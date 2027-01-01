#include "stdafx.h"
#include "item_schema.h"
#include "config.h"
#include "keyvalue.h"
#include "random.h"

#include <cstdio>  // M24: snprintf for the schema hash
#include <cstring> // strlen (sticker placement hash)

// ideally this would get parsed from the item schema...
static uint32_t ItemRarityFromString(std::string_view name)
{
    const std::pair<std::string_view, uint32_t> rarityNames[] = {
        { "default", ItemSchema::RarityDefault },
        { "common", ItemSchema::RarityCommon },
        { "uncommon", ItemSchema::RarityUncommon },
        { "rare", ItemSchema::RarityRare },
        { "mythical", ItemSchema::RarityMythical },
        { "legendary", ItemSchema::RarityLegendary },
        { "ancient", ItemSchema::RarityAncient },
        { "immortal", ItemSchema::RarityImmortal },
        { "unusual", ItemSchema::RarityUnusual },
    };

    for (const auto &pair : rarityNames)
    {
        if (pair.first == name)
        {
            return pair.second;
        }
    }

    assert(false);
    return ItemSchema::RarityCommon;
}

// Reads what kind of number an item attribute holds.
AttributeInfo::AttributeInfo(const KeyValue &key)
{
    std::string_view type = key.GetString("attribute_type");
    if (type.size())
    {
        if (type == "float")
        {
            m_type = AttributeType::Float;
        }
        else if (type == "uint32")
        {
            m_type = AttributeType::Uint32;
        }
        else if (type == "string")
        {
            m_type = AttributeType::String;
        }
        else
        {
            // not supported, fall back to float
            Platform::Print("Unsupported attribute type %s\n", std::string{ type }.c_str());
            m_type = AttributeType::Float;
        }
    }
    else
    {
        bool integer = key.GetNumber<int>("stored_as_integer");
        m_type = integer ? AttributeType::Uint32 : AttributeType::Float;
    }
}

ItemInfo::ItemInfo(uint32_t defIndex)
    : m_defIndex{ defIndex }
    , m_rarity{ ItemSchema::RarityCommon }
    , m_quality{ ItemSchema::QualityNormal }
    , m_level{ 1 }
    , m_supplyCrateSeries{ 0 }
    , m_tournamentEventId{ 0 }
    , m_isCoupon{ false }
    , m_isCaseKey{ false }
    , m_willProduceStatTrak{ false }
{
    // RecursiveParseItem parses the rest
}

PaintKitInfo::PaintKitInfo(const KeyValue &key)
    : m_defIndex{ FromString<uint32_t>(key.Name()) }
    , m_rarity{ ItemSchema::RarityCommon } // rarity is not set here, done in ParsePaintKitRarities
{
    m_minFloat = key.GetNumber<float>("wear_remap_min", 0.0f);
    m_maxFloat = key.GetNumber<float>("wear_remap_max", 1.0f);
    m_overlayModel = std::string{ key.GetString("cs2_overlay_model") };
    m_overlayMaterial = std::string{ key.GetString("cs2_overlay_material") };
    m_compositeName = std::string{ key.GetString("cs2_composite_name") };

    // "cs2_seed_variant" "<of> <draw> <rollMin> <rollMax> <lo> <hi>" (6 Nov 2026, see item_schema.h)
    const std::string variant{ key.GetString("cs2_seed_variant") };
    if (!variant.empty())
    {
        unsigned of = 0, draw = 0;
        float rollMin = 0, rollMax = 0, lo = 0, hi = 0;
        if (std::sscanf(variant.c_str(), "%u %u %f %f %f %f", &of, &draw, &rollMin, &rollMax, &lo, &hi) == 6 && of
            && draw < 64 && rollMax > rollMin && hi > lo)
        {
            m_seedVariantOf = of;
            m_seedVariantDraw = draw;
            m_seedVariantRollMin = rollMin;
            m_seedVariantRollMax = rollMax;
            m_seedVariantLo = lo;
            m_seedVariantHi = hi;
        }
    }
}

