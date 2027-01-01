#pragma once

// The clean exit (21 Dec 2026).
//
// Quitting the game (menu Quit, "quit", closing the window) sometimes ended in
// a stock CS:GO crash inside the material system's own tidy-up: it deletes
// every material and the graphics layer still points at one already gone
// (shaderapidx9+0x286FD, from materialsystem+0x3C669, calls address 0). About
// 1 in 7 when quitting just as a map finished loading (game test 46). Nothing
// is lost, but each one is a GAME CRASH in the launcher and the crash numbers.
//
// By the time the stock shut down reaches the material system, the engine has
// finished: config.cfg written, recordings closed, the game coordinator closed
// and inventory.txt saved, the cloud files written, Steam shut down. So at the
// start of the material system's Shutdown (its table entry 4) the game now
// ends itself with TerminateProcess, exit code 0, after a line in gc_log.txt.
// Only when ALL of clean_exit_rules.h holds: the engine says it is quitting to
// the desktop (host state 6, never the in-process restart 7), the game
// coordinator has closed, no -makereslists, no "Relaunch URL" waiting for the
// stock launcher, and "clean_exit" is not "0" in config.txt. Otherwise, and if
// any checked byte differs on this build, the stock shut down runs as before.
//
// One table entry changes (materialsystem's CMaterialSystem table, entry 4,
// pointed into csgc.dll). No code bytes change.
namespace ClientCleanExit
{
// From the Steam callbacks hook on the client: puts the hook in once
// materialsystem.dll and engine.dll are there (tried every 500 ms).
void Update();

// From the client's game coordinator proxy: open when made, closed when
// deleted (that is when inventory.txt is written for the last time).
void GcOpened();
void GcClosed();

// The same rule for the quit timer (client_quit_timer.h, 29 Dec 2026): a real
// quit to the desktop with our game coordinator closed? "clean_exit" itself is
// left out. Main thread.
bool QuittingToDesktop();
} // namespace ClientCleanExit
