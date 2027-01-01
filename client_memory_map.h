#pragma once

// A map of what fills the game's 4 GB, for finding what to cut (2 Dec 2026).
//
// Test only, off unless csgo_gc/config.txt says "memory_map" "1". Then:
//
//   Every big block of memory the game asks Windows for (VirtualAlloc) is
//   noted with the program file that asked for it, and
//
//   csgo_gc/memory_map.txt is written again each time the game reaches a
//   new high (at most once a minute): the totals, the biggest free gaps,
//   memory by program file that asked for it, the biggest blocks with their
//   owner, and the biggest program files.
//
// Windows 32-bit game only; empty everywhere else.
namespace ClientMemoryMap
{
// Called from InstallGC, before the engine starts (6 Dec 2026), so the
// hooks see what the engine, Direct3D and the graphics driver make while the
// game starts up. Does nothing unless "memory_map" is 1.
void StartEarly();

// Called every frame from the client's SteamAPI_RunCallbacks hook. Off: one
// compare. On: one clock read a frame, a look at the memory every 10 seconds.
void Update();
} // namespace ClientMemoryMap
