#pragma once

// THE SNIPER SCOPE'S FRAME KEPT AS BIG AS THE SCREEN (26 Dec 2026).
//
// Reported by the owner: zoomed in, the blur is there but the scope is missing or half missing, until
// hud_reloadscheme is typed. The scope picture (class CHudScope, client.dll) is drawn for the whole screen
// every frame, but the game only shows what lies inside that HUD part's own frame. The frame's size is set
// at one moment only, when the HUD is loaded (client.dll + 0x4BDB10), and that is what hud_reloadscheme does
// again. So a frame left too small cuts the scope off, and a frame with no size hides it; the blur is part
// of the 3D view and stays.
//
// Four times a second, only in a map, the frame is compared with the screen. If it differs and the screen
// has been the same for a second, it is set to 0,0 and the screen's size, with the same two calls the game
// makes itself. Lines, black and zoom are the game's own and are not touched. Each time is one line in
// gc_log.txt with both sizes.
//
// config.txt:  "scope_size_fix" "1"   on (the default)
//              "scope_size_fix" "0"   off. Read at game start.
//
// FAIR PLAY RULE: only ever to the full screen, never smaller, moved or hidden (FillScreen in the .cpp).
//
// NO change to any game file in memory: it only reads, and calls the window system's own functions.
// If client.dll is not the file this was written for, it does nothing.
// Windows 32-bit game only; an empty Update() elsewhere.

namespace ClientScopeSize
{
void Update(); // main thread, from the SteamAPI_RunCallbacks hook

#if defined(CSGC_SCOPE_SIZE_TEST)
// TEST BUILD ONLY (client_test_scope_size.cpp), never for players.
struct Frame
{
    int screenWide, screenTall, windowWide, windowTall, x, y, wide, tall;
};
bool ReadFrame(Frame &frame);
bool SetFrame(int x, int y, int wide, int tall);
#endif
} // namespace ClientScopeSize
