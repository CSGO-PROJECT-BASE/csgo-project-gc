#pragma once

// The FPS benchmark (2 Dec 2026). Test only: it does nothing unless the
// benchmark's own config starts it, so players never run it.
//
// A benchmark plays the same five
// minutes of the same match recording every time (csgo/cs_bench), with the
// camera locked on one player and x-ray on, exactly like the benchmark rules
// of 4 Oct 2026. The recording's action file (.vdm) turns the benchmark on
// and off at fixed ticks with two cvars made by setinfo:
//
//   cs_bench 1         start counting frames
//   cs_bench 2         stop, and write the result file
//   cs_bench_sample 1  also say where the time goes (see below)
//   cs_bench_name x    a name for the run, put in the result file
//
// What it writes, in csgo_gc:
//
//   fps_bench_<date>_<time>.txt         the result: average FPS, the slowest 1%
//                                       and 0.1% of frames, slowest and fastest
//                                       frame, hitches, FPS every 10 seconds,
//                                       and how busy each of the game's threads
//                                       was
//   fps_bench_<date>_<time>_frames.csv  every frame's time, for graphs and for
//                                       comparing two runs frame by frame
//
// Frames are timed on the game's main thread, from one call of the client's
// SteamAPI_RunCallbacks to the next (the engine runs it once a frame).
//
// WHERE THE TIME GOES (cs_bench_sample 1). Two seconds in, the busiest
// threads are picked (the main thread and the next three), and every
// millisecond each one is stopped for a moment and where it is running is
// noted: which program file, and when it is waiting inside Windows, which of
// the game's files asked it to wait. Stopping the threads costs a little FPS,
// so the FPS figures of a sampled run are not compared with unsampled ones.
// This answers the first question of the FPS work: is the main thread the
// limit, is the drawing thread (the graphics driver) the limit, or are both
// waiting on the graphics card.
//
// Windows 32-bit game only; empty everywhere else.
namespace FrameBench
{
// Called every frame from the client's SteamAPI_RunCallbacks hook, on the
// game's main thread. While no benchmark runs it is one clock read a frame
// and a cvar check four times a second.
void Update();
} // namespace FrameBench
