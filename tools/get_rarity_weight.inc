float GCConfig::GetRarityWeight(uint32_t rarity)
{
    for (const RarityWeight &weight : RarityWeights)
    {
        if (weight.rarity == rarity)
        {
            return weight.weight;
        }
    }

    // A rarity the table does not list (RarityDefault, RarityImmortal) simply
    // never drops, exactly as before.
    return 0;
}
