#pragma once

// How the game ran on this player's PC (22 Dec 2026).
//
// the owner wants to tell a new player what FPS to expect on a PC like theirs,
// and to see whether an update made the game faster or slower. Nothing
// collected FPS before. This counts it, in the player's own game, and leaves
// one line per map in csgo_gc/fps_report.txt for the launcher, which sends it
// once a match. The GC itself sends nothing. fps_measure_rules.h says what is
// counted and what is left out.
//
// NOTHING IS MEASURED UNLESS the player shares it: the launcher starts the
// game with CS_FPS_SHARE=1 in its environment. No CS_FPS_SHARE (an older
// launcher), "0", a game started for filming (CS_MOVIE_FILMING=1), or
// "fps_report" "0" in config.txt: Picture() returns at its first test.
//
// WHAT IT COSTS. A drawn picture: one clock reading and one store. Four times
// a second: three questions to the engine, two to Windows about which window
// is in front, and the last quarter second's pictures sorted into a table.
// The line is made between rounds, and a helper thread of its own writes the
// file and asks Windows how much memory is free. No memory question
// (VirtualQuery) and no file on the game's thread. "fps_report" "2" is for
// tests only: it also times itself and says so in gc_log.txt.
//
// No hook of its own: client_paused_frames.cpp's hook on FrameStageNotify
// calls Picture() after each drawn picture. If that hook is not in, nothing
// is measured.
//
// In the build only with the CMake option CSGC_FPS_MEASURE (CMakeLists.txt).
// Windows 32-bit game only; empty everywhere else.
namespace ClientFpsMeasure
{
// After every drawn picture, on the game's main thread.
void Picture();
} // namespace ClientFpsMeasure
