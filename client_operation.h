#pragma once

// The custom operation (3 Nov 2026, stage 1 of the CS2 ports shop; see the
// project notes CUSTOM_OPERATION_RESEARCH.md and CUSTOM_OPERATION_PLAN.md).
//
// The game's operation pages (Panorama, code.pbin) all start from
// GameTypesAPI.GetActiveSeasionIndexValue() [sic], and in this final client.dll
// that call is hard-wired to answer -1: every page gives up below 0, so no
// operation can be opened. This makes it answer the season the launcher has
// switched on instead, and the GC (Inventory) puts the player's
// CSOAccountSeasonalOperation (SO type 40: stars, spendable balance, pass) in
// the client's cache, which is what the pages read for "your stars".
//
// The state comes from inventory.txt, in a root block the launcher writes
// beside cs_voucher (before cs_meta, like the voucher, so its write elision
// sees a change):
//
//     "cs_operation"
//     {
//         "season"    "10"     // the items_game "seasonaloperations" index; 0 or no block = off
//         "balance"   "125"    // stars left to spend (redeemable_balance)
//         "earned"    "140"    // every star earned (tier_unlocked)
//         "premium"   "1"      // the pass (season_pass_time / premium_tiers)
//         "lap"       "0"      // the host's pass lap, 0-based (6 Nov 2026, the pass link)
//         "claimed"   "5"      // that lap's claimed tiers, bit t-1 for tier t
//         "cases"     "4001 4003 4004 4007 4010 4011"  // the lap's six case defs, slot order
//         "host"      "1"      // the block is the host's: it wins over operation_test.txt
//         "track"     "2"      // the pass's new track (20 Dec 2026); absent or 1 = the old track
//         "cs2cases"  "4904 5176 7007"  // the new track's CS2 case defs, tiers 2, 8 and 15
//     }
//
// With "host" 1 (the launcher's Season Pass, PASS_LINK_SPEC.md) SO 40 is
// packed for the pass page (Inventory's FillOperationObject) and the pages'
// redeems go to the host through the mint bridge (gc_client.cpp, 9209).
//
// TEST BUILD (build-game-cs2test.bat, CSGC_CS2_TEST_ITEMS): csgo_gc/operation_test.txt
// holding the same block overrides it, re-read whenever the file changes.
//
// How the season reaches the game: the function behind the call is
//
//     push ebp / mov ebp,esp / mov ecx,[ebp+8] / push -1 / push [ebp+0Ch] /
//     mov eax,[ecx] / call [eax+38h] / pop ebp / ret 8
//
// (client 0x5C7A90, one caller). It is found by those bytes plus the padding
// and the start of the function after it, GetActiveSeasionCodeName, and the
// immediate of `push -1` (6A FF) is set to the season while the operation is
// on and put back to FF when it is off. `push imm8` sign-extends, so seasons
// 1-127 only. Nothing else in client.dll is touched.
//
// The page drawing and the redeem rules belong to code.pbin and the host
// (stage 2); a TEST-BUILD-ONLY redeem lives in inventory.cpp
// (Inventory::RedeemOperationTest).
//
// The client.dll change is Windows 32-bit game only; the state and its
// parsing compile everywhere.
#include <cstdint>

class KeyValue;

namespace ClientOperation
{
// One player's operation as the GC holds it. Off is all zeroes.
struct State
{
    uint32_t season = 0;   // 0 = off
    uint32_t balance = 0;  // stars left to spend
    uint32_t earned = 0;   // every star earned
    bool premium = false;  // has the pass
    // The pass link (6 Nov 2026, PASS_LINK_SPEC.md section 4): the host's lap
    // (0-based), the claimed tiers of that lap (bit t-1 = tier t), the lap's
    // six case defs (0 = unknown) and whether the block is the host's.
    uint32_t lap = 0;
    uint32_t claimed = 0;
    uint32_t cases[6] = {};
    bool host = false;
    // The new track (20 Dec 2026, "4 - Armoury, Season Pass and mission
    // Stars"): 2 from the season the host's new_pass_from_season names, where
    // tiers 2, 8 and 15 give 10 of one CS2 case (cs2Cases, 0 = unknown) and
    // tiers 5, 12 and 18 two collection skins. 1 (or 0) is the old track.
    uint32_t track = 0;
    uint32_t cs2Cases[3] = {};

    bool On() const { return season != 0; }

    bool operator==(const State &other) const
    {
        if (season != other.season || balance != other.balance || earned != other.earned ||
            premium != other.premium || lap != other.lap || claimed != other.claimed || host != other.host ||
            track != other.track)
        {
            return false;
        }
        for (int i = 0; i < 6; i++)
        {
            if (cases[i] != other.cases[i])
            {
                return false;
            }
        }
        for (int i = 0; i < 3; i++)
        {
            if (cs2Cases[i] != other.cs2Cases[i])
            {
                return false;
            }
        }
        return true;
    }
    bool operator!=(const State &other) const { return !(*this == other); }
};

// The highest season the game can be handed (`push imm8` is sign-extended).
constexpr uint32_t kMaxSeason = 127;

// The pass page's numbers (pbin_operation_battle_pass.py _ReadHost), packed
// into SO 40 by Inventory's FillOperationObject (20 Dec 2026):
// Cs2CaseIndex: the five CS2 cases the new track can give, 1-5 in the page's
// CS_PASS_CS2_CASES order (Kilowatt 4904, Fever 7007, Gallery 7003, Genesis
// 5176, Dead Hand 5181); 0 for anything else.
uint32_t Cs2CaseIndex(uint32_t defIndex);
// One case slot in 10 bits: def - 4000 for 4001-5018, 1018 + Cs2CaseIndex for
// the five CS2 cases (their defs do not fit), 0 = unknown (the schema's case).
uint32_t PackPassCase(uint32_t defIndex);
// premium_tiers: 1 | claimed << 1; on the new track also bit 21 and the three
// CS2 slots' Cs2CaseIndex at bits 22, 25 and 28.
uint32_t PassPremiumTiers(const State &state);

// Reads a cs_operation block. No block, season 0, or a season above
// kMaxSeason is "off" (an off block keeps only its "host"). `what` names the
// file in log lines.
State FromBlock(const KeyValue *block, const char *what);

// The season the game should be told, 0 = the game's own -1. Called by the
// GC (any thread) whenever the state it holds changes; applied at once when
// client.dll is loaded (the GC first reads inventory.txt as client.dll asks
// for the game coordinator, before the menu exists), else by Update.
void Publish(uint32_t season);

// Called every frame from the client's SteamAPI_RunCallbacks hook. Finds the
// function once client.dll is loaded, then keeps its answer in line with
// the published season.
void Update();
} // namespace ClientOperation
