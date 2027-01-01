// Free sticker placements, kept with each item and sent to the match.
// Part of the class in inventory.h; split out of inventory.cpp on 19 Dec 2026.

#include "stdafx.h"
#include "inventory.h"
#include "voucher.h"
#include "config.h"
#include "gc_const.h"
#include "keyvalue.h"
#include "random.h"
#include "sticker_placement.h"
#include "sticker_sheet.h"
#include "item_looks.h"
#include "client_stickers.h"
#include "client_inventory_order.h"
#ifdef CSGC_CS2_TEST_ITEMS
#include "case_opening.h" // the operation's test redeem rolls like an unbox
#endif

#include <algorithm>
#include <filesystem>
#include <fstream> // WriteOperationTestClaimed (the Battle Pass test drops)
#include <map>
#include "inventory_internal.h"

// --- free sticker placements, with the item (20 Oct 2026) -------------------------
//
// The "sticker_placements" block of an entry: "<slot>" "<across> <up>
// <rotate> <size>" for every slot whose sticker was placed freely
// (sticker_placement.h: ToText/FromText). Read with the item and written
// with it, so the launcher, which keeps and rewrites this file, carries the
// placements to the host and back as it does the stickers themselves. The
// item's packed attribute (280 + slot) is derived from this on every read, so
// a file the launcher wrote (which never writes that attribute) still gives
// the game an item with the attribute other players' clients will see.
void Inventory::SetPackedPlacement(CSOEconItem &item, uint32_t slot, const StickerPlacement::Value *value)
{
    const uint32_t defIndex = StickerPlacement::AttributeSlot0 + slot;
    if (!value)
    {
        RemoveItemAttribute(item, defIndex);
        return;
    }
    const uint32_t packed = StickerPlacement::Encode(*value);
    for (CSOEconItemAttribute &attribute : *item.mutable_attribute())
    {
        if (attribute.def_index() == defIndex)
        {
            attribute.set_value_bytes(&packed, sizeof(packed));
            return;
        }
    }
    CSOEconItemAttribute *attribute = item.add_attribute();
    attribute->set_def_index(defIndex);
    attribute->set_value_bytes(&packed, sizeof(packed));
}

// the entry's block (or, from a file written before the block existed, its
// packed attributes); leaves the item's packed attributes matching.
void Inventory::ReadPlacements(const KeyValue &itemKey, CSOEconItem &item, PlacementSet &out)
{
    out = PlacementSet{};
    if (const KeyValue *block = itemKey.GetSubkey(StickerPlacement::FileBlock))
    {
        for (const KeyValue &slotKey : *block)
        {
            const std::string_view name = slotKey.Name();
            bool digits = !name.empty() && name.size() <= 2;
            for (char c : name)
            {
                digits = digits && c >= '0' && c <= '9';
            }
            const uint32_t slot = digits ? FromString<uint32_t>(name) : 0xFFFFFFFFu;
            if (slot >= static_cast<uint32_t>(StickerPlacement::Slots))
            {
                continue;
            }
            const std::string text{ slotKey.String() };
            StickerPlacement::Value value;
            if (StickerPlacement::FromText(text.c_str(), value))
            {
                out.set[slot] = true;
                out.value[slot] = value;
            }
        }
    }
    // a file from before the block (the GC's own, with the packed attribute
    // only): the attribute is the placement, at the precision it had
    for (const CSOEconItemAttribute &attribute : item.attribute())
    {
        const uint32_t slot = attribute.def_index() - StickerPlacement::AttributeSlot0;
        if (slot >= static_cast<uint32_t>(StickerPlacement::Slots) || out.set[slot]
            || attribute.value_bytes().size() != sizeof(uint32_t))
        {
            continue;
        }
        uint32_t packed = 0;
        memcpy(&packed, attribute.value_bytes().data(), sizeof(packed));
        StickerPlacement::Value value;
        if (StickerPlacement::Decode(packed, value))
        {
            out.set[slot] = true;
            out.value[slot] = value;
        }
    }
    // the packed attributes exactly as the placements say
    for (uint32_t slot = 0; slot < static_cast<uint32_t>(StickerPlacement::Slots); slot++)
    {
        SetPackedPlacement(item, slot, out.set[slot] ? &out.value[slot] : nullptr);
    }
}

// Takes the exact sticker places of an item that came from the host.
void Inventory::AdoptPlacements(uint64_t itemId, const PlacementSet &placements)
{
    bool any = false;
    for (bool set : placements.set)
    {
        any = any || set;
    }
    if (any)
    {
        m_placements[itemId] = placements;
    }
    else
    {
        m_placements.erase(itemId);
    }
    for (uint32_t slot = 0; slot < static_cast<uint32_t>(StickerPlacement::Slots); slot++)
    {
        ClientStickers::SetPlacement(itemId, slot, placements.set[slot] ? &placements.value[slot] : nullptr);
    }
}

// Writes an item's exact sticker places into inventory.txt.
void Inventory::WritePlacements(KeyValue &itemKey, uint64_t itemId) const
{
    const auto found = m_placements.find(itemId);
    if (found == m_placements.end())
    {
        return;
    }
    KeyValue *block = nullptr;
    for (uint32_t slot = 0; slot < static_cast<uint32_t>(StickerPlacement::Slots); slot++)
    {
        if (!found->second.set[slot])
        {
            continue;
        }
        if (!block)
        {
            block = &itemKey.AddSubkey(StickerPlacement::FileBlock);
        }
        char text[64];
        StickerPlacement::ToText(found->second.value[slot], text, sizeof(text));
        block->AddString(std::to_string(slot), text);
    }
}

void Inventory::ErasePlacement(uint64_t itemId, uint32_t slot)
{
    const auto found = m_placements.find(itemId);
    if (found != m_placements.end() && slot < static_cast<uint32_t>(StickerPlacement::Slots))
    {
        found->second.set[slot] = false;
        found->second.value[slot] = StickerPlacement::Value{};
        bool any = false;
        for (bool set : found->second.set)
        {
            any = any || set;
        }
        if (!any)
        {
            m_placements.erase(found);
        }
    }
    ClientStickers::SetPlacement(itemId, slot, nullptr);
}

// The exact placement of every placed sticker on the items this player is
// SHOWING (the equipped ones), sorted by item and slot: what the client GC sends
// the match so other players see each craft exactly as its owner does
// (sticker_sheet.h, 21 Oct 2026).
void Inventory::BuildStickerSheet(std::vector<StickerSheet::Entry> &entries) const
{
    entries.clear();
    for (const auto &placed : m_placements)
    {
        const auto item = m_items.find(placed.first);
        if (item == m_items.end() || !item->second.equipped_state_size())
        {
            continue; // nobody else sees it
        }
        for (uint32_t slot = 0; slot < static_cast<uint32_t>(StickerPlacement::Slots); slot++)
        {
            if (!placed.second.set[slot])
            {
                continue;
            }
            StickerSheet::Entry entry;
            entry.itemId = placed.first;
            entry.defIndex = item->second.def_index();
            entry.slot = slot;
            entry.value = placed.second.value[slot];
            if (StickerSheet::Clean(entry) && entries.size() < StickerSheet::MaxEntries)
            {
                entries.push_back(entry);
            }
        }
    }
    std::sort(entries.begin(), entries.end(), StickerSheet::Less);
}
