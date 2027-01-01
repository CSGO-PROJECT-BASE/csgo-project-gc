// Filling in a new item from a loot list, and a souvenir's stickers. The host uses it when it mints.
// Part of the class in item_schema.h; split out of item_schema.cpp on 19 Dec 2026.

#include "stdafx.h"
#include "item_schema.h"
#include "config.h"
#include "keyvalue.h"
#include "random.h"

#include <cstdio>  // M24: snprintf for the schema hash
#include <cstring> // strlen (sticker placement hash)

// for case opening FIXME: do we want to keep this here???
bool ItemSchema::CreateItemFromLootListItem(Random &random,
    const LootListItem &lootListItem,
    bool statTrak,
    ItemOrigin origin,
    UnacknowledgedType unacknowledgedType,
    CSOEconItem &item) const
{
    if (!CreateItem(lootListItem.itemInfo->m_defIndex, origin, unacknowledgedType, item))
    {
        assert(false);
        return false;
    }

    // quality override, stattrak makes it strange if it's not an unusual
    if (statTrak && lootListItem.quality != ItemSchema::QualityUnusual)
    {
        item.set_quality(ItemSchema::QualityStrange);
    }
    else
    {
        item.set_quality(lootListItem.quality);
    }

    // rarity override
    assert(lootListItem.rarity >= ItemSchema::RarityCommon && lootListItem.rarity <= ItemSchema::RarityImmortal);
    item.set_rarity(lootListItem.rarity);

    // setup type specficic attributes

    if (lootListItem.type == LootListItemSticker)
    {
        // mikkotodo anything else?
        CSOEconItemAttribute *attribute = item.add_attribute();
        attribute->set_def_index(ItemSchema::AttributeStickerId0);
        SetAttributeUint32(attribute, lootListItem.stickerKitInfo->m_defIndex);
    }
    else if (lootListItem.type == LootListItemSpray)
    {
        CSOEconItemAttribute *attribute = item.add_attribute();
        attribute->set_def_index(ItemSchema::AttributeStickerId0);
        SetAttributeUint32(attribute, lootListItem.stickerKitInfo->m_defIndex);

        // add AttributeSpraysRemaining when it's unsealed (mikkotodo how does the real gc do this)

        attribute = item.add_attribute();
        attribute->set_def_index(ItemSchema::AttributeSprayTintId);
        SetAttributeUint32(attribute, random.Integer<uint32_t>(ItemSchema::GraffitiTintMin, ItemSchema::GraffitiTintMax));
    }
    else if (lootListItem.type == LootListItemPatch)
    {
        // mikkotodo anything else?
        CSOEconItemAttribute *attribute = item.add_attribute();
        attribute->set_def_index(ItemSchema::AttributeStickerId0);
        SetAttributeUint32(attribute, lootListItem.stickerKitInfo->m_defIndex);
    }
    else if (lootListItem.type == LootListItemMusicKit)
    {
        CSOEconItemAttribute *attribute = item.add_attribute();
        attribute->set_def_index(ItemSchema::AttributeMusicId);
        SetAttributeUint32(attribute, lootListItem.musicDefinitionInfo->m_defIndex);
    }
    else if (lootListItem.type == LootListItemPaintable)
    {
        const PaintKitInfo *paintKitInfo = lootListItem.paintKitInfo;

        CSOEconItemAttribute *attribute = item.add_attribute();
        attribute->set_def_index(ItemSchema::AttributeTexturePrefab);
        SetAttributeUint32(attribute, paintKitInfo->m_defIndex);

        attribute = item.add_attribute();
        attribute->set_def_index(ItemSchema::AttributeTextureSeed);
        SetAttributeUint32(attribute, random.Integer<uint32_t>(0, 1000));

        // mikkotodo how does the float distribution work?
        attribute = item.add_attribute();
        attribute->set_def_index(ItemSchema::AttributeTextureWear);
        SetAttributeFloat(attribute, random.Float(paintKitInfo->m_minFloat, paintKitInfo->m_maxFloat));
    }
    else if (lootListItem.type == LootListItemNoAttribute)
    {
        // nothing
    }
    else
    {
        assert(false);
    }

    if (statTrak)
    {
        assert((lootListItem.type == LootListItemMusicKit) || (lootListItem.type == LootListItemPaintable));

        CSOEconItemAttribute *attribute = item.add_attribute();
        attribute->set_def_index(ItemSchema::AttributeKillEater);
        SetAttributeUint32(attribute, 0);

        // mikkotodo fix magic
        int scoreType = (lootListItem.type == LootListItemMusicKit) ? 1 : 0;

        attribute = item.add_attribute();
        attribute->set_def_index(ItemSchema::AttributeKillEaterScoreType);
        SetAttributeUint32(attribute, scoreType);
    }

    return true;
}

