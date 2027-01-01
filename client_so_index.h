#pragma once

// Item lookups in the game's SO cache by an index (14 Nov 2026).
//
// THE BLACK SCREEN WITH BIG INVENTORIES. Measured on the owner's PC with the
// sampler (hotspot_sampler.h): with 5,585 items the game took 42 seconds to
// take in the inventory at start-up (385 items: 0.16 s), growing with the
// square of the item count. 99% of that time was in one function of
// client.dll, Valve's CSharedObjectTypeCache::FindSharedObjectIndex:
//
//     for (i = 0; i < m_vecObjects.Count(); i++)
//         if (vec[i]->GetTypeID() == so.GetTypeID() && !vec[i]->BIsKeyLess(so) && !so.BIsKeyLess(vec[i]))
//             return i;
//     return -1;
//
// a walk over every item from the top for each lookup, and the game looks an
// item up (CPlayerInventory::GetSOCEconItem, from C_EconItemView::GetSOCData)
// for every item it sets up. 10,000 items would be over two minutes,
// 20,000 about nine.
//
// This answers the same question from a hash table keyed on the item id,
// for the item cache only, and leaves everything else to the game:
//   * The four calls to that function in client.dll are redirected here
//     (the way client_inventory_order.cpp redirects its sort); the function
//     itself is untouched and is still what answers every other cache.
//   * The table is kept per cache. The game only ever ADDS an object at the
//     end of the list (CUtlVector InsertBefore(Count())), so new objects are
//     picked up from where the table stopped. Anything else -- the list got
//     shorter (a removal shifts the rest down), its first or last entry is
//     not the one remembered -- and the table is built again from scratch.
//   * A hit is checked against the list before it is given back (same slot,
//     same object, same item id). An object whose key code is not the
//     CEconItem one stops the fast path for that cache for good.
//
// "so_index" "0" in config.txt leaves the game's own walk. Windows 32-bit
// game only; empty everywhere else.
namespace ClientSoIndex
{
// Called every frame from the client's SteamAPI_RunCallbacks hook. Installs
// itself once client.dll is loaded.
void Update();
} // namespace ClientSoIndex