StickerKitInfo::StickerKitInfo(const KeyValue &key)
    : m_defIndex{ FromString<uint32_t>(key.Name()) }
    , m_rarity{ ItemSchema::RarityDefault } // mikkotodo revisit... currently using item rarity if this is default
    , m_tournamentEventId{ 0 }
    , m_tournamentTeamId{ 0 }
    , m_tournamentPlayerId{ 0 }
    , m_isGold{ false }
    , m_isFoil{ false }
{
    std::string_view rarity = key.GetString("item_rarity");
    if (rarity.size())
    {
        m_rarity = ItemRarityFromString(rarity);
    }

    m_tournamentEventId = key.GetNumber<uint32_t>("tournament_event_id", 0);
    m_tournamentTeamId = key.GetNumber<uint32_t>("tournament_team_id", 0);
    m_tournamentPlayerId = key.GetNumber<uint32_t>("tournament_player_id", 0);

    // classify the finish from the kit name. gold takes priority because some
    // gold stickers are also foils (e.g. "kat2014_wolf_esl_gold_foil").
    std::string_view name = key.GetString("name");
    if (name.find("_gold") != std::string_view::npos)
    {
        m_isGold = true;
    }
    else if (name.find("_foil") != std::string_view::npos)
    {
        m_isFoil = true;
    }
}

MusicDefinitionInfo::MusicDefinitionInfo(const KeyValue &key)
    : m_defIndex{ FromString<uint32_t>(key.Name()) }
{
    assert(m_defIndex);
}

uint32_t LootListItem::CaseRarity() const
{
    if (quality == ItemSchema::QualityUnusual)
    {
        return ItemSchema::RarityUnusual;
    }

    return rarity;
}

ItemSchema::ItemSchema()
{
    ParseSchema("csgo/scripts/items/items_game.txt", "csgo_gc/unusual_loot_lists.txt");
}

ItemSchema::ItemSchema(const char *itemsGamePath, const char *unusualLootListsPath)
{
    ParseSchema(itemsGamePath, unusualLootListsPath);
}

// M24 (Phase 3.5): see SchemaHash(). Read separately from the parse so the
// hash covers the bytes on disk, not a parse tree that drops whitespace and
// comments -- what matters is that the two machines hold the same FILES.
//
// One hash PER FILE, joined with '-': "<items_game>-<unusual_loot_lists>".
// The host gates on the first half only -- items_game.txt is what the client
// must share to DRAW what the host rolled -- and merely logs a difference in
// the second, because the loot lists decide what the host rolls and the
// client never rolls. A single hash over both refused every player whose
// csgo_gc/unusual_loot_lists.txt was not byte-identical to the host's, and
// could not say which file was the odd one out.
static std::string HashBytes(const std::string &data)
{
    if (data.empty())
    {
        return "0000000000000000";
    }
    uint64_t hash = 14695981039346656037ULL;
    size_t offset = 0;
    // A UTF-8 byte-order mark is an editor's signature, not content.
    if (data.size() >= 3 && static_cast<uint8_t>(data[0]) == 0xEF && static_cast<uint8_t>(data[1]) == 0xBB
        && static_cast<uint8_t>(data[2]) == 0xBF)
    {
        offset = 3;
    }
    for (size_t i = offset; i < data.size(); i++)
    {
        const char c = data[i];
        if (c == '\r')
        {
            continue; // CRLF and LF copies of one file agree
        }
        hash ^= static_cast<uint8_t>(c);
        hash *= 1099511628211ULL;
    }
    char text[17];
    snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(hash));
    return text;
}

// Free sticker placement (13 Oct 2026): attributes 280-284 are left OUT of the
// hash. tools/sticker_placement.py add-attributes inserts exactly these blocks,
// and they change nothing the host rolls -- so a game that has them and a host
// that does not (or the reverse) still agree, and adding them is not a schema
// change every player must take before they can open a case again. Only the
// exact text the tool writes is skipped; any other edit still changes the hash.
static bool StripStickerPlacementAttributes(std::string &text)
{
    bool stripped = false;
    for (int slot = 0; slot < 5; slot++)
    {
        char block[512];
        snprintf(block, sizeof(block),
            "\t\t\"%d\"\n\t\t{\n"
            "\t\t\t\"name\"\t\t\"sticker slot %d placement\"\n"
            "\t\t\t\"attribute_class\"\t\t\"sticker_slot_placement\"\n"
            "\t\t\t\"description_format\"\t\t\"value_is_additive\"\n"
            "\t\t\t\"hidden\"\t\t\"1\"\n"
            "\t\t\t\"effect_type\"\t\t\"neutral\"\n"
            "\t\t\t\"stored_as_integer\"\t\t\"1\"\n"
            "\t\t}\n",
            280 + slot, slot);
        const size_t at = text.find(block);
        if (at != std::string::npos)
        {
            text.erase(at, strlen(block));
            stripped = true;
        }
    }
    return stripped;
}

