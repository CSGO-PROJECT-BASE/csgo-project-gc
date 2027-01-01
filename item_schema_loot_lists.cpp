// What each case and collection holds, what a trade-up can give, and the rare specials.
// Part of the class in item_schema.h; split out of item_schema.cpp on 19 Dec 2026.

#include "stdafx.h"
#include "item_schema.h"
#include "config.h"
#include "keyvalue.h"
#include "random.h"

#include <cstdio>  // M24: snprintf for the schema hash
#include <cstring> // strlen (sticker placement hash)

const LootList *ItemSchema::GetCrateLootList(uint32_t crateDefIndex) const
{
    auto itemSearch = m_itemInfo.find(crateDefIndex);
    if (itemSearch == m_itemInfo.end())
    {
        assert(false);
        return nullptr;
    }

    assert(itemSearch->second.m_supplyCrateSeries);

    auto lootListSearch = m_revolvingLootLists.find(itemSearch->second.m_supplyCrateSeries);
    if (lootListSearch == m_revolvingLootLists.end())
    {
        assert(false);
        return nullptr;
    }

    return &lootListSearch->second;
}

static void ParseAttributeAndItemName(std::string_view input, std::string_view &attribute, std::string_view &item)
{
    // fallbacks (mikkotodo unfuck)
    attribute = {};
    item = input;

    if (input[0] != '[')
        return;

    size_t attribEnd = input.find(']', 1);
    if (attribEnd == std::string_view::npos)
    {
        assert(false);
        return;
    }

    attribute = input.substr(1, attribEnd - 1);
    item = input.substr(attribEnd + 1);

    assert(attribute.size() && item.size());
}

// Works out from its name what kind of thing a line of a loot list is.
static LootListItemType LootListItemTypeFromName(std::string_view name, std::string_view attributeName)
{
    if (attributeName.empty())
    {
        return LootListItemNoAttribute;
    }

    const std::pair<std::string_view, LootListItemType> mapNames[] = {
        { "sticker", LootListItemSticker },
        { "spray", LootListItemSpray },
        { "patch", LootListItemPatch },
        { "musickit", LootListItemMusicKit }
    };

    for (const auto &pair : mapNames)
    {
        if (pair.first == name)
        {
            return pair.second;
        }
    }

    return LootListItemPaintable;
}

void ItemSchema::ParseLootLists(const KeyValue *lootListsKey, bool unusual)
{
    m_lootLists.reserve(lootListsKey->SubkeyCount());

    // Register every list first so aggregate lists can reference collections
    // declared later in items_game.txt.
    for (const KeyValue &lootListKey : *lootListsKey)
    {
        m_lootLists.emplace(std::piecewise_construct,
            std::forward_as_tuple(lootListKey.Name()),
            std::forward_as_tuple());
    }

    for (const KeyValue &lootListKey : *lootListsKey)
    {
        auto listSearch = m_lootLists.find(std::string{ lootListKey.Name() });
        assert(listSearch != m_lootLists.end());

        LootList &lootList = listSearch->second;
        lootList.isUnusual = unusual;

        for (const KeyValue &entryKey : lootListKey)
        {
            std::string_view entryName = entryKey.Name();

            // check for options that we ignore
            if (entryName == "will_produce_stattrak")
            {
                lootList.willProduceStatTrak = true;
                continue;
            }

            // check for options that we ignore
            if (entryName == "all_entries_as_additional_drops"
                || entryName == "contains_patches_representing_organizations"
                || entryName == "contains_stickers_autographed_by_proplayers"
                || entryName == "contains_stickers_representing_organizations"
                || entryName == "limit_description_to_number_rnd"
                || entryName == "public_list_contents")
            {
                continue;
            }

            std::string entryNameKey{ entryKey.Name() };

            // check if it's another loot list
            auto sublistSearch = m_lootLists.find(entryNameKey);
            if (sublistSearch != m_lootLists.end())
            {
                lootList.subLists.push_back(&sublistSearch->second);
                continue;
            }

            // check for an item
            LootListItem item;
            if (ParseLootListItem(item, entryName))
            {
                if (unusual)
                {
                    // override the quality here...
                    item.quality = QualityUnusual;
                }

                lootList.items.push_back(item);
            }
            else
            {
                // what the fuck is this...
                Platform::Print("Unhandled loot list entry %s!!!!\n", entryNameKey.c_str());
            }
        }
    }
}

