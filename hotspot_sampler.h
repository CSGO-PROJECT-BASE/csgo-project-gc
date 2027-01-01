#pragma once

#include <cstdint>

// Where the game spends a long GC message (14 Nov 2026).
//
// With 5,585 items the game took 41 seconds to take in the inventory at
// start-up (385 items: 0.16 s), growing with the square of the item count,
// and it is not our "Newest" sort (client_inventory_order.cpp counted fewer
// than 10,000 comparisons over those 41 seconds). It is somewhere in
// client.dll's own handling of the SO cache.
//
// This is a small sampling profiler for exactly that moment. Around the
// game's handling of each GC message (Hk_SteamAPI_RunCallbacks), Begin and
// End mark the window. A thread of its own, once the message has taken more
// than a quarter of a second, stops the game's thread about 200 times a
// second, notes where it is (the instruction pointer) and which return
// addresses into the game's modules sit on its stack, and lets it go again.
// When the message took a second or more, End writes the busiest spots to
// gc_log.txt as module+offset, which can then be looked up in client.dll.
//
// Nothing is allocated, locked or printed while the game's thread is
// stopped (the buffers are fixed and filled in place), so the game can never
// be caught holding a lock the sampler needs. At most three reports a
// session. Windows 32-bit game only; empty everywhere else.
namespace HotspotSampler
{
// The game's thread, just before it is handed a GC message.
void Begin();

// The game's thread, straight after. `ms` is how long it took.
void End(double ms, uint32_t type, uint32_t bytes);
} // namespace HotspotSampler
