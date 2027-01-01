// Name tags.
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

// 7 Oct 2026: a name is written into inventory.txt between double quotes, and
// neither the writer nor the reader of that file knows any way to escape one.
// A name with a double quote in it therefore cut the line short, the whole
// file stopped parsing, and the next start read an empty inventory. A double
// quote in a name becomes a single quote here, at the moment the name is set,
// so the game, the file and the host's voucher all carry the same text.
static std::string SafeCustomName(std::string_view name)
{
    std::string safe{ name };
    std::replace(safe.begin(), safe.end(), '"', '\'');
    return safe;
}

// 7 Oct 2026 (round 2): is this item a name tag that can be used up now?
// It has to be the name tag tool itself (item 1200) and it has to be in the
// backpack rather than inside a storage unit.
bool Inventory::IsUsableNameTag(uint64_t nameTagId) const
{
    const auto tag = m_items.find(nameTagId);
    if (tag == m_items.end())
    {
        return false;
    }
    if (tag->second.def_index() != ItemSchema::ItemNameTag)
    {
        Platform::Print("NameItem: refused - item %llu (def %u) is not a name tag\n",
            static_cast<unsigned long long>(nameTagId), tag->second.def_index());
        return false;
    }
    if (CasketIdFromItem(tag->second) != 0)
    {
        Platform::Print("NameItem: refused - name tag %llu is inside a storage unit\n",
            static_cast<unsigned long long>(nameTagId));
        return false;
    }
    return true;
}

bool Inventory::NameItem(uint64_t nameTagId,
    uint64_t itemId,
    std::string_view name,
    CMsgSOSingleObject &update,
    CMsgSOSingleObject &destroy,
    CMsgGCItemCustomizationNotification &notification)
{
    // 7 Oct 2026: the id comes from a panel the game drew earlier, so it goes
    // through the re-key map first, as unbox and craft already did. An id
    // that was never re-keyed comes back unchanged.
    itemId = ResolveItemId(itemId);
    nameTagId = ResolveItemId(nameTagId);

    auto it = m_items.find(itemId);
    if (it == m_items.end())
    {
        assert(false);
        return false;
    }

    // 7 Oct 2026: the name tag is checked BEFORE anything is changed. It used
    // to be looked up after the rename, so a request naming a tag that is not
    // there renamed the item anyway and then reported failure (the game and
    // the file were never told). And a request naming the item as its own tag
    // destroyed the item and then read it again. Both are refused up front
    // now; a normal rename is not affected.
    if (GetConfig().DestroyUsedItems()
        && (nameTagId == itemId || m_items.find(nameTagId) == m_items.end()))
    {
        assert(false);
        return false;
    }

    // 7 Oct 2026 (round 2): and the thing used up must really be a name tag.
    // Any item at all used to be accepted as "the tag" -- a free case key
    // would do -- and was then used up in its place.
    if (GetConfig().DestroyUsedItems() && !IsUsableNameTag(nameTagId))
    {
        return false;
    }

    it->second.mutable_custom_name()->assign(SafeCustomName(name));

    ToSingleObject(update, it->second);

    if (GetConfig().DestroyUsedItems())
    {
        auto tag = m_items.find(nameTagId);
        if (tag == m_items.end())
        {
            assert(false);
            return false;
        }

        DestroyItem(tag, destroy);
    }

    notification.add_item_id(it->second.id());
    notification.set_request(k_EGCItemCustomizationNotification_NameItem);

    return true;
}

bool Inventory::NameBaseItem(uint64_t nameTagId,
    uint32_t defIndex,
    std::string_view name,
    CMsgSOSingleObject &create,
    CMsgSOSingleObject &destroy,
    CMsgGCItemCustomizationNotification &notification)
{
    // 7 Oct 2026: the tag's id goes through the re-key map, like every other
    // id the game sends.
    nameTagId = ResolveItemId(nameTagId);

    // 7 Oct 2026: same check as NameItem, and for the same reason: without a
    // name tag to use up, the stock weapon copy below was still created and
    // then left behind when this returned false.
    if (GetConfig().DestroyUsedItems() && m_items.find(nameTagId) == m_items.end())
    {
        assert(false);
        return false;
    }

    // 7 Oct 2026 (round 2): and it must really be a name tag (see NameItem)
    if (GetConfig().DestroyUsedItems() && !IsUsableNameTag(nameTagId))
    {
        return false;
    }

    CSOEconItem &item = CreateItem(defIndex, ItemOriginBaseItem, UnacknowledgedInvalid);

    item.mutable_custom_name()->assign(SafeCustomName(name));

    ToSingleObject(create, item);

    if (GetConfig().DestroyUsedItems())
    {
        auto tag = m_items.find(nameTagId);
        if (tag == m_items.end())
        {
            assert(false);
            return false;
        }

        DestroyItem(tag, destroy);
    }

    notification.add_item_id(item.id()); // mikkotodo def index???
    notification.set_request(k_EGCItemCustomizationNotification_NameBaseItem);

    return true;
}

bool Inventory::RemoveItemName(uint64_t itemId,
    CMsgSOSingleObject &update,
    CMsgSOSingleObject &destroy,
    CMsgGCItemCustomizationNotification &notification)
{
    // 7 Oct 2026: the id comes from a panel the game drew earlier, so it goes
    // through the re-key map first, as unbox and craft already did. An id
    // that was never re-keyed comes back unchanged.
    itemId = ResolveItemId(itemId);

    auto it = m_items.find(itemId);
    if (it == m_items.end())
    {
        assert(false);
        return false;
    }

    // 7 Oct 2026: a stock weapon copy (rarity Default) exists only for what
    // is on it. Taking its name off used to destroy it outright -- stickers
    // and all. ScrapeSticker was already taught to keep the copy while
    // anything remains on it; this is the same rule from the other side: the
    // copy goes only when no sticker is left either, otherwise the name is
    // cleared and the item stays.
    bool stickersRemain = false;
    for (const CSOEconItemAttribute &attribute : it->second.attribute())
    {
        const uint32_t def = attribute.def_index();
        if (def >= ItemSchema::AttributeStickerId0 && def <= ItemSchema::AttributeStickerId0 + 5 * 4
            && (def - ItemSchema::AttributeStickerId0) % 4 == 0)
        {
            stickersRemain = true;
            break;
        }
    }

    if (it->second.rarity() == ItemSchema::RarityDefault && !stickersRemain)
    {
        notification.add_item_id(it->second.def_index() | ItemIdDefaultItemMask);
        notification.set_request(k_EGCItemCustomizationNotification_RemoveItemName);

        DestroyItem(it, destroy);
    }
    else
    {
        it->second.mutable_custom_name()->clear();

        notification.add_item_id(it->second.id());
        notification.set_request(k_EGCItemCustomizationNotification_RemoveItemName);

        ToSingleObject(update, it->second);
    }

    return true;
}
