#pragma once

// THE FIRST SHOT'S EFFECTS MADE READY WHEN THE MAP HAS LOADED (30 Dec 2026, engine and performance).
//
// The very first shot after a start freezes the picture for about 36 ms, in the original too
// game. In the saved test runs the graphics driver's own thread is BUILDING SHADERS (the small programs the card
// draws with) in exactly that picture, and the game waits for it. The driver builds one the first time something
// is really drawn with it: muzzle flash, muzzle smoke, tracer, dust and sparks of the hit.
//
// So a SHORT list of the game's own effect materials (42, the list is in the .cpp) is drawn once in the first
// pictures of each map, two a picture, inside a corner of 2 by 2 dots, at the moment the engine says "drawing
// starts". The game then draws its whole picture over it. Each is drawn with fog off and with fog on, because the
// driver may build another version for fog. Fog and the drawing area are put back as they were found.
// The freeze is not removed, it is MOVED to the first second of a map.
//
// NO change place of its own: it is called by two hooks that are there already, FrameStageNotify
// (client_paused_frames.cpp) and LevelShutdown (client_winchance_install.inc).
// It starts no effect, makes nothing in the map, plays no sound, sends nothing and hides nothing. It only draws
// with materials the game has loaded for the map by itself.
//
// It does nothing: outside a map, while a recording plays, with under 500 MB of the game's memory free, or if
// materialsystem.dll is not the file the numbers were read from.
//
// NOT covered: the shell (a real model), the flash's light on the gun, sound.
//
// config.txt:  "first_shot_ready" "0"   off (the default until the game test has shown that it works)
//              "first_shot_ready" "1"   on
//              "first_shot_ready" "2"   TESTS: one material every 20 pictures, each with a line in gc_log.txt, so
//                                       the frame times show which one is dear
// Windows 32-bit game only; empty everywhere else.
namespace ClientFirstShotReady
{
// From the FrameStageNotify hook, main thread, after the game's own work for that stage.
void Stage(int stage);
// From the map-change hook client_winchance_install.inc already has: a map change on the same PC can go by without
// one drawn picture outside a map, so the next map's turn is made ready here.
void OnLevelShutdown();
} // namespace ClientFirstShotReady