static std::string HashText(const std::string &data)
{
    if (data.find("\"sticker slot 0 placement\"") == std::string::npos)
    {
        return HashBytes(data);
    }
    // HashBytes skips '\r', so match the blocks on a copy without it
    std::string plain;
    plain.reserve(data.size());
    for (char c : data)
    {
        if (c != '\r')
        {
            plain += c;
        }
    }
    StripStickerPlacementAttributes(plain);
    return HashBytes(plain);
}

static std::string HashOneFile(const char *path)
{
    return HashText(LoadFile(path));
}

// CS2 ports (26 Oct 2026, cs2_items.h): the blocks of items_game_cs2.txt, if
// there is one beside items_game.txt, spliced into the text that is parsed --
// before items_game.txt's last brace, so they read as more top-level blocks
// (the parser merges a repeated "items" / "paint_kits" into the first). The
// schema hash is NOT affected: it is taken from items_game.txt alone.
static void SpliceCs2Schema(std::string &text, const char *itemsGamePath)
{
    std::string path = itemsGamePath ? itemsGamePath : "";
    const size_t slash = path.find_last_of("/\\");
    path = (slash == std::string::npos ? std::string{} : path.substr(0, slash + 1)) + "items_game_cs2.txt";
    const std::string extra = LoadFile(path.c_str());
    if (extra.empty())
    {
        return;
    }
    const size_t open = extra.find('{');
    const size_t close = extra.rfind('}');
    const size_t last = text.rfind('}');
    if (open == std::string::npos || close == std::string::npos || close <= open || last == std::string::npos)
    {
        Platform::Print("ItemSchema: %s has no root block, not merged\n", path.c_str());
        return;
    }
    text.insert(last, extra.substr(open + 1, close - open - 1) + "\n");
    Platform::Print("ItemSchema: %s merged (%zu bytes)\n", path.c_str(), close - open - 1);
}

