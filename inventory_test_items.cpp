// TEST BUILD ONLY (build-game-cs2test.bat): CS2 items listed in a file, and the operation shop and pass
// without the launcher or host. Empty in every build players get.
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

#ifdef CSGC_CS2_TEST_ITEMS
// TEST BUILD ONLY (build-game-cs2test.bat, 26 Oct 2026). Adds the CS2 ports
// to the inventory as items of their own -- a CS2-mesh weapon def and/or a CS2
// paint kit from items_game_cs2.txt -- so the real items (9007, 9009, 9061,
// kit 1410...) can be tried before the host mints them. Nothing is taken from
// or copied off the player's own items. The items live for the session only
// and are never written to inventory.txt, so the launcher and host never see
// them. Never in a build players get. One line per item (# = comment), read
// once at start:
//   <def> <paint kit> [float] [seed]      float 0.05 and seed 1 if left out
//   9061 1451 0.02 7                      (a USP-S | Spiral Glitch)
namespace
{
struct Cs2TestLine
{
    uint32_t def = 0, kit = 0, seed = 1;
    float wear = 0.05f;
};

const std::vector<Cs2TestLine> &Cs2TestLines()
{
    static const std::vector<Cs2TestLine> lines = [] {
        std::vector<Cs2TestLine> result;
        FILE *file = fopen("csgo_gc/cs2_test_items.txt", "r");
        if (!file)
        {
            Platform::Print("cs2 items: TEST BUILD - no csgo_gc/cs2_test_items.txt, no CS2 port items added\n");
            return result;
        }
        char text[256];
        while (fgets(text, sizeof(text), file))
        {
            if (char *comment = strchr(text, '#'))
            {
                *comment = '\0';
            }
            Cs2TestLine line;
            if (sscanf(text, "%u %u %f %u", &line.def, &line.kit, &line.wear, &line.seed) >= 2 && line.def)
            {
                result.push_back(line);
            }
        }
        fclose(file);
        Platform::Print("cs2 items: TEST BUILD - %d item(s) in csgo_gc/cs2_test_items.txt\n",
            static_cast<int>(result.size()));
        return result;
    }();
    return lines;
}
} // namespace

void Inventory::AddCs2TestItems()
{
    if (!m_cs2TestItems.empty())
    {
        return; // once a session
    }
    for (const Cs2TestLine &line : Cs2TestLines())
    {
        if (!m_itemSchema.ItemInfoByDefIndex(line.def))
        {
            Platform::Print("cs2 items: TEST BUILD - def %u is not in the schema, not added\n", line.def);
            continue;
        }
        CSOEconItem &item = CreateItem(line.def, ItemOriginPurchased, UnacknowledgedInvalid);
        const uint64_t itemId = item.id();
        if (line.kit)
        {
            SetItemAttributeFloat(item, ItemSchema::AttributeTexturePrefab, static_cast<float>(line.kit));
            SetItemAttributeFloat(item, ItemSchema::AttributeTextureSeed, static_cast<float>(line.seed));
            SetItemAttributeFloat(item, ItemSchema::AttributeTextureWear, line.wear);
            NormalizePaintedItem(item);
        }
        m_cs2TestItems.insert(itemId);
        RememberAcquired(itemId, static_cast<int64_t>(time(nullptr)));
        Platform::Print("cs2 items: TEST BUILD - added item %u: def %u, kit %u, float %.4f, seed %u (session only)\n",
            HighItemId(itemId), line.def, line.kit, line.wear, line.seed);
    }
}
#endif

#ifdef CSGC_CS2_TEST_ITEMS
// TEST BUILD ONLY (build-game-cs2test.bat, 3 Nov 2026): the custom operation
// without the launcher or host. NEVER in a build players get.
//
// csgo_gc/operation_test.txt holds a cs_operation block like inventory.txt's
// (client_operation.h) and overrides it while it exists. It is read at start
// and again whenever the file's time changes, so an edit reaches the page
// within half a second (TakeOperationChange, every refresh tick).
//
// RedeemOperationTest answers the shop page's ClientRedeemMissionReward
// (9209) by itself: it checks the request against the season's
// operational_point_redeemable entries in items_game_cs2.txt, takes the
// stars off the test balance (in memory: a restart, or an edit of the file,
// puts the file's balance back), rolls one item of the entry's loot list
// the way the host's unbox does (CaseOpening: a rarity by the one weight
// table, then uniform within it; 4 Nov 2026 -- a collection's list mixes
// rarities, a tier's has one) and makes it a session-only item the way
// AddCs2TestItems does -- never
// written to inventory.txt, so the launcher and the host never see it. It
// is the one roll outside the host, and exists only because this build is
// never a player's; the shipping redeem (stage 2) asks the host.
namespace
{
constexpr const char *OperationTestFilePath = "csgo_gc/operation_test.txt";
// Where the client's season comes from: cs2_items.cpp puts each season this
// file defines in place of the game's own, whole (see its MergeInto).
constexpr const char *OperationTestSchemaPath = "csgo/scripts/items/items_game_cs2.txt";
// ... or, since the CS2 ports were folded into items_game.txt (6 Nov 2026,
// cs2_hd_models/pipeline/build_items_cs2.py fold()), items_game.txt itself:
// the season is replaced there whole, and items_game_cs2.txt is an empty stub.
constexpr const char *OperationTestFoldedPath = "csgo/scripts/items/items_game.txt";

// The file the test season is read from: items_game_cs2.txt while it carries
// a "seasonaloperations" block, else items_game.txt. pathOut names it.
std::string LoadOperationTestSchema(const char *&pathOut)
{
    std::string text = LoadFile(OperationTestSchemaPath);
    if (text.find("seasonaloperations") != std::string::npos)
    {
        pathOut = OperationTestSchemaPath;
        return text;
    }
    pathOut = OperationTestFoldedPath;
    return LoadFile(OperationTestFoldedPath);
}

// A KeyValues tree that KEEPS repeated keys. The GC's KeyValue merges a
// repeated key into the first, which folds all of a season's
// operational_point_redeemable entries into one; the season is read with
// this instead.
struct TestKv
{
    std::string name;
    std::string value;
    std::vector<TestKv> children;
    bool block = false;
};

bool TestKvSpace(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f';
}

// 0 at the end, '{' or '}', 'q' for a quoted string and 'b' for a bare one
// (the string in `text`).
char TestKvToken(const char *&p, const char *end, std::string &text)
{
    for (;;)
    {
        while (p < end && TestKvSpace(*p))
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
            p++; // the closing quote
        }
        return 'q';
    }
    while (p < end && !TestKvSpace(*p) && *p != '{' && *p != '}' && *p != '"')
    {
        text += *p++;
    }
    return 'b';
}

