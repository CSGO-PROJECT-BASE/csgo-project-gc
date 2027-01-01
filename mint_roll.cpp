#include "stdafx.h"
#include "mint_roll.h"

#include "case_opening.h"
#include "item_schema.h"
#include "random.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <string_view>
#include <unordered_set>

// ---------------------------------------------------------------------------
// Concurrency note, stated here rather than defended with a lock:
//
// The host serialises every mint. InventoryManager::handle_service_request
// takes backendMutex_ for the whole call, so two mint_* requests cannot
// interleave and the one Random below is never touched by two threads at once.
// Adding a mutex here would be a lock that protects nothing and hides the fact
// that the real serialisation is the request lock.
// ---------------------------------------------------------------------------

namespace GcMint
{

const char *ResultText(Result result)
{
    switch (result)
    {
    case Result::Ok: return "ok";
    case Result::NotLoaded: return "the item schema is not loaded";
    case Result::BadInput: return "malformed mint request";
    case Result::NotACrate: return "that item is not a container";
    case Result::NotEligible: return "those items cannot fulfil this contract";
    case Result::RollFailed: return "the loot list produced no item";
    }
    return "unknown";
}

struct Engine::State
{
    std::unique_ptr<ItemSchema> schema;
    Random random;

    // The custom operation's seasons (SeasonRedeemables): read from the same
    // items_game.txt the schema came from, once, on first use after a Load.
    std::string itemsGamePath;
    bool seasonsRead{};
    std::string seasonsError;
    std::map<uint32_t, std::vector<Engine::Redeemable>> seasons;
};

Engine::Engine()
    : m_state{ std::make_unique<State>() }
{
}

Engine::~Engine() = default;

// Parses items_game.txt and unusual_loot_lists.txt from explicit paths.
bool Engine::Load(const std::string &itemsGamePath,
    const std::string &unusualLootListsPath,
    std::string &errorOut)
{
    errorOut.clear();
    m_state->schema.reset();

    auto schema = std::make_unique<ItemSchema>(itemsGamePath.c_str(), unusualLootListsPath.c_str());
    if (!schema->Loaded())
    {
        errorOut = schema->LoadError().empty()
            ? std::string("the item schema did not parse")
            : schema->LoadError();
        return false;
    }

    m_state->schema = std::move(schema);
    m_state->itemsGamePath = itemsGamePath;
    m_state->seasonsRead = false;
    m_state->seasonsError.clear();
    m_state->seasons.clear();
    return true;
}

bool Engine::Loaded() const
{
    return m_state->schema != nullptr;
}

std::string Engine::SchemaHash() const
{
    return m_state->schema ? m_state->schema->SchemaHash() : std::string();
}

// --- CSOEconItem -> GcMint::Item -------------------------------------------
//
// The roll builds a CSOEconItem because that is what CreateItemFromLootListItem
// has always produced. Everything downstream of this function is protobuf-free.

namespace
{

const CSOEconItemAttribute *FindAttribute(const CSOEconItem &item, uint32_t defIndex)
{
    for (const CSOEconItemAttribute &attribute : item.attribute())
    {
        if (attribute.def_index() == defIndex)
        {
            return &attribute;
        }
    }

    return nullptr;
}

// Fills an item with everything that was rolled: skin, wear, pattern, stickers
// and StatTrak.
void FillItem(const ItemSchema &schema, const CSOEconItem &econItem, Item &out)
{
    out = Item{};

    out.defIndex = econItem.def_index();
    out.rarity = econItem.rarity();
    out.quality = econItem.quality();
    out.origin = econItem.origin();

    if (const ItemInfo *itemInfo = schema.ItemInfoByDefIndex(out.defIndex))
    {
        out.schemaName = itemInfo->m_name;
    }

    if (const CSOEconItemAttribute *attribute = FindAttribute(econItem, ItemSchema::AttributeTexturePrefab))
    {
        out.paintKit = schema.AttributeUint32(attribute);
    }
    if (const CSOEconItemAttribute *attribute = FindAttribute(econItem, ItemSchema::AttributeTextureSeed))
    {
        out.paintSeed = schema.AttributeUint32(attribute);
    }
    if (const CSOEconItemAttribute *attribute = FindAttribute(econItem, ItemSchema::AttributeTextureWear))
    {
        out.wear = schema.AttributeFloat(attribute);
    }
    if (const CSOEconItemAttribute *attribute = FindAttribute(econItem, ItemSchema::AttributeKillEater))
    {
        out.statTrakCount = static_cast<int32_t>(schema.AttributeUint32(attribute));
    }
    else if (out.quality == ItemSchema::QualityStrange)
    {
        out.statTrakCount = 0;
    }
    if (const CSOEconItemAttribute *attribute = FindAttribute(econItem, ItemSchema::AttributeTournamentEventId))
    {
        out.tournamentEventId = schema.AttributeUint32(attribute);
    }
    if (const CSOEconItemAttribute *attribute = FindAttribute(econItem, ItemSchema::AttributeMusicId))
    {
        out.musicDefIndex = schema.AttributeUint32(attribute);
    }
    if (const CSOEconItemAttribute *attribute = FindAttribute(econItem, ItemSchema::AttributeSprayTintId))
    {
        out.sprayTintId = schema.AttributeUint32(attribute);
    }

    out.souvenir = (out.quality == ItemSchema::QualityTournament) || (out.tournamentEventId != 0);

    // Sticker slots 0..4, kept slot-ordered with zeros for the gaps so a
    // sticker on slot 3 stays on slot 3 (the launcher's writer skips zero kits
    // but keeps the numbering).
    int lastOccupied = -1;
    uint32_t kits[5]{};
    float wears[5]{};
    for (int slot = 0; slot < 5; slot++)
    {
        const uint32_t idAttribute = ItemSchema::AttributeStickerId0 + (slot * 4);
        const uint32_t wearAttribute = ItemSchema::AttributeStickerWear0 + (slot * 4);
        if (const CSOEconItemAttribute *attribute = FindAttribute(econItem, idAttribute))
        {
            kits[slot] = schema.AttributeUint32(attribute);
            if (kits[slot])
            {
                lastOccupied = slot;
            }
        }
        if (const CSOEconItemAttribute *attribute = FindAttribute(econItem, wearAttribute))
        {
            wears[slot] = schema.AttributeFloat(attribute);
        }
    }
    for (int slot = 0; slot <= lastOccupied; slot++)
    {
        out.stickerKits.push_back(kits[slot]);
        out.stickerWears.push_back(wears[slot]);
    }
}

// The paint kit an INPUT carries. The host stores it explicitly, so unlike the
// GC's version there is no attribute to dig out -- but the same "no paint kit,
// no contract" rule applies.
bool InputPaintKit(const Input &input, uint32_t &paintKitOut)
{
    paintKitOut = input.paintKit;
    return input.paintKit != 0;
}

// Defined further down, with the Armory's rolls; Unbox uses them too.
uint32_t StockDefForCs2Mesh(const ItemSchema &schema, uint32_t defIndex);
uint32_t CollectiblePinForCommodity(const ItemSchema &schema, uint32_t defIndex);

} // namespace

// --- unbox -----------------------------------------------------------------

// `adminOdds` is the host's answer to "is the REQUESTER on admin_whitelist", and
// nothing else may set it. It is ignored entirely in a build without
// CS_ADMIN_BUILD.
Result Engine::Unbox(uint32_t crateDefIndex, bool adminOdds, Item &itemOut, std::string &errorOut)
{
    errorOut.clear();
    if (!Loaded())
    {
        errorOut = ResultText(Result::NotLoaded);
        return Result::NotLoaded;
    }

    const ItemSchema &schema = *m_state->schema;

    // D6, on the host this time: only items whose def_index resolves to a
    // crate loot list can be opened.
    if (!schema.GetCrateLootList(crateDefIndex))
    {
        errorOut = "item definition " + std::to_string(crateDefIndex) + " is not a container";
        return Result::NotACrate;
    }

    CSOEconItem crate;
    crate.set_def_index(crateDefIndex);

    CaseOpening caseOpening{ schema, m_state->random, adminOdds };

    CSOEconItem rolled;
    if (!caseOpening.SelectItemFromCrate(crate, rolled))
    {
        errorOut = "container " + std::to_string(crateDefIndex) + " produced no item";
        return Result::RollFailed;
    }

    FillItem(schema, rolled, itemOut);
    itemOut.origin = ItemOriginCrate;
    // 7 Nov 2026: the same two swaps the Armory makes (MakeRewardItem). The pin
    // capsules roll "Commodity Pin - X", which the launcher knows as the
    // "Collectible Pin - X" of the same name, so every pin capsule opened as a
    // case was refused; a CS2-mesh item is stored as its stock gun.
    itemOut.defIndex = StockDefForCs2Mesh(schema, itemOut.defIndex);
    itemOut.defIndex = CollectiblePinForCommodity(schema, itemOut.defIndex);
    return Result::Ok;
}

// --- gift ------------------------------------------------------------------

// A gift package rolls `rollCount` items from its own loot list. The host mints
// each into the recipient the game server named.
Result Engine::Gift(uint32_t giftDefIndex, uint32_t rollCount,
    std::vector<Item> &itemsOut, std::string &errorOut)
{
    errorOut.clear();
    itemsOut.clear();

    if (!Loaded())
    {
        errorOut = ResultText(Result::NotLoaded);
        return Result::NotLoaded;
    }

    if (!rollCount || rollCount > 64)
    {
        errorOut = "implausible gift roll count";
        return Result::BadInput;
    }

    switch (giftDefIndex)
    {
    case ItemSchema::ItemGiftPackage:
    case ItemSchema::ItemPalletOfPresents:
    case ItemSchema::ItemAudienceParticipationParcel:
        break;

    default:
        errorOut = "item definition " + std::to_string(giftDefIndex) + " is not a gift package";
        return Result::NotACrate;
    }

    const ItemSchema &schema = *m_state->schema;
    if (!schema.GetCrateLootList(giftDefIndex))
    {
        errorOut = "gift package " + std::to_string(giftDefIndex) + " has no loot list";
        return Result::NotACrate;
    }

    CSOEconItem gift;
    gift.set_def_index(giftDefIndex);

    // A gift never gets the admin profile: the people who receive the rolls are
    // not the person who opened it, so a whitelisted admin's multiplier would
    // be applied to other players' items.
    CaseOpening caseOpening{ schema, m_state->random, /*hostAdminOdds=*/false };

    itemsOut.reserve(rollCount);
    for (uint32_t i = 0; i < rollCount; i++)
    {
        CSOEconItem rolled;
        if (!caseOpening.SelectItemFromCrate(gift, rolled))
        {
            itemsOut.clear();
            errorOut = "gift package " + std::to_string(giftDefIndex) + " produced no item";
            return Result::RollFailed;
        }

        Item &item = itemsOut.emplace_back();
        FillItem(schema, rolled, item);
        item.origin = ItemOriginCrate;
    }

    return Result::Ok;
}

// --- store purchase --------------------------------------------------------

// A store purchase creates the stock item of a definition. No roll, but it goes
// through here so there is ONE place that decides what a legal item looks like.
Result Engine::Purchase(uint32_t defIndex, Item &itemOut, std::string &errorOut)
{
    errorOut.clear();
    if (!Loaded())
    {
        errorOut = ResultText(Result::NotLoaded);
        return Result::NotLoaded;
    }

    const ItemSchema &schema = *m_state->schema;

    CSOEconItem econItem;
    if (!schema.CreateItem(defIndex, ItemOriginPurchased, UnacknowledgedPurchased, econItem))
    {
        errorOut = "item definition " + std::to_string(defIndex) + " is not in the schema";
        return Result::BadInput;
    }

    FillItem(schema, econItem, itemOut);
    itemOut.origin = ItemOriginPurchased;
    return Result::Ok;
}

// --- trade-up contracts ----------------------------------------------------
//
// Moved from Inventory::TradeUp / Inventory::RedTradeUp. The ownership and
// duplicate-input checks those functions did against m_items are the host's
// job now (it proves ownership in SQL, inside the mint transaction); what is
// left here is the part that decides what a legal OUTPUT is, and that part is
// unchanged.

namespace
{

// Finds which collection an item in a trade-up counts for.
std::string CollectionForInput(const ItemSchema &schema, const Input &input,
    uint32_t paintKit, bool requireRareSpecials, std::string &errorOut)
{
    std::vector<std::string> collections;
    if (!schema.GetCollectionsForPaintedItem(input.defIndex, paintKit, collections))
    {
        if (!schema.GetCollectionsForPaintKit(paintKit, collections))
        {
            errorOut = "input item (def " + std::to_string(input.defIndex) + ", paint "
                + std::to_string(paintKit) + ") has no collection mapping";
            return {};
        }
    }

    std::sort(collections.begin(), collections.end());

    if (!requireRareSpecials)
    {
        return collections.front();
    }

    // Souvenir/map collections ship no knives, so a Covert from one can never
    // trade up. The client blocks it too, via the recipe's output rarity.
    for (const std::string &collection : collections)
    {
        if (schema.CollectionHasRareSpecials(collection))
        {
            return collection;
        }
    }

    // Shown to the player as it is, in the game and in the launcher.
    // (Not the gun's name: the host has only file names like weapon_m4a1.)
    errorOut = "one of the Covert skins comes from a case or collection without knives or gloves "
               "(like the Genesis Case or a map collection), so it cannot become one. Nothing was used up";
    return {};
}

} // namespace

// Ten same-rarity paintables in, one of the next grade out.
Result Engine::TradeUp(const std::vector<Input> &inputs, Item &itemOut, std::string &errorOut)
{
    errorOut.clear();
    if (!Loaded())
    {
        errorOut = ResultText(Result::NotLoaded);
        return Result::NotLoaded;
    }

    if (inputs.size() != 10)
    {
        errorOut = "a trade-up contract takes exactly 10 items, got " + std::to_string(inputs.size());
        return Result::BadInput;
    }

    const ItemSchema &schema = *m_state->schema;

    uint32_t inputRarity = 0;
    bool statTrakSet = false;
    bool hasStatTrak = false;
    float totalWear = 0.0f;
    int wearCount = 0;
    std::map<std::string, int> collectionCounts;

    for (const Input &input : inputs)
    {
        uint32_t paintKit = 0;
        if (!InputPaintKit(input, paintKit))
        {
            errorOut = "trade-up input (def " + std::to_string(input.defIndex) + ") has no paint kit";
            return Result::NotEligible;
        }

        // Souvenir skins cannot be used in trade-up contracts. They carry the
        // tournament (gold) quality and a tournament event id attribute.
        if (input.quality == ItemSchema::QualityTournament || input.souvenir)
        {
            errorOut = "trade-up input (def " + std::to_string(input.defIndex) + ") is a souvenir";
            return Result::NotEligible;
        }

        const uint32_t rarity = schema.GetPaintedRarity(input.defIndex, paintKit, input.rarity);
        if (rarity < ItemSchema::RarityCommon || rarity > ItemSchema::RarityLegendary)
        {
            errorOut = "trade-up input (def " + std::to_string(input.defIndex) + ") has rarity "
                + std::to_string(rarity) + ", which cannot be traded up";
            return Result::NotEligible;
        }

        if (inputRarity == 0)
        {
            inputRarity = rarity;
        }
        else if (rarity != inputRarity)
        {
            errorOut = "trade-up inputs must all be the same rarity";
            return Result::NotEligible;
        }

        const std::string collection =
            CollectionForInput(schema, input, paintKit, /*requireRareSpecials=*/false, errorOut);
        if (collection.empty())
        {
            return Result::NotEligible;
        }
        collectionCounts[collection]++;

        if (!statTrakSet)
        {
            hasStatTrak = input.statTrak;
            statTrakSet = true;
        }
        else if (input.statTrak != hasStatTrak)
        {
            errorOut = "trade-up inputs must all be StatTrak or all non-StatTrak";
            return Result::NotEligible;
        }

        totalWear += input.wear;
        wearCount++;
    }

    float avgWear = 0.15f;
    if (wearCount > 0)
    {
        avgWear = totalWear / wearCount;
        avgWear = std::max(0.0f, std::min(1.0f, avgWear));
    }

    const uint32_t outputRarity = inputRarity + 1;
    if (outputRarity > ItemSchema::RarityAncient)
    {
        errorOut = "items of rarity " + std::to_string(inputRarity) + " cannot be traded up";
        return Result::NotEligible;
    }

    std::vector<std::string> weightedCollections;
    for (const auto &pair : collectionCounts)
    {
        std::vector<const LootListItem *> candidates;
        if (!schema.GetTradeUpCandidates(pair.first, outputRarity, candidates))
        {
            continue;
        }
        for (int i = 0; i < pair.second; i++)
        {
            weightedCollections.push_back(pair.first);
        }
    }

    if (weightedCollections.empty())
    {
        errorOut = "no input collection has an item of rarity " + std::to_string(outputRarity);
        return Result::NotEligible;
    }

    const uint32_t roll =
        m_state->random.Integer<uint32_t>(0, static_cast<uint32_t>(weightedCollections.size() - 1));
    const std::string &selectedCollection = weightedCollections[roll];

    std::vector<const LootListItem *> outputCandidates;
    if (!schema.GetTradeUpCandidates(selectedCollection, outputRarity, outputCandidates))
    {
        errorOut = "no trade-up candidates for collection " + selectedCollection;
        return Result::NotEligible;
    }

    std::vector<const LootListItem *> validCandidates;
    validCandidates.reserve(outputCandidates.size());
    for (const LootListItem *candidate : outputCandidates)
    {
        if (!candidate || !candidate->paintKitInfo)
        {
            continue;
        }

        const float minWear = candidate->paintKitInfo->m_minFloat;
        const float maxWear = candidate->paintKitInfo->m_maxFloat;
        const float mappedWear = minWear + avgWear * (maxWear - minWear);
        if (mappedWear < minWear || mappedWear > maxWear)
        {
            continue;
        }

        validCandidates.push_back(candidate);
    }

    if (validCandidates.empty())
    {
        errorOut = "no trade-up candidate in " + selectedCollection + " accepts that average wear";
        return Result::NotEligible;
    }

    const uint32_t candidateIndex =
        m_state->random.Integer<uint32_t>(0, static_cast<uint32_t>(validCandidates.size() - 1));
    const LootListItem *selected = validCandidates[candidateIndex];

    itemOut = Item{};
    // a CS2-shaped gun of the CS2 cases is stored as its normal gun, as from a case
    itemOut.defIndex = StockDefForCs2Mesh(schema, selected->itemInfo->m_defIndex);
    itemOut.paintKit = selected->paintKitInfo->m_defIndex;
    itemOut.paintSeed = m_state->random.Integer<uint32_t>(0, 1000);
    itemOut.rarity = outputRarity;
    itemOut.quality = hasStatTrak ? ItemSchema::QualityStrange : ItemSchema::QualityUnique;
    itemOut.origin = ItemOriginCrafted;
    itemOut.statTrakCount = hasStatTrak ? 0 : -1;
    itemOut.schemaName = selected->itemInfo->m_name;

    {
        const float minWear = selected->paintKitInfo->m_minFloat;
        const float maxWear = selected->paintKitInfo->m_maxFloat;
        itemOut.wear = minWear + avgWear * (maxWear - minWear);
    }

    return Result::Ok;
}

// Five Coverts from collections that ship rare specials, one gold out.
Result Engine::RedTradeUp(const std::vector<Input> &inputs, Item &itemOut, std::string &errorOut)
{
    errorOut.clear();
    if (!Loaded())
    {
        errorOut = ResultText(Result::NotLoaded);
        return Result::NotLoaded;
    }

    constexpr size_t RedTradeUpInputCount = 5;
    if (inputs.size() != RedTradeUpInputCount)
    {
        errorOut = "a red trade-up takes exactly 5 items, got " + std::to_string(inputs.size());
        return Result::BadInput;
    }

    const ItemSchema &schema = *m_state->schema;

    bool statTrakSet = false;
    bool hasStatTrak = false;
    float totalWear = 0.0f;
    int wearCount = 0;
    std::map<std::string, int> collectionCounts;

    for (const Input &input : inputs)
    {
        uint32_t paintKit = 0;
        if (!InputPaintKit(input, paintKit))
        {
            errorOut = "red trade-up input (def " + std::to_string(input.defIndex) + ") has no paint kit";
            return Result::NotEligible;
        }

        if (input.quality == ItemSchema::QualityTournament || input.souvenir)
        {
            errorOut = "red trade-up input (def " + std::to_string(input.defIndex) + ") is a souvenir";
            return Result::NotEligible;
        }

        if (input.quality == ItemSchema::QualityUnusual)
        {
            errorOut = "red trade-up input (def " + std::to_string(input.defIndex)
                + ") is already a rare special";
            return Result::NotEligible;
        }

        // Knives inherit item_rarity "ancient" from the melee_unusual prefab, so
        // GetPaintedRarity clamps them to 6 - indistinguishable from a Covert rifle.
        const ItemInfo *itemInfo = schema.ItemInfoByDefIndex(input.defIndex);
        if (!itemInfo || itemInfo->m_rarity >= ItemSchema::RarityAncient || input.defIndex >= 500)
        {
            errorOut = "red trade-up input (def " + std::to_string(input.defIndex)
                + ") is a rare special base item";
            return Result::NotEligible;
        }

        const uint32_t rarity = schema.GetPaintedRarity(input.defIndex, paintKit, input.rarity);
        if (rarity != ItemSchema::RarityAncient)
        {
            errorOut = "red trade-up input (def " + std::to_string(input.defIndex) + ") has rarity "
                + std::to_string(rarity) + ", expected Covert";
            return Result::NotEligible;
        }

        const std::string collection =
            CollectionForInput(schema, input, paintKit, /*requireRareSpecials=*/true, errorOut);
        if (collection.empty())
        {
            return Result::NotEligible;
        }
        collectionCounts[collection]++;

        if (!statTrakSet)
        {
            hasStatTrak = input.statTrak;
            statTrakSet = true;
        }
        else if (input.statTrak != hasStatTrak)
        {
            errorOut = "red trade-up inputs must all be StatTrak or all non-StatTrak";
            return Result::NotEligible;
        }

        totalWear += input.wear;
        wearCount++;
    }

    float avgWear = 0.15f;
    if (wearCount > 0)
    {
        avgWear = totalWear / wearCount;
        avgWear = std::max(0.0f, std::min(1.0f, avgWear));
    }

    std::vector<std::string> weightedCollections;
    for (const auto &pair : collectionCounts)
    {
        std::vector<const LootListItem *> candidates;
        if (!schema.GetRareSpecialCandidates(pair.first, candidates))
        {
            continue;
        }
        for (int i = 0; i < pair.second; i++)
        {
            weightedCollections.push_back(pair.first);
        }
    }

    if (weightedCollections.empty())
    {
        errorOut = "no input collection has a rare special pool";
        return Result::NotEligible;
    }

    const uint32_t roll =
        m_state->random.Integer<uint32_t>(0, static_cast<uint32_t>(weightedCollections.size() - 1));
    const std::string &selectedCollection = weightedCollections[roll];

    std::vector<const LootListItem *> candidates;
    if (!schema.GetRareSpecialCandidates(selectedCollection, candidates))
    {
        errorOut = "no rare special candidates for collection " + selectedCollection;
        return Result::NotEligible;
    }

    const uint32_t index =
        m_state->random.Integer<uint32_t>(0, static_cast<uint32_t>(candidates.size() - 1));
    LootListItem cs2Look;
    const LootListItem *selected =
        CaseOpening::TossDopplerLook(schema, m_state->random, candidates[index], cs2Look);

    // unusual stattrak is only valid below def index 1000, gloves must never get it
    const bool wantStatTrak = hasStatTrak && selected->itemInfo->m_defIndex < 1000;

    CSOEconItem econItem;
    if (!schema.CreateItemFromLootListItem(m_state->random, *selected, wantStatTrak,
            ItemOriginCrafted, UnacknowledgedRecycling, econItem))
    {
        errorOut = "could not create rare special def "
            + std::to_string(selected->itemInfo->m_defIndex);
        return Result::RollFailed;
    }

    FillItem(schema, econItem, itemOut);
    itemOut.origin = ItemOriginCrafted;

    // CreateItemFromLootListItem rolls a random wear; a contract derives it
    // from the inputs.
    if (selected->paintKitInfo)
    {
        const float minWear = selected->paintKitInfo->m_minFloat;
        const float maxWear = selected->paintKitInfo->m_maxFloat;
        itemOut.wear = minWear + avgWear * (maxWear - minWear);
    }

    return Result::Ok;
}

// --- schema queries and plausibility ---------------------------------------

bool Engine::IsCrate(uint32_t defIndex) const
{
    return Loaded() && m_state->schema->GetCrateLootList(defIndex) != nullptr;
}

bool Engine::IsCaseKey(uint32_t defIndex) const
{
    return Loaded() && m_state->schema->IsCaseKey(defIndex);
}

std::string Engine::SchemaName(uint32_t defIndex) const
{
    if (!Loaded())
    {
        return {};
    }

    const ItemInfo *itemInfo = m_state->schema->ItemInfoByDefIndex(defIndex);
    return itemInfo ? itemInfo->m_name : std::string();
}

// The wear range a paint kit allows, for the admin spawn path that used to draw
// uniformly in [0.01, 0.95] from a launcher-side mt19937.
bool Engine::PaintKitWearRange(uint32_t paintKitDefIndex, float &minOut, float &maxOut) const
{
    if (!Loaded())
    {
        return false;
    }

    const PaintKitInfo *paintKitInfo = m_state->schema->PaintKitInfoByDefIndex(paintKitDefIndex);
    if (!paintKitInfo)
    {
        return false;
    }

    minOut = paintKitInfo->m_minFloat;
    maxOut = paintKitInfo->m_maxFloat;
    return true;
}

// A wear inside that range, drawn from THIS generator.
float Engine::RollWear(uint32_t paintKitDefIndex)
{
    float minWear = 0.0f;
    float maxWear = 1.0f;
    if (!PaintKitWearRange(paintKitDefIndex, minWear, maxWear))
    {
        // Not a paintable finish. The launcher used to draw uniformly in
        // [0.01, 0.95] here from a generator of its own; there is one roll now
        // and a paintless item simply has no wear.
        return 0.0f;
    }

    return m_state->random.Float(minWear, maxWear);
}

uint32_t Engine::RollPaintSeed()
{
    return m_state->random.Integer<uint32_t>(0, 1000);
}

// "Could any loot list in this schema have produced this tuple?" Used on every
// path that still accepts an item description from outside the roll (admin
// `spawn` with explicit attributes, legacy rows on first host start).
bool Engine::Plausible(const Item &item, std::string &whyNotOut) const
{
    whyNotOut.clear();

    if (!Loaded())
    {
        whyNotOut = ResultText(Result::NotLoaded);
        return false;
    }

    const ItemSchema &schema = *m_state->schema;

    const ItemInfo *itemInfo = schema.ItemInfoByDefIndex(item.defIndex);
    if (!itemInfo)
    {
        whyNotOut = "no item definition " + std::to_string(item.defIndex) + " in the schema";
        return false;
    }

    if (item.rarity < ItemSchema::RarityCommon || item.rarity > ItemSchema::RarityImmortal)
    {
        whyNotOut = "rarity " + std::to_string(item.rarity) + " is not a real rarity";
        return false;
    }

    if (item.paintSeed > 1000)
    {
        whyNotOut = "pattern seed " + std::to_string(item.paintSeed) + " is outside 0..1000";
        return false;
    }

    if (item.paintKit != 0)
    {
        const PaintKitInfo *paintKitInfo = schema.PaintKitInfoByDefIndex(item.paintKit);
        if (!paintKitInfo)
        {
            whyNotOut = "no paint kit " + std::to_string(item.paintKit) + " in the schema";
            return false;
        }

        // Float ranges are per paint kit and are the tightest thing in the
        // schema: a 0.000 float on a finish whose minimum is 0.06 is the
        // classic forged skin.
        const float epsilon = 1e-4f;
        if (item.wear < paintKitInfo->m_minFloat - epsilon
            || item.wear > paintKitInfo->m_maxFloat + epsilon)
        {
            whyNotOut = "wear " + std::to_string(item.wear) + " is outside paint kit "
                + std::to_string(item.paintKit) + "'s range";
            return false;
        }

        std::vector<std::string> collections;
        if (!schema.GetCollectionsForPaintedItem(item.defIndex, item.paintKit, collections)
            && !schema.GetCollectionsForPaintKit(item.paintKit, collections))
        {
            whyNotOut = "no collection pairs item " + std::to_string(item.defIndex)
                + " with paint kit " + std::to_string(item.paintKit);
            return false;
        }

        const uint32_t painted = schema.GetPaintedRarity(item.defIndex, item.paintKit, item.rarity);
        if (painted != item.rarity)
        {
            whyNotOut = "rarity " + std::to_string(item.rarity) + " does not match the schema's "
                + std::to_string(painted) + " for this finish";
            return false;
        }
    }
    else if (item.wear != 0.0f)
    {
        whyNotOut = "a paintless item cannot carry a wear value";
        return false;
    }

    if (item.statTrakCount >= 0)
    {
        if (item.quality != ItemSchema::QualityStrange && item.quality != ItemSchema::QualityUnusual)
        {
            whyNotOut = "StatTrak on quality " + std::to_string(item.quality);
            return false;
        }
        if (item.quality == ItemSchema::QualityUnusual && item.defIndex >= 1000)
        {
            whyNotOut = "StatTrak rare special above def index 1000 (gloves)";
            return false;
        }
    }

    if (item.souvenir && item.tournamentEventId == 0)
    {
        whyNotOut = "souvenir with no tournament event id";
        return false;
    }

    return true;
}

// --- the custom operation: the Armory and the Season Pass ---------------
//
// 6 Nov 2026, PASS_LINK_SPEC.md. The steps are csgo_gc's test build's
// (Inventory::RedeemOperationTest, MintOperationTestRoll and TakePassDropsTest
// in inventory.cpp), moved here so the HOST rolls them for real. They are
// copies rather than a shared helper because inventory.cpp's are test-build
// code that makes session-only items in the game's own inventory; these make
// GcMint::Items for the host's transaction and nothing else.

namespace
{

// A KeyValues tree that KEEPS repeated keys. The GC's KeyValue merges a
// repeated key into the first, which folds all of a season's
// operational_point_redeemable entries into one; the seasons are read with
// this instead. The same tokenizer as inventory.cpp's TestKv (comments,
// quoted and bare strings, [$CONDITION] tails skipped).
struct SeasonKv
{
    std::string name;
    std::string value;
    std::vector<SeasonKv> children;
    bool block = false;
};

bool SeasonKvSpace(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f';
}

// Reads one word of the season file.
char SeasonKvToken(const char *&p, const char *end, std::string &text)
{
    for (;;)
    {
        while (p < end && SeasonKvSpace(*p))
        {
            p++;
        }
        if (p + 1 < end && p[0] == '/' && p[1] == '/')
        {
            while (p < end && *p != '\n')
            {
                p++;
            }
            continue;
        }
        break;
    }
    if (p >= end)
    {
        return 0;
    }
    if (*p == '{' || *p == '}')
    {
        return *p++;
    }
    text.clear();
    if (*p == '"')
    {
        for (p++; p < end && *p != '"'; p++)
        {
            text += *p;
        }
        if (p < end)
        {
            p++;
        }
        return 'q';
    }
    while (p < end && !SeasonKvSpace(*p) && *p != '{' && *p != '}' && *p != '"')
    {
        text += *p++;
    }
    return 'b';
}

void SeasonKvSkipCondition(const char *&p, const char *end)
{
    const char *start = p;
    std::string text;
    if (SeasonKvToken(p, end, text) != 'b' || text.empty() || text[0] != '[')
    {
        p = start;
    }
}

// Reads one block of the season file, with the blocks inside it.
bool SeasonKvParse(const char *&p, const char *end, std::vector<SeasonKv> &out, int depth)
{
    std::string text;
    for (;;)
    {
        const char kind = SeasonKvToken(p, end, text);
        if (kind == 0)
        {
            return depth == 0;
        }
        if (kind == '}')
        {
            return depth > 0;
        }
        if (kind != 'q' && kind != 'b')
        {
            return false;
        }
        SeasonKv &node = out.emplace_back();
        node.name = text;
        const char next = SeasonKvToken(p, end, text);
        if (next == 'q' || next == 'b')
        {
            node.value = text;
        }
        else if (next == '{')
        {
            node.block = true;
            if (!SeasonKvParse(p, end, node.children, depth + 1))
            {
                return false;
            }
        }
        else
        {
            return false;
        }
        SeasonKvSkipCondition(p, end);
    }
}

bool SeasonKvSameName(std::string_view a, std::string_view b)
{
    if (a.size() != b.size())
    {
        return false;
    }
    for (size_t i = 0; i < a.size(); i++)
    {
        const char x = (a[i] >= 'A' && a[i] <= 'Z') ? static_cast<char>(a[i] - 'A' + 'a') : a[i];
        const char y = (b[i] >= 'A' && b[i] <= 'Z') ? static_cast<char>(b[i] - 'A' + 'a') : b[i];
        if (x != y)
        {
            return false;
        }
    }
    return true;
}

const SeasonKv *SeasonKvFind(const SeasonKv &block, std::string_view name)
{
    for (const SeasonKv &child : block.children)
    {
        if (SeasonKvSameName(child.name, name))
        {
            return &child;
        }
    }
    return nullptr;
}

// client.dll's V_atoi: an optional sign, then "0x" and hex digits or decimal
// digits, up to the first other character ("R123" reads as 0).
int32_t SeasonValveAtoi(std::string_view text)
{
    size_t i = 0;
    bool negative = false;
    if (i < text.size() && (text[i] == '-' || text[i] == '+'))
    {
        negative = (text[i] == '-');
        i++;
    }
    uint32_t value = 0;
    if (i + 1 < text.size() && text[i] == '0' && (text[i + 1] == 'x' || text[i + 1] == 'X'))
    {
        for (i += 2; i < text.size(); i++)
        {
            const char c = text[i];
            uint32_t digit;
            if (c >= '0' && c <= '9')
            {
                digit = static_cast<uint32_t>(c - '0');
            }
            else if (c >= 'a' && c <= 'f')
            {
                digit = static_cast<uint32_t>(c - 'a' + 10);
            }
            else if (c >= 'A' && c <= 'F')
            {
                digit = static_cast<uint32_t>(c - 'A' + 10);
            }
            else
            {
                break;
            }
            value = value * 16 + digit;
        }
    }
    else
    {
        for (; i < text.size() && text[i] >= '0' && text[i] <= '9'; i++)
        {
            value = value * 10 + static_cast<uint32_t>(text[i] - '0');
        }
    }
    return static_cast<int32_t>(negative ? 0u - value : value);
}

// The redeem id client.dll gives an entry without one of its own: CRC-32 of
// its item_name exactly as written (the standard reflected table, started at
// 0xFFFFFFFF, inverted at the end).
uint32_t SeasonCrc32(std::string_view text)
{
    uint32_t crc = 0xFFFFFFFFu;
    for (const char c : text)
    {
        crc ^= static_cast<uint8_t>(c);
        for (int bit = 0; bit < 8; bit++)
        {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

// Every item a loot list can give, through its sub-lists.
void CollectLoot(const LootList &list, std::unordered_set<const LootList *> &visited,
    std::vector<const LootListItem *> &out)
{
    if (!visited.insert(&list).second)
    {
        return;
    }
    for (const LootListItem &item : list.items)
    {
        if (item.itemInfo)
        {
            out.push_back(&item);
        }
    }
    for (const LootList *subList : list.subLists)
    {
        CollectLoot(*subList, visited, out);
    }
}

// Gloves carry the star (quality 3), as every glove does; a knife def is
// unusual in the schema already (pick.quality), a glove def is not.
bool IsGloveInfo(const ItemInfo &info)
{
    return info.m_name.find("gloves") != std::string::npos || info.m_name.find("handwraps") != std::string::npos;
}

// A CS2-mesh item (9000 + N, "weapon_ak47_cs2") as the stock gun N: the
// launcher's catalog, the database and inventory.txt keep ports as the stock
// def plus the kit (28 Oct 2026: ports are ordinary items), and csgo_gc
// hands the game the CS2 mesh again (ItemSchema::Cs2MeshDefIndex). Only a def
// whose schema name ends in "_cs2" and whose stock gun exists is mapped, so
// the operation's own 99xx self-opening items can never be caught by it.
uint32_t StockDefForCs2Mesh(const ItemSchema &schema, uint32_t defIndex)
{
    if (defIndex <= 9000 || defIndex >= 9900)
    {
        return defIndex;
    }
    const ItemInfo *mesh = schema.ItemInfoByDefIndex(defIndex);
    if (!mesh || mesh->m_name.size() < 4 || mesh->m_name.compare(mesh->m_name.size() - 4, 4, "_cs2") != 0)
    {
        return defIndex;
    }
    return schema.ItemInfoByDefIndex(defIndex - 9000) ? defIndex - 9000 : defIndex;
}

// A "Commodity Pin - X" as the "Collectible Pin - X" of the same name (6 Nov 2026,
// the owner: "buying pins can roll a long time and never land"). The stock pin capsules'
// loot lists, which the Armory's pin capsules use, give the commodity pins (defs
// 6101 up); the launcher's catalog knows each pin once, under the collectible
// pin's def (6001 up, the same name and picture), so the host refused every
// series 1-3 pin it rolled ("the host rolled an item its catalog does not know").
// A commodity pin with no collectible twin (the Half-Life: Alyx ones, which the
// catalog has as they are) stays as it is.
uint32_t CollectiblePinForCommodity(const ItemSchema &schema, uint32_t defIndex)
{
    static constexpr std::string_view kCommodity = "Commodity Pin - ";
    const ItemInfo *pin = schema.ItemInfoByDefIndex(defIndex);
    if (!pin || pin->m_name.size() <= kCommodity.size() || pin->m_name.compare(0, kCommodity.size(), kCommodity) != 0)
    {
        return defIndex;
    }
    const ItemInfo *twin = schema.FindItemInfoByName("Collectible Pin - " + pin->m_name.substr(kCommodity.size()));
    return twin ? twin->m_defIndex : defIndex;
}

// One loot-list pick made into an Item: the quality rule above, crate origin,
// the CS2 mesh as the stock gun, a commodity pin as its collectible twin.
bool MakeRewardItem(const ItemSchema &schema, Random &random, const LootListItem &pick, bool statTrak,
    Item &itemOut, std::string &errorOut)
{
    CSOEconItem temp;
    if (!schema.CreateItemFromLootListItem(random, pick, statTrak, ItemOriginCrate, UnacknowledgedFoundInCrate, temp))
    {
        errorOut = "item definition " + std::to_string(pick.itemInfo->m_defIndex) + " could not be made";
        return false;
    }
    // A StatTrak item keeps the strange quality it was made with.
    if (!statTrak)
    {
        temp.set_quality((IsGloveInfo(*pick.itemInfo) || pick.quality == ItemSchema::QualityUnusual)
                ? ItemSchema::QualityUnusual
                : ItemSchema::QualityUnique);
    }
    FillItem(schema, temp, itemOut);
    itemOut.origin = ItemOriginCrate;
    itemOut.defIndex = StockDefForCs2Mesh(schema, itemOut.defIndex);
    itemOut.defIndex = CollectiblePinForCommodity(schema, itemOut.defIndex);
    return true;
}

} // namespace

// Every redeemable of `season` in the loaded items_game.txt, in schema order.
bool Engine::SeasonRedeemables(uint32_t season, std::vector<Redeemable> &out, std::string &errorOut)
{
    out.clear();
    errorOut.clear();
    if (!Loaded())
    {
        errorOut = ResultText(Result::NotLoaded);
        return false;
    }
    State &state = *m_state;
    if (!state.seasonsRead)
    {
        state.seasonsRead = true;
        state.seasons.clear();
        state.seasonsError.clear();
        std::ifstream file(state.itemsGamePath, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        const char *p = text.data();
        const char *const end = text.data() + text.size();
        if (end - p >= 3 && std::memcmp(p, "\xEF\xBB\xBF", 3) == 0)
        {
            p += 3; // a UTF-8 BOM
        }
        std::vector<SeasonKv> root;
        if (text.empty())
        {
            state.seasonsError = state.itemsGamePath + " could not be read";
        }
        else if (!SeasonKvParse(p, end, root, 0))
        {
            state.seasonsError = state.itemsGamePath + " did not parse as KeyValues";
        }
        for (const SeasonKv &top : root)
        {
            for (const SeasonKv &block : top.children)
            {
                if (!block.block || !SeasonKvSameName(block.name, "seasonaloperations"))
                {
                    continue;
                }
                for (const SeasonKv &seasonKey : block.children)
                {
                    const int32_t index = SeasonValveAtoi(seasonKey.name); // the client: atoi(name)
                    if (!seasonKey.block || index <= 0)
                    {
                        continue;
                    }
                    std::vector<Redeemable> &entries = state.seasons[static_cast<uint32_t>(index)];
                    entries.clear(); // a later block for the season wins
                    for (const SeasonKv &entryKey : seasonKey.children)
                    {
                        if (!entryKey.block || !SeasonKvSameName(entryKey.name, "operational_point_redeemable"))
                        {
                            continue;
                        }
                        Redeemable entry;
                        if (const SeasonKv *itemName = SeasonKvFind(entryKey, "item_name"))
                        {
                            entry.itemName = itemName->value;
                        }
                        if (const SeasonKv *points = SeasonKvFind(entryKey, "points"))
                        {
                            entry.points = static_cast<uint32_t>(SeasonValveAtoi(points->value));
                        }
                        if (const SeasonKv *redeemId = SeasonKvFind(entryKey, "redeem_id"))
                        {
                            entry.redeemId = static_cast<uint32_t>(SeasonValveAtoi(redeemId->value));
                        }
                        if (!entry.redeemId && !entry.itemName.empty())
                        {
                            entry.redeemId = SeasonCrc32(entry.itemName);
                        }
                        entries.push_back(std::move(entry));
                    }
                }
            }
        }
    }
    const auto found = state.seasons.find(season);
    if (found == state.seasons.end())
    {
        errorOut = !state.seasonsError.empty()
            ? state.seasonsError
            : state.itemsGamePath + " has no \"seasonaloperations\" block for season " + std::to_string(season);
        return false;
    }
    out = found->second;
    return true;
}

namespace
{

// One roll of a self-opening item's loot list (an Armory entry). allowStatTrak
// false is the pass's rule (PASS_LINK_SPEC.md section 2: no StatTrak from a
// tier), true the Armory's (the list's willProduceStatTrak, as
// Inventory::RedeemOperationTest).
Result RollBoxLootList(const ItemSchema &schema, Random &random, const std::string &itemName, bool allowStatTrak,
    Item &itemOut, std::string &errorOut)
{
    const ItemInfo *box = schema.FindItemInfoByName(itemName);
    if (!box || box->m_lootListName.empty())
    {
        errorOut = "\"" + itemName + "\" is not an item with a loot list in the host's schema";
        return Result::NotACrate;
    }
    const LootList *lootList = schema.FindLootList(box->m_lootListName);
    if (!lootList)
    {
        errorOut = "loot list \"" + box->m_lootListName + "\" is not in the host's schema";
        return Result::NotACrate;
    }
    // Never the admin profile: the Armory's prices are its odds, the same for
    // everyone (the test build never had a profile either).
    CaseOpening caseOpening{ schema, random, /*hostAdminOdds=*/false };
    const LootListItem *picked = caseOpening.SelectFromLootList(*lootList);
    if (!picked || !picked->itemInfo)
    {
        errorOut = "loot list \"" + box->m_lootListName + "\" rolled nothing";
        return Result::RollFailed;
    }
    if (!MakeRewardItem(schema, random, *picked, allowStatTrak && lootList->willProduceStatTrak, itemOut, errorOut))
    {
        return Result::RollFailed;
    }
    return Result::Ok;
}

} // namespace

Result Engine::RollReward(const std::string &itemName, Item &itemOut, std::string &errorOut)
{
    errorOut.clear();
    if (!Loaded())
    {
        errorOut = ResultText(Result::NotLoaded);
        return Result::NotLoaded;
    }
    return RollBoxLootList(*m_state->schema, m_state->random, itemName, /*allowStatTrak=*/true, itemOut, errorOut);
}

// The Season Pass's collection drops, from the season's Armory collections (its
// selfopeningitem_cs2ports_col_* redeemables): rarity 0 one collection
// uniformly, then one roll of it by its own rarity weights (as RollReward);
// rarity N one of the collections holding a skin of SHOWN rarity N
// (LootListItem::CaseRarity: 5 Classified, 6 Covert) uniformly, then one such
// skin uniformly.
Result Engine::PassCollectionDrop(uint32_t season, uint32_t rarity, Item &itemOut, std::string &errorOut)
{
    errorOut.clear();
    if (!Loaded())
    {
        errorOut = ResultText(Result::NotLoaded);
        return Result::NotLoaded;
    }
    std::vector<Redeemable> entries;
    if (!SeasonRedeemables(season, entries, errorOut))
    {
        return Result::BadInput;
    }
    constexpr const char *kCollectionPrefix = "selfopeningitem_cs2ports_col_";
    std::vector<std::string> collections;
    for (const Redeemable &entry : entries)
    {
        if (entry.itemName.rfind(kCollectionPrefix, 0) == 0)
        {
            collections.push_back(entry.itemName);
        }
    }
    if (collections.empty())
    {
        errorOut = "season " + std::to_string(season) + "'s Armory sells no " + kCollectionPrefix + "* collection to roll";
        return Result::BadInput;
    }
    Random &random = m_state->random;
    if (rarity == 0)
    {
        // The Collection tier: a random collection, rolled by its own rarity
        // weights, never StatTrak.
        return RollBoxLootList(*m_state->schema, random, collections[random.Integer<size_t>(0, collections.size() - 1)],
            /*allowStatTrak=*/false, itemOut, errorOut);
    }

    const ItemSchema &schema = *m_state->schema;
    std::vector<std::pair<std::string, std::vector<const LootListItem *>>> holding;
    for (const std::string &name : collections)
    {
        const ItemInfo *info = schema.FindItemInfoByName(name);
        const LootList *list = (info && !info->m_lootListName.empty()) ? schema.FindLootList(info->m_lootListName)
                                                                        : nullptr;
        if (!list)
        {
            continue;
        }
        std::vector<const LootListItem *> all;
        std::unordered_set<const LootList *> visited;
        CollectLoot(*list, visited, all);
        std::vector<const LootListItem *> pool;
        for (const LootListItem *candidate : all)
        {
            if (candidate->itemInfo && candidate->CaseRarity() == rarity)
            {
                pool.push_back(candidate);
            }
        }
        if (!pool.empty())
        {
            holding.emplace_back(name, std::move(pool));
        }
    }
    if (holding.empty())
    {
        errorOut = "no collection in season " + std::to_string(season) + "'s Armory holds a skin of rarity " +
            std::to_string(rarity);
        return Result::RollFailed;
    }
    const auto &pool = holding[random.Integer<size_t>(0, holding.size() - 1)].second;
    const LootListItem &pick = *pool[random.Integer<size_t>(0, pool.size() - 1)];
    if (!MakeRewardItem(schema, random, pick, /*statTrak=*/false, itemOut, errorOut))
    {
        return Result::RollFailed;
    }
    return Result::Ok;
}

} // namespace GcMint
