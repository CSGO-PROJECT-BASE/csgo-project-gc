#pragma once

// BOT HITREG TEST BUILD ONLY (20 Oct 2026, the hitreg/FPS sweep).
//
// Compiled in only with -DCSGC_HITREG_PROBE=ON (build-game-hitreg-probe.bat),
// and even then it does nothing unless csgo_gc/config.txt says
// "hitreg_probe" "1". Never part of a build players get.
//
// What it is for: "client impact inside the hitbox, but no server damage" is a
// fact only the player's own game knows. With sv_showimpacts 1 or 2 the game
// draws a small red box where ITS OWN trace of each bullet ended
// (cs_player_shared.cpp:1601-1605: debugoverlay->AddBoxOverlay(endpos,
// (-2,-2,-2), (2,2,2), (0,0,0), 255,0,0,127, time)). This catches those calls
// and writes one line per client impact to csgo_gc/hitreg_probe.tsv:
//
//     <qpc microseconds> TAB <x> TAB <y> TAB <z>
//
// The server-side test plugin (cs_hitreg_lab.sp) logs the server's impact
// points and damage for the same shots; the analysis lines the two up.
//
// The hook is a patch of slot 1 of the engine's IVDebugOverlay vtable
// ("VDebugOverlay004"). This build is for the test bench only.
namespace HitregProbe
{
// Called every frame from the client's SteamAPI_RunCallbacks hook. Installs
// once engine.dll is loaded (if the config key is on) and flushes the lines
// gathered since the last call to the file, at most every 100 ms.
void Update();
} // namespace HitregProbe
