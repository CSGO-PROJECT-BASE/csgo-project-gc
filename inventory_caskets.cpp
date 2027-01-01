// Storage units, and setting an attribute on an item.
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

// --- storage units (caskets) ------------------------------------------------
// (CasketItemDefIndex / CasketMaxItems are declared at the top of this file:
//  RemoveItem, far above, needs the def index for its non-empty-casket guard.)

// casket helpers: the 64-bit casket id a stored item carries (0 = not stored),
// setting/clearing that tag, and refreshing a casket's metadata attributes (item
// count + modification date)
uint64_t Inventory::CasketIdFromItem(const CSOEconItem &item) const
{
    uint32_t low = 0;
    uint32_t high = 0;
    for (const CSOEconItemAttribute &attribute : item.attribute())
    {
        if (attribute.def_index() == ItemSchema::AttributeCasketItemIdLow)
        {
            low = m_itemSchema.AttributeUint32(&attribute);
        }
        else if (attribute.def_index() == ItemSchema::AttributeCasketItemIdHigh)
        {
            high = m_itemSchema.AttributeUint32(&attribute);
        }
    }

    return (static_cast<uint64_t>(high) << 32) | low;
}

void Inventory::SetItemAttributeUint32(CSOEconItem &item, uint32_t defIndex, uint32_t value)
{
    for (CSOEconItemAttribute &attribute : *item.mutable_attribute())
    {
        if (attribute.def_index() == defIndex)
        {
            m_itemSchema.SetAttributeUint32(&attribute, value);
            return;
        }
    }

    CSOEconItemAttribute *attribute = item.add_attribute();
    attribute->set_def_index(defIndex);
    m_itemSchema.SetAttributeUint32(attribute, value);
}

// The float twin of the above, for the wear and sticker-wear attributes an
// item minted on the host arrives with. Same set-or-add shape, same reason:
// ItemSchema::CreateItem may already have produced the attribute.
void Inventory::SetItemAttributeFloat(CSOEconItem &item, uint32_t defIndex, float value)
{
    for (CSOEconItemAttribute &attribute : *item.mutable_attribute())
    {
        if (attribute.def_index() == defIndex)
        {
            m_itemSchema.SetAttributeFloat(&attribute, value);
            return;
        }
    }

    CSOEconItemAttribute *attribute = item.add_attribute();
    attribute->set_def_index(defIndex);
    m_itemSchema.SetAttributeFloat(attribute, value);
}

void Inventory::RemoveItemAttribute(CSOEconItem &item, uint32_t defIndex)
{
    auto *attributes = item.mutable_attribute();
    for (int i = 0; i < attributes->size(); i++)
    {
        if (attributes->Get(i).def_index() == defIndex)
        {
            attributes->DeleteSubrange(i, 1);
            i--;
        }
    }
}

uint32_t Inventory::CasketItemCount(uint64_t casketId) const
{
    uint32_t count = 0;
    for (const auto &pair : m_items)
    {
        if (CasketIdFromItem(pair.second) == casketId)
        {
            count++;
        }
    }

    return count;
}

void Inventory::RefreshCasketMetadata(CSOEconItem &casket)
{
    SetItemAttributeUint32(casket, ItemSchema::AttributeItemsCount, CasketItemCount(casket.id()));
    SetItemAttributeUint32(casket, ItemSchema::AttributeModificationDate, static_cast<uint32_t>(time(nullptr)));
}

