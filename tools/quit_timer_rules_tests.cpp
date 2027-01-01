// Tests for quit_timer_rules.h on made-up times (29 Dec 2026).
// Build and run from the GC folder's tools folder:
//   g++ -std=c++17 -I.. quit_timer_rules_tests.cpp -o quit_timer_rules_tests && ./quit_timer_rules_tests
#include "clean_exit_rules.h"
#include "quit_timer_rules.h"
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

CleanExit::Facts EngineQuit()
{
    CleanExit::Facts facts;
    facts.engineReadable = true;
    facts.hostState = CleanExit::kHostShutdown;
    facts.hostNextState = CleanExit::kHostShutdown;
    facts.gcOpen = false;
    return facts;
}

bool RealQuit(const CleanExit::Facts &facts)
{
    return CleanExit::Decide(facts).choice == CleanExit::Choice::EndNow;
}

QuitTimer::Facts Good()
{
    QuitTimer::Facts facts;
    facts.switchedOn = true;
    facts.realQuit = RealQuit(EngineQuit());
    facts.onMainThread = true;
    facts.watchRunning = true;
    facts.canReadSaving = true;
    return facts;
}

// A whole closing on a made-up clock. The writer finishes at savedAt, the
// game is gone at closedAt (both from the moment our part closed).
constexpr uint64_t kNever = ~0ull;
constexpr uint64_t kStart = 1000000;
struct Outcome
{
    bool timerStarted;
    uint64_t endedAt; // kNever: the timer did not end the game
    uint64_t waited;
};

Outcome Close(uint64_t savedAt, uint64_t closedAt, uint64_t lateWriteFrom = kNever, uint64_t lateWriteTo = kNever)
{
    uint64_t now = kStart;
    uint64_t budget = QuitTimer::kSavingLimitMs;
    const auto pending = [&] {
        const uint64_t t = now - kStart;
        return (t < savedAt ? 1 : 0) + (t >= lateWriteFrom && t < lateWriteTo ? 1 : 0);
    };
    int firstCount = 0;
    const bool saved = QuitTimer::WaitForSaving(pending, [&] { return now; }, [&] { now += 1; }, budget, firstCount)
        == QuitTimer::Saving::Written;
    Outcome out{ saved, kNever, now - kStart };
    const uint64_t startedAt = saved ? now : 0;
    const uint64_t closing = now - kStart; // closing goes on from here
    for (; now - kStart < closing + 120000; now += 10)
    {
        if (closedAt != kNever && now - kStart >= closing + closedAt)
        {
            return out; // the game is gone by itself
        }
        if (QuitTimer::TimeToEnd(startedAt, now, pending()))
        {
            out.endedAt = now - kStart;
            return out;
        }
    }
    return out;
}
} // namespace

