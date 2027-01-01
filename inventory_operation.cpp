// The custom operation and the Season Pass: the cs_operation block, and what the game is told about it.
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

// ---- the custom operation (3 Nov 2026, client_operation.h) -----------------

// season_pass_time for a player with the pass. The shop page only asks
// whether it is above 0; a fixed date keeps an unchanged state's object the
// same, so it is never sent again for nothing.
constexpr uint32_t OperationPassTime = 1704067200; // 1 January 2024

// The pass link (6 Nov 2026, PASS_LINK_SPEC.md section 5). With the host's
// block, SO 40 is packed for the pass page (pbin_operation.py CsPass):
//   tier_unlocked       earned % 100, the Stars into the current lap
//   premium_tiers       1 | claimed << 1 (still >= 1: the track is premium)
//                       and, from 20 Dec 2026: bit 21 the new track, bits
//                       22-24, 25-27, 28-30 its three CS2 cases (tiers 2, 8,
//                       15) as Cs2CaseIndex, 0 = unknown
//   mission_id          the lap's case defs 0-2, 10 bits each from 4000
//   missions_completed  the same for 3-5 (0 = unknown: the schema's case);
//                       1019-1023 are the five CS2 cases (Cs2CaseIndex + 1018),
//                       which have defs above 5023 (Fever 7007, Genesis 5176)
//   season_pass_time    HostPassTimeMark | (lap + 1); the page tells this
//                       from OperationPassTime (0x65928B00) by the high half
constexpr uint32_t HostPassTimeMark = 0x40000000;

// (PackPassCase and PassPremiumTiers are in client_operation.cpp, with tests:
// tools/run_operation_pack_tests.sh)
using ClientOperation::PackPassCase;

// inventory_operation.cpp.
void FillOperationObject(const ClientOperation::State &state, CSOAccountSeasonalOperation &object)
{
    if (state.host)
    {
        const uint32_t *cases = state.cases;
        object.set_season_value(state.season);
        object.set_tier_unlocked(state.earned % 100);
        object.set_premium_tiers(ClientOperation::PassPremiumTiers(state));
        object.set_mission_id(PackPassCase(cases[0]) | PackPassCase(cases[1]) << 10 | PackPassCase(cases[2]) << 20);
        object.set_missions_completed(
            PackPassCase(cases[3]) | PackPassCase(cases[4]) << 10 | PackPassCase(cases[5]) << 20);
        object.set_redeemable_balance(state.balance);
        object.set_season_pass_time(HostPassTimeMark | ((state.lap + 1) & 0xFFFFu));
        return;
    }
    object.set_season_value(state.season);            // the key: the season index
    object.set_tier_unlocked(state.earned);           // every star earned
    object.set_premium_tiers(state.premium ? 1 : 0);  // the track pages' pass
    object.set_mission_id(0);                         // no in-game mission cards
    object.set_missions_completed(0);
    object.set_redeemable_balance(state.balance);     // the shop's "your stars"
    object.set_season_pass_time(state.premium ? OperationPassTime : 0); // the shop's pass
}

void Inventory::ReadOperation(const KeyValue &inventoryKey)
{
    m_operationFromFile = ClientOperation::FromBlock(inventoryKey.GetSubkey("cs_operation"), "inventory.txt");
}

// Works out the season pass numbers for the menu, from the host's answer or a
// test file.
void Inventory::SettleOperation()
{
    ClientOperation::State state = m_operationFromFile;
    const char *source = "inventory.txt";
#ifdef CSGC_CS2_TEST_ITEMS
    // The host's block (the pass link) wins: the test file waits until the
    // launcher stops writing one.
    if (m_operationTestPresent && !m_operationFromFile.host)
    {
        state = m_operationTest;
        source = "csgo_gc/operation_test.txt, TEST BUILD";
    }
#endif
    if (state != m_operation)
    {
        if (state.On() && state.host)
        {
            Platform::Print("operation: season %u on (inventory.txt, the host's): %u star(s) to spend, %u earned, "
                            "lap %u, claimed 0x%X, cases %u %u %u %u %u %u, track %u, CS2 cases %u %u %u\n",
                state.season, state.balance, state.earned, state.lap + 1, state.claimed, state.cases[0],
                state.cases[1], state.cases[2], state.cases[3], state.cases[4], state.cases[5], state.track,
                state.cs2Cases[0], state.cs2Cases[1], state.cs2Cases[2]);
        }
        else if (state.On())
        {
            Platform::Print("operation: season %u on (%s): %u star(s) to spend, %u earned, %s\n", state.season,
                source, state.balance, state.earned, state.premium ? "with the pass" : "no pass");
        }
        else
        {
            Platform::Print("operation: off (%s)\n", source);
        }
        m_operation = state;
    }
    ClientOperation::Publish(m_operation.season);
}

