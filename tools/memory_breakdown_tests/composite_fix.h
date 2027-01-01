#pragma once

// Guards the material system's composite (weapon skin) texture generation
// thread against dequeuing a CCompositeTexture that has already been freed.
// See .dev/tools/analyze_dump.py output: applying video settings while in a
// map releases textures that are still queued on that thread, which then calls
// through a dangling vtable and takes the process down.
namespace CompositeFix
{
// Called every frame from the client's SteamAPI_RunCallbacks hook. Installs
// itself once materialsystem.dll is loaded, then does nothing. Compiles to an
// empty function on every build except the Windows x86 client (the patch is
// inline x86 assembly against materialsystem.dll), so the Linux server .so is
// unaffected.
void Update();

// The game's thread, from CHLClient::LevelShutdown (client_winchance.cpp):
// a map is ending or loading. Skin reuse lets go of everything it kept and
// keeps nothing until a few seconds into the next map. (6 Dec 2026)
void OnLevelShutdown();

// How many finished skins skin reuse is keeping and about how many MB they
// hold, for the memory breakdown (client_error_note.cpp, 20 Dec 2026). Any
// thread: two plain reads with no lock, so the pair can be a moment apart.
// False where there is no skin reuse or it has not started.
bool KeptSkinsNow(unsigned &count, unsigned &mb);
} // namespace CompositeFix