// Steps over a bare "[$WIN32]"-style condition after a value or a block.
void TestKvSkipCondition(const char *&p, const char *end)
{
    const char *start = p;
    std::string text;
    if (TestKvToken(p, end, text) != 'b' || text.empty() || text[0] != '[')
    {
        p = start;
    }
}

bool TestKvParse(const char *&p, const char *end, std::vector<TestKv> &out, int depth)
{
    std::string text;
    for (;;)
    {
        const char kind = TestKvToken(p, end, text);
        if (kind == 0)
        {
            return depth == 0; // the end of the text inside a block: cut short
        }
        if (kind == '}')
        {
            return depth > 0;
        }
        if (kind != 'q' && kind != 'b')
        {
            return false;
        }
        TestKv &node = out.emplace_back();
        node.name = text;
        const char next = TestKvToken(p, end, text);
        if (next == 'q' || next == 'b')
        {
            node.value = text;
        }
        else if (next == '{')
        {
            node.block = true;
            if (!TestKvParse(p, end, node.children, depth + 1))
            {
                return false;
            }
        }
        else
        {
            return false;
        }
        TestKvSkipCondition(p, end);
    }
}

// KeyValues names compare without case.
bool TestKvSameName(std::string_view a, std::string_view b)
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

// The first key of that name, as KeyValues::FindKey answers.
const TestKv *TestKvFind(const TestKv &block, std::string_view name)
{
    for (const TestKv &child : block.children)
    {
        if (TestKvSameName(child.name, name))
        {
            return &child;
        }
    }
    return nullptr;
}

// client.dll's V_atoi (0x996470), which KeyValues::GetInt uses on a string:
// an optional sign, then "0x" and hex digits or decimal digits, up to the
// first other character.
int32_t TestValveAtoi(std::string_view text)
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
// its item_name exactly as written (0x6EDBD4 -> 0x9A0020: the standard
// reflected table, started at 0xFFFFFFFF, inverted at the end; checked
// against the table in client.dll, 3 Nov 2026). The client sends it in
// ClientRedeemMissionReward.redeem_id.
uint32_t TestCrc32(std::string_view text)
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

struct OperationTestEntry
{
    uint32_t redeemId = 0;
    uint32_t points = 0;
    std::string itemName;
};

// The season's operational_point_redeemable entries as client.dll reads them
// (0x6EC400): an entry's redeem id is its "redeem_id" as a number (GetInt,
// so "123", not "R123"), or, when that is 0, the CRC-32 of its "item_name";
// its cost is "points". Only items_game_cs2.txt is read: a season there
// replaces the game's own whole, and the last block for a season is the one
// the client keeps.
bool ReadOperationTestEntries(uint32_t season, std::vector<OperationTestEntry> &entries, std::string &reasonOut)
{
    const char *schemaPath = OperationTestSchemaPath;
    const std::string text = LoadOperationTestSchema(schemaPath);
    if (text.empty())
    {
        reasonOut = std::string("there is no ") + schemaPath;
        return false;
    }
    const char *p = text.data();
    const char *const end = text.data() + text.size();
    if (end - p >= 3 && memcmp(p, "\xEF\xBB\xBF", 3) == 0)
    {
        p += 3; // a UTF-8 BOM
    }
    std::vector<TestKv> root;
    if (!TestKvParse(p, end, root, 0))
    {
        reasonOut = std::string(schemaPath) + " did not parse";
        return false;
    }

    bool found = false;
    for (const TestKv &top : root)
    {
        for (const TestKv &block : top.children)
        {
            if (!block.block || !TestKvSameName(block.name, "seasonaloperations"))
            {
                continue;
            }
            for (const TestKv &seasonKey : block.children)
            {
                const int32_t index = TestValveAtoi(seasonKey.name); // the client: atoi(name)
                if (!seasonKey.block || index <= 0 || static_cast<uint32_t>(index) != season)
                {
                    continue;
                }
                found = true;
                entries.clear(); // a later block for the season wins
                for (const TestKv &entryKey : seasonKey.children)
                {
                    if (!entryKey.block || !TestKvSameName(entryKey.name, "operational_point_redeemable"))
                    {
                        continue;
                    }
                    OperationTestEntry entry;
                    if (const TestKv *itemName = TestKvFind(entryKey, "item_name"))
                    {
                        entry.itemName = itemName->value;
                    }
                    if (const TestKv *points = TestKvFind(entryKey, "points"))
                    {
                        entry.points = static_cast<uint32_t>(TestValveAtoi(points->value));
                    }
                    if (const TestKv *redeemId = TestKvFind(entryKey, "redeem_id"))
                    {
                        entry.redeemId = static_cast<uint32_t>(TestValveAtoi(redeemId->value));
                    }
                    if (!entry.redeemId && !entry.itemName.empty())
                    {
                        entry.redeemId = TestCrc32(entry.itemName);
                    }
                    entries.push_back(std::move(entry));
                }
            }
        }
    }
    if (!found)
    {
        reasonOut = std::string(schemaPath) + " has no \"seasonaloperations\" block for season " +
            std::to_string(season);
        return false;
    }
    return true;
}

