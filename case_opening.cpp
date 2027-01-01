#include "stdafx.h"
#include "case_opening.h"
#include "config.h"
#include "item_schema.h"
#include "random.h"

// Boosted odds are gone. csgo_gc/case_odds.txt is no longer read (or written,
// or honoured) by anything: every unbox rolls the one compiled-in Valve table
// in config.cpp. A stale case_odds.txt left in a game folder is inert.

CaseOpening::CaseOpening(const ItemSchema &itemSchema, Random &random, bool hostAdminOdds)
    : m_itemSchema{ itemSchema }
    , m_random{ random }
    , m_hostAdminOdds{ hostAdminOdds }
{
#ifndef CS_ADMIN_BUILD
    // In the game DLL there is no such thing as an admin profile: the flag is
    // accepted so the signature is one signature, and then discarded here so
    // no client build can carry it into a roll.
    m_hostAdminOdds = false;
#endif
}

// returns true if there are unusuals (stattrak able)
static bool GetLootListItems(const LootList &lootList, std::vector<const LootListItem *> &items)
{
    bool unusuals = lootList.isUnusual;

    for (const LootList *other : lootList.subLists)
    {
        unusuals |= GetLootListItems(*other, items);
    }

    for (const LootListItem &item : lootList.items)
    {
        items.push_back(&item);
    }

    return unusuals;
}

// the launcher's and the game's number of the Genesis Case (items_game.txt)
static constexpr uint32_t GenesisCaseDefIndex = 5176;

static bool CompareRarity(const LootListItem *a, const LootListItem *b) { return a->CaseRarity() < b->CaseRarity(); }
static bool RarityLower(const LootListItem *a, uint32_t b) { return a->CaseRarity() < b; }
static bool RarityUpper(uint32_t a, const LootListItem *b) { return a < b->CaseRarity(); }

// Rolls one item out of a case: rarity first, by the odds in config.cpp, then
// the item, its wear and StatTrak.
bool CaseOpening::SelectItemFromCrate(const CSOEconItem &crate, CSOEconItem &item)
{
    const LootList *lootList = m_itemSchema.GetCrateLootList(crate.def_index());
    if (!lootList)
    {
        assert(false);
        return false;
    }

    assert(lootList->subLists.empty() != lootList->items.empty());

    std::vector<const LootListItem *> lootListItems;
    lootListItems.reserve(32); // overkill
    bool containsUnusuals = GetLootListItems(*lootList, lootListItems);
    if (!lootListItems.size())
    {
        assert(false);
        return false;
    }

    // must be sorted for SelectLootListItem and friends
    std::sort(lootListItems.begin(), lootListItems.end(), CompareRarity);

    // No crate classification: cases, souvenir packages and sticker capsules all
    // roll the same official weight table now, so there is nothing to select
    // between. (This block used to detect all-sticker crates before souvenir
    // ones, because tournament capsules also carry a tournament event id and
    // would otherwise have been rolled against the souvenir boost table.)
    const LootListItem *lootListItem = SelectLootListItem(lootListItems);
    if (!lootListItem)
    {
        assert(false);
        return false;
    }

    // 20 Dec 2026: the Genesis Case has no knives or gloves, like the real one,
    // but all its skins exist as StatTrak: 1 in 10, as in a case with golds.
    // Only this container; souvenir packages, collections and capsules without
    // golds still never give StatTrak.
    const bool canStatTrak = containsUnusuals || crate.def_index() == GenesisCaseDefIndex;
    bool statTrak = ShouldMakeStatTrak(*lootListItem, *lootList, canStatTrak);

    LootListItem cs2Look;
    lootListItem = TossDopplerLook(m_itemSchema, m_random, lootListItem, cs2Look);

    if (!m_itemSchema.CreateItemFromLootListItem(m_random, *lootListItem, statTrak, ItemOriginCrate, UnacknowledgedFoundInCrate, item))
    {
        return false;
    }

    // souvenir packages attach their tournament event id and stickers to the
    // unboxed weapon. Only paintable weapon skins may become souvenirs -- stickers,
    // graffiti and other items pulled from tournament capsules (which also carry a
    // tournament event id) must not be tagged as souvenirs.
    if (lootListItem->type == LootListItemPaintable)
    {
        m_itemSchema.ApplySouvenirData(m_random, crate.def_index(), item);
    }

    return true;
}

const LootListItem *CaseOpening::TossDopplerLook(const ItemSchema &itemSchema, Random &random,
    const LootListItem *picked, LootListItem &copy)
{
    const PaintKitInfo *twin = itemSchema.Cs2LookOf(*picked);
    if (!twin || random.Integer<uint32_t>(0, 1) != 1)
    {
        return picked;
    }
    copy = *picked;
    copy.paintKitInfo = twin;
    return &copy;
}

