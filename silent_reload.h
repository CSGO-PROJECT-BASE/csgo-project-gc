// Hold R for a silent reload, in parts. Also carries the noise ring. This file
// lists what other files may use from silent_reload.cpp.

#pragma once

#include <cstdint>

class GCMessageRead;

// CS2-style silent reload (11 Dec 2026).
//
// Tap R: the normal reload, as always. Hold R: once it has been held for
// "silent_reload_hold" seconds (0.18 by default) the reload turns silent. A
// silent reload takes longer ("silent_reload_time" times the normal reload,
// 1.9 by default, the same as CS2: an AK goes from about 2.4 to about 4.6
// seconds), and its sounds are quieter and carry a much shorter distance for
// everyone else. Letting go of R after that does not undo it, so it cannot be
// used to hide the start of a fast reload. Shell-by-shell shotguns (Nova,
// XM1014, Sawed-Off) are left as they are.
//
// Two halves:
//
// Server (the Linux game servers' csgo_gc.so, and csgc.dll when the game is
// a listen server for offline games). Rides on the refund's server
// interfaces. Hooks CBasePlayer::ProcessUsercmds through the CCSPlayer
// vtable to see who
// is holding R, watches each player's weapon for the start of a reload, and
// when a reload turns silent moves the weapon's "ready to fire" times later,
// slows the first-person reload animation to match, and tells every player's
// game that this player's reload is silent until a given time.
//
// Client (the players' csgc.dll only). Hooks IEngineSound::EmitSound in
// engine.dll. While another player's reload is silent, that player's weapon
// sounds are played at "silent_reload_volume" of their volume, at most at
// "silent_reload_soundlevel" dB (shorter reach), and not at all for anyone
// further away than "silent_reload_radius" units. The numbers come from the
// server with every message, so a player cannot change them on their own PC.
//
// Off switch: "silent_reload" "0" in the server's GC config.txt.
// Notes: docs/SILENT_RELOAD.md.
namespace SilentReload
{
// Server half. Called every frame from Refund::Update once the refund's
// server interfaces are up; puts the player command hook in the first time
// a real player is on the server.
void ServerUpdate();

// From the refund's ServerActivate / LevelShutdown hooks.
void LevelChanged();

// Client half. Called every frame from the client's SteamAPI_RunCallbacks
// hook; puts the sound hook in once engine.dll is loaded. Empty everywhere
// except the 32-bit Windows game.
void ClientUpdate();

// A k_EMsgNetworkSilentReload from our game server (networking_client.cpp).
void ClientMessage(GCMessageRead &message);
} // namespace SilentReload

// Sends a GC network message to one player from the game server
// (steam_hook.cpp, through the server GC's networking worker). Safe to call
// on the game thread. Does nothing when there is no server GC.
void SilentReloadNetSend(uint64_t steamId, const void *data, uint32_t size);
