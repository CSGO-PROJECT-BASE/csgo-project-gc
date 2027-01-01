// Tests for leftover_server_rules.h (25 Dec 2026).
// Build and run from the GC folder's tools folder:
//   g++ -std=c++17 -I.. leftover_server_rules_tests.cpp -o leftover_server_rules_tests && ./leftover_server_rules_tests
#include "leftover_server_rules.h"
#include <cstdio>

using namespace LeftoverServer;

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

Facts Left()
{
    Facts f;
    f.readable = true;
    f.serverState = 2;
    f.hostState = kHostRun;
    f.hostNextState = kHostRun;
    f.signonState = kNotConnecting;
    f.inGame = false;
    f.loadingScreen = false;
    f.playingDemo = false;
    return f;
}

// looks until something happens, at most `most` looks; returns how many it took, 0 = nothing happened
int LooksUntil(Watch &watch, const Facts &f, unsigned &now, Act wanted, int most = 40)
{
    for (int i = 1; i <= most; i++)
    {
        now += kLookEveryMs;
        if (watch.Look(f, now) == wanted)
        {
            return i;
        }
    }
    return 0;
}

void NeverStops(const Facts &f, const char *what)
{
    Watch watch;
    unsigned now = 1000;
    Expect(LooksUntil(watch, f, now, Act::Stop, 400) == 0, what);
}
} // namespace

int main()
{
    Expect(!IsLeftOver(Facts{}), "nothing known: left alone");
    {
        Watch watch;
        unsigned now = 1000;
        Expect(LooksUntil(watch, Left(), now, Act::Stop) == kLooksInARow, "stopped at the fifth look");
        Facts gone = Left();
        gone.serverState = 0;
        Expect(LooksUntil(watch, gone, now, Act::Stopped) == 1, "says it stopped");
        Expect(LooksUntil(watch, gone, now, Act::Stop) == 0, "a normal menu is left alone");
        Expect(LooksUntil(watch, Left(), now, Act::Stop) == kLooksInARow, "a second refusal is dealt with too");
    }
    Facts f = Left(); f.readable = false; NeverStops(f, "not readable");
    f = Left(); f.serverState = 0; NeverStops(f, "online play or the menu: no server on this PC");
    f = Left(); f.serverState = 1; NeverStops(f, "a map still being read in");
    f = Left(); f.inGame = true; NeverStops(f, "in a match or a warm-up");
    f = Left(); f.loadingScreen = true; NeverStops(f, "a loading screen");
    f = Left(); f.playingDemo = true; NeverStops(f, "watching a recording");
    for (int signon = 1; signon <= 7; signon++)
    {
        f = Left(); f.signonState = signon; NeverStops(f, "joining or in a server");
    }
    f = Left(); f.signonState = -1; NeverStops(f, "signon unknown");
    for (int host = -1; host <= 7; host++)
    {
        if (host == kHostRun)
        {
            continue;
        }
        f = Left(); f.hostState = host; NeverStops(f, "the engine is starting, changing or stopping");
        f = Left(); f.hostNextState = host; NeverStops(f, "the engine is about to start, change or stop");
    }
    {
        // the short moment between a map read in and its player joining
        Watch watch;
        unsigned now = 1000;
        Facts joining = Left();
        joining.signonState = 1;
        bool stopped = false;
        for (int i = 0; i < 50; i++)
        {
            stopped = stopped || LooksUntil(watch, Left(), now, Act::Stop, kLooksInARow - 1) != 0;
            stopped = stopped || LooksUntil(watch, joining, now, Act::Stop, 1) != 0;
        }
        Expect(!stopped, "four looks and then joining never stops anything");
    }
    {
        Watch watch;
        unsigned now = 1000;
        LooksUntil(watch, Left(), now, Act::Stop, kLooksInARow - 1);
        now += 10000; // the game stood still for ten seconds
        Expect(watch.Look(Left(), now) == Act::Nothing, "a long gap starts the count again");
        Expect(LooksUntil(watch, Left(), now, Act::Stop) == kLooksInARow, "and then five new looks are needed");
    }
    {
        Watch watch;
        unsigned now = 1000;
        int asked = 0, said = 0;
        for (int i = 0; i < 2000; i++)
        {
            now += kLookEveryMs;
            const Act act = watch.Look(Left(), now);
            asked += act == Act::Stop;
            said += act == Act::StillThere;
        }
        Expect(asked == kMostTries && said == kMostTries, "a server that will not stop is asked three times, then left alone");
    }
    {
        Watch watch;
        unsigned now = 1000;
        LooksUntil(watch, Left(), now, Act::Stop);
        Facts playing = Left();
        playing.inGame = true;
        playing.signonState = 6;
        Expect(LooksUntil(watch, playing, now, Act::StillThere, 100) == 0, "a new match started meanwhile is no failure");
    }
    {
        Watch watch;
        unsigned now = 0xFFFFFC00u; // the clock goes round to 0 after 49 days
        Expect(LooksUntil(watch, Left(), now, Act::Stop) == kLooksInARow, "works while the clock goes round");
    }
    {
        // the line with the facts
        auto lines = [](FactsNote &note, const Facts &facts, unsigned &now, int looks) {
            int said = 0;
            for (int i = 0; i < looks; i++)
            {
                now += kLookEveryMs;
                said += note.Due(facts, now);
            }
            return said;
        };
        FactsNote note;
        unsigned now = 1000;
        Facts odd = Left();
        odd.signonState = 1; // the fix does nothing: this has to be in the log
        Expect(lines(note, odd, now, 20) == 0, "no line before five seconds");
        Expect(lines(note, odd, now, 400) == 1, "one line after that, not more");
        Facts other = odd;
        other.loadingScreen = true;
        Expect(lines(note, other, now, 400) == 1, "other facts get their own line");
        Facts none = Left();
        none.serverState = 0;
        Expect(lines(note, none, now, 400) == 0, "no line at a normal menu or online");
        Facts playing = Left();
        playing.inGame = true;
        Expect(lines(note, playing, now, 400) == 0, "no line in a match");
    }
    std::printf("%d of %d checks passed\n", s_run - s_failed, s_run);
    return s_failed ? 1 : 0;
}