// Makes sure the loot list of a collection is there.
void ItemSchema::EnsureCollectionLootList(std::string_view lootListName,
    const std::vector<std::string_view> &collectionNames)
{
    auto emplace = m_lootLists.try_emplace(std::string{ lootListName });
    LootList &lootList = emplace.first->second;
    if (!lootList.items.empty() || !lootList.subLists.empty())
    {
        return;
    }

    for (std::string_view collectionName : collectionNames)
    {
        auto collectionSearch = m_itemSets.find(std::string{ collectionName });
        if (collectionSearch == m_itemSets.end())
        {
            Platform::Print("Missing collection %s for loot list %s\n",
                std::string{ collectionName }.c_str(), std::string{ lootListName }.c_str());
            continue;
        }

        const std::vector<LootListItem> &collectionItems = collectionSearch->second.items;
        lootList.items.insert(lootList.items.end(), collectionItems.begin(), collectionItems.end());
    }
}

static uint64_t PaintedItemKey(uint32_t defIndex, uint32_t paintKitDefIndex)
{
    return (static_cast<uint64_t>(defIndex) << 32) | paintKitDefIndex;
}

// Splits a crate's loot list into the unusual sublists it can roll and the ordinary
// painted items it contains, which are what identify the owning collection.
static void WalkCrateLootList(const LootList &lootList,
    std::unordered_set<const LootList *> &visited,
    std::vector<const LootList *> &outUnusual,
    std::vector<const LootListItem *> &outItems)
{
    if (!visited.insert(&lootList).second)
    {
        return;
    }

    if (lootList.isUnusual)
    {
        outUnusual.push_back(&lootList);
        return;
    }

    for (const LootListItem &item : lootList.items)
    {
        outItems.push_back(&item);
    }

    for (const LootList *subList : lootList.subLists)
    {
        WalkCrateLootList(*subList, visited, outUnusual, outItems);
    }
}

// Adds the rare special items (knives and gloves) to each case.
void ItemSchema::BuildCollectionRareSpecials()
{
    std::unordered_map<uint64_t, const std::string *> itemToCollection;

    for (const auto &pair : m_itemSets)
    {
        if (!pair.second.isCollection)
        {
            continue;
        }

        for (const LootListItem &item : pair.second.items)
        {
            if (!item.itemInfo || !item.paintKitInfo)
            {
                continue;
            }

            itemToCollection.emplace(
                PaintedItemKey(item.itemInfo->m_defIndex, item.paintKitInfo->m_defIndex), &pair.first);
        }
    }

    for (const auto &pair : m_lootLists)
    {
        const LootList &lootList = pair.second;
        if (lootList.isUnusual)
        {
            continue;
        }

        std::unordered_set<const LootList *> visited;
        std::vector<const LootList *> unusualLists;
        std::vector<const LootListItem *> items;
        WalkCrateLootList(lootList, visited, unusualLists, items);

        if (unusualLists.empty())
        {
            continue;
        }

        // The crate's ordinary contents vote on which collection it ships.
        std::unordered_map<const std::string *, int> votes;
        for (const LootListItem *item : items)
        {
            if (!item->itemInfo || !item->paintKitInfo)
            {
                continue;
            }

            auto search = itemToCollection.find(
                PaintedItemKey(item->itemInfo->m_defIndex, item->paintKitInfo->m_defIndex));
            if (search != itemToCollection.end())
            {
                votes[search->second]++;
            }
        }

        const std::string *collection = nullptr;
        int bestVotes = 0;
        for (const auto &vote : votes)
        {
            if (vote.second > bestVotes)
            {
                bestVotes = vote.second;
                collection = vote.first;
            }
        }

        if (!collection)
        {
            continue;
        }

        std::vector<const LootList *> &target = m_collectionRareSpecials[*collection];
        for (const LootList *unusual : unusualLists)
        {
            bool present = false;
            for (const LootList *existing : target)
            {
                if (existing == unusual)
                {
                    present = true;
                    break;
                }
            }

            if (!present)
            {
                target.push_back(unusual);
            }
        }
    }

    Platform::Print("Rare special pools: %zu collections can produce golds\n",
        m_collectionRareSpecials.size());
}

