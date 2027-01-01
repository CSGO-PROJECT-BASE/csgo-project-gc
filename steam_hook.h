// The bridge between the game and our GC. Puts our versions in front of
// Steam's, and Hk_SteamAPI_RunCallbacks runs every feature's Update once a
// picture: the list of what runs each picture is there. This file lists what
// other files may use from steam_hook.cpp.

#pragma once

void SteamHookInstall(bool dedicated);
