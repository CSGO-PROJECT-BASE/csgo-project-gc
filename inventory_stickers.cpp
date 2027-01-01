// Applying and scraping stickers.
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

// Puts a sticker on an item, or scrapes it, and tells the game.
bool Inventory::ApplySticker(const CMsgApplySticker &message,
    CMsgSOSingleObject &update,
    CMsgSOSingleObject &destroy,
    CMsgGCItemCustomizationNotification &notification)
{
    assert(message.has_sticker_item_id());
    assert(message.has_sticker_slot());
    assert(!message.has_sticker_wear());

    // 7 Oct 2026: the id comes from a panel the game drew earlier, so it goes
    // through the re-key map first, as unbox and craft already did. An id
    // that was never re-keyed comes back unchanged.
    const uint64_t stickerItemId = ResolveItemId(message.sticker_item_id());
    const uint64_t targetItemId = ResolveItemId(message.item_item_id());

    // D5: slots are 0-5 (attributes 113-136); an unchecked slot lands the
    // computed attribute def_index on unrelated attributes (slot 40 -> 273,
    // the casket reference) and corrupts the item
    if (message.sticker_slot() >= static_cast<uint32_t>(StickerPlacement::Slots))
    {
        Platform::Print("ApplySticker: rejected out-of-range sticker slot %u\n", message.sticker_slot());
        return false;
    }

    auto sticker = m_items.find(stickerItemId);
    if (sticker == m_items.end())
    {
        assert(false);
        return false;
    }

    // applying a sticker to itself would destroy the item being updated
    if (!message.baseitem_defidx() && targetItemId == stickerItemId)
    {
        assert(false);
        return false;
    }

    // 7 Oct 2026 (round 2): the item being stuck on must really be a loose
    // sticker or a patch. Anything that carries a kit number in attribute 113
    // used to pass: a sealed graffiti, or a WEAPON that already has a sticker
    // in its first position. The game never asks for either, so a normal
    // sticker or patch is not affected.
    if (sticker->second.def_index() != ItemSchema::ItemSticker
        && sticker->second.def_index() != ItemSchema::ItemPatch)
    {
        Platform::Print("ApplySticker: refused - item %llu (def %u) is not a sticker or a patch\n",
            static_cast<unsigned long long>(stickerItemId), sticker->second.def_index());
        return false;
    }

    // ... and it must be in the backpack, not put away in a storage unit
    if (CasketIdFromItem(sticker->second) != 0)
    {
        Platform::Print("ApplySticker: refused - sticker %llu is inside a storage unit\n",
            static_cast<unsigned long long>(stickerItemId));
        return false;
    }

    // read everything we need from the sticker up front: CreateItem below can
    // rehash m_items, which invalidates the sticker iterator (A1)
    uint32_t stickerKit = 0;

    for (const CSOEconItemAttribute &attribute : sticker->second.attribute())
    {
        if (attribute.def_index() == ItemSchema::AttributeStickerId0)
        {
            stickerKit = m_itemSchema.AttributeUint32(&attribute);
            break;
        }
    }

    if (!stickerKit)
    {
        assert(false);
        return false;
    }

    const bool stickerIsPatch = (sticker->second.def_index() == ItemSchema::ItemPatch);

    CSOEconItem *item = nullptr;

    if (message.baseitem_defidx())
    {
        item = &CreateItem(message.baseitem_defidx(), ItemOriginBaseItem, UnacknowledgedInvalid);
    }
    else
    {
        auto it = m_items.find(targetItemId);
        if (it == m_items.end())
        {
            assert(false);
            return false;
        }

        // 7 Oct 2026 (round 2): a position that already holds a sticker is
        // refused. A second one used to be added on top of the first: two
        // attributes with the same number on one item, which the file, the
        // launcher and the server's voucher check each read differently. The
        // game only ever offers empty positions, so this is never hit in
        // normal play.
        const uint32_t wantedAttribute = ItemSchema::AttributeStickerId0 + (message.sticker_slot() * 4);
        for (const CSOEconItemAttribute &existing : it->second.attribute())
        {
            if (existing.def_index() == wantedAttribute)
            {
                Platform::Print("ApplySticker: refused - item %llu already has a sticker in position %u\n",
                    static_cast<unsigned long long>(targetItemId), message.sticker_slot());
                return false;
            }
        }

        item = &it->second;
    }

    assert(item);

    // mikkotodo lookup table instead of this crap...
    uint32_t attributeStickerId = StickerPlacement::StickerAttribute(message.sticker_slot());
    uint32_t attributeStickerWear = StickerPlacement::StickerAttribute(message.sticker_slot(), StickerPlacement::StickerAttributeIsWear);

    // add the sticker id attribute
    CSOEconItemAttribute *attribute = item->add_attribute();
    attribute->set_def_index(attributeStickerId);
    m_itemSchema.SetAttributeUint32(attribute, stickerKit);

    // add the sticker wear attribute if this is not a patch (mikkotodo revisit...)
    if (!stickerIsPatch)
    {
        attribute = item->add_attribute();
        attribute->set_def_index(attributeStickerWear);
        m_itemSchema.SetAttributeFloat(attribute, 0);
    }

    // Free sticker placement (14 Oct 2026): where the player put the sticker
    // in the apply-sticker view (client_stickers.cpp), stored with it as
    // attribute 280 + slot. Only here, as the sticker goes on: it is fixed
    // after. (The host accepts a placement only with a new sticker too.)
    StickerPlacement::Value placement;
    if (ClientStickers::TakeApplyPlacement(message.sticker_slot(), placement))
    {
        // exact, with the item (the file block); packed, on the item
        PlacementSet &placements = m_placements[item->id()];
        placements.set[message.sticker_slot()] = true;
        placements.value[message.sticker_slot()] = placement;
        SetPackedPlacement(*item, message.sticker_slot(), &placement);
        ClientStickers::SetPlacement(item->id(), message.sticker_slot(), &placement);
        char text[64];
        StickerPlacement::ToText(placement, text, sizeof(text));
        Platform::Print("ApplySticker: slot %u placed at %s (packed %u)\n", message.sticker_slot(), text,
            StickerPlacement::Encode(placement));
    }
    else
    {
        ErasePlacement(item->id(), message.sticker_slot()); // the game's own spot
        SetPackedPlacement(*item, message.sticker_slot(), nullptr);
    }

    // Sticker wear attributes last: a weapon reaches other players with at most
    // 32 attributes (MAX_ATTRIBUTES_PER_ITEM, both binaries), and ten stickers
    // with placements and a paint come close. Whatever is cut off should be
    // wear (a sticker looks fresh), never an id or a placement.
    {
        auto *attribs = item->mutable_attribute();
        std::vector<CSOEconItemAttribute> wears;
        for (auto attrib = attribs->begin(); attrib != attribs->end();)
        {
            const uint32_t def = attrib->def_index();
            const int wearSlot = def > 0 ? StickerPlacement::StickerSlotOfAttribute(def - StickerPlacement::StickerAttributeIsWear) : -1;
            if (wearSlot >= 0)
            {
                wears.push_back(*attrib);
                attrib = attribs->erase(attrib);
            }
            else
            {
                attrib++;
            }
        }
        for (const CSOEconItemAttribute &wear : wears)
        {
            *attribs->Add() = wear;
        }
    }

    ToSingleObject(update, *item);

    // remove the sticker (re-found: CreateItem may have invalidated the iterator)
    if (GetConfig().DestroyUsedItems())
    {
        sticker = m_items.find(stickerItemId);
        if (sticker != m_items.end())
        {
            DestroyItem(sticker, destroy);
        }
    }

    // notification, if any
    notification.add_item_id(item->id());
    notification.set_request(k_EGCItemCustomizationNotification_ApplySticker);

    return true;
}

