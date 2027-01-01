#pragma once

// The rules for two stock CS:GO faults fixed in csgc.dll on 22 Dec 2026
// (client_tidy_and_highlights.h). Pure, so tools/tidy_and_highlight_rules_tests.cpp
// can test them on any computer.
//
// 1. THE TIDY-UP. tier0.dll keeps small pieces of memory in a fixed 224 MB
//    store. When a request finds its pool full, tier0 tidies every pool
//    (tier0+0xC110) on whichever thread asked. On panorama's helper thread
//    (64 KB of stack) that needs about 54 KB for our biggest pool and the game
//    closes with a stack overflow (0xC00000FD at tier0+0x3B839). Now the main
//    thread, and any thread with stack left for the biggest pool, tidies as
//    before. A thread without that room hands the tidy-up to our helper
//    thread (1 MB of stack) and waits for it, so the store is tidied exactly
//    as stock, only on a thread that has the room (22 Dec 2026, after game
//    test 48 f: refusing outright looked like it left about 150 MB of room
//    set aside). Only if the helper is missing, or has not finished in
//    kHelperWaitMs, is that thread told "nothing freed" (0); its request
//    then takes the normal memory path, as it does when a tidy-up frees
//    nothing.
//
// 2. THE HIGHLIGHT SCAN. While a recording plays, the engine looks for its
//    important moments (kills, round events: CDemoPlayer::ScanForImportantTicks,
//    engine+0xC2C50) by re-reading the whole recording. The stock engine only
//    stops once it has found some, so a recording with none is re-read on
//    every step: about one picture every 5 seconds, and it never ends. Now the
//    scan runs once per playback. A playback starts when the engine builds its
//    list of important event kinds again (GetImportantGameEventIDs,
//    engine+0xC2890, only does that when the list is empty; StopPlayback
//    empties it), so that is when "scanned" is forgotten.
namespace TidyAndHighlights
{

// ---- 1. the tidy-up -------------------------------------------------------

enum class TidyChoice
{
    RunStock,     // call tier0's own tidy-up, as before
    HandToHelper, // our helper thread (room on its stack) tidies; this thread waits
    SayNothing    // return 0 ("nothing freed") without tidying
};

// How long a thread waits for the helper's tidy-up. A tidy-up takes about
// 2 ms, 215 ms at the very worst seen (game test 47). Past this the thread
// is told "nothing freed" and the helper's tidy-up goes on by itself; this
// is also what keeps a thread that holds something the tidy-up needs from
// waiting for ever.
constexpr unsigned kHelperWaitMs = 500;

// The helper's stack: a reservation, only the pages used are committed.
// The worst case (every one of the store's 14,336 pages in one pool) needs
// StackNeededForTidy(14336) = 319 KB.
constexpr unsigned kHelperStackBytes = 1024 * 1024;

// The stack a tidy-up needs (code reviews, 22 Dec 2026). Tidying one pool
// (tier0+0xCF20) sets aside three lists on the stack, and its helper
// (+0xD340) two more (+0xD351 sized by the free pages found, +0xD40A by the
// pool's pages): five lists, each 4 bytes for every page the pool owns,
// rounded up to 16 bytes (lea [count*4+15]; and -16). The pools are tidied
// one after another, so the biggest pool decides. On top: the functions' own
// frames and what Windows keeps at the end of every stack, which
// kStackMargin covers many times over (the frames are well under 1 KB; 32 KB
// is also over 1,600 pages of growth between the look and the tidy-up).
constexpr unsigned kTidyLists = 5;
constexpr unsigned kStackMargin = 32 * 1024;
constexpr unsigned kMostPages = 1u << 20; // 16 GB of pages: anything above is a bad read

inline unsigned StackNeededForTidy(unsigned biggestPoolPages)
{
    if (biggestPoolPages > kMostPages)
    {
        biggestPoolPages = kMostPages;
    }
    const unsigned list = (biggestPoolPages * 4 + 15) & ~15u;
    return kTidyLists * list + kStackMargin;
}

// Stock on the main thread, and on any thread with room on its stack for
// the tidy-up (so the last-chance tidy before an out-of-memory close still
// runs there). A thread that would overflow, such as panorama's 64 KB
// helper thread once a pool is big, hands it to our helper thread when that
// is running (helperReady), and is told "nothing freed" only when it is not.
// stackKnown false (the thread's stack could not be measured) counts as no
// room. The helper itself never hands on: it calls tier0's tidy-up directly,
// after HelperMayTidy.
inline TidyChoice DecideTidy(bool switchedOn, bool onMainThread, bool stackKnown, unsigned stackLeft, unsigned stackNeeded,
    bool helperReady)
{
    if (!switchedOn || onMainThread)
    {
        return TidyChoice::RunStock;
    }
    if (stackKnown && stackLeft >= stackNeeded)
    {
        return TidyChoice::RunStock;
    }
    return helperReady ? TidyChoice::HandToHelper : TidyChoice::SayNothing;
}

// The same room rule on the helper's own stack (always true with 1 MB and
// the 224 MB store; checked anyway in case a pool is read wrong).
inline bool HelperMayTidy(bool stackKnown, unsigned stackLeft, unsigned stackNeeded)
{
    return stackKnown && stackLeft >= stackNeeded;
}

// Handing over: a thread asks for tidy-up number `asked` (the count of asks
// so far, its own included); the helper says which ask it has finished
// (`done`, it always takes every ask made before it started). The thread's
// own ask is answered once done has reached it. Counts wrap like unsigned
// ints, so compare by difference.
inline bool AskAnswered(unsigned asked, unsigned done)
{
    return static_cast<int>(done - asked) >= 0;
}

// ---- 2. the highlight scan ------------------------------------------------

// One per game: the engine has one demo player.
struct ScanMemory
{
    const void *player = nullptr; // the demo player the memory is about
    bool scanned = false;         // the scan has run in this playback
};

// Called just before the engine's GetImportantGameEventIDs. listCountBefore
// is the engine's important event kinds count (demo player +0x8C4) before it.
// An empty list means a new playback (the engine is about to build it again).
inline void BeforeEventList(ScanMemory &memory, const void *player, int listCountBefore)
{
    if (player != memory.player || listCountBefore == 0)
    {
        memory.player = player;
        memory.scanned = false;
    }
}

enum class ScanChoice
{
    RunStock,      // call the engine's scan (it may return at once by itself)
    SkipFoundNone  // the scan already ran in this playback and found nothing
};

// Called in place of the engine's ScanForImportantTicks. foundCount is the
// important ticks found so far (+0x8D8), listCount the event kinds (+0x8C4).
// The stock scan returns at once by itself when foundCount > 0 or
// listCount == 0, so only a call that really reads the recording counts.
inline ScanChoice DecideScan(ScanMemory &memory, bool switchedOn, const void *player, int foundCount, int listCount)
{
    if (player != memory.player)
    {
        memory.player = player;
        memory.scanned = false;
    }
    if (!switchedOn)
    {
        return ScanChoice::RunStock;
    }
    if (foundCount > 0 || listCount <= 0)
    {
        return ScanChoice::RunStock; // stock returns at once, nothing read
    }
    if (memory.scanned)
    {
        return ScanChoice::SkipFoundNone;
    }
    memory.scanned = true; // this call reads the recording once
    return ScanChoice::RunStock;
}

} // namespace TidyAndHighlights
