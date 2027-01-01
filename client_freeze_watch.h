#pragma once

// The freeze watch (5 Dec 2026).
//
// On 5 December the game stopped drawing for 17 and 27 seconds in the middle
// of matches. A frozen game never finishes the frame it is stuck in, so the
// "frames: a frame took" line in gc_log.txt only appears afterwards, if at
// all, and a player who closes the game in Task Manager leaves nothing
// behind: no crash file, no log line, nothing that says what it was stuck on.
// The one freeze that was understood was understood from a Task Manager dump
// the owner made by hand while it was frozen.
//
// So a thread of its own watches the frame count. When the game has drawn no
// frame for freeze_dump_seconds (12 by default), it writes a small dump of
// the game (every thread's stack and the memory it points at, a few MB) to
// csgo_gc/freezes/freeze_<date>_<time>.dmp and a line to gc_log.txt. At most
// three a game; dumps over seven days old are deleted at start. A long map
// load can also trip it now and then; that costs a few MB and nothing else.
//
// The freeze sampler (added the same day). The Task Manager dump showed the
// main thread busy in the engine's own drawing code at that instant, not
// stuck waiting on anything, so one snapshot cannot say where a freeze goes.
// Now, once no frame has been drawn for a second, the same watch thread stops
// the main thread every 10 ms, notes where it is and what is on its stack,
// and lets it go again. A stall of 2.5 seconds or more gets a short report in
// gc_log.txt, lines starting "freeze:", listing the busiest spots as
// module+offset; that also covers freezes that come back on their own before
// any dump is written. At most six reports a game.
//
// Drawn pictures count too (21 Dec 2026). The frame hook runs with Steam's
// callbacks, and the engine stops those while a recording is paused, though
// it goes on drawing the paused picture hundreds of times a second. Counting
// only the hook made every pause over 2.5 s a "freeze" (using up the six
// reports a game) and every pause over 12 s a dump. So the watch also reads
// the game's own count of drawn pictures (gpGlobals->framecount): while
// either count moves, the game is not frozen. A real freeze, the main thread
// stuck in our code or the engine's, stops both. WatchDrawnFrames hands over
// where that count is (the sticker code finds it in client.dll);
// until then, or if it is never found, the watch works as before.
//
// Map loads are not freezes (21 Dec 2026, freeze_load_gate.h). Every map or
// recording load gave one to three "freeze:" lines of 3 to 6 s. The watch now
// reads the engine's loading screen flag and connection (signon) state; a
// stall during a load, or in the first 10 s after the first frame, is
// reported and dumped only past 20 s. Other stalls as before.
//
// FrameDone is called from the frame hook (steam_hook.cpp, once a frame on
// the game's main thread). Update starts the watch once.
//
// Windows 32-bit game only; empty everywhere else.

namespace ClientFreezeWatch
{

void FrameDone();
void Update();
// globalsPointer: the address of client.dll's gpGlobals. Any thread, any time.
void WatchDrawnFrames(void **globalsPointer);
// For the quit timer, which this thread also looks after (29 Dec 2026).
bool Running();      // the watch thread was started
bool OnMainThread(); // the caller is the game's main thread

} // namespace ClientFreezeWatch