// Every item a loot list can give, through its sub-lists.
void CollectOperationTestLoot(const LootList &list, std::unordered_set<const LootList *> &visited,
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
        CollectOperationTestLoot(*subList, visited, out);
    }
}

// Gloves carry the star (quality 3), as every glove in inventory.txt does;
// guns are unique (4).
bool IsOperationTestGlove(const ItemInfo &info)
{
    return info.m_name.find("gloves") != std::string::npos || info.m_name.find("handwraps") != std::string::npos;
}

// ---- the Battle Pass (TEST BUILD, 4 Nov 2026; Inventory::TakePassDropsTest)

// The track's drop names (make_operation.py PASS): a case is its own def
// name; the rest are display items (defs 9906-9909, 9946-9947, 9954-9959),
// never given as such.
constexpr const char *PassStarsPrefix = "cs2ports_pass_stars_";      // + N: N Stars to spend
constexpr const char *PassCollectionName = "cs2ports_pass_collection"; // one roll of a random collection
constexpr const char *PassCollectionPrefix = "selfopeningitem_cs2ports_col_";
// 6 Nov 2026 (the owner: "level 50 should be a pink collection drop and levell 100
// should be a red drop / the cases should be better and more expensive ones in
// multiples of 5"):
constexpr const char *PassCollectionRarityPrefix = "cs2ports_pass_collection_"; // + rarity name: a skin of that
                                                                                 // rarity from a random collection
constexpr const char *PassCasesPrefix = "cs2ports_pass_cases_"; // + N + "_" + a case's def name: N of that case

// A rarity's schema name as ItemSchema's number (0: not one).
uint32_t OperationTestRarity(std::string_view name)
{
    const std::pair<std::string_view, uint32_t> names[] = { { "common", ItemSchema::RarityCommon },
        { "uncommon", ItemSchema::RarityUncommon }, { "rare", ItemSchema::RarityRare },
        { "mythical", ItemSchema::RarityMythical }, { "legendary", ItemSchema::RarityLegendary },
        { "ancient", ItemSchema::RarityAncient } };
    for (const auto &[text, rarity] : names)
    {
        if (text == name)
        {
            return rarity;
        }
    }
    return 0;
}

// A whole number from the test block, 0 when absent or not a number.
uint32_t OperationTestNumber(const KeyValue &block, std::string_view key)
{
    const std::string_view text = block.GetString(key);
    uint32_t value = 0;
    if (text.empty() || std::from_chars(text.data(), text.data() + text.size(), value).ec != std::errc{})
    {
        return 0;
    }
    return value;
}

// The season's track as client.dll reads it (MissionsAPI
// GetSeasonalOperationTrackRewardsCount / ...TrackRewardSchema): its
// quest_reward rows in order, one per Star; a row's "item_name", or empty for
// a gap ("none"). Only items_game_cs2.txt, the last block for the season
// winning, as ReadOperationTestEntries reads the shop.
bool ReadOperationTestPass(uint32_t season, std::vector<std::string> &rows, std::string &reasonOut)
{
    const char *schemaPath = OperationTestSchemaPath;
    const std::string text = LoadOperationTestSchema(schemaPath);
    if (text.empty())
    {
        reasonOut = std::string("there is no ") + schemaPath;
        return false;
    }
    const char *p = text.data();
    const char *const end = text.data() + text.size();
    if (end - p >= 3 && memcmp(p, "\xEF\xBB\xBF", 3) == 0)
    {
        p += 3; // a UTF-8 BOM
    }
    std::vector<TestKv> root;
    if (!TestKvParse(p, end, root, 0))
    {
        reasonOut = std::string(schemaPath) + " did not parse";
        return false;
    }
    bool found = false;
    for (const TestKv &top : root)
    {
        for (const TestKv &block : top.children)
        {
            if (!block.block || !TestKvSameName(block.name, "seasonaloperations"))
            {
                continue;
            }
            for (const TestKv &seasonKey : block.children)
            {
                const int32_t index = TestValveAtoi(seasonKey.name);
                if (!seasonKey.block || index <= 0 || static_cast<uint32_t>(index) != season)
                {
                    continue;
                }
                found = true;
                rows.clear(); // a later block for the season wins
                for (const TestKv &rowKey : seasonKey.children)
                {
                    if (!rowKey.block || !TestKvSameName(rowKey.name, "quest_reward"))
                    {
                        continue;
                    }
                    const TestKv *itemName = TestKvFind(rowKey, "item_name");
                    rows.push_back(itemName ? itemName->value : std::string());
                }
            }
        }
    }
    if (!found || rows.empty())
    {
        reasonOut = std::string(schemaPath) + " has no track (quest_reward rows) for season " +
            std::to_string(season);
        return false;
    }
    return true;
}