// Makes a new item of a kind, with the attributes it needs. From the original
// csgo_gc.
bool ItemSchema::CreateItem(uint32_t defIndex, ItemOrigin origin, UnacknowledgedType unacknowledgedType, CSOEconItem &econItem) const
{
    auto itemSearch = m_itemInfo.find(defIndex);
    if (itemSearch == m_itemInfo.end())
    {
        assert(false);
        return false;
    }

    const ItemInfo &itemInfo = itemSearch->second;

    // urgh wtf is this crap
    if (itemInfo.m_isCoupon)
    {
        assert(itemInfo.m_lootListName.size());
        auto lootListSearch = m_lootLists.find(itemInfo.m_lootListName);
        if (lootListSearch == m_lootLists.end())
        {
            assert(false);
            return false;
        }

        const LootList &lootList = lootListSearch->second;
        assert(lootList.subLists.size() == 0 && lootList.items.size() == 1);
        assert(lootList.willProduceStatTrak == false && lootList.isUnusual == false);

        // 10 Nov 2026: the asserts above are not in release builds. A coupon
        // whose loot list has no items of its own (an edited items_game.txt)
        // used to read past the end of an empty list below -- on the host,
        // inside a store purchase. Refuse the item instead.
        if (lootList.items.empty() || !lootList.items.front().itemInfo)
        {
            return false;
        }

        Random random;

        return CreateItemFromLootListItem(random,
            lootList.items.front(),
            itemInfo.m_willProduceStatTrak,
            origin,
            unacknowledgedType,
            econItem);
    }

    econItem.set_inventory(InventoryUnacknowledged(unacknowledgedType));
    econItem.set_def_index(defIndex);
    econItem.set_quantity(1);
    econItem.set_level(itemInfo.m_level);
    econItem.set_quality(itemInfo.m_quality);
    econItem.set_flags(0);
    econItem.set_origin(origin);
    econItem.set_in_use(false);
    econItem.set_rarity(itemInfo.m_rarity);

    return true;
}

// picks a random sticker kit from a pool, preferring gold-finish variants, then
// foil-finish, and falling back to paper/holo ones. returns 0 when the pool is empty.
static uint32_t PickTournamentSticker(const TournamentStickerPool &pool, Random &random)
{
    const std::vector<uint32_t> &choices = !pool.gold.empty() ? pool.gold
        : !pool.foil.empty() ? pool.foil
        : pool.other;
    if (choices.empty())
    {
        return 0;
    }

    return choices[random.Integer<size_t>(0, choices.size() - 1)];
}

// NOT CONNECTED: nothing in this release calls this. It is here if you need it.
bool ItemSchema::IsSouvenirCrate(uint32_t crateDefIndex) const
{
    // only souvenir packages carry a tournament event id
    auto crateSearch = m_itemInfo.find(crateDefIndex);
    return crateSearch != m_itemInfo.end() && crateSearch->second.m_tournamentEventId != 0;
}

void ItemSchema::ApplySouvenirData(Random &random, uint32_t crateDefIndex, CSOEconItem &item) const
{
    // only souvenir packages carry a tournament event id
    auto crateSearch = m_itemInfo.find(crateDefIndex);
    if (crateSearch == m_itemInfo.end())
    {
        return;
    }

    uint32_t tournamentEventId = crateSearch->second.m_tournamentEventId;
    if (!tournamentEventId)
    {
        // not a souvenir package, nothing to do
        return;
    }

    // attach the tournament event id, this is what makes the item a souvenir
    CSOEconItemAttribute *eventAttribute = item.add_attribute();
    eventAttribute->set_def_index(AttributeTournamentEventId);
    SetAttributeUint32(eventAttribute, tournamentEventId);

    // souvenir items use the tournament (gold) quality so the game shows the
    // "Souvenir" nameplate and the launcher recognises them as souvenirs
    item.set_quality(QualityTournament);

    // apply the corresponding tournament stickers
    auto stickerSearch = m_tournamentStickerKits.find(tournamentEventId);
    if (stickerSearch == m_tournamentStickerKits.end())
    {
        return;
    }

    const TournamentStickerSet &set = stickerSearch->second;

    // collect the sticker kits that make up the souvenir loadout, then place them
    // in a random slot order below
    std::vector<uint32_t> stickerKits;

    // the souvenir loadout is two distinct team stickers plus the event logo,
    // all in the gold finish when the event provides one
    std::vector<uint32_t> teamIds;
    teamIds.reserve(set.teams.size());
    for (const auto &pair : set.teams)
    {
        teamIds.push_back(pair.first);
    }

    if (!teamIds.empty())
    {
        size_t firstIndex = random.Integer<size_t>(0, teamIds.size() - 1);
        stickerKits.push_back(PickTournamentSticker(set.teams.at(teamIds[firstIndex]), random));

        if (teamIds.size() >= 2)
        {
            size_t secondIndex = random.Integer<size_t>(0, teamIds.size() - 2);
            if (secondIndex >= firstIndex)
            {
                secondIndex++; // ensure a distinct second team
            }
            stickerKits.push_back(PickTournamentSticker(set.teams.at(teamIds[secondIndex]), random));
        }
    }

    // the event-logo (tournament) sticker
    stickerKits.push_back(PickTournamentSticker(set.logos, random));

    // drop any empty picks so they don't occupy a slot
    stickerKits.erase(std::remove(stickerKits.begin(), stickerKits.end(), 0u), stickerKits.end());

    // build the list of weapon sticker positions and shuffle it so the stickers
    // land in random (distinct) slots -- e.g. a single DreamHack 2013 sticker can
    // appear in any position, not always the first one (Fisher-Yates)
    constexpr uint32_t WeaponStickerSlots = 4;
    std::vector<uint32_t> slots;
    slots.reserve(WeaponStickerSlots);
    for (uint32_t i = 0; i < WeaponStickerSlots; i++)
    {
        slots.push_back(i);
    }

    for (size_t i = slots.size(); i > 1; i--)
    {
        size_t j = random.Integer<size_t>(0, i - 1);
        std::swap(slots[i - 1], slots[j]);
    }

    for (size_t i = 0; i < stickerKits.size() && i < slots.size(); i++)
    {
        CSOEconItemAttribute *stickerAttribute = item.add_attribute();
        stickerAttribute->set_def_index(AttributeStickerId0 + (slots[i] * 4));
        SetAttributeUint32(stickerAttribute, stickerKits[i]);
    }
}
