#pragma once

// The rule for the clean exit (client_clean_exit.h, 21 Dec 2026): whether the
// game may end itself at the start of the material system's shut down, or
// must go on with the stock shut down. Pure, so tools/clean_exit_rules_tests.cpp
// can test it on any computer.
//
// The engine's host state (CHostState in engine.dll, read by
// client_clean_exit.cpp): "quit", "exit" and closing the window set it to 6
// (shut down to the desktop); "_restart" sets it to 7, and the stock launcher
// then starts the whole engine again INSIDE the same game process. So a 7 must
// never end the game, and only a 6 may.
namespace CleanExit
{

constexpr int kHostShutdown = 6; // quit to the desktop
constexpr int kHostRestart = 7;  // the engine starts again in this process
constexpr int kUnknown = -1;     // could not be read

struct Facts
{
    bool switchedOn = true;      // "clean_exit" in config.txt, on unless "0"
    bool engineReadable = false; // the host state's place was found and checked
    int hostState = kUnknown;    // the engine's current host state
    int hostNextState = kUnknown;
    bool gcOpen = true;          // the game coordinator not yet closed (inventory not yet saved)
    bool makeReslists = false;   // -makereslists: the launcher may run the engine again
    bool relaunchUrl = false;    // HKCU Software\Valve\Source "Relaunch URL": the stock launcher opens it after the shut down
};

enum class Choice
{
    EndNow,     // end the process here, exit code 0
    StockShutDown // go on with the game's own shut down, as before
};

struct Answer
{
    Choice choice;
    const char *why; // for gc_log.txt
};

// Decides what happens when the game closes, from the facts it is given: leave
// by our quick way or let the game close itself. No Windows calls in here, so it
// can be tested.
inline Answer Decide(const Facts &facts)
{
    if (!facts.switchedOn)
    {
        return { Choice::StockShutDown, "switched off in config.txt (\"clean_exit\" \"0\")" };
    }
    if (!facts.engineReadable)
    {
        return { Choice::StockShutDown, "the engine's quit state could not be read on this engine.dll" };
    }
    if (facts.hostState == kHostRestart || facts.hostNextState == kHostRestart)
    {
        return { Choice::StockShutDown, "the engine is restarting, not quitting" };
    }
    if (facts.hostState != kHostShutdown && facts.hostNextState != kHostShutdown)
    {
        return { Choice::StockShutDown, "the engine did not say it is quitting to the desktop" };
    }
    if (facts.gcOpen)
    {
        return { Choice::StockShutDown, "the game coordinator has not closed yet (inventory not saved yet)" };
    }
    if (facts.makeReslists)
    {
        return { Choice::StockShutDown, "-makereslists is on the command line" };
    }
    if (facts.relaunchUrl)
    {
        return { Choice::StockShutDown, "the game left a Relaunch URL for the launcher to open" };
    }
    return { Choice::EndNow, "quitting to the desktop, everything saved" };
}

} // namespace CleanExit