void ItemSchema::ParseSchema(const char *itemsGamePath, const char *unusualLootListsPath)
{
    // P-GC1: items_game.txt (6.5 MB) is read ONCE, and hashed on a helper
    // thread while this one parses it. It used to be read twice -- once for
    // the hash, once for the parse -- and the hash, a byte-at-a-time loop,
    // ran before the parse instead of beside it. This runs on the game's
    // main thread during start-up, so both were pure waiting. The hash is the
    // same function over the same bytes, so SchemaHash() is unchanged.
    KeyValue itemSchema{ "root" };
    bool itemsGameParsed = false;
    {
        const std::string itemsGameText = LoadFile(itemsGamePath);
        std::string itemsGameHash;
        std::thread hasher;
        try
        {
            hasher = std::thread{ [&itemsGameText, &itemsGameHash] { itemsGameHash = HashText(itemsGameText); } };
        }
        catch (...)
        {
            // no thread to be had: hash here, as before
            itemsGameHash = HashText(itemsGameText);
        }

        try
        {
            // the CS2 ports' blocks parsed with it, hashed without (SpliceCs2Schema)
            std::string parseText = itemsGameText;
            SpliceCs2Schema(parseText, itemsGamePath);
            itemsGameParsed = itemSchema.ParseFromString(parseText);
        }
        catch (...)
        {
            if (hasher.joinable())
            {
                hasher.join();
            }
            throw;
        }

        if (hasher.joinable())
        {
            hasher.join();
        }

        m_schemaHash = itemsGameHash + "-" + HashOneFile(unusualLootListsPath);
    }

    if (!itemsGameParsed)
    {
        m_loadError = std::string("items_game.txt did not parse: ") + itemsGamePath;
        assert(false);
        return;
    }

    const KeyValue *itemsGame = itemSchema.GetSubkey("items_game");
    if (!itemsGame)
    {
        m_loadError = std::string("items_game.txt has no items_game block: ") + itemsGamePath;
        assert(false);
        return;
    }

    const KeyValue *itemsKey = itemsGame->GetSubkey("items");
    if (itemsKey)
    {
        ParseItems(itemsKey, itemsGame->GetSubkey("prefabs"));
    }

    const KeyValue *attributesKey = itemsGame->GetSubkey("attributes");
    if (attributesKey)
    {
        ParseAttributes(attributesKey);
    }

    const KeyValue *stickerKitsKey = itemsGame->GetSubkey("sticker_kits");
    if (stickerKitsKey)
    {
        ParseStickerKits(stickerKitsKey);
    }

    const KeyValue *paintKitsKey = itemsGame->GetSubkey("paint_kits");
    if (paintKitsKey)
    {
        ParsePaintKits(paintKitsKey);
    }

    const KeyValue *paintKitsRarityKey = itemsGame->GetSubkey("paint_kits_rarity");
    if (paintKitsRarityKey)
    {
        ParsePaintKitRarities(paintKitsRarityKey);
    }

    const KeyValue *itemSetsKey = itemsGame->GetSubkey("item_sets");
    if (itemSetsKey)
    {
        ParseItemSets(itemSetsKey);
    }

    const KeyValue *musicDefinitionsKey = itemsGame->GetSubkey("music_definitions");
    if (musicDefinitionsKey)
    {
        ParseMusicDefinitions(musicDefinitionsKey);
    }

    // unusual loot lists are not included in client_loot_lists
    // we need to parse these after items and paint kits but before client_loot_lists
    {
        KeyValue unusualLootLists{ "unusual_loot_lists" };

        if (unusualLootLists.ParseFromFile(unusualLootListsPath))
        {
            ParseLootLists(&unusualLootLists, true);
        }
        else
        {
            // no knives sorry
            m_loadError = std::string("unusual_loot_lists.txt did not parse: ") + unusualLootListsPath;
            assert(false);
        }
    }

    const KeyValue *lootListsKey = itemsGame->GetSubkey("client_loot_lists");
    if (lootListsKey)
    {
        ParseLootLists(lootListsKey, false);
    }

    const std::vector<std::string_view> legacySouvenirCollections = {
        "set_dust_2", "set_safehouse", "set_lake",
        "set_italy", "set_train", "set_mirage"
    };
    EnsureCollectionLootList("crate_dhw13_promo", legacySouvenirCollections);
    EnsureCollectionLootList("crate_ems14_promo", legacySouvenirCollections);

    EnsureCollectionLootList("giftpkg_2013_winter", {
        "set_kimono", "set_chopshop", "set_cobblestone", "set_canals",
        "set_op10_ct", "set_assault", "set_baggage", "set_op10_t",
        "set_gods_and_monsters", "set_stmarc", "set_norse"
    });

    const KeyValue *revolvingLootListsKey = itemsGame->GetSubkey("revolving_loot_lists");
    if (revolvingLootListsKey)
    {
        ParseRevolvingLootLists(revolvingLootListsKey);
    }

    BuildCollectionRareSpecials();

    // CS2 ports: which (stock gun, kit) the game is handed as the CS2-mesh item.
    ParseCs2MeshIcons(itemsGame->GetSubkey("alternate_icons2"));
    IndexCs2Looks();
    Platform::Print("ItemSchema: %zu CS2-port (gun, kit) pairs are drawn on their CS2-mesh item (9000 + N)\n",
        m_cs2MeshDefs.size());

    // Loaded means BOTH files parsed. A schema without the unusual loot lists
    // has no rare specials at all, which would silently turn every gold into a
    // Covert -- exactly the kind of quiet degradation the host must refuse.
    m_loaded = m_loadError.empty();
}

