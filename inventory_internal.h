#pragma once

// Shared by inventory.cpp and the inventory_*.cpp files beside it: file names, item id ranges
// and the small helpers they all use. Not for anyone else.

#include "stdafx.h"
#include "inventory.h"

constexpr const char *InventoryFilePath = "csgo_gc/inventory.txt";
// Sidecar listing the high item ids this GC currently holds, rewritten on
// every inventory read/write. ONLY the GC writes it, so the launcher can
// always tell which items the game has actually seen (its own inventory.txt
// writes race with ours and can mask the information there).
constexpr const char *InventoryAckFilePath = "csgo_gc/inventory_ack.txt";
// High-water mark of every high item id this GC has ever allocated. Ids must
// never be reused - not even across a full inventory clear - because the
// client caches inventory panels by item id: a fresh unbox allocated an id an
// OLD item once held inherits that item's picture. Only the GC writes it.
constexpr const char *InventorySeqFilePath = "csgo_gc/inventory_seq.txt";

// Storage units. Declared here rather than beside the casket functions because
// RemoveItem's guard (4.7) sits above them and needs the def index.
constexpr uint32_t CasketItemDefIndex = 1201;
constexpr uint32_t CasketMaxItems = 1000;

// The launcher mints its local item ids - which double as inventory.txt file
// keys for every item we have not bound yet - from a reserved band starting
// here, and injected case keys live at 1e9+. Our own allocator must stay BELOW
// the band: seeding m_lastHighItemId from an adopted launcher key walked it
// straight into the launcher's range, where an in-game unbox could be minted
// under the very id the launcher was about to hand to a different item.
constexpr uint32_t LauncherFileKeyBase = 500000000;

// Where the launcher's INJECTED case keys live. It writes one key per owned
// case, with the file key derived from that case's own file key, so a case at
// file key F always ships the key at file key LauncherInjectedKeyBase + F.
// UnlockCrate relies on that derivation - see the note there.
constexpr uint32_t LauncherInjectedKeyBase = 1000000000;

// Where OUR ids start, and the ceiling we must stay under (the launcher's
// injected case keys live at 1e9+).
//
// The client's inventory sort offers "Newest", and it ranks by ITEM ID - not by
// the inventory slot. That is why an unboxed item sat below every admin spawn
// however good its slot was: the launcher mints from 5e8 and our allocator was
// starting far below that, so everything made in game looked older than
// everything the launcher made. Ids minted here must be HIGHER than any the
// launcher hands out. It allocates upward from LauncherFileKeyBase and is a few
// thousand in, so there is 2e8 of headroom before it could reach us.
constexpr uint32_t GcItemIdBase = 700000000;
constexpr uint32_t GcItemIdCeiling = 1000000000;

// mikkotodo actual versioning
constexpr uint64_t InventoryVersion = 7523377975160828514;

// mix the account id into item ids to avoid collisions in multiplayer games
inline uint64_t ComposeItemId(uint32_t accountId, uint32_t highItemId)
{
    uint64_t low = accountId;
    uint64_t high = highItemId;
    return low | (high << 32);
}

inline uint32_t HighItemId(uint64_t itemId)
{
    return (itemId >> 32);
}

// helper, see ItemIdDefaultItemMask for more information
inline bool IsDefaultItemId(uint64_t itemId, uint32_t &defIndex, uint32_t &paintKitIndex)
{
    if ((itemId & ItemIdDefaultItemMask) == ItemIdDefaultItemMask)
    {
        defIndex = itemId & 0xffff;
        paintKitIndex = (itemId >> 16) & 0xffff;
        return true;
    }

    return false;
}

// inventory_operation.cpp
void FillOperationObject(const ClientOperation::State &state, CSOAccountSeasonalOperation &object);
