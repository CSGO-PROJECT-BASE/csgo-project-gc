// Tests for the sound cache giving memory back when a PC runs short
// (client_sound_shed.h, 20 Dec 2026).
//
// HOW TO RUN: build.bat in this folder (needs the Visual Studio build tools).
// It builds a 32-bit program from the real client_sound_shed.h and runs it.
//
// Three parts:
//  1. The sums in client_sound_shed.h, checked directly.
//  2. A stand-in sound cache that follows the engine's own rule for a new
//     sound, as read from engine.dll (engine + 0x5D97D): over the limit, free
//     as many bytes as the new sound needs, and if the cache is still over
//     the limit the sound is refused. The steps of ShedSoundsWhenShort
//     (client_cache_limits_sound.inc) are run against it every quarter
//     second, in the same order, through whole made-up matches.
//  3. The real engine.dll files, read as plain files: the place the 2 Dec fix
//     goes is found the way the GC finds it, and the function the GC will
//     call must start exactly kEvictorStartBack bytes before it, with the
//     bytes the GC checks, and end by taking one number off the stack.
// Nothing of the game is started.

#include "../../client_sound_shed.h"

#include <cstdio>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

using namespace SoundShed;

static int s_checks, s_failed;
#define CHECK(what)                                              \
    do                                                           \
    {                                                            \
        ++s_checks;                                              \
        if (!(what))                                             \
        {                                                        \
            ++s_failed;                                          \
            printf("FAILED line %d: %s\n", __LINE__, #what);     \
        }                                                        \
    } while (0)

// The live figures (22 Dec 2026: the full limit is 255 MB, the same as normal CS:GO; it was 300).
constexpr unsigned kFullMb = 255;
// The made-up games below were written for a 300 MB cache: the rest of the game holds this much more,
// so free memory crosses the same figures with the smaller cache.
constexpr unsigned kOtherMore = 300 - kFullMb;
static Settings Live()
{
    Settings settings;
    settings.fullLimitBytes = kFullMb * kMb;
    settings.shortLimitBytes = 128 * kMb;
    settings.startFreeMb = 600;
    return settings;
}

// 22 Dec 2026: sounds given back at the main menu after a match.
static void TheMenuSums()
{
    const unsigned keep = 64 * kMb;
    CHECK(MenuBytesToThrowOut(267 * kMb, 0) == 0);            // switched off
    CHECK(MenuBytesToThrowOut(64 * kMb, keep) == 0);           // already down
    CHECK(MenuBytesToThrowOut(10 * kMb, keep) == 0);
    CHECK(MenuBytesToThrowOut(267 * kMb, keep) == 16 * kMb);   // one bite
    CHECK(MenuBytesToThrowOut(70 * kMb, keep) == 6 * kMb);     // never under what is kept
    CHECK(MenuBytesToThrowOut(64 * kMb + 1, keep) == 1);
    CHECK(!MenuKeepGoing(80 * kMb, 64 * kMb, keep, 1));        // down: stop
    CHECK(MenuKeepGoing(267 * kMb, 251 * kMb, keep, 1));       // still over and it freed something: go on
    CHECK(!MenuKeepGoing(267 * kMb, 267 * kMb, keep, 1));      // a go freed nothing: stop
    CHECK(!MenuKeepGoing(267 * kMb, 270 * kMb, keep, 1));      // the cache grew (a map is loading): stop
    CHECK(!MenuKeepGoing(267 * kMb, 251 * kMb, keep, kMenuMaxGoes));
    CHECK(!MenuKeepGoing(267 * kMb, 251 * kMb, 0, 1));
    // a whole visit to the menu: 267 MB comes down to exactly 64 MB, and never lower
    unsigned held = 267 * kMb, goes = 0;
    for (;;)
    {
        const unsigned bytes = MenuBytesToThrowOut(held, keep);
        if (!bytes)
        {
            break;
        }
        const unsigned before = held;
        held -= bytes;
        ++goes;
        CHECK(held >= keep);
        if (!MenuKeepGoing(before, held, keep, goes))
        {
            break;
        }
    }
    CHECK(held == keep);
    CHECK(goes == 13);                                         // 203 MB in 16 MB bites: a little over 3 seconds
    CHECK(goes < kMenuMaxGoes);
    // the biggest cache the settings allow (1024 MB) still finishes inside the cap
    static_assert((1024 - 32) / kMenuBiteMb + 1 <= kMenuMaxGoes, "the biggest cache must finish inside the cap");
}

static void TheSums()
{
    const Settings live = Live();
    CHECK(Enabled(live));
    CHECK(ResumeFreeMb(live) == 800);

    // Short or not.
    CHECK(!NowShort(false, 2400, live));
    CHECK(!NowShort(false, 600, live));
    CHECK(NowShort(false, 599, live));
    CHECK(NowShort(true, 599, live));
    CHECK(NowShort(true, 727, live));  // all 127 MB given back from 600: still short, no flipping
    CHECK(NowShort(true, 800, live));
    CHECK(!NowShort(true, 801, live));

    // Switched off, or limits that make no sense: never short, nothing thrown out.
    Settings off = live;
    off.startFreeMb = 0;
    CHECK(!Enabled(off) && !NowShort(false, 10, off) && !NowShort(true, 10, off));
    Settings same = live;
    same.shortLimitBytes = same.fullLimitBytes;
    CHECK(!Enabled(same) && !NowShort(false, 10, same));
    Settings upsideDown = live;
    upsideDown.shortLimitBytes = 400 * kMb;
    CHECK(!Enabled(upsideDown) && !NowShort(false, 10, upsideDown));
    Settings noShort = live;
    noShort.shortLimitBytes = 0;
    CHECK(!Enabled(noShort));

    // The resume figure always clears everything the cache can give back.
    Settings wide = live;
    wide.fullLimitBytes = 1024 * kMb;
    wide.shortLimitBytes = 32 * kMb;
    CHECK(ResumeFreeMb(wide) > wide.startFreeMb + (1024 - 32));
    CHECK(NowShort(true, wide.startFreeMb + 992, wide));

    // How much to throw out.
    CHECK(BytesToThrowOut(false, 100, kFullMb * kMb, live) == 0);          // not short: never
    CHECK(BytesToThrowOut(true, 590, 128 * kMb, live) == 0);           // already down
    CHECK(BytesToThrowOut(true, 590, 100 * kMb, live) == 0);
    CHECK(BytesToThrowOut(true, 590, kFullMb * kMb, live) == 4 * kMb);     // a small bite
    CHECK(BytesToThrowOut(true, 400, kFullMb * kMb, live) == 4 * kMb);
    CHECK(BytesToThrowOut(true, 399, kFullMb * kMb, live) == 16 * kMb);    // urgent: a bigger one
    CHECK(BytesToThrowOut(true, 590, 129 * kMb, live) == 1 * kMb);     // never under the short limit
    CHECK(BytesToThrowOut(true, 100, 128 * kMb + 5, live) == 5);

    // The limit.
    CHECK(LimitFor(false, 50 * kMb, live) == kFullMb * kMb);
    CHECK(LimitFor(false, kFullMb * kMb, live) == kFullMb * kMb);
    CHECK(LimitFor(true, 50 * kMb, live) == 128 * kMb);
    CHECK(LimitFor(true, 128 * kMb, live) == 128 * kMb);
    CHECK(LimitFor(true, 200 * kMb, live) == 202 * kMb);               // draining: just above what it holds
    CHECK(LimitFor(true, 299 * kMb, live) == kFullMb * kMb);               // never over the full limit
    CHECK(LimitFor(true, kFullMb * kMb, live) == kFullMb * kMb);
    for (unsigned held = 0; held <= kFullMb; ++held)
    {
        const unsigned limit = LimitFor(true, held * kMb, live);
        if (limit < held * kMb || limit > kFullMb * kMb || limit < 128 * kMb)
        {
            CHECK(!"the short limit left its bounds");
        }
    }
}

// A stand-in for the engine's sound cache.
struct FakeCache
{
    std::deque<unsigned> sounds; // sizes, the one used longest ago first
    unsigned held = 0, limit = 0;
    unsigned pinnedBytes = 0;    // at the front of the queue and never freed (still held or still loading)
    unsigned refused = 0, loaded = 0, evictCalls = 0, mostFreedInOneCall = 0;
    unsigned long long freedBytes = 0;

    // The engine's throwing-out function: frees the sounds used longest ago
    // until it has freed `bytes`, or nothing it may free is left.
    void Evict(unsigned bytes)
    {
        ++evictCalls;
        unsigned freed = 0;
        while (freed < bytes && held > pinnedBytes && !sounds.empty())
        {
            const unsigned size = sounds.front();
            sounds.pop_front();
            held -= size;
            freed += size;
        }
        freedBytes += freed;
        if (freed > mostFreedInOneCall)
        {
            mostFreedInOneCall = freed;
        }
    }
    // The engine's rule for a new sound (engine + 0x5D97D).
    bool Load(unsigned size)
    {
        if (held + size > limit)
        {
            Evict(size);
            if (held + size > limit)
            {
                ++refused;
                return false;
            }
        }
        sounds.push_back(size);
        held += size;
        ++loaded;
        return true;
    }
};

struct Run
{
    unsigned refused = 0, becameShort = 0, becameRoomy = 0, ticksToShort = 0, lowestFreeMb = 0xFFFFFFFFu;
    unsigned heldAtEndMb = 0, limitAtEndMb = 0, biggestBiteKb = 0, gcCalls = 0;
    bool limitEverUnderHeld = false, limitEverOverFull = false, touchedWhileRoomy = false;
};

// One made-up session. otherMb(tick) is everything in the game's 4 GB except
// the sounds; the cache starts with startHeldMb of 150 KB sounds and
// loadsPerTick new sounds arrive every quarter second.
template <typename OtherFn>
static Run Play(const Settings &settings, unsigned startHeldMb, unsigned pinnedMb, unsigned loadsPerTick, unsigned ticks,
    OtherFn otherMb, bool naive = false)
{
    const unsigned kSound = 150 * 1024;
    FakeCache cache;
    cache.limit = settings.fullLimitBytes;
    cache.pinnedBytes = pinnedMb * kMb;
    while (cache.held + kSound <= startHeldMb * kMb)
    {
        cache.sounds.push_back(kSound);
        cache.held += kSound;
    }
    Run run;
    bool isShort = false;
    unsigned shortSince = 0;
    for (unsigned tick = 0; tick < ticks; ++tick)
    {
        const unsigned usedMb = otherMb(tick) + cache.held / kMb;
        const unsigned freeMb = usedMb >= 4095 ? 0 : 4095 - usedMb;
        if (freeMb < run.lowestFreeMb)
        {
            run.lowestFreeMb = freeMb;
        }
        // ---- the steps of ShedSoundsWhenShort, in its order ----
        const bool nowShort = NowShort(isShort, freeMb, settings);
        if (!nowShort)
        {
            if (isShort)
            {
                isShort = false;
                cache.limit = settings.fullLimitBytes;
                ++run.becameRoomy;
            }
        }
        else
        {
            if (!isShort)
            {
                isShort = true;
                ++run.becameShort;
                shortSince = tick;
            }
            if (naive)
            {
                cache.limit = settings.shortLimitBytes; // what this change does NOT do
            }
            else
            {
                const unsigned bytes = BytesToThrowOut(true, freeMb, cache.held, settings);
                if (bytes)
                {
                    const unsigned before = cache.held;
                    cache.Evict(bytes);
                    ++run.gcCalls;
                    if ((before - cache.held) / 1024 > run.biggestBiteKb)
                    {
                        run.biggestBiteKb = (before - cache.held) / 1024;
                    }
                }
                cache.limit = LimitFor(true, cache.held, settings);
            }
            if (!run.ticksToShort && cache.held <= settings.shortLimitBytes)
            {
                run.ticksToShort = tick - shortSince + 1;
            }
        }
        // ---- end of the steps ----
        if (!naive && cache.limit < cache.held)
        {
            run.limitEverUnderHeld = true;
        }
        if (cache.limit > settings.fullLimitBytes)
        {
            run.limitEverOverFull = true;
        }
        if (!isShort && (cache.limit != settings.fullLimitBytes || run.gcCalls != 0) && run.becameShort == 0)
        {
            run.touchedWhileRoomy = true;
        }
        for (unsigned i = 0; i < loadsPerTick; ++i)
        {
            cache.Load(kSound); // the game goes on loading sounds
        }
    }
    run.refused = cache.refused;
    run.heldAtEndMb = cache.held / kMb;
    run.limitAtEndMb = cache.limit / kMb;
    return run;
}

static void MadeUpMatches()
{
    const Settings live = Live();

    // A. A PC with room (the owner's: about 1,100 MB free at the worst): a 40
    // minute match with the cache full. Nothing is ever touched.
    {
        const Run run = Play(live, kFullMb, 0, 5, 40 * 60 * 4, [](unsigned) { return 2700u; });
        printf("A  PC with room: lowest free %u MB, GC calls %u, limit %u MB, refused %u\n", run.lowestFreeMb, run.gcCalls,
            run.limitAtEndMb, run.refused);
        CHECK(run.becameShort == 0 && run.gcCalls == 0 && !run.touchedWhileRoomy);
        CHECK(run.limitAtEndMb == kFullMb && run.refused == 0);
    }
    // A2. Just above the line the whole time (601 MB free at the worst): still nothing.
    {
        const Run run = Play(live, kFullMb, 0, 5, 2400, [](unsigned) { return 4095u - 601u - kFullMb; });
        CHECK(run.lowestFreeMb >= 600 && run.becameShort == 0 && run.gcCalls == 0 && run.limitAtEndMb == kFullMb);
    }
    // B. Memory creeps up until under 600 MB is free, cache full at 255 MB, sounds
    // still loading 20 a second. It drains to 128 MB in small bites, no sound
    // is ever refused, and it does not flip back.
    {
        const Run run = Play(live, kFullMb, 0, 5, 2400, [](unsigned tick) { return 2900u + kOtherMore + (tick < 305 ? tick : 305u); });
        printf("B  short, just under 600 MB free: down to %u MB in %.1f s, biggest bite %u KB, refused %u, lowest free %u MB\n",
            run.heldAtEndMb, run.ticksToShort / 4.0, run.biggestBiteKb, run.refused, run.lowestFreeMb);
        CHECK(run.becameShort == 1 && run.becameRoomy == 0);
        CHECK(run.refused == 0 && !run.limitEverUnderHeld && !run.limitEverOverFull);
        CHECK(run.heldAtEndMb <= 128 && run.heldAtEndMb >= 126 && run.limitAtEndMb == 128);
        CHECK(run.ticksToShort > 0 && run.ticksToShort <= 60 * 4);
        CHECK(run.biggestBiteKb <= 4 * 1024 + 150);
        CHECK(run.lowestFreeMb >= 580);
    }
    // C. Memory shoots up (a map loading on a PC that does not fit): urgent
    // bites of 16 MB while under 400 MB free, small ones again once the
    // first 55 MB is back, all 127 MB back within about 10 seconds.
    {
        const Run run = Play(live, kFullMb, 0, 5, 400, [](unsigned tick) { return tick < 20 ? 2700u : 3450u; });
        printf("C  sudden, under 400 MB free: down to %u MB in %.1f s, biggest bite %u KB, refused %u\n", run.heldAtEndMb,
            run.ticksToShort / 4.0, run.biggestBiteKb, run.refused);
        CHECK(run.becameShort == 1 && run.refused == 0 && !run.limitEverUnderHeld);
        CHECK(run.ticksToShort > 0 && run.ticksToShort <= 11 * 4);
        CHECK(run.biggestBiteKb > 8 * 1024); // the urgent bites were used
        CHECK(run.biggestBiteKb <= 16 * 1024 + 150);
        CHECK(run.heldAtEndMb <= 128);
    }
    // D. Short during the match, then back at the menu with plenty free: the
    // full 255 MB limit returns, once.
    {
        const Run run = Play(live, kFullMb, 0, 5, 2400, [](unsigned tick) { return tick < 1200 ? 3210u + kOtherMore : 2300u; });
        printf("D  back to room: short %u time(s), roomy again %u time(s), limit %u MB, cache %u MB, refused %u\n",
            run.becameShort, run.becameRoomy, run.limitAtEndMb, run.heldAtEndMb, run.refused);
        CHECK(run.becameShort == 1 && run.becameRoomy == 1);
        CHECK(run.limitAtEndMb == kFullMb && run.refused == 0 && !run.limitEverUnderHeld);
        CHECK(run.heldAtEndMb > 128); // and it fills again
    }
    // E. 200 MB of the cache cannot be freed (sounds still held): the limit
    // stays above what the cache holds, so new sounds still load.
    {
        const Run run = Play(live, kFullMb, 200, 5, 1200, [](unsigned) { return 3210u + kOtherMore; });
        printf("E  200 MB cannot be freed: cache %u MB, limit %u MB, refused %u\n", run.heldAtEndMb, run.limitAtEndMb,
            run.refused);
        CHECK(run.refused == 0 && !run.limitEverUnderHeld);
        CHECK(run.heldAtEndMb >= 200 && run.limitAtEndMb >= run.heldAtEndMb && run.limitAtEndMb <= kFullMb);
    }
    // F. Hovering right at the line, free memory going 595, 605, 595 ... as
    // other things come and go: it becomes short once and stays, no flipping.
    {
        const Run run = Play(live, 128, 0, 5, 2400, [](unsigned tick) { return 4095u - 128u - ((tick / 8) % 2 ? 605u : 595u); });
        CHECK(run.becameShort == 1 && run.becameRoomy == 0 && run.refused == 0);
    }
    // G. Switched off ("sound_cache_short_free_mb" "0"): nothing, however short.
    {
        Settings off = live;
        off.startFreeMb = 0;
        const Run run = Play(off, kFullMb, 0, 5, 800, [](unsigned) { return 3500u; });
        CHECK(run.becameShort == 0 && run.gcCalls == 0 && run.limitAtEndMb == kFullMb && run.refused == 0);
    }
    // H. What is NOT done, to show why: the limit dropped to 128 MB at once
    // with 255 MB in the cache. By the engine's rule new sounds are refused
    // until the cache has drained.
    {
        const Run run = Play(live, kFullMb, 0, 5, 2400, [](unsigned) { return 3210u + kOtherMore; }, true);
        printf("H  (not done) limit dropped at once: %u sounds refused\n", run.refused);
        CHECK(run.refused > 100);
    }
}

// ---- the real engine.dll, read as a plain file ----

static bool ReadFile(const char *path, std::vector<unsigned char> &out)
{
    FILE *file = fopen(path, "rb");
    if (!file)
    {
        return false;
    }
    fseek(file, 0, SEEK_END);
    const long size = ftell(file);
    fseek(file, 0, SEEK_SET);
    out.resize(size > 0 ? static_cast<size_t>(size) : 0);
    const size_t got = out.empty() ? 0 : fread(out.data(), 1, out.size(), file);
    fclose(file);
    return got == out.size() && !out.empty();
}

static unsigned U32(const std::vector<unsigned char> &d, size_t at)
{
    return d[at] | (d[at + 1] << 8) | (d[at + 2] << 16) | (static_cast<unsigned>(d[at + 3]) << 24);
}

static void RealEngine(const char *path)
{
    // The bytes FixSoundEvictor looks for (client_cache_limits_sound.inc, kEvictorBytes).
    static const unsigned char kEvictorBytes[] = { 0x8B, 0x43, 0x04, 0x85, 0xC0, 0x74, 0x18, 0x8B, 0x48, 0x08, 0x3B, 0x4D,
        0xF4, 0x73, 0x10, 0x8B, 0x58, 0x04 };
    std::vector<unsigned char> d;
    if (!ReadFile(path, d))
    {
        printf("   %s: not there, skipped\n", path);
        return;
    }
    const size_t pe = U32(d, 0x3C);
    const unsigned sections = d[pe + 6] | (d[pe + 7] << 8);
    const unsigned optional = d[pe + 20] | (d[pe + 21] << 8);
    size_t found = 0, foundRva = 0;
    int matches = 0;
    for (unsigned i = 0; i < sections; ++i)
    {
        const size_t s = pe + 24 + optional + 40 * i;
        const unsigned virtualSize = U32(d, s + 8), rva = U32(d, s + 12), rawSize = U32(d, s + 16), raw = U32(d, s + 20);
        const unsigned characteristics = U32(d, s + 36);
        if (!(characteristics & 0x20000000)) // executable
        {
            continue;
        }
        const size_t size = virtualSize < rawSize ? virtualSize : rawSize;
        for (size_t offset = 0; offset + sizeof(kEvictorBytes) <= size; ++offset)
        {
            if (memcmp(&d[raw + offset], kEvictorBytes, sizeof(kEvictorBytes)) == 0)
            {
                found = raw + offset;
                foundRva = rva + offset;
                ++matches;
            }
        }
    }
    printf("   %s: the fix's place found %d time(s), at engine + 0x%zX\n", path, matches, foundRva);
    CHECK(matches == 1);
    if (matches != 1)
    {
        return;
    }
    const size_t start = found - kEvictorStartBack;
    printf("   the function the GC calls: engine + 0x%zX\n", foundRva - kEvictorStartBack);
    // It starts with the bytes the GC checks before it ever calls it ...
    CHECK(memcmp(&d[start], kEvictorStartBytes, sizeof(kEvictorStartBytes)) == 0);
    // ... is the start of a function (padding before it) ...
    CHECK(d[start - 1] == 0xCC);
    // ... takes its one number from [ebp+8] and compares it with 0 ...
    static const unsigned char kReadsArgument[] = { 0x83, 0x7D, 0x08, 0x00 };
    bool readsArgument = false;
    size_t end = 0;
    for (size_t at = start; at < start + 0x140; ++at)
    {
        readsArgument = readsArgument || memcmp(&d[at], kReadsArgument, sizeof(kReadsArgument)) == 0;
        // ... and ends "pop ebx / mov esp, ebp / pop ebp / ret 4": one number off the stack, so __stdcall with one argument.
        static const unsigned char kEnd[] = { 0x5B, 0x8B, 0xE5, 0x5D, 0xC2, 0x04, 0x00 };
        if (!end && memcmp(&d[at], kEnd, sizeof(kEnd)) == 0)
        {
            end = at + sizeof(kEnd);
        }
    }
    CHECK(readsArgument);
    CHECK(end != 0 && end > found); // the fix's place is inside this same function
    // The engine's own rule for a new sound, which the whole design rests on:
    // "push esi / call <this function>" with esi the new sound's size, then a
    // second look at the limit.
    int callers = 0;
    for (size_t at = 0x400; at + 5 < d.size(); ++at)
    {
        if (d[at] == 0xE8)
        {
            const int relative = static_cast<int>(U32(d, at + 1));
            if (static_cast<long long>(at) + 5 + relative == static_cast<long long>(start))
            {
                ++callers;
                if (d[at - 1] == 0x56) // push esi
                {
                    // mov eax, [held] / add eax, esi / cmp eax, [limit] / ja refused
                    CHECK(d[at + 5] == 0xA1 && d[at + 10] == 0x03 && d[at + 11] == 0xC6 && d[at + 12] == 0x3B && d[at + 13] == 0x05
                        && d[at + 18] == 0x0F && d[at + 19] == 0x87);
                    // held and limit are next to each other, held first (the GC reads held as limit - 1)
                    CHECK(U32(d, at + 6) + 4 == U32(d, at + 14));
                }
            }
        }
    }
    printf("   called from %d place(s) in the engine\n", callers);
    CHECK(callers == 2);
}

int main(int argc, char **argv)
{
    TheSums();
    TheMenuSums();
    MadeUpMatches();
    printf("the real engine.dll:\n");
    if (argc > 1)
    {
        for (int i = 1; i < argc; ++i)
        {
            RealEngine(argv[i]);
        }
    }
    else
    {
        RealEngine("C:\\CSGO Project\\bin\\engine.dll");
        RealEngine("C:\\Program Files (x86)\\CSGO Project\\bin\\engine.dll");
    }
    printf("%d checks, %d failed\n", s_checks, s_failed);
    return s_failed ? 1 : 0;
}