// See the declaration (every build since 6 Nov 2026). The same steps as
// SelectItemFromCrate up to its pick, on a loot list given directly.
const LootListItem *CaseOpening::SelectFromLootList(const LootList &lootList)
{
    std::vector<const LootListItem *> lootListItems;
    lootListItems.reserve(32);
    GetLootListItems(lootList, lootListItems);
    if (!lootListItems.size())
    {
        return nullptr;
    }

    // must be sorted for SelectLootListItem and friends
    std::sort(lootListItems.begin(), lootListItems.end(), CompareRarity);
    return SelectLootListItem(lootListItems);
}

// get a range of loot list items with a specific rarity from a vector sorted by rarity
static std::pair<size_t, size_t> FindRarityRange(const std::vector<const LootListItem *> &items, uint32_t rarity)
{
    // MUST have items and they MUST be sorted
    assert(items.size() && std::is_sorted(items.begin(), items.end(), CompareRarity));

    auto lower = std::lower_bound(items.begin(), items.end(), rarity, RarityLower);
    auto upper = std::upper_bound(lower, items.end(), rarity, RarityUpper);

    size_t begin = std::distance(items.begin(), lower);
    size_t end = std::distance(items.begin(), upper);

    return std::make_pair(begin, end);
}

const LootListItem *CaseOpening::SelectLootListItem(const std::vector<const LootListItem *> &items)
{
    uint32_t rarity = RandomRarityForItems(items);

    auto [begin, end] = FindRarityRange(items, rarity);
    if (begin == end)
    {
        assert(false);
        return nullptr;
    }

    size_t index = m_random.Integer(begin, end - 1);
    return items[index];
}

uint32_t CaseOpening::RandomRarityForItems(const std::vector<const LootListItem *> &items)
{
    // MUST have items and they MUST be sorted
    assert(items.size() && std::is_sorted(items.begin(), items.end(), CompareRarity));

    std::vector<RarityWeight> weights;
    weights.reserve(items.size()); // overkill

    float totalWeight = 0;

    // items are sorted by rarity, so iterate through the available rarities like this
    for (size_t i = 0; i < items.size(); i++)
    {
        uint32_t rarity = items[i]->CaseRarity();
        float weight = GCConfig::GetRarityWeight(rarity);

#ifdef CS_ADMIN_BUILD
        // The one multiplier (see HostAdminRarityMultiplier in case_opening.h).
        // m_hostAdminOdds is set by the HOST, per request, only after
        // get_admin_permissions confirmed the requester is on admin_whitelist.
        // Gold, Covert and Classified only; every other grade keeps the
        // compiled weight, and the total below re-normalises around it.
        if (m_hostAdminOdds
            && (rarity == ItemSchema::RarityUnusual
                || rarity == ItemSchema::RarityAncient
                || rarity == ItemSchema::RarityLegendary))
        {
            weight *= HostAdminRarityMultiplier;
        }
#endif

        weights.push_back({ rarity, weight });
        totalWeight += weight;

        // skip over any duplicate rarities
        while (i + 1 < items.size() && items[i]->CaseRarity() == items[i + 1]->CaseRarity())
        {
            i++;
        }
    }

    // Every rarity in this crate is one the table does not list (RarityDefault
    // or RarityImmortal). Nothing can be weighted, so roll uniformly rather than
    // fail the unbox. There is no second table to fall back to any more.
    if (totalWeight <= 0.0f)
    {
        for (RarityWeight &pair : weights)
        {
            pair.weight = 1.0f;
            totalWeight += pair.weight;
        }
    }

    for (const RarityWeight &pair : weights)
    {
        Platform::Print("CASE OPENING: rarity %u weight %f\n", pair.rarity, pair.weight);
    }

    // play the game of chance...
    float value = m_random.Float(0.0f, totalWeight);
    float accum = 0.0f;

    for (const RarityWeight &pair : weights)
    {
        accum += pair.weight;
        if (value < accum)
        {
            return pair.rarity;
        }
    }

    // 10 Nov 2026: the float draw can land exactly on totalWeight (the
    // standard library's float generator is allowed to round up to its top
    // end), and then no "value < accum" above is true. That used to return
    // rarity 0, which no item has, so the unbox failed with "produced no
    // item". The draw belongs to the last bucket, as it would have one step
    // lower. This changes no odds: it only catches that one rounding case.
    if (!weights.empty())
    {
        return weights.back().rarity;
    }

    assert(false);
    return 0;
}

bool CaseOpening::ShouldMakeStatTrak(const LootListItem &item, const LootList &lootList, bool containsUnusuals)
{
    if (lootList.willProduceStatTrak)
    {
        // must be stattrak
        return true;
    }

    if (!containsUnusuals)
    {
        // not a chance
        return false;
    }

    // unusual stattraks only valid below id 1000
    if (item.quality == ItemSchema::QualityUnusual
        && item.itemInfo->m_defIndex >= 1000)
    {
        return false;
    }

    // roll the dice
    return (m_random.Integer(1, 10) == 1);
}
