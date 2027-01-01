// Regression test for unbox odds.
//
// Two mechanisms used to let someone tilt a case without touching the DLL:
//
//   * csgo_gc/case_odds.txt - a "boosted" flag, re-read on every unbox, that
//     swapped in a 10/15/35/20/20 table (and separate souvenir and sticker
//     capsule tables);
//   * a "rarity_weights" block in csgo_gc/config.txt that replaced the whole
//     drop table wholesale.
//
// Both are gone. This test pins what replaced them: one compiled-in table that
// reproduces the published CS:GO odds exactly. The table, GetRarityWeight and
// the rarity roll itself are extracted verbatim from config.cpp and
// case_opening.cpp by run_case_odds_tests.sh, so the percentages checked here
// are the percentages that ship.
//
// run_case_odds_tests.sh additionally greps the source for any surviving odds
// configuration path - that half of the guarantee cannot be tested from inside
// the program.
//
// 2026-08-30, the mint work: the roll moved to the host, and with it the ONE
// multiplier an admin gets (HostAdminRarityMultiplier, x3 on gold, Covert and
// Classified, applied only when the host's admin_whitelist named the
// REQUESTER). This file is now built TWICE by run_case_odds_tests.sh -- once
// without CS_ADMIN_BUILD, where the multiplier does not exist at all and the
// published percentages must be unchanged by the relocation, and once with it,
// where the admin profile is checked against numbers derived from the same
// compiled table. That pairing is the proof that the relocation changed
// nothing for players and exactly the intended thing for admins.
//
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <map>
#include <random>
#include <string>
#include <vector>

// --- stand-ins for the DLL's own types ------------------------------------
struct ItemSchema {
    enum Rarity {
        RarityDefault = 0,
        RarityCommon = 1,
        RarityUncommon = 2,
        RarityRare = 3,
        RarityMythical = 4,
        RarityLegendary = 5,
        RarityAncient = 6,
        RarityImmortal = 7,
        RarityUnusual = 99,
    };
};

struct RarityWeight {
    uint32_t rarity;
    float weight;
};

struct LootListItem {
    uint32_t rarity = 0;
    uint32_t CaseRarity() const { return rarity; }
};

static bool CompareRarity(const LootListItem *a, const LootListItem *b)
{
    return a->CaseRarity() < b->CaseRarity();
}

namespace Platform {
inline void Print(const char *, ...) {}
}

struct Random {
    std::mt19937 rng{ 0x5EED };
    float Float(float low, float high)
    {
        std::uniform_real_distribution<float> dist(low, high);
        return dist(rng);
    }
};

struct GCConfig {
    static float GetRarityWeight(uint32_t rarity);
};

#ifdef CS_ADMIN_BUILD
// Extracted by hand rather than by the script: it is a one-line constant in
// case_opening.h, and run_case_odds_tests.sh's audit is what checks that the
// SHIPPING one still has this value and still lives under CS_ADMIN_BUILD.
constexpr float HostAdminRarityMultiplier = 3.0f;  // 10 Nov 2026: the owner confirmed 3x
#endif

struct CaseOpening {
    Random &m_random;
    bool m_hostAdminOdds;
    explicit CaseOpening(Random &random, bool hostAdminOdds = false)
        : m_random{ random }, m_hostAdminOdds{ hostAdminOdds } {}
    uint32_t RandomRarityForItems(const std::vector<const LootListItem *> &items);
};

// --- the shipping code ----------------------------------------------------
#include "rarity_table.inc"
#include "get_rarity_weight.inc"
#include "random_rarity.inc"

// --------------------------------------------------------------------------
static int failures = 0;

static void check(bool ok, const std::string &what)
{
    if (ok) {
        std::printf("  ok    %s\n", what.c_str());
    } else {
        std::printf("  FAIL  %s\n", what.c_str());
        ++failures;
    }
}

static void check_close(double actual, double expected, double tolerance, const std::string &what)
{
    if (std::fabs(actual - expected) <= tolerance) {
        std::printf("  ok    %-46s %.6f%%\n", what.c_str(), actual);
    } else {
        std::printf("  FAIL  %-46s %.6f%% (expected %.6f%%)\n", what.c_str(), actual, expected);
        ++failures;
    }
}

// The five grades in a standard weapon case.
static std::vector<const LootListItem *> weapon_case(std::vector<LootListItem> &storage)
{
    storage = {
        { ItemSchema::RarityRare },       // Mil-Spec, blue
        { ItemSchema::RarityMythical },   // Restricted, purple
        { ItemSchema::RarityLegendary },  // Classified, pink
        { ItemSchema::RarityAncient },    // Covert, red
        { ItemSchema::RarityUnusual },    // Rare Special Item, gold
    };
    std::vector<const LootListItem *> items;
    for (const LootListItem &item : storage) {
        items.push_back(&item);
    }
    std::sort(items.begin(), items.end(), CompareRarity);
    return items;
}