// items_game "item_sub_position" -> CS:GO loadout position. The weapon
// ranges were read back from equipped_state rows the game itself wrote
// (melee 0, secondary 2-7, smg 8-13, rifle 14-19, heavy 20-25, gloves 41);
// musickit = 54, flair0 = 55 (pins and trophies) and spray0 = 56
// (LoadoutSlotGraffiti). Anything else answers -1 and is left
// to the game, which never asks the GC for those through the Multi message.
int LoadoutSlotFromName(std::string_view name)
{
    struct Range
    {
        std::string_view prefix;
        int base;
        int count;
    };
    static constexpr Range ranges[] = {
        { "secondary", 2, 6 }, { "smg", 8, 6 }, { "rifle", 14, 6 },
        { "heavy", 20, 6 }, { "grenade", 26, 6 }, { "equipment", 32, 6 },
    };
    if (name == "melee")
    {
        return 0;
    }
    if (name == "c4")
    {
        return 1;
    }
    if (name == "clothing_hands")
    {
        return 41;
    }
    // 10 Oct 2026: the music kit and the pin/trophy (flair) slots, so an
    // equip that comes through the Multi message lands in the right slot
    // instead of being skipped as "no known slot". Same loadout positions
    // the single-item equip already uses (music kit 54, flair 55).
    if (name == "musickit")
    {
        return 54;
    }
    if (name == "flair0")
    {
        return 55;
    }
    if (name == "spray0")
    {
        return 56;
    }
    for (const Range &range : ranges)
    {
        if (name.size() == range.prefix.size() + 1 && name.compare(0, range.prefix.size(), range.prefix) == 0)
        {
            const char digit = name.back();
            if (digit >= '0' && digit < '0' + range.count)
            {
                return range.base + (digit - '0');
            }
        }
    }
    return -1;
}

// Reads every item from items_game.txt.
void ItemSchema::ParseItems(const KeyValue *itemsKey, const KeyValue *prefabsKey)
{
    m_itemInfo.reserve(itemsKey->SubkeyCount());

    for (const KeyValue &itemKey : *itemsKey)
    {
        if (itemKey.Name() == "default")
        {
            // ignore this
            continue;
        }

        uint32_t defIndex = FromString<uint32_t>(itemKey.Name());
        auto emplace = m_itemInfo.try_emplace(defIndex, defIndex);

        ParseItemRecursive(emplace.first->second, itemKey, prefabsKey);

        // FIXME: remove, temp slop to make sure we parse correctly
        auto &itemInfo = emplace.first->second;
        if (!itemInfo.m_isCoupon)
        {
            // FIXME: self opening purchases
            if (itemInfo.m_lootListName.size())
            {
                Platform::Print("Non coupon item associated loot list in %s!!!\n", itemInfo.m_name.c_str());
            }

            //assert(!itemInfo.m_lootListName.size());
            assert(!itemInfo.m_willProduceStatTrak);
        }
        else
        {
            assert(itemInfo.m_lootListName.size());
        }
    }

    IndexItemNames();
}

void ItemSchema::IndexItemNames()
{
    m_itemInfoByName.clear();
    m_itemInfoByName.reserve(m_itemInfo.size());
    for (auto &pair : m_itemInfo)
    {
        // emplace keeps the first: the entry the old front-to-back scan hit
        m_itemInfoByName.emplace(pair.second.m_name, &pair.second);
    }
}

// Every build since 6 Nov 2026 (was TEST BUILD ONLY, Inventory::RedeemOperationTest):
// the host rolls the Armory and the Season Pass from loot lists by name.
const ItemInfo *ItemSchema::FindItemInfoByName(std::string_view name) const
{
    const auto it = m_itemInfoByName.find(std::string{ name });
    return it == m_itemInfoByName.end() ? nullptr : it->second;
}

const LootList *ItemSchema::FindLootList(std::string_view name) const
{
    const auto it = m_lootLists.find(std::string{ name });
    return it == m_lootLists.end() ? nullptr : &it->second;
}

void ItemSchema::IndexPaintKitDefIndices()
{
    m_paintKitInfoByDefIndex.clear();
    m_paintKitInfoByDefIndex.reserve(m_paintKitInfo.size());
    for (const auto &pair : m_paintKitInfo)
    {
        // emplace keeps the first: the entry the old front-to-back scan hit
        m_paintKitInfoByDefIndex.emplace(pair.second.m_defIndex, &pair.second);
    }
}