// CRC-32 as client.dll gives an operational_point_redeemable entry without
// a redeem_id (the standard reflected table, from 0xFFFFFFFF, inverted; the
// test build's TestCrc32 is the same rule).
static uint32_t OperationRedeemCrc32(std::string_view text)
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

// The pass link (6 Nov 2026, PASS_LINK_SPEC.md section 5).
uint32_t Inventory::PassClaimTier(uint32_t redeemId)
{
    static const std::array<uint32_t, 20> ids = [] {
        std::array<uint32_t, 20> out{};
        for (uint32_t tier = 1; tier <= 20; tier++)
        {
            out[tier - 1] = OperationRedeemCrc32("cs2ports_pass_claim_" + std::to_string(tier));
        }
        return out;
    }();
    for (uint32_t tier = 1; tier <= 20; tier++)
    {
        if (ids[tier - 1] == redeemId)
        {
            return tier;
        }
    }
    return 0;
}

// The host's answer to mint_pass_claim / mint_op_redeem: the numbers it sent (an
// absent line keeps what is held) go into the cs_operation state as
// inventory.txt had it, so SO 40 and our own rewrite of the file carry them
// until the launcher writes its own.
bool Inventory::ApplyHostOperationAnswer(std::optional<uint32_t> balance, std::optional<uint32_t> earned,
    std::optional<uint32_t> lap, std::optional<uint32_t> claimed)
{
    if (!m_operationFromFile.host || !m_operationFromFile.On())
    {
        return false;
    }
    ClientOperation::State &state = m_operationFromFile;
    if (balance)
    {
        state.balance = *balance;
    }
    if (earned)
    {
        state.earned = *earned;
    }
    if (lap)
    {
        state.lap = *lap; // the case defs follow with the launcher's next write
    }
    if (claimed)
    {
        state.claimed = *claimed;
    }
    const ClientOperation::State before = m_operation;
    SettleOperation();
    return m_operation != before;
}

// Brings the client's CSOAccountSeasonalOperation (SO type 40) in line with the
// state in effect, once a cache has been built for the client: off -> on is a
// create, on -> off a destroy, a new balance / total / pass an update, another
// season a destroy and a create.
bool Inventory::TakeOperationChange(CMsgSOSingleObject &destroy, CMsgSOSingleObject &update, CMsgSOSingleObject &create)
{
#ifdef CSGC_CS2_TEST_ITEMS
    if (ReadOperationTest())
    {
        SettleOperation();
    }
#endif
    if (!m_operationShownValid || m_operation == m_operationShown)
    {
        return false; // no cache yet (it will carry the state), or nothing new
    }

    const ClientOperation::State &shown = m_operationShown;
    const ClientOperation::State &now = m_operation;
    const bool sameSeason = shown.On() && now.On() && shown.season == now.season;
    if (shown.On() && !sameSeason)
    {
        CSOAccountSeasonalOperation gone; // the key is all a destroy needs
        gone.set_season_value(shown.season);
        ToSingleObject(destroy, SOTypeAccountSeasonalOperation, gone);
    }
    if (now.On())
    {
        CSOAccountSeasonalOperation object;
        FillOperationObject(now, object);
        ToSingleObject(sameSeason ? update : create, SOTypeAccountSeasonalOperation, object);
    }
    m_operationShown = now;
    return true;
}