bool Inventory::CasketAdd(uint64_t casketId,
    uint64_t itemId,
    CMsgSOSingleObject &destroyItem,
    CMsgSOSingleObject &updateCasket,
    CMsgGCItemCustomizationNotification &notification)
{
    // 7 Oct 2026: the id comes from a panel the game drew earlier, so it goes
    // through the re-key map first, as unbox and craft already did. An id
    // that was never re-keyed comes back unchanged.
    casketId = ResolveItemId(casketId);
    itemId = ResolveItemId(itemId);

    auto casketIt = m_items.find(casketId);
    auto itemIt = m_items.find(itemId);
    if (casketIt == m_items.end() || itemIt == m_items.end())
    {
        Platform::Print("CasketAdd: refused - casket %llu or item %llu not found\n",
            casketId, itemId);
        return false;
    }

    if (casketIt->second.def_index() != CasketItemDefIndex)
    {
        Platform::Print("CasketAdd: refused - %llu is not a storage unit (def_index %u)\n",
            casketId, casketIt->second.def_index());
        return false;
    }

    if (itemIt->second.def_index() == CasketItemDefIndex)
    {
        Platform::Print("CasketAdd: refused - %llu is itself a storage unit\n", itemId);
        return false;
    }

    if (CasketIdFromItem(itemIt->second) != 0)
    {
        Platform::Print("CasketAdd: refused - %llu is already stored in %llu\n",
            itemId, CasketIdFromItem(itemIt->second));
        return false;
    }

    if (CasketItemCount(casketId) >= CasketMaxItems)
    {
        notification.add_item_id(casketId);
        notification.set_request(k_EGCItemCustomizationNotification_CasketTooFull);
        return true;
    }

    // stored items can't stay equipped
    itemIt->second.clear_equipped_state();

    SetItemAttributeUint32(itemIt->second, ItemSchema::AttributeCasketItemIdLow, static_cast<uint32_t>(casketId));
    SetItemAttributeUint32(itemIt->second, ItemSchema::AttributeCasketItemIdHigh, static_cast<uint32_t>(casketId >> 32));

    // remove from the client's view (the item itself stays in m_items)
    CSOEconItem destroyStub;
    destroyStub.set_id(itemIt->second.id());
    ToSingleObject(destroyItem, destroyStub);

    RefreshCasketMetadata(casketIt->second);
    ToSingleObject(updateCasket, casketIt->second);

    notification.add_item_id(casketId);
    notification.set_request(k_EGCItemCustomizationNotification_CasketAdded);
    return true;
}

bool Inventory::CasketExtract(uint64_t casketId,
    uint64_t itemId,
    CMsgSOSingleObject &updateItem,
    CMsgSOSingleObject &updateCasket,
    CMsgGCItemCustomizationNotification &notification)
{
    // 7 Oct 2026: the id comes from a panel the game drew earlier, so it goes
    // through the re-key map first, as unbox and craft already did. An id
    // that was never re-keyed comes back unchanged.
    casketId = ResolveItemId(casketId);
    itemId = ResolveItemId(itemId);

    auto casketIt = m_items.find(casketId);
    auto itemIt = m_items.find(itemId);
    if (casketIt == m_items.end() || itemIt == m_items.end())
    {
        return false;
    }

    if (CasketIdFromItem(itemIt->second) != casketId)
    {
        return false; // not stored in this storage unit
    }

    RemoveItemAttribute(itemIt->second, ItemSchema::AttributeCasketItemIdLow);
    RemoveItemAttribute(itemIt->second, ItemSchema::AttributeCasketItemIdHigh);

    // unpositioned; the client acknowledges and re-positions it
    itemIt->second.set_inventory(0);

    ToSingleObject(updateItem, itemIt->second);

    RefreshCasketMetadata(casketIt->second);
    ToSingleObject(updateCasket, casketIt->second);

    notification.add_item_id(casketId);
    notification.set_request(k_EGCItemCustomizationNotification_CasketRemoved);
    return true;
}

// Everything the pickers could be looking at, dumped side by side. Called when
// a storage unit is opened, which is the one moment we know the player is about
// to try to put something in one.
// NOT CONNECTED: nothing in this release calls this. It is here if you need it.
void Inventory::DumpPickerCandidates() const
{
    Platform::Print("--- inventory as the client sees it (%zu items) ---\n", m_items.size());
    for (const auto &pair : m_items)
    {
        const CSOEconItem &item = pair.second;
        if (CasketIdFromItem(item) != 0)
        {
            continue; // stored items are not in the backpack
        }
        DumpItem("  item", item);
    }
    Platform::Print("--- end inventory ---\n");
}

bool Inventory::CasketLoadContents(uint64_t casketId,
    std::vector<CMsgSOSingleObject> &creates,
    CMsgGCItemCustomizationNotification &notification)
{
    // 7 Oct 2026: the id comes from a panel the game drew earlier, so it goes
    // through the re-key map first, as unbox and craft already did. An id
    // that was never re-keyed comes back unchanged.
    casketId = ResolveItemId(casketId);

    auto casketIt = m_items.find(casketId);
    if (casketIt == m_items.end() || casketIt->second.def_index() != CasketItemDefIndex)
    {
        return false;
    }

    for (const auto &pair : m_items)
    {
        if (CasketIdFromItem(pair.second) == casketId)
        {
            CMsgSOSingleObject &create = creates.emplace_back();
            ToSingleObject(create, pair.second);
        }
    }

    notification.add_item_id(casketId);
    notification.set_request(k_EGCItemCustomizationNotification_CasketContents);
    return true;
}