// ideally this would get parsed from the item schema...
static uint32_t ItemQualityFromString(std::string_view name)
{
    const std::pair<std::string_view, uint32_t> qualityNames[] = {
        { "normal", ItemSchema::QualityNormal },
        { "genuine", ItemSchema::QualityGenuine },
        { "vintage", ItemSchema::QualityVintage },
        { "unusual", ItemSchema::QualityUnusual },
        { "unique", ItemSchema::QualityUnique },
        { "community", ItemSchema::QualityCommunity },
        { "developer", ItemSchema::QualityDeveloper },
        { "selfmade", ItemSchema::QualitySelfmade },
        { "customized", ItemSchema::QualityCustomized },
        { "strange", ItemSchema::QualityStrange },
        { "completed", ItemSchema::QualityCompleted },
        { "haunted", ItemSchema::QualityHaunted },
        { "tournament", ItemSchema::QualityTournament },
    };

    for (const auto &pair : qualityNames)
    {
        if (pair.first == name)
        {
            return pair.second;
        }
    }

    assert(false);
    return ItemSchema::QualityUnique; // i guess???
}

// i hate my life
static std::vector<std::string_view> SplitString(std::string_view input, char delimiter)
{
    size_t offset = 0;
    std::vector<std::string_view> result;

    while (true)
    {
        size_t i = input.find(delimiter, offset);
        if (i == std::string_view::npos)
        {
            result.emplace_back(input.substr(offset));
            break;
        }

        result.emplace_back(input.substr(offset, i - offset));
        offset = i + 1;
    }

    return result;
}

// Reads one item and first everything it is based on (its prefabs).
void ItemSchema::ParseItemRecursive(ItemInfo &info, const KeyValue &itemKey, const KeyValue *prefabsKey)
{
    std::string_view prefabString = itemKey.GetString("prefab");
    if (prefabString.size() && prefabsKey)
    {
        // might have multiple specifications in a single statement
        std::vector<std::string_view> prefabNames = SplitString(prefabString, ' ');
        for (std::string_view prefabName : prefabNames)
        {
            if (prefabName == "weapon_case_key")
            {
                info.m_isCaseKey = true;
            }

            const KeyValue *prefabKey = prefabsKey->GetSubkey(prefabName);
            if (prefabKey)
            {
                ParseItemRecursive(info, *prefabKey, prefabsKey);
            }
            else
            {
                // not available to us mortals...
                Platform::Print("No such prefab '%s'\n", std::string{ prefabName }.c_str());
            }
        }
    }

    std::string_view name = itemKey.GetString("name");
    if (name.size())
    {
        info.m_name = name;
    }

    // 21 Oct 2026: what the client needs to make a gun's placed sticker
    // models ahead of time (ItemInfo::m_viewModel). The item's own entries
    // win over its prefabs', slot by slot, as the game merges them.
    std::string_view viewModel = itemKey.GetString("model_player");
    if (viewModel.size())
    {
        info.m_viewModel = viewModel;
    }
    if (const KeyValue *stickers = itemKey.GetSubkey("stickers"))
    {
        for (const KeyValue &slotKey : *stickers)
        {
            const std::string_view slotName = slotKey.Name();
            uint32_t slot = 0;
            const std::from_chars_result parsed = std::from_chars(slotName.data(), slotName.data() + slotName.size(), slot);
            const std::string_view geometry = slotKey.GetString("viewmodel_geometry");
            if (parsed.ec == std::errc{} && slot < 10 && geometry.size())
            {
                info.m_stickerGeometry[slot] = geometry;
            }
        }
    }

    // C2: loadout position and teams. Parsed at every level of the prefab
    // chain like everything else here; the innermost (the item's own) wins.
    std::string_view subPosition = itemKey.GetString("item_sub_position");
    if (subPosition.size())
    {
        const int slot = LoadoutSlotFromName(subPosition);
        if (slot >= 0)
        {
            info.m_loadoutSlot = slot;
        }
    }
    if (const KeyValue *usedBy = itemKey.GetSubkey("used_by_classes"))
    {
        info.m_usedByTerrorists = info.m_usedByTerrorists || usedBy->GetNumber<int>("terrorists", 0) != 0;
        info.m_usedByCounterTerrorists = info.m_usedByCounterTerrorists || usedBy->GetNumber<int>("counter-terrorists", 0) != 0;
    }

    std::string_view quality = itemKey.GetString("item_quality");
    if (quality.size())
    {
        info.m_quality = ItemQualityFromString(quality);
    }

    std::string_view rarity = itemKey.GetString("item_rarity");
    if (rarity.size())
    {
        info.m_rarity = ItemRarityFromString(rarity);
    }

    uint32_t minLevel = itemKey.GetNumber<uint32_t>("min_ilevel", 0);
    uint32_t maxLevel = itemKey.GetNumber<uint32_t>("max_ilevel", 0);
    if (minLevel && maxLevel)
    {
        assert(minLevel == maxLevel);
        info.m_level = minLevel;
    }

    std::string_view itemType = itemKey.GetString("item_type");
    if (itemType.size())
    {
        info.m_isCoupon = (itemType == "coupon");
    }

    std::string_view lootListName = itemKey.GetString("loot_list_name");
    if (lootListName.size())
    {
        info.m_lootListName = lootListName;
    }

    info.m_willProduceStatTrak = itemKey.GetNumber("will_produce_stattrak", false);

    const KeyValue *attributes = itemKey.GetSubkey("attributes");
    if (attributes)
    {
        const KeyValue *supplyCrateSeries = attributes->GetSubkey("set supply crate series");
        if (supplyCrateSeries)
        {
            info.m_supplyCrateSeries = supplyCrateSeries->GetNumber<uint32_t>("value");
        }

        // souvenir packages carry the tournament event id that gets attached to the unboxed item
        const KeyValue *tournamentEventId = attributes->GetSubkey("tournament event id");
        if (tournamentEventId)
        {
            info.m_tournamentEventId = tournamentEventId->GetNumber<uint32_t>("value");
        }
    }
}