static void RemoveStickerAttributes(CSOEconItem &item, uint32_t slot)
{
    // mikkotodo lookup table instead of this crap...
    // mikkotodo rest of attribs???
    uint32_t attributeStickerId = StickerPlacement::StickerAttribute(slot);
    uint32_t attributeStickerWear = StickerPlacement::StickerAttribute(slot, StickerPlacement::StickerAttributeIsWear);

    for (auto attrib = item.mutable_attribute()->begin(); attrib != item.mutable_attribute()->end();)
    {
        // a sticker scraped off takes its free placement with it
        if (attrib->def_index() == attributeStickerId
            || attrib->def_index() == attributeStickerWear
            || attrib->def_index() == StickerPlacement::AttributeSlot0 + slot)
        {
            attrib = item.mutable_attribute()->erase(attrib);
        }
        else
        {
            attrib++;
        }
    }
}

bool Inventory::ScrapeSticker(const CMsgApplySticker &message,
    CMsgSOSingleObject &update,
    CMsgSOSingleObject &destroy,
    CMsgGCItemCustomizationNotification &notification)
{
    // D5: same slot bound as ApplySticker
    if (message.sticker_slot() >= static_cast<uint32_t>(StickerPlacement::Slots))
    {
        Platform::Print("ScrapeSticker: rejected out-of-range sticker slot %u\n", message.sticker_slot());
        return false;
    }

    // 7 Oct 2026: through the re-key map first, like every other id the game sends.
    auto it = m_items.find(ResolveItemId(message.item_item_id()));
    if (it == m_items.end())
    {
        assert(false);
        return false;
    }

    CSOEconItem &item = it->second;

    // mikkotodo lookup table instead of this crap...
    uint32_t attributeStickerWear = StickerPlacement::StickerAttribute(message.sticker_slot(), StickerPlacement::StickerAttributeIsWear);

    CSOEconItemAttribute *wearAttribute = nullptr;
    for (int i = 0; i < item.attribute_size(); i++)
    {
        if (item.mutable_attribute(i)->def_index() == attributeStickerWear)
        {
            wearAttribute = item.mutable_attribute(i);
            break;
        }
    }

    float wearLevel = 0.0f;

    if (wearAttribute)
    {
        // mikkotodo randomize
        float wearIncrement = 1.0f / 9;
        wearLevel = m_itemSchema.AttributeFloat(wearAttribute) + wearIncrement;
    }

    // if the wear attribute is not present, remove it outright (patches)
    if (!wearAttribute || wearLevel > 1.0f)
    {
        // so long, and thanks for all the fish

        // mikkotodo fix... should this be deduced from the item???
        uint32_t request = k_EGCItemCustomizationNotification_RemoveSticker;
        if (!wearAttribute)
        {
            request = k_EGCItemCustomizationNotification_RemovePatch;
        }

        // A default-weapon clone -- a stock gun the player put a sticker on
        // (rarity Default: the schema's rarity for a base item, and what the
        // launcher writes one back with) -- exists only for what is on it.
        // Once the LAST sticker is gone and it carries no name, the clone goes
        // too, or the player is left with a duplicate of the stock weapon in
        // the loadout. It used to be destroyed on the first scrape, taking any
        // other stickers with it; now it survives while anything remains.
        bool otherStickersRemain = false;
        for (const CSOEconItemAttribute &attribute : item.attribute())
        {
            const uint32_t def = attribute.def_index();
            const int stickerSlot = StickerPlacement::StickerSlotOfAttribute(def);
            if (stickerSlot >= 0 && stickerSlot != static_cast<int>(message.sticker_slot()))
            {
                otherStickersRemain = true;
                break;
            }
        }

        if (item.rarity() == ItemSchema::RarityDefault && !otherStickersRemain && item.custom_name().empty())
        {
            // sticker removal notification with a fake item id
            notification.add_item_id(item.def_index() | ItemIdDefaultItemMask);
            notification.set_request(request);

            // this was a default weapon clone with a sticker so destroy the entire item
            DestroyItem(it, destroy);
        }
        else
        {
            // sticker removal notification
            notification.add_item_id(item.id());
            notification.set_request(request);

            // remove the sticker, and its placement with it
            RemoveStickerAttributes(item, message.sticker_slot());
            ErasePlacement(item.id(), message.sticker_slot());
            ClientStickers::StickerScraped(item.id(), message.sticker_slot());

            ToSingleObject(update, item);
        }
    }
    else
    {
        // just update the wear
        m_itemSchema.SetAttributeFloat(wearAttribute, wearLevel);

        ToSingleObject(update, item);
    }

    return true;
}
