#pragma once

// The in-game inventory's "Newest" order (20 Oct 2026).
//
// The Panorama inventory always applies its saved sort, and the default one,
// inv_sort_age, ranks items by ITEM ID -- not by when the player got them.
// Our ids come in bands (the launcher mints from 5e8, this GC from 7e8), so
// every unbox made in game sat above everything the launcher ever minted,
// however old, and nothing the launcher could write changed that: the
// "inventory" slot field never orders the grid.
//
// This makes the game rank "Newest" by the acquisition time the GC keeps for
// every item (Inventory::m_acquiredByItemId: the launcher's `acquired` line in
// inventory.txt, or the moment an item was minted in game), newest first, and
// by item id, newest first, between items got in the same second. The
// launcher lists its own grid by the same two keys, so the two agree.
//
// Windows 32-bit game only; empty everywhere else.
#include <cstdint>
#include <unordered_map>

namespace ClientInventoryOrder
{
// Called every frame from the client's SteamAPI_RunCallbacks hook. Installs
// itself once client.dll is loaded.
void Update();

// The GC's current table: item id -> unix seconds the player got it. Safe to
// call from the GC's worker thread; the sort reads a copy on the game thread.
void Publish(const std::unordered_map<uint64_t, int64_t> &acquiredByItemId);
} // namespace ClientInventoryOrder
