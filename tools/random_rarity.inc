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