// Writes "claimed" into operation_test.txt: the line replaced where it is,
// else added before the block's closing brace. The rest of the file is kept.
bool WriteOperationTestClaimed(uint32_t claimed, std::string &reasonOut)
{
    std::string text = LoadFile(OperationTestFilePath);
    if (text.empty())
    {
        reasonOut = std::string(OperationTestFilePath) + " could not be read";
        return false;
    }
    const std::string eol = text.find("\r\n") != std::string::npos ? "\r\n" : "\n";
    const std::string line = "\t\"claimed\"\t\t\"" + std::to_string(claimed) + "\"";
    std::string out;
    bool done = false;
    size_t pos = 0;
    while (pos < text.size())
    {
        size_t next = text.find('\n', pos);
        next = next == std::string::npos ? text.size() : next + 1;
        std::string_view current(text.data() + pos, next - pos);
        size_t first = current.find_first_not_of(" \t");
        const std::string_view body = first == std::string_view::npos ? std::string_view() : current.substr(first);
        if (!done && body.rfind("\"claimed\"", 0) == 0)
        {
            out += line + eol;
            done = true;
        }
        else
        {
            out.append(current.data(), current.size());
        }
        pos = next;
    }
    if (!done)
    {
        const size_t brace = out.rfind('}');
        if (brace == std::string::npos)
        {
            reasonOut = std::string(OperationTestFilePath) + " has no closing brace";
            return false;
        }
        out.insert(brace, line + eol);
    }
    std::ofstream file(OperationTestFilePath, std::ios::binary | std::ios::trunc);
    if (!file || !file.write(out.data(), static_cast<std::streamsize>(out.size())))
    {
        reasonOut = std::string(OperationTestFilePath) + " could not be written";
        return false;
    }
    return true;
}
} // namespace

bool Inventory::ReadOperationTest()
{
    std::error_code ec;
    const auto time = std::filesystem::last_write_time(OperationTestFilePath, ec);
    const int64_t stamp = ec ? 0 : static_cast<int64_t>(time.time_since_epoch().count());
    if (stamp == m_operationTestStamp)
    {
        return false; // unchanged (or still absent)
    }
    m_operationTestStamp = stamp;

    if (!stamp)
    {
        if (!m_operationTestPresent)
        {
            return false;
        }
        m_operationTestPresent = false;
        Platform::Print("operation: TEST BUILD - csgo_gc/operation_test.txt is gone; inventory.txt's block is used again\n");
        return true;
    }

    KeyValue testKey{ "operation_test" };
    if (!testKey.ParseFromFile(OperationTestFilePath))
    {
        Platform::Print("operation: TEST BUILD - csgo_gc/operation_test.txt did not parse; what was in effect stays (save it again to retry)\n");
        return false;
    }
    const KeyValue *block = testKey.GetSubkey("cs_operation");
    if (!block)
    {
        Platform::Print("operation: TEST BUILD - csgo_gc/operation_test.txt has no \"cs_operation\" block; ignored\n");
        const bool wasPresent = m_operationTestPresent;
        m_operationTestPresent = false;
        return wasPresent;
    }
    m_operationTest = ClientOperation::FromBlock(block, "csgo_gc/operation_test.txt");
    m_operationTestPresent = true;
    m_operationTestClaimed = OperationTestNumber(*block, "claimed"); // the Battle Pass (TakePassDropsTest)
    Platform::Print("operation: TEST BUILD - csgo_gc/operation_test.txt read: season %u, balance %u, earned %u, premium %d, "
                    "Battle Pass claimed %u (overrides inventory.txt; stars spent are not saved)\n",
        m_operationTest.season, m_operationTest.balance, m_operationTest.earned, m_operationTest.premium ? 1 : 0,
        m_operationTestClaimed);
    return true;
}