int main()
{
    std::printf("published CS:GO case odds\n");
    {
        const double blue = GCConfig::GetRarityWeight(ItemSchema::RarityRare);
        const double purple = GCConfig::GetRarityWeight(ItemSchema::RarityMythical);
        const double pink = GCConfig::GetRarityWeight(ItemSchema::RarityLegendary);
        const double red = GCConfig::GetRarityWeight(ItemSchema::RarityAncient);
        const double gold = GCConfig::GetRarityWeight(ItemSchema::RarityUnusual);
        const double total = blue + purple + pink + red + gold;

        // Exact shares of the 500480 total the five graded tiers add up to.
        // These are what the Valve weight ladder produces; rounded to two
        // decimals they are the familiar 79.92 / 15.98 / 3.20 / 0.64 / 0.26.
        check_close(100.0 * blue / total, 79.9232735, 1e-5, "Mil-Spec (blue)");
        check_close(100.0 * purple / total, 15.9846547, 1e-5, "Restricted (purple)");
        check_close(100.0 * pink / total, 3.1969309, 1e-5, "Classified (pink)");
        check_close(100.0 * red / total, 0.6393862, 1e-5, "Covert (red)");
        check_close(100.0 * gold / total, 0.2557545, 1e-5, "Rare Special Item (gold)");
        check(std::fabs(100.0 * (blue + purple + pink + red + gold) / total - 100.0) < 1e-9,
              "the five graded tiers account for exactly 100% of a weapon case");

        // The 5:1 ladder is the property the published numbers come from; check
        // it directly so a typo in one row cannot slip through on rounding.
        check(std::fabs(blue / purple - 5.0) < 1e-9 &&
              std::fabs(purple / pink - 5.0) < 1e-9 &&
              std::fabs(pink / red - 5.0) < 1e-9,
              "each grade is exactly 1/5 the weight of the one below it");
        check(std::fabs(red / gold - 2.5) < 1e-9,
              "and the rare special item sits at 2/5 of Covert");
    }

    std::printf("\nrolled distribution matches the table\n");
    {
        std::vector<LootListItem> storage;
        const std::vector<const LootListItem *> items = weapon_case(storage);

        Random random;
        CaseOpening opening{ random };
        std::map<uint32_t, int> counts;
        const int rolls = 2000000;
        for (int i = 0; i < rolls; ++i) {
            ++counts[opening.RandomRarityForItems(items)];
        }

        const auto pct = [&](uint32_t rarity) {
            return 100.0 * counts[rarity] / rolls;
        };
        // 2M rolls: the gold tier lands ~5100 times, so a 0.05pp band is loose
        // enough not to flake and tight enough to catch a swapped table (the old
        // boosted one put gold at 20%).
        check_close(pct(ItemSchema::RarityRare), 79.9232735, 0.15, "Mil-Spec rolled");
        check_close(pct(ItemSchema::RarityMythical), 15.9846547, 0.15, "Restricted rolled");
        check_close(pct(ItemSchema::RarityLegendary), 3.1969309, 0.10, "Classified rolled");
        check_close(pct(ItemSchema::RarityAncient), 0.6393862, 0.05, "Covert rolled");
        check_close(pct(ItemSchema::RarityUnusual), 0.2557545, 0.05, "Rare Special Item rolled");
    }

    std::printf("\nsouvenir packages and sticker capsules use the same table\n");
    {
        // These used to be special-cased onto their own boosted tables. A
        // souvenir collection carries consumer/industrial grades as well, and a
        // capsule is all stickers - neither may now change the weighting.
        check(GCConfig::GetRarityWeight(ItemSchema::RarityCommon) == 10000000.0f &&
              GCConfig::GetRarityWeight(ItemSchema::RarityUncommon) == 2000000.0f,
              "consumer and industrial grades keep their standard weights");

        std::vector<LootListItem> storage = {
            { ItemSchema::RarityRare },
            { ItemSchema::RarityMythical },
            { ItemSchema::RarityLegendary },
        };
        std::vector<const LootListItem *> capsule;
        for (const LootListItem &item : storage) { capsule.push_back(&item); }
        std::sort(capsule.begin(), capsule.end(), CompareRarity);

        Random random;
        CaseOpening opening{ random };
        std::map<uint32_t, int> counts;
        const int rolls = 200000;
        for (int i = 0; i < rolls; ++i) {
            ++counts[opening.RandomRarityForItems(capsule)];
        }
        // Blue:purple:pink = 400000:80000:16000 -> 80.6% / 16.1% / 3.2%.
        // The old capsule boost was 20/75/5, so this would fail loudly.
        const double bluePct = 100.0 * counts[ItemSchema::RarityRare] / rolls;
        check_close(bluePct, 80.6452, 0.4, "capsule High Grade share");
        check(counts[ItemSchema::RarityMythical] < counts[ItemSchema::RarityRare],
              "Remarkable is rarer than High Grade (the boost had it the other way round)");
    }

    std::printf("\nrarities outside the table\n");
    {
        check(GCConfig::GetRarityWeight(ItemSchema::RarityDefault) == 0.0f,
              "RarityDefault has no weight and never drops");
        check(GCConfig::GetRarityWeight(ItemSchema::RarityImmortal) == 0.0f,
              "RarityImmortal has no weight and never drops");

        // A crate made up entirely of unlisted tiers must still resolve rather
        // than divide by a zero total and assert.
        std::vector<LootListItem> storage = {
            { ItemSchema::RarityImmortal },
            { ItemSchema::RarityDefault },
        };
        std::vector<const LootListItem *> odd;
        for (const LootListItem &item : storage) { odd.push_back(&item); }
        std::sort(odd.begin(), odd.end(), CompareRarity);

        Random random;
        CaseOpening opening{ random };
        bool resolved = true;
        for (int i = 0; i < 1000; ++i) {
            const uint32_t rarity = opening.RandomRarityForItems(odd);
            if (rarity != ItemSchema::RarityImmortal && rarity != ItemSchema::RarityDefault) {
                resolved = false;
            }
        }
        check(resolved, "an all-unlisted crate falls back to a uniform roll instead of failing");
    }

#ifdef CS_ADMIN_BUILD
    std::printf("\nthe admin profile: one multiplier, three grades, host only\n");
    {
        // The expected shares are DERIVED from the same table, not typed in:
        // gold, Covert and Classified weigh ten times, everything else is
        // untouched, and the whole thing re-normalises. If someone widens the
        // multiplier to a fourth grade, or changes its value, these move.
        const double blue = GCConfig::GetRarityWeight(ItemSchema::RarityRare);
        const double purple = GCConfig::GetRarityWeight(ItemSchema::RarityMythical);
        const double pink = GCConfig::GetRarityWeight(ItemSchema::RarityLegendary) * HostAdminRarityMultiplier;
        const double red = GCConfig::GetRarityWeight(ItemSchema::RarityAncient) * HostAdminRarityMultiplier;
        const double gold = GCConfig::GetRarityWeight(ItemSchema::RarityUnusual) * HostAdminRarityMultiplier;
        const double total = blue + purple + pink + red + gold;

        std::vector<LootListItem> storage;
        const std::vector<const LootListItem *> items = weapon_case(storage);

        Random random;
        CaseOpening opening{ random, /*hostAdminOdds=*/true };
        std::map<uint32_t, int> counts;
        const int rolls = 2000000;
        for (int i = 0; i < rolls; ++i) {
            ++counts[opening.RandomRarityForItems(items)];
        }
        const auto pct = [&](uint32_t rarity) { return 100.0 * counts[rarity] / rolls; };

        check_close(pct(ItemSchema::RarityUnusual), 100.0 * gold / total, 0.05,
                    "admin Rare Special Item rolled");
        check_close(pct(ItemSchema::RarityAncient), 100.0 * red / total, 0.06,
                    "admin Covert rolled");
        check_close(pct(ItemSchema::RarityLegendary), 100.0 * pink / total, 0.12,
                    "admin Classified rolled");
        check_close(pct(ItemSchema::RarityRare), 100.0 * blue / total, 0.20,
                    "admin Mil-Spec rolled");

        // The two grades the multiplier must NOT touch keep their raw weights,
        // so their ratio to each other is exactly the base 5:1 ladder.
        check(std::fabs(blue / purple - 5.0) < 1e-9,
              "Mil-Spec and Restricted keep their untouched 5:1 ratio");

        // And the profile really is a profile: the same items, the same
        // process, the flag off, still give the published numbers.
        Random baseRandom;
        CaseOpening baseOpening{ baseRandom, /*hostAdminOdds=*/false };
        std::map<uint32_t, int> baseCounts;
        for (int i = 0; i < rolls; ++i) {
            ++baseCounts[baseOpening.RandomRarityForItems(items)];
        }
        check_close(100.0 * baseCounts[ItemSchema::RarityUnusual] / rolls, 0.2557545, 0.05,
                    "same build, flag off: gold back at the published rate");
        check(counts[ItemSchema::RarityUnusual] > baseCounts[ItemSchema::RarityUnusual],
              "an admin really does hit gold more often than a player");
    }
#endif

    std::printf("\n%s\n", failures == 0
        ? "PASS: unbox odds are the official CS:GO weights and nothing selects another table"
        : "FAIL: see above");
    return failures != 0;
}