void ItemSchema::ParseAttributes(const KeyValue *attributesKey)
{
    m_attributeInfo.reserve(attributesKey->SubkeyCount());

    for (const KeyValue &attributeKey : *attributesKey)
    {
        uint32_t defIndex = FromString<uint32_t>(attributeKey.Name());
        assert(defIndex);
        m_attributeInfo.try_emplace(defIndex, attributeKey);
    }
}

// Reads every sticker, and groups tournament stickers by event.
void ItemSchema::ParseStickerKits(const KeyValue *stickerKitsKey)
{
    m_stickerKitInfo.reserve(stickerKitsKey->SubkeyCount());

    for (const KeyValue &stickerKitKey : *stickerKitsKey)
    {
        std::string_view name = stickerKitKey.GetString("name");

        auto emplace = m_stickerKitInfo.emplace(std::piecewise_construct,
            std::forward_as_tuple(name),
            std::forward_as_tuple(stickerKitKey));

        // index tournament stickers by event so we can apply them to souvenir items
        const StickerKitInfo &info = emplace.first->second;
        // ...and every kit by def index, for the rarity heal on a loose sticker
        // (node-based map: the pointer survives rehashing)
        m_stickerKitInfoByDefIndex.emplace(info.m_defIndex, &info);
        if (!info.m_tournamentEventId)
        {
            continue;
        }

        // skip player autograph/signature stickers -- souvenirs use team logos and
        // the event logo, never individual player signatures
        if (info.m_tournamentPlayerId)
        {
            continue;
        }

        // group by team logo vs event logo, and by finish (gold preferred, then foil)
        TournamentStickerSet &set = m_tournamentStickerKits[info.m_tournamentEventId];
        TournamentStickerPool &pool = info.m_tournamentTeamId
            ? set.teams[info.m_tournamentTeamId]
            : set.logos;
        if (info.m_isGold)
        {
            pool.gold.push_back(info.m_defIndex);
        }
        else if (info.m_isFoil)
        {
            pool.foil.push_back(info.m_defIndex);
        }
        else
        {
            pool.other.push_back(info.m_defIndex);
        }
    }
}

void ItemSchema::ParsePaintKits(const KeyValue *paintKitsKey)
{
    m_paintKitInfo.reserve(paintKitsKey->SubkeyCount());

    for (const KeyValue &paintKitKey : *paintKitsKey)
    {
        std::string_view name = paintKitKey.GetString("name");

        m_paintKitInfo.emplace(std::piecewise_construct,
            std::forward_as_tuple(name),
            std::forward_as_tuple(paintKitKey));
    }

    IndexPaintKitDefIndices();
}