bool Inventory::RedeemOperationTest(const CMsgGCCstrike15_v2_ClientRedeemMissionReward &request,
    CMsgSOSingleObject &create,
    CMsgGCItemCustomizationNotification &notification,
    std::string &reasonOut)
{
    Platform::Print("operation: TEST BUILD - redeem asked: season %u, redeem id %u, cost %u (the page's balance %u)\n",
        request.campaign_id(), request.redeem_id(), request.expected_cost(), request.redeemable_balance());

    if (m_operationFromFile.host)
    {
        reasonOut = "the Season Pass is the host's (inventory.txt says host 1), so the host answers redeems";
        return false;
    }
    if (!m_operationTestPresent || !m_operation.On())
    {
        reasonOut = "no operation is on from csgo_gc/operation_test.txt (a test build spends only that file's stars)";
        return false;
    }
    if (request.campaign_id() != m_operation.season)
    {
        reasonOut = "the page asked for season " + std::to_string(request.campaign_id()) + ", the operation is season " +
            std::to_string(m_operation.season);
        return false;
    }

    std::vector<OperationTestEntry> entries;
    if (!ReadOperationTestEntries(m_operation.season, entries, reasonOut))
    {
        return false;
    }
    const OperationTestEntry *entry = nullptr;
    for (const OperationTestEntry &candidate : entries)
    {
        if (candidate.redeemId != 0 && candidate.redeemId == request.redeem_id())
        {
            entry = &candidate;
            break;
        }
    }
    if (!entry)
    {
        reasonOut = "no reward with redeem id " + std::to_string(request.redeem_id()) + " in season " +
            std::to_string(m_operation.season) + " of items_game_cs2.txt (" + std::to_string(entries.size()) +
            " reward(s) there)";
        return false;
    }
    if (request.expected_cost() != entry->points)
    {
        reasonOut = "the page offered " + std::to_string(request.expected_cost()) + " star(s) for " + entry->itemName +
            ", which costs " + std::to_string(entry->points);
        return false;
    }
    if (m_operationTest.balance < entry->points)
    {
        reasonOut = "not enough stars: " + entry->itemName + " costs " + std::to_string(entry->points) +
            ", the test balance is " + std::to_string(m_operationTest.balance);
        return false;
    }
    if (request.redeemable_balance() != m_operationTest.balance)
    {
        Platform::Print("operation: TEST BUILD - the page's balance is %u, the GC's %u; going by the GC's\n",
            request.redeemable_balance(), m_operationTest.balance);
    }

    const ItemInfo *tier = m_itemSchema.FindItemInfoByName(entry->itemName);
    if (!tier || tier->m_lootListName.empty())
    {
        reasonOut = "\"" + entry->itemName + "\" is not an item with a loot list in the GC's schema";
        return false;
    }
    const LootList *lootList = m_itemSchema.FindLootList(tier->m_lootListName);
    if (!lootList)
    {
        reasonOut = "loot list \"" + tier->m_lootListName + "\" is not in the GC's schema";
        return false;
    }
    std::vector<const LootListItem *> pool;
    std::unordered_set<const LootList *> visited;
    CollectOperationTestLoot(*lootList, visited, pool);
    if (pool.empty())
    {
        reasonOut = "loot list \"" + tier->m_lootListName + "\" gives nothing";
        return false;
    }
    // The pool by the rarity the roll buckets by (CaseRarity: the shown
    // rarity, the item's grade - 1 + the kit's, or 99 for an unusual), for
    // the log.
    std::map<uint32_t, size_t> poolByRarity;
    for (const LootListItem *candidate : pool)
    {
        poolByRarity[candidate->CaseRarity()]++;
    }
    std::string poolText;
    for (const auto &[rarity, count] : poolByRarity)
    {
        poolText += (poolText.empty() ? "" : " ") + std::to_string(rarity) + ":" + std::to_string(count);
    }

    // A local generator: Inventory has none, and this build is never a player's.
    // The pick is the host unbox's own (CaseOpening, the one weight table in
    // config.cpp, never the admin profile in this DLL): a rarity weighted
    // among those the list holds, then one item of it uniformly. A list of one
    // rarity (the tiers) is uniform over the list, as before.
    Random random;
    CaseOpening caseOpening{ m_itemSchema, random };
    const LootListItem *picked = caseOpening.SelectFromLootList(*lootList);
    if (!picked || !picked->itemInfo)
    {
        reasonOut = "loot list \"" + tier->m_lootListName + "\" rolled nothing";
        return false;
    }
    const LootListItem &pick = *picked;
    const uint32_t pickRarity = pick.CaseRarity();

    // Seed 0-1000 and a float uniform over the kit's wear_remap_min..max
    // (CreateItemFromLootListItem); found in a crate, like an unbox.
    // StatTrak only from a StatTrak list (6 Nov 2026): the Armory's StatTrak
    // music kits (cs2ports_mkst_*) are "will_produce_stattrak" lists, as
    // Valve's StatTrak music kit capsules are -- the kit comes out strange
    // with its kill eater at 0, score type 1 (MVPs), exactly as from one.
    const bool statTrak = lootList->willProduceStatTrak;
    CSOEconItem temp;
    if (!m_itemSchema.CreateItemFromLootListItem(random, pick, statTrak, ItemOriginCrate,
            UnacknowledgedFoundInCrate, temp))
    {
        reasonOut = "def " + std::to_string(pick.itemInfo->m_defIndex) + " could not be made";
        return false;
    }
    // Gloves and knives (the gold tier holds the Doppler (CS2) knives too, 4 Nov 2026) are unusual (the star);
    // a knife def is unusual in the schema, a glove def is not, so gloves go by name. A StatTrak item keeps the
    // strange quality it was made with.
    if (!statTrak)
    {
        temp.set_quality((IsOperationTestGlove(*pick.itemInfo) || pick.quality == ItemSchema::QualityUnusual)
                ? ItemSchema::QualityUnusual : ItemSchema::QualityUnique);
    }

    CSOEconItem &item = CreateItem(temp);
    NormalizePaintedItem(item);
    const uint64_t itemId = item.id();
    m_cs2TestItems.insert(itemId); // session only: WriteToFile leaves it out
    RememberAcquired(itemId, static_cast<int64_t>(time(nullptr)));

    uint32_t kit = 0, seed = 0;
    float wear = 0.0f;
    for (const CSOEconItemAttribute &attribute : item.attribute())
    {
        switch (attribute.def_index())
        {
        case ItemSchema::AttributeTexturePrefab:
            kit = m_itemSchema.AttributeUint32(&attribute);
            break;
        case ItemSchema::AttributeTextureSeed:
            seed = m_itemSchema.AttributeUint32(&attribute);
            break;
        case ItemSchema::AttributeTextureWear:
            wear = m_itemSchema.AttributeFloat(&attribute);
            break;
        }
    }

    const uint32_t balanceBefore = m_operationTest.balance;
    m_operationTest.balance -= entry->points;
    SettleOperation();

    ToSingleObject(create, item);
    notification.add_item_id(itemId);
    notification.set_request(k_EGCItemCustomizationNotification_ClientRedeemMissionReward);

    Platform::Print("operation: TEST BUILD - redeemed %s (redeem id %u) for %u star(s): item %u = def %u %s%s, kit %u, "
                    "float %.6f, seed %u, quality %u, rarity %u; rolled rarity %u (1 of %zu there; pool by rarity %s, "
                    "%zu in all); balance %u -> %u (session only)\n",
        entry->itemName.c_str(), entry->redeemId, entry->points, HighItemId(itemId), item.def_index(),
        pick.itemInfo->m_name.c_str(), statTrak ? " (StatTrak)" : "", kit, wear, seed, item.quality(), item.rarity(), pickRarity,
        poolByRarity[pickRarity], poolText.c_str(), pool.size(), balanceBefore, m_operationTest.balance);
    DumpItem("operation-test", item);
    return true;
}

