#pragma once

#include <cstdint>

// The rules of the quit timer (client_quit_timer.h, 29 Dec 2026). Pure, so
// tools/quit_timer_rules_tests.cpp can test them on made-up times.
namespace QuitTimer
{

constexpr uint64_t kEndAfterMs = 5000;   // closing may take this long once everything is saved
constexpr uint64_t kSavingLimitMs = 8000; // the most one quit ever waits for the saving, all waits together

struct Facts
{
    bool switchedOn = false;   // "quit_timer" "1" in config.txt; no line is off
    bool realQuit = false;     // clean_exit_rules.h: quitting to the desktop, inventory saved, no restart
    bool onMainThread = false; // the closing runs where it always does
    bool watchRunning = false; // the freeze watch's thread is there to do the timing
    bool canReadSaving = false; // filesystem_stdio.dll is the one expected
};

// nullptr: go on and wait for the saving. Otherwise why not, for gc_log.txt.
inline const char *WhyNot(const Facts &facts)
{
    if (!facts.switchedOn)
    {
        return "switched off (no \"quit_timer\" \"1\" in config.txt)";
    }
    if (!facts.realQuit)
    {
        return "this is not a quit to the desktop";
    }
    if (!facts.onMainThread)
    {
        return "the closing does not run on the main thread";
    }
    if (!facts.watchRunning)
    {
        return "the freeze watch is off (freeze_dump_seconds 0)";
    }
    if (!facts.canReadSaving)
    {
        return "filesystem_stdio.dll is not the one expected";
    }
    return nullptr;
}

enum class Saving
{
    Written,       // no write is waiting
    StillWriting,  // the time ran out first
    CountNotUsable // the count went below 0
};

// Waits until no file write is waiting, at most budgetMs. pending() gives the
// number of writes not finished, now() a clock in ms, sleep() a short pause.
// budgetMs goes down by the time used, so a second wait in the same quit only
// gets what is left. The game changes its count from two threads without a
// lock, so it can drift: below 0 it says nothing about the files, and the wait
// ends at once. firstCount: the first count seen, for gc_log.txt.
template<typename Pending, typename Now, typename Sleep>
Saving WaitForSaving(Pending pending, Now now, Sleep sleep, uint64_t &budgetMs, int &firstCount)
{
    const uint64_t began = now();
    int count = pending();
    firstCount = count;
    for (;; count = pending())
    {
        const uint64_t used = now() - began;
        if (count <= 0 || used >= budgetMs)
        {
            budgetMs = used >= budgetMs ? 0 : budgetMs - used;
            return count < 0 ? Saving::CountNotUsable : count == 0 ? Saving::Written : Saving::StillWriting;
        }
        sleep();
    }
}

// From the freeze watch's thread, every look: may the game be ended now?
// startedAt 0: the timer was never started. A write that came in later holds
// it back until that is written too.
inline bool TimeToEnd(uint64_t startedAt, uint64_t now, int pending)
{
    return startedAt != 0 && now >= startedAt && now - startedAt >= kEndAfterMs && pending == 0;
}

} // namespace QuitTimer
