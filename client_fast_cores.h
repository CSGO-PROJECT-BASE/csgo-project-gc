#pragma once

// The game's main thread kept on the processor's fastest cores (2 Dec 2026).
//
// WHY. The FPS benchmark (client_frame_bench.h) showed the main thread is
// what limits the frame rate on a fast PC: on an i5-13600KF with an RTX 3070
// Ti it was busy 90% of the time while the drawing thread and the graphics
// card waited for it. Anything that slows the main thread costs frames
// directly.
//
// Two kinds of processor have cores that are not all alike:
//
//   Intel 12th, 13th and 14th gen (and newer) mix fast cores with slow
//   "efficient" cores. Windows usually puts a game's busy threads on the fast
//   ones, but it can move a thread to a slow core for a moment, and every
//   frame the main thread spends there is slower.
//
//   AMD Ryzen chips with two halves where only one has the extra 3D cache
//   (7900X3D, 7950X3D, 9900X3D, 9950X3D). CS:GO's main thread runs much faster
//   on the half with the big cache, and AMD's own driver only steers it there
//   if Windows recognises the program as a game, which a renamed game may not
//   be.
//
// WHAT. Once the game has been running for a few seconds, the main thread is
// given Windows "CPU sets" for the fast cores only: the cores with the highest
// efficiency class (Intel), and of those the ones sharing the biggest
// last-level cache (AMD X3D). This is Windows' own soft preference, the same
// thing Windows does for a game it recognises: no other program is affected,
// the game's other threads can still use every core, and if those cores are
// all busy Windows can still run the thread elsewhere.
//
// It does nothing at all when every core is alike (most processors), when the
// player has set the game's affinity themselves, or when Windows has no CPU
// sets (before Windows 10).
//
// "fast_cores" in csgo_gc/config.txt: 1 (default) on, 0 off, so the two can be
// compared with the FPS benchmark.
//
// Windows 32-bit game only; empty everywhere else.
namespace ClientFastCores
{
// Called every frame from the client's SteamAPI_RunCallbacks hook, on the
// game's main thread. Does its work once, a few seconds in; one clock read
// a call until then, nothing after.
void Update();
} // namespace ClientFastCores