// TEST BUILD ONLY: one roll of a selfopeningitem's loot list exactly as
// RedeemOperationTest rolls a shop reward (CaseOpening, then
// CreateItemFromLootListItem, the star for gloves and knives), made a
// session-only item. nullptr, and reasonOut, when it cannot.
CSOEconItem *Inventory::MintOperationTestRoll(const std::string &boxName, std::string &reasonOut)
{
    const ItemInfo *box = m_itemSchema.FindItemInfoByName(boxName);
    if (!box || box->m_lootListName.empty())
    {
        reasonOut = "\"" + boxName + "\" is not an item with a loot list in the GC's schema";
        return nullptr;
    }
    const LootList *lootList = m_itemSchema.FindLootList(box->m_lootListName);
    if (!lootList)
    {
        reasonOut = "loot list \"" + box->m_lootListName + "\" is not in the GC's schema";
        return nullptr;
    }
    Random random;
    CaseOpening caseOpening{ m_itemSchema, random };
    const LootListItem *picked = caseOpening.SelectFromLootList(*lootList);
    if (!picked || !picked->itemInfo)
    {
        reasonOut = "loot list \"" + box->m_lootListName + "\" rolled nothing";
        return nullptr;
    }
    CSOEconItem temp;
    if (!m_itemSchema.CreateItemFromLootListItem(random, *picked, /*statTrak=*/false, ItemOriginCrate,
            UnacknowledgedFoundInCrate, temp))
    {
        reasonOut = "def " + std::to_string(picked->itemInfo->m_defIndex) + " could not be made";
        return nullptr;
    }
    temp.set_quality((IsOperationTestGlove(*picked->itemInfo) || picked->quality == ItemSchema::QualityUnusual)
            ? ItemSchema::QualityUnusual : ItemSchema::QualityUnique);
    CSOEconItem &item = CreateItem(temp);
    NormalizePaintedItem(item);
    m_cs2TestItems.insert(item.id()); // session only: WriteToFile leaves it out
    RememberAcquired(item.id(), static_cast<int64_t>(time(nullptr)));
    DumpItem("operation-pass-test", item);
    return &item;
}

