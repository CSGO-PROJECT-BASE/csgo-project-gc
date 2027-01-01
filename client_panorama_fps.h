#pragma once

// The menus and HUD (Panorama) drawn at their own frame cap (3 Dec 2026).
//
// The FPS benchmark showed Panorama takes about 10% of the game's main
// thread in a match, and hiding the HUD raised FPS by about 10% (439 to 484
// on the owner's PC, the player's own view of a real match). panorama.dll has
// its own frame cap settings (panorama_max_fps and three more), but in this
// build of the game they are development-only, so the console says they do
// not exist.
//
// This finds them through the engine's cvar list, writes what each one is and
// what it is set to into gc_log.txt, makes them usable in the console (for
// testing), and, when "panorama_max_fps" in csgo_gc/config.txt is above 0,
// sets panorama_max_fps to it. 0 (the default) leaves the game's own value.
//
// Windows 32-bit game only; empty everywhere else.
namespace ClientPanoramaFps
{
// Called every frame from the client's SteamAPI_RunCallbacks hook. Looks once
// a second for the first two minutes, until it has found all four.
void Update();
} // namespace ClientPanoramaFps
