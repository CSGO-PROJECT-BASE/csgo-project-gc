// Tests for clean_exit_rules.h (21 Dec 2026).
// Build and run from the GC folder's tools folder:
//   g++ -std=c++17 -I.. clean_exit_rules_tests.cpp -o clean_exit_rules_tests && ./clean_exit_rules_tests
#include "clean_exit_rules.h"
#include <cstdio>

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

CleanExit::Facts Quitting()
{
    CleanExit::Facts facts;
    facts.switchedOn = true;
    facts.engineReadable = true;
    facts.hostState = CleanExit::kHostShutdown;
    facts.hostNextState = CleanExit::kHostShutdown;
    facts.gcOpen = false;
    facts.makeReslists = false;
    facts.relaunchUrl = false;
    return facts;
}

bool Ends(const CleanExit::Facts &facts)
{
    return CleanExit::Decide(facts).choice == CleanExit::Choice::EndNow;
}
} // namespace

int main()
{
    using namespace CleanExit;

    Expect(Ends(Quitting()), "a normal quit with everything saved ends the game");

    {
        Facts f = Quitting();
        f.hostState = 4; // still running, next is shut down
        Expect(Ends(f), "next state 6 alone is a quit");
        f = Quitting();
        f.hostNextState = 5;
        Expect(Ends(f), "current state 6 alone is a quit");
    }
    {
        Facts f = Quitting();
        f.hostState = kHostRestart;
        f.hostNextState = kHostRestart;
        Expect(!Ends(f), "_restart never ends the game");
        f.hostState = kHostShutdown;
        Expect(!Ends(f), "a restart in the next state wins over a quit");
        f.hostState = kHostRestart;
        f.hostNextState = kHostShutdown;
        Expect(!Ends(f), "a restart in the current state wins over a quit");
    }
    {
        Facts f = Quitting();
        f.hostState = 0;
        f.hostNextState = 0;
        Expect(!Ends(f), "a shut down without a quit (start-up failed) goes the stock way");
        f.hostState = 4;
        f.hostNextState = 5;
        Expect(!Ends(f), "running or ending a game is not a quit");
    }
    {
        Facts f = Quitting();
        f.engineReadable = false;
        Expect(!Ends(f), "an engine whose state could not be read goes the stock way");
        f = Quitting();
        f.hostState = kUnknown;
        f.hostNextState = kUnknown;
        Expect(!Ends(f), "unknown states go the stock way");
    }
    {
        Facts f = Quitting();
        f.gcOpen = true;
        Expect(!Ends(f), "never before the game coordinator has saved and closed");
    }
    {
        Facts f = Quitting();
        f.switchedOn = false;
        Expect(!Ends(f), "clean_exit 0 puts the stock shut down back");
    }
    {
        Facts f = Quitting();
        f.makeReslists = true;
        Expect(!Ends(f), "-makereslists goes the stock way");
    }
    {
        Facts f = Quitting();
        f.relaunchUrl = true;
        Expect(!Ends(f), "a Relaunch URL is left for the stock launcher to open");
    }
    {
        // Every answer has a reason for gc_log.txt.
        Facts f = Quitting();
        bool allHaveWhy = Decide(f).why && *Decide(f).why;
        f.gcOpen = true;
        allHaveWhy = allHaveWhy && Decide(f).why && *Decide(f).why;
        Expect(allHaveWhy, "every answer says why");
    }
    {
        // Only one fact changed from a clean quit at a time: all but the quit itself refuse.
        int refused = 0;
        for (int which = 0; which < 6; which++)
        {
            Facts f = Quitting();
            switch (which)
            {
            case 0: f.switchedOn = false; break;
            case 1: f.engineReadable = false; break;
            case 2: f.hostNextState = kHostRestart; break;
            case 3: f.gcOpen = true; break;
            case 4: f.makeReslists = true; break;
            case 5: f.relaunchUrl = true; break;
            }
            refused += Ends(f) ? 0 : 1;
        }
        Expect(refused == 6, "each single safety fact on its own stops the early end");
    }

    std::printf("%d of %d clean exit rule tests passed\n", s_run - s_failed, s_run);
    return s_failed == 0 ? 0 : 1;
}
