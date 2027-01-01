#pragma once

// ---------------------------------------------------------------------------
// The roll, as a library.
//
// Every item this project mints -- unbox, trade-up, red trade-up, gift, store
// purchase -- is rolled HERE, and this file is compiled into two binaries:
//
//   * csgc.dll / .so, where nothing calls it any more. The game GC is a
//     display layer: it asks the launcher, the launcher asks the host, and it
//     draws whatever comes back. The code stays in the DLL only because it
//     lives in the same tree, and the CMake source list is shared.
//   * the host launcher (CsgoProjectAdminLauncher, CS_ADMIN_BUILD), which
//     links csgo_gc's case_opening/item_schema/keyvalue/config/graffiti/random
//     translation units as a static library and calls this.
//
// The relocation is a MOVE, not a re-implementation. Inventory::UnlockCrate,
// Inventory::TradeUp and Inventory::RedTradeUp used to hold three copies of
// this logic between them; their bodies are here now and those methods are
// gone. There is one definition of what a legal item is.
//
// This header is deliberately PROTOBUF-FREE. The launcher's translation units
// must be able to include it without protobuf headers on the include path --
// only mint_roll.cpp (and the rest of the static library) sees CSOEconItem.
// ---------------------------------------------------------------------------

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace GcMint
{

enum class Result
{
    Ok = 0,
    NotLoaded,     // items_game.txt / unusual_loot_lists.txt did not parse
    BadInput,      // malformed request (wrong input count, unknown def index)
    NotACrate,     // the named item has no crate loot list
    NotEligible,   // valid items, but this contract cannot be fulfilled
    RollFailed     // the loot list resolved but produced nothing
};

const char *ResultText(Result result);

// A minted item, in the GC's own terms, with no protobuf in sight. The host
// converts this to its InventoryItem with the launcher's existing
// (def_index, paint_kit) -> catalog mapping (cs::gc_item_from_attributes).
struct Item
{
    uint32_t defIndex{};
    uint32_t paintKit{};            // 0 = paintless
    uint32_t paintSeed{};
    float wear{};
    uint32_t rarity{};              // 1..7 -- never the 99 sentinel
    uint32_t quality{};             // 3 unusual/gold, 9 strange, 12 tournament
    uint32_t origin{};              // ItemOrigin (8 crate, 4 crafted, 2 purchased)
    int32_t statTrakCount{ -1 };    // -1 = not StatTrak
    uint32_t tournamentEventId{};
    bool souvenir{};
    std::vector<uint32_t> stickerKits;   // slot-ordered, 0 = empty slot
    std::vector<float> stickerWears;     // parallel to stickerKits
    uint32_t musicDefIndex{};
    uint32_t sprayTintId{};
    std::string schemaName;         // ItemInfo::m_name, for logs and events
};

// An item being CONSUMED, described to the roll. The host fills these from the
// database rows it has already proven the player owns; nothing here comes from
// the client.
struct Input
{
    uint32_t defIndex{};
    uint32_t paintKit{};
    float wear{};
    uint32_t rarity{};   // as stored; the schema re-derives the painted rarity
    uint32_t quality{};
    bool statTrak{};
    bool souvenir{};
};

// ---------------------------------------------------------------------------
// The engine. One per process; the host serialises every request behind
// InventoryManager::backendMutex_ (handle_service_request holds it for the
// whole call), so the generator needs no lock of its own -- see the note in
// mint_roll.cpp.
// ---------------------------------------------------------------------------
class Engine
{
public:
    Engine();
    ~Engine();

    Engine(const Engine &) = delete;
    Engine &operator=(const Engine &) = delete;

    // Parses items_game.txt and unusual_loot_lists.txt from explicit paths.
    // Returns false and fills errorOut on failure; every roll below then
    // answers Result::NotLoaded, which is what makes the host REFUSE to serve
    // mint actions rather than inventing a fallback.
    bool Load(const std::string &itemsGamePath,
        const std::string &unusualLootListsPath,
        std::string &errorOut);

    bool Loaded() const;

    // M24 (Phase 3.5): the loaded schema's file hash (ItemSchema::SchemaHash),
    // empty when not loaded. The host compares it with the `schema=` line
    // the GC sends on every mint request.
    std::string SchemaHash() const;

    // `adminOdds` is the host's answer to "is the REQUESTER on
    // admin_whitelist", and nothing else may set it. It is ignored entirely in
    // a build without CS_ADMIN_BUILD.
    Result Unbox(uint32_t crateDefIndex, bool adminOdds, Item &itemOut, std::string &errorOut);

    // Ten same-rarity paintables in, one of the next grade out.
    Result TradeUp(const std::vector<Input> &inputs, Item &itemOut, std::string &errorOut);

    // Five Coverts from collections that ship rare specials, one gold out.
    Result RedTradeUp(const std::vector<Input> &inputs, Item &itemOut, std::string &errorOut);

    // A gift package rolls `rollCount` items from its own loot list. The host
    // mints each into the recipient the game server named.
    Result Gift(uint32_t giftDefIndex, uint32_t rollCount,
        std::vector<Item> &itemsOut, std::string &errorOut);

    // A store purchase creates the stock item of a definition. No roll, but it
    // goes through here so there is ONE place that decides what a legal item
    // looks like.
    Result Purchase(uint32_t defIndex, Item &itemOut, std::string &errorOut);

    bool IsCrate(uint32_t defIndex) const;
    bool IsCaseKey(uint32_t defIndex) const;

    // The catalog name for a def index, empty when unknown.
    std::string SchemaName(uint32_t defIndex) const;

    // ---- plausibility ----------------------------------------------------
    //
    // "Could any loot list in this schema have produced this tuple?" Used on
    // every path that still accepts an item description from outside the roll
    // (admin `spawn` with explicit attributes, legacy rows on first host
    // start). A FLOOR, not a ceiling: it proves the item is a shape the schema
    // can express, not that the player obtained it legitimately.
    bool Plausible(const Item &item, std::string &whyNotOut) const;

    // The wear range a paint kit allows, for the admin spawn path that used to
    // draw uniformly in [0.01, 0.95] from a launcher-side mt19937.
    bool PaintKitWearRange(uint32_t paintKitDefIndex, float &minOut, float &maxOut) const;

    // A wear inside that range, drawn from THIS generator.
    float RollWear(uint32_t paintKitDefIndex);

    // A pattern seed, drawn from THIS generator (the roll's own 0..1000).
    uint32_t RollPaintSeed();

    // ---- the custom operation: the Armory and the Season Pass ---------
    //
    // 6 Nov 2026 (PASS_LINK_SPEC.md: the launcher's pass and the in-game one
    // linked, the HOST the one source of truth). The in-game Armory and the
    // pass's collection drops were rolled by csgo_gc's TEST BUILD only
    // (Inventory::RedeemOperationTest / TakePassDropsTest, session-only
    // items); the host rolls them now, with the same steps, so what the test
    // build showed is what a player gets.

    // One operational_point_redeemable entry of a season, as client.dll reads
    // it (0x6EC400): the redeem id is the entry's "redeem_id" as a number
    // (V_atoi, so "123"; an "R123" reads as 0) or, when that is 0, the CRC-32
    // of its "item_name" -- exactly what the page sends in
    // ClientRedeemMissionReward.redeem_id. "points" is its Star price.
    struct Redeemable
    {
        uint32_t redeemId{};
        uint32_t points{};
        std::string itemName;
    };

    // Every redeemable of `season` in the loaded items_game.txt, in schema
    // order. Read with a parser that KEEPS repeated keys (the GC's KeyValue
    // folds a season's many operational_point_redeemable blocks into one);
    // the last block for a season wins, as in the client. False, with a
    // reason, when the file has no such season.
    bool SeasonRedeemables(uint32_t season, std::vector<Redeemable> &out, std::string &errorOut);

    // One roll of a reward item's loot list (a self-opening Armory item: a
    // rarity tier, a collection, a pin capsule, a music kit): rarity by the
    // one weight table, then uniform within it (CaseOpening::
    // SelectFromLootList). StatTrak only from a "will_produce_stattrak" list
    // (the StatTrak music kits); gloves and knives get the star, everything
    // else is Unique; crate origin. A CS2-mesh item (9000 + N, the operation's
    // gun lists) comes back as the stock gun N with its kit -- ports are
    // ordinary items in the launcher and the database (PASS_LINK_SPEC.md
    // section 3); csgo_gc hands the game the CS2 mesh again.
    Result RollReward(const std::string &itemName, Item &itemOut, std::string &errorOut);

    // The Season Pass's collection drops, from the season's Armory
    // collections (its selfopeningitem_cs2ports_col_* redeemables):
    //   rarity 0   one collection uniformly, then one roll of it by its own
    //              rarity weights (as RollReward);
    //   rarity N   one of the collections holding a skin of SHOWN rarity N
    //              (LootListItem::CaseRarity: 5 Classified, 6 Covert)
    //              uniformly, then one such skin uniformly.
    // Never StatTrak (a pass drop is a plain skin, PASS_LINK_SPEC.md 2);
    // otherwise RollReward's quality and origin rules.
    Result PassCollectionDrop(uint32_t season, uint32_t rarity, Item &itemOut, std::string &errorOut);

private:
    struct State;
    std::unique_ptr<State> m_state;
};

} // namespace GcMint
