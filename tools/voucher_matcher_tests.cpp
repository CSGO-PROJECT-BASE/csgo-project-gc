// Compares the voucher matcher that ships (voucher.cpp, hash-map buckets
// built once per voucher, 7 Oct 2026) against the matcher it replaced, on
// thousands of made-up vouchers. The old matcher is kept HERE, word for word,
// as the reference: if the two ever give a different answer for the same
// voucher and the same items in the same order, this fails.
//
// Both ways of making the new matcher are checked: from the entries (tests
// and tools) and from a MatchIndex kept between messages (the game server).
// The kept index is also used for several "messages" in a row, to show that
// one message's matches never use up entries for the next.
//
// Run with tools/run_voucher_matcher_tests.sh.

#include "voucher.cpp"

#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace
{

// ---- the matcher as it was before 7 Oct 2026, unchanged ---------------------
class OldMatcher
{
public:
    explicit OldMatcher(const std::vector<VoucherEntry> &entries)
    {
        for (const VoucherEntry &entry : entries)
        {
            std::string key = entry.MatchKey();
            Bucket *bucket = nullptr;
            for (auto &pair : m_buckets)
            {
                if (pair.first == key)
                {
                    bucket = &pair.second;
                    break;
                }
            }
            if (!bucket)
            {
                m_buckets.emplace_back(std::move(key), Bucket{});
                bucket = &m_buckets.back().second;
            }
            bucket->seeds.push_back(entry.seed);
        }
    }

    bool Take(const VoucherEntry &item)
    {
        std::string key = item.MatchKey();
        for (auto &pair : m_buckets)
        {
            if (pair.first != key)
            {
                continue;
            }
            std::vector<int32_t> &seeds = pair.second.seeds;
            for (size_t i = 0; i < seeds.size(); i++)
            {
                if (seeds[i] == item.seed)
                {
                    seeds.erase(seeds.begin() + i);
                    return true;
                }
            }
            for (size_t i = 0; i < seeds.size(); i++)
            {
                if (seeds[i] == VoucherEntry::AnySeed)
                {
                    seeds.erase(seeds.begin() + i);
                    return true;
                }
            }
            return false;
        }
        return false;
    }

private:
    struct Bucket
    {
        std::vector<int32_t> seeds;
    };
    std::vector<std::pair<std::string, Bucket>> m_buckets;
};

int g_checks = 0;
int g_failures = 0;

// A made-up entry from a SMALL space of looks, so the same look turns up many
// times (multiplicity), with and without wildcard seeds.
VoucherEntry RandomEntry(std::mt19937 &rng, bool allowWildcard)
{
    VoucherEntry entry;
    entry.defIndex = 1 + rng() % 6;
    entry.paintKit = rng() % 4;
    const unsigned seedKind = rng() % 10;
    entry.seed = (allowWildcard && seedKind == 0) ? VoucherEntry::AnySeed : static_cast<int32_t>(rng() % 5);
    entry.hasWear = (rng() % 3) != 0;
    if (entry.hasWear)
    {
        const float wear = static_cast<float>(rng() % 4) * 0.125f;
        std::memcpy(&entry.wearBits, &wear, sizeof(wear));
    }
    entry.statTrak = (rng() % 4) == 0;
    if (rng() % 5 == 0)
    {
        entry.customName = (rng() % 2) ? "one" : "two \"quoted\"";
    }
    if (rng() % 4 == 0)
    {
        entry.stickers[rng() % VoucherEntry::StickerSlots] = 1 + rng() % 3;
    }
    return entry;
}

void CompareOnce(std::mt19937 &rng, size_t entryCount, size_t itemCount)
{
    std::vector<VoucherEntry> entries;
    for (size_t i = 0; i < entryCount; i++)
    {
        entries.push_back(RandomEntry(rng, /*allowWildcard=*/true));
    }

    const Voucher::MatchIndex kept{ entries };

    // three "messages" against the same kept index
    for (int message = 0; message < 3; message++)
    {
        std::vector<VoucherEntry> items;
        for (size_t i = 0; i < itemCount; i++)
        {
            // half the time an item that IS in the voucher (so matches happen), else a random one
            if (!entries.empty() && rng() % 2)
            {
                VoucherEntry item = entries[rng() % entries.size()];
                if (item.seed == VoucherEntry::AnySeed)
                {
                    item.seed = static_cast<int32_t>(rng() % 5); // an item always has a real seed
                }
                items.push_back(item);
            }
            else
            {
                items.push_back(RandomEntry(rng, /*allowWildcard=*/false));
            }
        }

        OldMatcher before{ entries };
        Voucher::Matcher fromEntries{ entries };
        Voucher::Matcher fromIndex{ kept };

        for (size_t i = 0; i < items.size(); i++)
        {
            const bool want = before.Take(items[i]);
            const bool gotEntries = fromEntries.Take(items[i]);
            const bool gotIndex = fromIndex.Take(items[i]);
            g_checks++;
            if (want != gotEntries || want != gotIndex)
            {
                g_failures++;
                if (g_failures <= 10)
                {
                    std::printf("  FAIL  %zu entries, message %d, item %zu (%s): old %d, new from entries %d, new from kept index %d\n",
                        entryCount, message, i, items[i].Canonical().c_str(), want, gotEntries, gotIndex);
                }
            }
        }
    }
}

} // namespace

int main()
{
    std::mt19937 rng{ 20261007 };

    std::printf("== the new matcher gives the old matcher's answers ==\n");
    CompareOnce(rng, 0, 5);          // an empty voucher
    for (int round = 0; round < 4000; round++)
    {
        CompareOnce(rng, rng() % 40, rng() % 60);
    }
    for (int round = 0; round < 20; round++)
    {
        CompareOnce(rng, 1500 + rng() % 500, 400); // inventory-sized
    }

    // a copied matcher must stand on its own (it carries its own index)
    {
        std::vector<VoucherEntry> entries{ RandomEntry(rng, false) };
        Voucher::Matcher first{ entries };
        Voucher::Matcher second = first;
        g_checks += 3;
        if (!first.Take(entries[0]) || !second.Take(entries[0]) || second.Take(entries[0]))
        {
            g_failures++;
            std::printf("  FAIL  a copied matcher did not behave as its own matcher\n");
        }
    }

    std::printf("\n%d checks, %d failure(s)\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
