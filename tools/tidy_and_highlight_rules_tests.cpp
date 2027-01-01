// Tests for tidy_and_highlight_rules.h (22 Dec 2026).
// Build and run from the GC folder's tools folder:
//   g++ -std=c++17 -I.. tidy_and_highlight_rules_tests.cpp -o tidy_and_highlight_rules_tests && ./tidy_and_highlight_rules_tests
#include "tidy_and_highlight_rules.h"
#include <cstdio>

using namespace TidyAndHighlights;

namespace
{
int s_failed;
int s_run;

void Expect(bool ok, const char *what)
{
    s_run++;
    if (!ok)
    {
        s_failed++;
        std::printf("FAIL: %s\n", what);
    }
}

// A stand-in for the engine's demo player, stepped the way the packet
// reader steps it: GetImportantGameEventIDs (builds the list only while it
// is empty), then ScanForImportantTicks (returns at once when ticks were
// found or the list is empty). Counts how often the recording is read.
struct FakeEngine
{
    int listCount = 0;     // +0x8C4
    int foundCount = 0;    // +0x8D8
    int kindsInGame = 6;   // what GetImportantGameEventIDs puts in the list
    int ticksInRecording = 0;
    int reads = 0;         // whole-recording reads
    int scanCalls = 0;     // calls that reached the stock scan

