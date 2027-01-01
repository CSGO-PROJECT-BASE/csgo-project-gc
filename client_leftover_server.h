#pragma once

#include "leftover_server_rules.h"

// The left-over server (25 Dec 2026).
//
// A map started on your own PC runs its own server. When that server refuses
// the player (banned after being kicked for team damage, for example) the
// game goes back to the menu but the server keeps running with nobody in it.
// The next map is then treated as a map change on that server
// ("Host_Changelevel" in the console instead of "Host_NewGame"), no player is
// brought in, and the loading screen stays for ever. Leaving stops the server,
// so the try after that works. Stock engine behaviour, seen in the logs of
// a test on 25 Dec 2026.
//
// So: when the player is at the menu, joining nothing, with a server still
// running on this PC for five looks in a row (about 1.25 s), the game is
// given the command a player would use, "disconnect". Whether it may is in
// leftover_server_rules.h. Never while in a match, joining any server,
// loading, or watching a recording. Off with "stop_leftover_server" "0".
namespace ClientLeftoverServer
{
// From the Steam callbacks hook on the client, once a frame. Looks four times
// a second, otherwise one clock question.
void Update();

// For client_held_map.cpp only: the facts as they are this moment (false when
// the engine was not found or not checked yet), whether the server was told to
// stop, and a command put in the game's own queue.
bool ReadFacts(LeftoverServer::Facts &facts);
bool StopAsked();
void QueueCommand(const char *text);
} // namespace ClientLeftoverServer