// TEST BUILD ONLY (build-game-cs2test.bat, 4 Nov 2026): the Battle Pass's
// drops without the launcher or host. NEVER in a build players get.
//
// The track is the season's quest_reward rows in items_game_cs2.txt
// (make_operation.py PASS), one row per Star, a drop on every 5th. Row i is
// passed once operation_test.txt's "earned" is above i; every drop passed and
// not yet given ("claimed", a count of Stars like "earned") is given here, the
// way Valve's GC gave track rewards: when the tier unlocked, with nothing
// asked by the client. A case is a new case. "cs2ports_pass_stars_N" adds N to
// the test balance -- Stars to spend, never "earned", so a bonus never moves
// the track. "cs2ports_pass_collection" rolls one of the Armory's collections
// (a random selfopeningitem_cs2ports_col_* of the season's shop) as the shop's
// redeem does. The items are session only, like the redeem's, and the bonus
// lives in the in-memory balance; "claimed" is written back to the file so a
// restart does not give the drops again (set it to 0 to have them again).
// "cs2ports_pass_collection_<rarity>" (6 Nov 2026) is a skin of that rarity:
// one of the collections holding one, uniformly, then one such skin of it,
// uniformly (the shown rarity, CaseRarity, as the shop's roll buckets).
// "cs2ports_pass_cases_<N>_<case>" is N new cases.
// The shipping pass is the host's (a star ledger and one mint per tier; see
// CUSTOM_OPERATION_PLAN.md, "Battle pass").
bool Inventory::TakePassDropsTest(std::vector<CMsgSOSingleObject> &creates, std::string &note)
{
    if (m_operationFromFile.host)
    {
        return false; // the pass link: the host gives the drops (mint_pass_claim)
    }
    if (ReadOperationTest())
    {
        SettleOperation(); // an edit of the file first, so a new "earned" counts at once
    }
    if (!m_operationTestPresent || !m_operation.On() || !m_operationShownValid)
    {
        return false; // no test operation, or no cache for the client yet
    }
    const uint32_t from = m_operationTestClaimed;
    const uint32_t to = m_operationTest.earned;
    if (from >= to)
    {
        return false;
    }
    m_operationTestClaimed = to; // in memory at once, so a failure below is not retried every tick

    std::vector<std::string> rows;
    std::string reason;
    if (!ReadOperationTestPass(m_operation.season, rows, reason))
    {
        Platform::Print("operation: TEST BUILD - Battle Pass: %s; nothing given\n", reason.c_str());
        return false;
    }

    std::vector<std::string> collections; // read at the first collection drop
    bool collectionsRead = false;
    auto readCollections = [&]() {
        if (collectionsRead)
        {
            return;
        }
        collectionsRead = true;
        std::vector<OperationTestEntry> entries;
        std::string entriesWhy;
        if (ReadOperationTestEntries(m_operation.season, entries, entriesWhy))
        {
            for (const OperationTestEntry &entry : entries)
            {
                if (entry.itemName.rfind(PassCollectionPrefix, 0) == 0)
                {
                    collections.push_back(entry.itemName);
                }
            }
        }
    };
    // a collection's items of one rarity (empty when it has none)
    auto rarityPool = [this](const std::string &box, uint32_t rarity) {
        std::vector<const LootListItem *> out;
        const ItemInfo *info = m_itemSchema.FindItemInfoByName(box);
        const LootList *list = (info && !info->m_lootListName.empty()) ? m_itemSchema.FindLootList(info->m_lootListName)
                                                                        : nullptr;
        if (!list)
        {
            return out;
        }
        std::vector<const LootListItem *> all;
        std::unordered_set<const LootList *> visited;
        CollectOperationTestLoot(*list, visited, all);
        for (const LootListItem *candidate : all)
        {
            if (candidate->itemInfo && candidate->CaseRarity() == rarity)
            {
                out.push_back(candidate);
            }
        }
        return out;
    };
    Random random;
    uint32_t drops = 0, items = 0, stars = 0, failed = 0;
    const uint32_t end = std::min<uint32_t>(to, static_cast<uint32_t>(rows.size()));
    for (uint32_t i = from; i < end; i++)
    {
        const std::string &name = rows[i];
        if (name.empty())
        {
            continue; // a gap
        }
        drops++;
        if (name.rfind(PassStarsPrefix, 0) == 0)
        {
            const uint32_t bonus = static_cast<uint32_t>(strtoul(name.c_str() + strlen(PassStarsPrefix), nullptr, 10));
            stars += bonus;
            Platform::Print("operation: TEST BUILD - Battle Pass star %u: +%u Stars to spend\n", i + 1, bonus);
            continue;
        }
        if (name.rfind(PassCasesPrefix, 0) == 0)
        {
            // N of a stock case, each a new case
            const char *rest = name.c_str() + strlen(PassCasesPrefix);
            char *after = nullptr;
            const unsigned long count = strtoul(rest, &after, 10);
            const std::string caseName = (after && *after == '_') ? std::string{ after + 1 } : std::string{};
            const ItemInfo *caseInfo = caseName.empty() ? nullptr : m_itemSchema.FindItemInfoByName(caseName);
            if (!count || count > 100 || !caseInfo)
            {
                failed++;
                Platform::Print("operation: TEST BUILD - Battle Pass star %u (%s): nothing given - %s\n", i + 1,
                    name.c_str(), !caseInfo ? ("\"" + caseName + "\" is not in the GC's schema").c_str()
                                            : "the count is not 1-100");
                continue;
            }
            uint64_t first = 0;
            for (unsigned long c = 0; c < count; c++)
            {
                CSOEconItem &made = CreateItem(caseInfo->m_defIndex, ItemOriginCrate, UnacknowledgedDropped);
                m_cs2TestItems.insert(made.id()); // session only: WriteToFile leaves it out
                RememberAcquired(made.id(), static_cast<int64_t>(time(nullptr)));
                ToSingleObject(creates.emplace_back(), made);
                first = first ? first : made.id();
                items++;
            }
            Platform::Print("operation: TEST BUILD - Battle Pass star %u: %lu x %s = items %u.. , def %u (session only)\n",
                i + 1, count, caseName.c_str(), HighItemId(first), caseInfo->m_defIndex);
            continue;
        }
        std::string why;
        CSOEconItem *item = nullptr;
        if (name.rfind(PassCollectionRarityPrefix, 0) == 0)
        {
            // a skin of one rarity: a collection holding one, then one such skin
            const std::string rarityName = name.substr(strlen(PassCollectionRarityPrefix));
            const uint32_t rarity = OperationTestRarity(rarityName);
            readCollections();
            std::vector<std::pair<std::string, std::vector<const LootListItem *>>> holding;
            for (const std::string &box : collections)
            {
                std::vector<const LootListItem *> pool = rarity ? rarityPool(box, rarity) : std::vector<const LootListItem *>{};
                if (!pool.empty())
                {
                    holding.emplace_back(box, std::move(pool));
                }
            }
            if (!rarity)
            {
                why = "\"" + rarityName + "\" is not a rarity";
            }
            else if (holding.empty())
            {
                why = "no collection in the season's shop holds a " + rarityName + " skin";
            }
            else
            {
                const auto &[box, pool] = holding[random.Integer<size_t>(0, holding.size() - 1)];
                const LootListItem &pick = *pool[random.Integer<size_t>(0, pool.size() - 1)];
                CSOEconItem temp;
                if (!m_itemSchema.CreateItemFromLootListItem(random, pick, /*statTrak=*/false, ItemOriginCrate,
                        UnacknowledgedFoundInCrate, temp))
                {
                    why = "def " + std::to_string(pick.itemInfo->m_defIndex) + " could not be made";
                }
                else
                {
                    temp.set_quality((IsOperationTestGlove(*pick.itemInfo) || pick.quality == ItemSchema::QualityUnusual)
                            ? ItemSchema::QualityUnusual : ItemSchema::QualityUnique);
                    CSOEconItem &made = CreateItem(temp);
                    NormalizePaintedItem(made);
                    m_cs2TestItems.insert(made.id()); // session only: WriteToFile leaves it out
                    RememberAcquired(made.id(), static_cast<int64_t>(time(nullptr)));
                    DumpItem("operation-pass-test", made);
                    item = &made;
                    Platform::Print("operation: TEST BUILD - Battle Pass star %u: %s collection drop from %s (1 of %zu "
                                    "collections holding one, 1 of %zu such skins there): item %u = def %u %s, rarity %u "
                                    "(session only)\n",
                        i + 1, rarityName.c_str(), box.c_str(), holding.size(), pool.size(), HighItemId(made.id()),
                        made.def_index(), pick.itemInfo->m_name.c_str(), made.rarity());
                }
            }
        }
        else if (name == PassCollectionName)
        {
            readCollections();
            if (collections.empty())
            {
                why = "the season's shop sells no selfopeningitem_cs2ports_col_* collection to roll";
            }
            else
            {
                const std::string &box = collections[random.Integer<size_t>(0, collections.size() - 1)];
                item = MintOperationTestRoll(box, why);
                if (item)
                {
                    Platform::Print("operation: TEST BUILD - Battle Pass star %u: random collection drop from %s: "
                                    "item %u = def %u (session only)\n",
                        i + 1, box.c_str(), HighItemId(item->id()), item->def_index());
                }
            }
        }
        else if (const ItemInfo *info = m_itemSchema.FindItemInfoByName(name))
        {
            item = &CreateItem(info->m_defIndex, ItemOriginCrate, UnacknowledgedDropped);
            m_cs2TestItems.insert(item->id()); // session only: WriteToFile leaves it out
            RememberAcquired(item->id(), static_cast<int64_t>(time(nullptr)));
            Platform::Print("operation: TEST BUILD - Battle Pass star %u: %s = item %u, def %u (session only)\n", i + 1,
                name.c_str(), HighItemId(item->id()), item->def_index());
        }
        else
        {
            why = "\"" + name + "\" is not in the GC's schema";
        }
        if (item)
        {
            ToSingleObject(creates.emplace_back(), *item);
            items++;
        }
        else
        {
            failed++;
            Platform::Print("operation: TEST BUILD - Battle Pass star %u (%s): nothing given - %s\n", i + 1,
                name.c_str(), why.c_str());
        }
    }

    if (stars)
    {
        const uint32_t balanceBefore = m_operationTest.balance;
        m_operationTest.balance += stars;
        SettleOperation(); // TakeOperationChange carries the new balance to the page
        Platform::Print("operation: TEST BUILD - Battle Pass: balance %u -> %u (session only)\n", balanceBefore,
            m_operationTest.balance);
    }

    std::string writeWhy;
    if (WriteOperationTestClaimed(to, writeWhy))
    {
        // our own write is not an edit: its time is taken as read, or the next
        // tick would read the file again and lose the balance above
        std::error_code ec;
        const auto time = std::filesystem::last_write_time(OperationTestFilePath, ec);
        if (!ec)
        {
            m_operationTestStamp = static_cast<int64_t>(time.time_since_epoch().count());
        }
    }
    else
    {
        Platform::Print("operation: TEST BUILD - Battle Pass: %s; a restart gives these drops again\n", writeWhy.c_str());
    }
    Platform::Print("operation: TEST BUILD - Battle Pass: Stars %u -> %u: %u drop(s), %u item(s), +%u Stars, %u failed\n",
        from, to, drops, items, stars, failed);
    if (!drops)
    {
        return !creates.empty(); // only gaps passed: nothing to tell
    }

    uint32_t tier = 0;
    int64_t nextRow = -1;
    for (uint32_t i = 0; i < rows.size(); i++)
    {
        if (rows[i].empty())
        {
            continue;
        }
        if (i < to)
        {
            tier++;
        }
        else if (nextRow < 0)
        {
            nextRow = i;
        }
    }
    note = "Battle Pass: tier " + std::to_string(tier) + " reached (" + std::to_string(to) + " Stars earned).";
    if (items)
    {
        note += " " + std::to_string(items) + (items == 1 ? " drop" : " drops") + " added to your inventory.";
    }
    if (stars)
    {
        note += " +" + std::to_string(stars) + " Stars to spend in the Armory.";
    }
    if (failed)
    {
        note += " " + std::to_string(failed) + " could not be given (see gc_log).";
    }
    note += nextRow >= 0 ? " " + std::to_string(nextRow + 1 - to) + " more Stars to the next drop." : " Every drop earned.";
    note += " (Test build: these last this session only.)";
    return true;
}
#endif