// The rarity of a painted gun: from the gun and the skin together.
static uint32_t PaintedItemRarity(uint32_t itemRarity, uint32_t paintKitRarity)
{
    int rarity = (itemRarity - 1) + paintKitRarity;
    if (rarity < 0)
    {
        return 0;
    }

    if (rarity > ItemSchema::RarityAncient)
    {
        if (paintKitRarity == ItemSchema::RarityImmortal)
        {
            return ItemSchema::RarityImmortal;
        }

        return ItemSchema::RarityAncient;
    }

    return rarity;
}

// mikkotodo rewrite this function
bool ItemSchema::ParseLootListItem(LootListItem &item, std::string_view name)
{
    // check for an attribute + item combo
    std::string_view attributeName, itemName;
    ParseAttributeAndItemName(name, attributeName, itemName);

    const ItemInfo *itemInfo = ItemInfoByName(itemName);
    if (!itemInfo)
    {
        Platform::Print("No such item %s!!!\n", std::string{ itemName }.c_str());
        return false;
    }

    item.itemInfo = itemInfo;
    item.type = LootListItemTypeFromName(itemName, attributeName);

    // until proven otherwise...
    item.rarity = itemInfo->m_rarity;
    item.quality = itemInfo->m_quality;

    if (item.type == LootListItemNoAttribute)
    {
        // no attribute
    }
    else if (item.type == LootListItemSticker || item.type == LootListItemSpray || item.type == LootListItemPatch)
    {
        // the attribute is the sticker name
        item.stickerKitInfo = StickerKitInfoByName(attributeName);
        if (!item.stickerKitInfo)
        {
            Platform::Print("WARNING: No such sticker kit %s\n", std::string{ attributeName }.c_str());
            return false;
        }

        // sticker kits affect the item rarity (mikkotodo how do these work, something like PaintedItemRarity???)
        assert(itemInfo->m_rarity == 1);

        if (item.stickerKitInfo->m_rarity)
        {
            item.rarity = item.stickerKitInfo->m_rarity;
        }
    }
    else if (item.type == LootListItemMusicKit)
    {
        // the attribute is the music definition name
        item.musicDefinitionInfo = MusicDefinitionInfoByName(attributeName);
        if (!item.musicDefinitionInfo)
        {
            Platform::Print("WARNING: No such music definition %s\n", std::string{ attributeName }.c_str());
            return false;
        }
    }
    else
    {
        // probably a paint kit
        assert(item.type == LootListItemPaintable);
        item.paintKitInfo = PaintKitInfoByName(attributeName);
        if (!item.paintKitInfo)
        {
            assert(false);
            Platform::Print("WARNING: No such paint kit %s\n", std::string{ attributeName }.c_str());
            return false;
        }

        // paint kits affect the item rarity
        item.rarity = PaintedItemRarity(itemInfo->m_rarity, item.paintKitInfo->m_rarity);
    }

    return true;
}

// Reads which case belongs to which loot list.
void ItemSchema::ParseRevolvingLootLists(const KeyValue *revolvingLootListsKey)
{
    m_revolvingLootLists.reserve(revolvingLootListsKey->SubkeyCount());

    for (const KeyValue &revolvingLootListKey : *revolvingLootListsKey)
    {
        uint32_t index = FromString<uint32_t>(revolvingLootListKey.Name());
        assert(index);

        // ugh
        std::string lootListName = std::string{ revolvingLootListKey.String() };

        auto it = m_lootLists.find(lootListName);
        if (it == m_lootLists.end())
        {
            //Platform::Print("Ignoring revolving loot list %s\n", lootListName.c_str());
            continue;
        }

        m_revolvingLootLists.try_emplace(index, it->second);
    }
}

