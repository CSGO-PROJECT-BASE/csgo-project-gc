#pragma once

// The quit timer (29 Dec 2026).
//
// On 28 December the game froze while closing: the engine's own shut down
// waits without a limit for Steam's networking part to stop, and that part was
// waiting for the Steam program, up to 90 seconds at a time. The clean exit
// (client_clean_exit.h) comes after that place, so it could not help.
//
// Now, on a real quit and once our game coordinator has closed (inventory.txt
// written), the main thread waits until the game's background writer has
// finished every file, config.cfg (settings and key binds) above all. Only
// then a clock starts, and if the game is still there 5 seconds later the
// freeze watch's thread ends it: one line in gc_log.txt, exit code 0. A normal
// quit is gone long before that. The same wait stands in front of the clean
// exit, which also comes before the game's own wait for that writer.
//
// Never on "_restart", a map change or a disconnect: our game coordinator only
// closes when Steam is shut down, and clean_exit_rules.h asks the engine
// whether that is a quit to the desktop. If the writing does not finish within
// 8 seconds, the game's count of unfinished files is below 0, or anything
// does not match, there is no timer and the game closes
// as before.
//
// Only with "quit_timer" "1" in config.txt; 0 or no line turns the timer and
// both waits off. The timer
// also needs the freeze watch (freeze_dump_seconds not 0); no new thread.
namespace ClientQuitTimer
{

// Main thread, straight after ClientCleanExit::GcClosed().
void GcClosed();

// Main thread, just before the clean exit ends the game. False only when files
// are still being written after the time limit; then do not end the game.
bool SavedBeforeCleanExit();

// The freeze watch's thread, every look (10 ms).
void Tick();

} // namespace ClientQuitTimer
