// Picks the item out of a case by the odds in config.cpp, and holds the host-
// only admin multiplier. This file lists what other files may use from
// case_opening.cpp.

#pragma once

class ItemSchema;
class Random;

struct LootListItem;
struct LootList;

#ifdef CS_ADMIN_BUILD
// ---------------------------------------------------------------------------
// The admin odds multiplier. HOST ONLY, and there is exactly one of it.
//
// It is not a table, not a file and not a mode -- all three of those existed
// once and were removed, and the source audit in tools/run_case_odds_tests.sh
// fails if any of them comes back. It is a scalar applied to the ONE compiled
// table, for ONE request, when the host has already answered
// InventoryRepository::get_admin_permissions for the *requesting* steam id
// against the admin_whitelist table.
//
// Nothing a client sends can set it: the flag reaching CaseOpening is produced
// inside the host's mint transaction, after the whitelist lookup, and the game
// DLL never defines CS_ADMIN_BUILD at all -- so in csgc.dll this constant
// does not exist and the branch that reads it is not compiled.
//
// Scope: the gold bucket (LootListItem::CaseRarity() == ItemSchema::
// RarityUnusual, the 99 sentinel -- knives and gloves), Covert (6) and
// Classified (5). Nowhere else, and the odds test checks both the base and
// the admin distribution.
//
// The VALUE is compiled in and the SCOPE is fixed here. What the host can do
// at runtime is turn the whole profile off -- see host_settings
// .admin_odds_enabled on the launcher side, which gates the `hostAdminOdds`
// flag before it ever reaches this file. That switch can only ever NARROW
// the profile: it cannot raise a multiplier, widen a grade, or give a
// non-admin anything, because none of those live at the other end of it.
// ---------------------------------------------------------------------------
constexpr float HostAdminRarityMultiplier = 3.0f;
#endif

// There is exactly one odds table: the official Valve drop weights, compiled
// into config.cpp. The BoostedOddsMode enum that used to pick between a boosted
// case table, a boosted souvenir table and a boosted sticker-capsule table is
// gone along with them, so a crate no longer needs classifying before it rolls.

class CaseOpening
{
public:
    // `hostAdminOdds` is only ever true inside the host's mint transaction,
    // for a steam id the admin_whitelist named. Defaulted false so every
    // existing call site -- and the whole game DLL, which cannot even see the
    // parameter's effect because CS_ADMIN_BUILD is undefined there -- rolls
    // the plain table.
    CaseOpening(const ItemSchema &itemSchema, Random &random, bool hostAdminOdds = false);

    bool SelectItemFromCrate(const CSOEconItem &crate, CSOEconItem &item);

    // SelectItemFromCrate's own pick -- rarity by the one weight table
    // (RandomRarityForItems), then uniform within it -- for a loot list that
    // is not a supply crate's. The operation's rewards are self-opening items
    // (a loot_list_name and no "set supply crate series"), which
    // GetCrateLootList cannot find, so SelectItemFromCrate cannot open them.
    // Only the pick: no StatTrak, no souvenir data, no item; the caller makes
    // it. Test build only from 4 Nov (Inventory::RedeemOperationTest); every
    // build since 6 Nov 2026, because the HOST now rolls the Armory and the
    // Season Pass's collection drops (GcMint::Engine::RollReward /
    // PassCollectionDrop, PASS_LINK_SPEC.md). The admin profile applies the
    // same way it does to a crate: only when the caller passed hostAdminOdds.
    const LootListItem *SelectFromLootList(const LootList &lootList);

    // 20 Dec 2026: a Doppler or Gamma Doppler knife has CS:GO's or CS2's look,
    // half and half. The ONE coin, for cases and the Covert contract. Call it
    // once, after the pick is settled, so no chance changes: only the paint kit
    // is swapped for its CS2 twin (same price, same wear range). `copy` holds
    // the swapped item; anything without a twin comes back as it is, no draw.
    static const LootListItem *TossDopplerLook(const ItemSchema &itemSchema, Random &random,
        const LootListItem *picked, LootListItem &copy);

private:
    const LootListItem *SelectLootListItem(const std::vector<const LootListItem *> &items);
    uint32_t RandomRarityForItems(const std::vector<const LootListItem *> &items);
    bool ShouldMakeStatTrak(const LootListItem &item, const LootList &lootList, bool containsUnusuals);

    const ItemSchema &m_itemSchema;
    Random &m_random;
    // See HostAdminRarityMultiplier above. Always false in csgc.dll.
    bool m_hostAdminOdds;
};