// Every collection a gun with this skin is in.
bool ItemSchema::GetCollectionsForPaintedItem(uint32_t defIndex, uint32_t paintKitDefIndex,
    std::vector<std::string> &outCollections) const
{
    outCollections.clear();

    for (const auto &pair : m_itemSets)
    {
        const ItemSet &itemSet = pair.second;
        if (!itemSet.isCollection)
        {
            continue;
        }

        for (const LootListItem &item : itemSet.items)
        {
            if (!item.itemInfo || !item.paintKitInfo)
            {
                continue;
            }

            if (item.itemInfo->m_defIndex == defIndex && item.paintKitInfo->m_defIndex == paintKitDefIndex)
            {
                outCollections.push_back(pair.first);
                break;
            }
        }
    }

    return !outCollections.empty();
}

// Every collection this skin is in.
bool ItemSchema::GetCollectionsForPaintKit(uint32_t paintKitDefIndex,
    std::vector<std::string> &outCollections) const
{
    outCollections.clear();

    for (const auto &pair : m_itemSets)
    {
        const ItemSet &itemSet = pair.second;
        if (!itemSet.isCollection)
        {
            continue;
        }

        for (const LootListItem &item : itemSet.items)
        {
            if (!item.paintKitInfo)
            {
                continue;
            }

            if (item.paintKitInfo->m_defIndex == paintKitDefIndex)
            {
                outCollections.push_back(pair.first);
                break;
            }
        }
    }

    return !outCollections.empty();
}

std::string ItemSchema::GetCollectionDisplayName(std::string_view collectionName) const
{
    auto it = m_itemSets.find(std::string{ collectionName });
    if (it == m_itemSets.end())
    {
        return std::string{ collectionName };
    }

    if (it->second.name.empty())
    {
        return std::string{ collectionName };
    }

    return it->second.name;
}

// What a trade-up contract of one rarity in one collection can give.
bool ItemSchema::GetTradeUpCandidates(std::string_view collectionName, uint32_t outputRarity,
    std::vector<const LootListItem *> &outCandidates) const
{
    outCandidates.clear();

    auto it = m_itemSets.find(std::string{ collectionName });
    if (it == m_itemSets.end())
    {
        return false;
    }

    const ItemSet &itemSet = it->second;
    for (const LootListItem &item : itemSet.items)
    {
        if (item.type != LootListItemPaintable)
        {
            continue;
        }

        if (!item.itemInfo || !item.paintKitInfo)
        {
            continue;
        }

        if (item.rarity == outputRarity)
        {
            outCandidates.push_back(&item);
        }
    }

    return !outCandidates.empty();
}

// the rare special ("gold") pool of the crate this collection ships in.
bool ItemSchema::GetRareSpecialCandidates(std::string_view collectionName,
    std::vector<const LootListItem *> &outCandidates) const
{
    outCandidates.clear();

    auto it = m_collectionRareSpecials.find(std::string{ collectionName });
    if (it == m_collectionRareSpecials.end())
    {
        return false;
    }

    for (const LootList *lootList : it->second)
    {
        for (const LootListItem &item : lootList->items)
        {
            if (item.type != LootListItemPaintable)
            {
                continue;
            }

            if (!item.itemInfo || !item.paintKitInfo)
            {
                continue;
            }

            if (item.quality != QualityUnusual)
            {
                continue;
            }

            outCandidates.push_back(&item);
        }
    }

    return !outCandidates.empty();
}

bool ItemSchema::CollectionHasRareSpecials(std::string_view collectionName) const
{
    return m_collectionRareSpecials.count(std::string{ collectionName }) != 0;
}

uint32_t ItemSchema::GetPaintedRarity(uint32_t defIndex, uint32_t paintKitDefIndex, uint32_t fallbackRarity) const
{
    const ItemInfo *itemInfo = ItemInfoByDefIndex(defIndex);
    const PaintKitInfo *paintKitInfo = PaintKitInfoByDefIndex(paintKitDefIndex);

    if (!itemInfo || !paintKitInfo)
    {
        return fallbackRarity;
    }

    return PaintedItemRarity(itemInfo->m_rarity, paintKitInfo->m_rarity);
}
