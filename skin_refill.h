#pragma once

// The player's own skins put back at once after a texture reload (22 Dec 2026).
//
// WHY. After a screen size, window mode or texture detail change in a match,
// the player's own gun skin and gloves were plain black for one to two
// seconds. Stock CS:GO does the same. The game paints a skin once, makes the
// texture from the painted picture and then throws the picture away
// (materialsystem.dll, the end of the composite's Finalize). When every
// texture is reloaded, the texture asks its regenerator for its picture, the
// regenerator finds it gone, prints "FAILURE ... forcing regenerate" and has
// the whole skin painted again from nothing, a few frames' work each on the
// composite thread, one skin after the other. Until a skin's turn is done its
// texture is empty.
//
// WHAT. Just before the game throws a finished picture away, a copy of it is
// written to a file (csgo_gc/skin_copies, on a thread of ours, never in the
// way of a frame). When the regenerator later finds its picture gone, the
// copy is read from the file straight into the picture the game wants filled,
// and the repaint is not asked for: the same bytes the game made, back in the
// same reload, before a frame is drawn with the texture. If there is no copy,
// or it does not fit what the game asks for, or anything at all goes wrong,
// the game repaints exactly as before.
//
// COST. No memory is held: the copy lives on disk only. While a copy is being
// written its bytes exist a second time (1.4 MB for a 1024 skin as the game
// stores it, 5.5 MB lossless, never more than kPendingMost at once; a copy
// that would go over is skipped). Disk: at most kDiskMost, the files are
// deleted by Windows when the game closes (they are opened delete-on-close)
// and the folder is emptied at each start, with the switch off too. Nothing is
// written unless 768 MB would stay free on that disk afterwards (checked at the
// start for the whole kDiskMost, and again before each copy).
//
// WHICH. Composites of 1024 and up: the local player's weapons, knife and
// gloves and the inspect panel (the same rule as skin_quality.h). Other
// players' 512 skins are repainted by the game as before; they are quick and
// were not seen black.
//
// Two call-into-csgc.dll changes in materialsystem.dll, each found by the
// bytes around it, both or neither (skin_refill_rules.h has the bytes):
// the 6-byte "mov ecx, [edi+258h]" at the end of Finalize, and the
// regenerator's call to ForceRegenerate. Nothing of the texture reload room
// (client_texture_reload_room.h) is touched, and a refill frees memory the
// repaint would have used during a reload.
//
// "skin_refill" in csgo_gc/config.txt: 1 (default) on, 0 off (the game's own
// way: black until repainted).
//
// Windows 32-bit game only; empty everywhere else.
namespace SkinRefill
{
// Called every frame from the client's SteamAPI_RunCallbacks hook. Installs
// itself once materialsystem.dll is loaded; after that it only writes the
// log lines for what the two hooks did.
void Update();
} // namespace SkinRefill