int main()
{
    using namespace QuitTimer;

    Expect(WhyNot(Good()) == nullptr, "a real quit starts the wait");
    {
        Facts f = Good();
        f.switchedOn = false;
        Expect(WhyNot(f) != nullptr, "quit_timer 0 turns it off");
        Expect(!Facts{}.switchedOn, "no quit_timer line: off");
        f = Good();
        f.onMainThread = false;
        Expect(WhyNot(f) != nullptr, "never from another thread");
        f = Good();
        f.watchRunning = false;
        Expect(WhyNot(f) != nullptr, "no freeze watch, no timer");
        f = Good();
        f.canReadSaving = false;
        Expect(WhyNot(f) != nullptr, "another filesystem_stdio.dll, no timer");
    }
    {
        // what the engine says decides whether it is a real quit
        CleanExit::Facts e = EngineQuit();
        e.hostState = CleanExit::kHostRestart;
        e.hostNextState = CleanExit::kHostRestart;
        Facts f = Good();
        f.realQuit = RealQuit(e);
        Expect(WhyNot(f) != nullptr, "never on _restart");
        e = EngineQuit();
        e.hostState = 4;
        e.hostNextState = 4;
        f.realQuit = RealQuit(e);
        Expect(WhyNot(f) != nullptr, "never while a game runs (disconnect)");
        e.hostNextState = 3;
        f.realQuit = RealQuit(e);
        Expect(WhyNot(f) != nullptr, "never on a map change");
        e = EngineQuit();
        e.gcOpen = true;
        f.realQuit = RealQuit(e);
        Expect(WhyNot(f) != nullptr, "never before the inventory is saved");
        e = EngineQuit();
        e.relaunchUrl = true;
        f.realQuit = RealQuit(e);
        Expect(WhyNot(f) != nullptr, "never with a Relaunch URL waiting");
        e = EngineQuit();
        e.makeReslists = true;
        f.realQuit = RealQuit(e);
        Expect(WhyNot(f) != nullptr, "never with -makereslists");
        e = EngineQuit();
        e.engineReadable = false;
        f.realQuit = RealQuit(e);
        Expect(WhyNot(f) != nullptr, "never on an engine that could not be read");
    }
    {
        Outcome o = Close(0, 1000);
        Expect(o.timerStarted && o.waited == 0 && o.endedAt == kNever, "a normal quit: no wait, never used");
        o = Close(0, 4900);
        Expect(o.endedAt == kNever, "a slow quit of 4.9 s is left alone");
        o = Close(0, kNever);
        Expect(o.endedAt == kEndAfterMs, "a hung quit ends at 5 s");
        o = Close(0, 91000);
        Expect(o.endedAt == kEndAfterMs, "the 28 December freeze (91 s) ends at 5 s");
    }
    {
        // slow disk: the 5 s only start once it is written
        Outcome o = Close(3000, kNever);
        Expect(o.timerStarted && o.waited == 3000 && o.endedAt == 3000 + kEndAfterMs, "writing for 3 s: ends at 8 s, not 5");
        o = Close(kSavingLimitMs - 1, kNever);
        Expect(o.timerStarted && o.endedAt == kSavingLimitMs - 1 + kEndAfterMs, "written just inside the limit");
        o = Close(60000, kNever);
        Expect(!o.timerStarted && o.waited == kSavingLimitMs && o.endedAt == kNever, "a stuck disk: 8 s, then no timer at all");
        o = Close(kNever, kNever);
        Expect(!o.timerStarted && o.endedAt == kNever, "never written: the game is never ended");
    }
    {
        // a write that comes in after the clock started holds it back
        const Outcome o = Close(0, kNever, 4000, 9000);
        Expect(o.endedAt == 9000, "a late write is finished before the end");
    }
    {
        // two waits in one quit share the 8 s
        uint64_t now = kStart;
        uint64_t budget = kSavingLimitMs;
        const auto clock = [&] { return now; };
        const auto sleep = [&] { now += 1; };
        int count = 0;
        const Saving first = WaitForSaving([&] { return now - kStart < 6000 ? 1 : 0; }, clock, sleep, budget, count);
        Expect(first == Saving::Written && budget == 2000, "the first wait leaves what it did not use");
        const uint64_t again = now;
        const Saving second = WaitForSaving([] { return 1; }, clock, sleep, budget, count);
        Expect(second == Saving::StillWriting && now - again == 2000 && budget == 0, "the second wait only gets the rest");
        const uint64_t third = now;
        Expect(WaitForSaving([] { return 1; }, clock, sleep, budget, count) == Saving::StillWriting && now == third, "nothing left: one look, no wait");
        Expect(WaitForSaving([] { return 0; }, clock, sleep, budget, count) == Saving::Written, "nothing left but all written: yes");
    }
    {
        // the count drifted: below 0 is "not used", at once
        uint64_t now = kStart;
        uint64_t budget = kSavingLimitMs;
        int count = 0;
        const auto clock = [&] { return now; };
        const auto sleep = [&] { now += 1; };
        Expect(WaitForSaving([] { return -1; }, clock, sleep, budget, count) == Saving::CountNotUsable && now == kStart
                && budget == kSavingLimitMs,
            "below 0 from the start: not used, no wait");
        Expect(count == -1, "the first count seen is kept, also below 0");
        const auto falls = [&] { return now - kStart < 40 ? 2 : -1; };
        Expect(WaitForSaving(falls, clock, sleep, budget, count) == Saving::CountNotUsable && now - kStart == 40,
            "below 0 during the wait: not used from that moment");
        Expect(count == 2, "the first count seen is the first, not the last");
        Expect(WaitForSaving([] { return 0; }, clock, sleep, budget, count) == Saving::Written && count == 0,
            "a first count of 0 is kept as 0");
        Expect(!TimeToEnd(kStart, kStart + 999999, -1), "below 0 after the clock started: the game is never ended");
    }
    Expect(!TimeToEnd(0, kStart + 999999, 0), "a timer that was not started never ends the game");
    Expect(!TimeToEnd(kStart, kStart - 5, 0), "a clock behind the start does not end the game");

    std::printf("%d of %d quit timer tests passed\n", s_run - s_failed, s_run);
    return s_failed == 0 ? 0 : 1;
}