    void EventList()
    {
        if (listCount == 0)
        {
            listCount = kindsInGame;
        }
    }
    void Scan()
    {
        scanCalls++;
        if (foundCount > 0 || listCount == 0)
        {
            return;
        }
        reads++;
        foundCount = ticksInRecording;
    }
    void StopPlayback()
    {
        foundCount = 0;
        listCount = 0;
    }
};

void Step(FakeEngine &engine, ScanMemory &memory, bool on, const void *player)
{
    BeforeEventList(memory, player, engine.listCount);
    engine.EventList();
    if (DecideScan(memory, on, player, engine.foundCount, engine.listCount) == ScanChoice::RunStock)
    {
        engine.Scan();
    }
}

void TestTidy()
{
    const unsigned need = StackNeededForTidy(4490);
    Expect(DecideTidy(true, true, false, 0, need, false) == TidyChoice::RunStock, "main thread tidies, whatever its stack");
    Expect(DecideTidy(false, false, false, 0, need, false) == TidyChoice::RunStock, "switched off: any thread tidies, as stock");
    Expect(DecideTidy(false, true, true, 0, need, false) == TidyChoice::RunStock, "switched off: main thread tidies");
    // The crash: panorama's helper thread, 64 KB of stack, the 48-byte pool at
    // 4,490 pages (crash file 20261222_032426).
    Expect(need > 64 * 1024, "4,490 pages need more than panorama's whole 64 KB stack");
    Expect(DecideTidy(true, false, true, 60 * 1024, need, false) == TidyChoice::SayNothing, "panorama's thread is refused");
    // A worker with 1 MB of stack keeps the stock tidy-up, the last-chance
    // one before an out-of-memory close included.
    Expect(DecideTidy(true, false, true, 1000 * 1024, need, false) == TidyChoice::RunStock, "1 MB thread tidies as stock");
    // The whole store (14,336 pages) in one pool: 5 lists of 57,344 bytes.
    const unsigned worst = StackNeededForTidy(14336);
    Expect(worst == 5 * 57344 + kStackMargin, "worst case: 5 lists of 4 bytes a page plus the margin");
    Expect(DecideTidy(true, false, true, worst - 1, worst, false) == TidyChoice::SayNothing, "one byte short: refused");
    Expect(DecideTidy(true, false, true, worst, worst, false) == TidyChoice::RunStock, "just enough: tidies");
    // Measured need for 4,490 pages in the crash file: 3 lists, 53,904 bytes,
    // and it overflowed before the helper's two (+0xD340). The rule must cover all 5.
    Expect(need >= 5 * 17968, "4,490 pages: room for all five lists");
    Expect(need == 5 * 17968 + kStackMargin, "4,490 pages: exactly 5 lists plus the margin");
    Expect(DecideTidy(true, false, false, 900 * 1024, need, false) == TidyChoice::SayNothing, "stack not measured: refused");
    // 22 Dec 2026, after game test 48 f: with the helper running, a thread
    // without room hands the tidy-up over instead of being refused.
    Expect(DecideTidy(true, false, true, 60 * 1024, need, true) == TidyChoice::HandToHelper, "panorama's thread hands over");
    Expect(DecideTidy(true, false, false, 900 * 1024, need, true) == TidyChoice::HandToHelper, "stack not measured: hands over");
    Expect(DecideTidy(true, false, true, worst - 1, worst, true) == TidyChoice::HandToHelper, "one byte short: hands over");
    Expect(DecideTidy(true, false, true, worst, worst, true) == TidyChoice::RunStock, "room: tidies itself, helper or not");
    Expect(DecideTidy(true, true, false, 0, need, true) == TidyChoice::RunStock, "main thread never hands over");
    Expect(DecideTidy(false, false, true, 60 * 1024, need, true) == TidyChoice::RunStock, "switched off: stock, never hands over");
    // The helper's own stack covers the worst case with room to spare.
    Expect(HelperMayTidy(true, kHelperStackBytes - 4096, worst), "1 MB helper: room for the whole store in one pool");
    Expect(!HelperMayTidy(true, 60 * 1024, need), "helper rule: same room rule");
    Expect(!HelperMayTidy(false, kHelperStackBytes, need), "helper stack not measured: no");
    Expect(worst < kHelperStackBytes / 3, "worst need is under a third of the helper's stack");
    Expect(kHelperWaitMs > 215, "the wait outlasts the slowest tidy-up seen");
    // Asks and answers, wrapping included.
    Expect(AskAnswered(5, 5), "own ask done");
    Expect(AskAnswered(5, 7), "later ask done covers it");
    Expect(!AskAnswered(6, 5), "not yet");
    Expect(AskAnswered(0xFFFFFFFFu, 0u), "wraps: done 0 after ask 0xFFFFFFFF");
    Expect(!AskAnswered(1u, 0xFFFFFFFFu), "wraps: ask 1 not done by 0xFFFFFFFF");
    Expect(StackNeededForTidy(0) == kStackMargin, "empty pools: margin only");
    Expect(StackNeededForTidy(0xFFFFFFFFu) == StackNeededForTidy(kMostPages), "a bad read cannot wrap round");
    Expect(StackNeededForTidy(kMostPages) > 16u * 1024 * 1024, "a bad read asks for more stack than any thread has");
}

void TestNoKillsRecordingReadOnce()
{
    FakeEngine engine;
    ScanMemory memory;
    int player = 0;
    for (int i = 0; i < 10000; ++i)
    {
        Step(engine, memory, true, &player);
    }
    Expect(engine.reads == 1, "no kills: the recording is read once in 10000 steps");
}

void TestNoKillsStockReadsEveryStep()
{
    FakeEngine engine;
    ScanMemory memory;
    int player = 0;
    for (int i = 0; i < 500; ++i)
    {
        Step(engine, memory, false, &player);
    }
    Expect(engine.reads == 500, "switched off: stock reads on every step");
}

void TestNormalRecordingFindsHighlights()
{
    FakeEngine engine;
    engine.ticksInRecording = 37;
    ScanMemory memory;
    int player = 0;
    for (int i = 0; i < 1000; ++i)
    {
        Step(engine, memory, true, &player);
    }
    Expect(engine.reads == 1, "normal recording: read once");
    Expect(engine.foundCount == 37, "normal recording: highlights found");
}

void TestNextPlaybackScansAgain()
{
    FakeEngine engine;
    ScanMemory memory;
    int player = 0;
    for (int i = 0; i < 100; ++i)
    {
        Step(engine, memory, true, &player);
    }
    engine.StopPlayback();
    engine.ticksInRecording = 12; // playdemo of a normal recording next
    for (int i = 0; i < 100; ++i)
    {
        Step(engine, memory, true, &player);
    }
    Expect(engine.reads == 2, "second playback: scanned again");
    Expect(engine.foundCount == 12, "second playback: its highlights found");
    // the same empty recording played again also gets its one scan
    engine.StopPlayback();
    engine.ticksInRecording = 0;
    for (int i = 0; i < 100; ++i)
    {
        Step(engine, memory, true, &player);
    }
    Expect(engine.reads == 3, "third playback (no kills again): one more read only");
}

void TestNoEventKindsNeverCounts()
{
    // The game has no important event kinds: stock returns at once, and
    // that must not use up the one scan.
    FakeEngine engine;
    engine.kindsInGame = 0;
    ScanMemory memory;
    int player = 0;
    for (int i = 0; i < 50; ++i)
    {
        Step(engine, memory, true, &player);
    }
    Expect(engine.reads == 0, "no event kinds: nothing read");
    Expect(engine.scanCalls == 50, "no event kinds: stock called (returns at once)");
    Expect(!memory.scanned, "no event kinds: the one scan is not used up");
}

void TestOtherPlayerResets()
{
    ScanMemory memory;
    int a = 0;
    int b = 0;
    Expect(DecideScan(memory, true, &a, 0, 5) == ScanChoice::RunStock, "first scan runs");
    Expect(DecideScan(memory, true, &a, 0, 5) == ScanChoice::SkipFoundNone, "second scan skipped");
    Expect(DecideScan(memory, true, &b, 0, 5) == ScanChoice::RunStock, "another demo player: scan runs");
}

void TestFoundAlwaysStock()
{
    ScanMemory memory;
    int a = 0;
    memory.player = &a;
    memory.scanned = true;
    Expect(DecideScan(memory, true, &a, 3, 5) == ScanChoice::RunStock, "ticks found: stock (returns at once)");
}
} // namespace

int main()
{
    TestTidy();
    TestNoKillsRecordingReadOnce();
    TestNoKillsStockReadsEveryStep();
    TestNormalRecordingFindsHighlights();
    TestNextPlaybackScansAgain();
    TestNoEventKindsNeverCounts();
    TestOtherPlayerResets();
    TestFoundAlwaysStock();
    std::printf("%d of %d checks passed\n", s_run - s_failed, s_run);
    return s_failed ? 1 : 0;
}