// Reads the skin collections.
void ItemSchema::ParseItemSets(const KeyValue *itemSetsKey)
{
    m_itemSets.reserve(itemSetsKey->SubkeyCount());

    for (const KeyValue &itemSetKey : *itemSetsKey)
    {
        ItemSet itemSet;
        itemSet.name = std::string{ itemSetKey.GetString("name", itemSetKey.Name()) };
        itemSet.isCollection = itemSetKey.GetNumber("is_collection", false);

        const KeyValue *itemsKey = itemSetKey.GetSubkey("items");
        if (itemsKey)
        {
            itemSet.items.reserve(itemsKey->SubkeyCount());
            for (const KeyValue &itemKey : *itemsKey)
            {
                LootListItem item;
                if (ParseLootListItem(item, itemKey.Name()))
                {
                    itemSet.items.push_back(item);
                }
            }
        }

        m_itemSets.emplace(std::piecewise_construct,
            std::forward_as_tuple(itemSetKey.Name()),
            std::forward_as_tuple(std::move(itemSet)));
    }
}

void ItemSchema::ParsePaintKitRarities(const KeyValue *raritiesKey)
{
    for (const KeyValue &key : *raritiesKey)
    {
        PaintKitInfo *paintKitInfo = PaintKitInfoByName(key.Name());        if (!paintKitInfo)
        {
            //assert(false);
            //Platform::Print("No such paint kit '%s'!!!\n", std::string{ key.Name() }.c_str());
            continue;
        }

        assert(paintKitInfo->m_rarity == RarityCommon);
        paintKitInfo->m_rarity = ItemRarityFromString(key.String());
    }
}

void ItemSchema::ParseMusicDefinitions(const KeyValue *musicDefinitionsKey)
{
    m_musicDefinitionInfo.reserve(musicDefinitionsKey->SubkeyCount());

    for (const KeyValue &musicDefinitionKey : *musicDefinitionsKey)
    {
        std::string_view name = musicDefinitionKey.GetString("name");

        m_musicDefinitionInfo.emplace(std::piecewise_construct,
            std::forward_as_tuple(name),
            std::forward_as_tuple(musicDefinitionKey));
    }
}

ItemInfo *ItemSchema::ItemInfoByName(std::string_view name)
{
    auto it = m_itemInfoByName.find(std::string{ name });
    if (it != m_itemInfoByName.end())
    {
        return it->second;
    }

    assert(false);
    return nullptr;
}

const ItemInfo *ItemSchema::ItemInfoByDefIndex(uint32_t defIndex) const
{
    auto it = m_itemInfo.find(defIndex);
    if (it == m_itemInfo.end())
    {
        return nullptr;
    }

    return &it->second;
}

bool ItemSchema::IsCaseKey(uint32_t defIndex) const
{
    const ItemInfo *info = ItemInfoByDefIndex(defIndex);
    return info && info->m_isCaseKey;
}

StickerKitInfo *ItemSchema::StickerKitInfoByName(std::string_view name)
{
    auto it = m_stickerKitInfo.find(std::string{ name });
    if (it == m_stickerKitInfo.end())
    {
        assert(false);
        return nullptr;
    }

    return &it->second;
}

PaintKitInfo *ItemSchema::PaintKitInfoByName(std::string_view name)
{
    auto it = m_paintKitInfo.find(std::string{ name });
    if (it == m_paintKitInfo.end())
    {
        //assert(false);
        return nullptr;
    }

    return &it->second;
}

const PaintKitInfo *ItemSchema::PaintKitInfoByDefIndex(uint32_t defIndex) const
{
    auto it = m_paintKitInfoByDefIndex.find(defIndex);
    return it != m_paintKitInfoByDefIndex.end() ? it->second : nullptr;
}

const StickerKitInfo *ItemSchema::StickerKitInfoByDefIndex(uint32_t defIndex) const
{
    // Indexed in ParseStickerKits: NormalizePaintedItem asks for every sticker
    // on every file read, and ten thousand kits are too many to scan per item.
    auto it = m_stickerKitInfoByDefIndex.find(defIndex);
    return it != m_stickerKitInfoByDefIndex.end() ? it->second : nullptr;
}

MusicDefinitionInfo *ItemSchema::MusicDefinitionInfoByName(std::string_view name)
{
    auto it = m_musicDefinitionInfo.find(std::string{ name });
    if (it == m_musicDefinitionInfo.end())
    {
        assert(false);
        return nullptr;
    }

    return &it->second;
}
