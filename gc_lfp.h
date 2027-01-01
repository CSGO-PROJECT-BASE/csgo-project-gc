#pragma once

#include <cstdint>

// Looking to Play (2 Nov 2026), see gc_lfp.cpp. The one piece the Steam hook
// needs: the game inviting a player to its lobby, from any thread.
namespace LookingToPlay
{
void NoteLobbyInvite(uint64_t inviteeSteamId);
}
