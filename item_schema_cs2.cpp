// CS2 items among the ordinary ones: which gun model a skin is shown on, its colours per seed and its
// overlay.
// Part of the class in item_schema.h; split out of item_schema.cpp on 19 Dec 2026.

#include "stdafx.h"
#include "item_schema.h"
#include "config.h"
#include "keyvalue.h"
#include "random.h"

#include <cstdio>  // M24: snprintf for the schema hash
#include <cstring> // strlen (sticker placement hash)

// ---- CS2 ports as ordinary items (6 Nov 2026, see the header) ---------------

// alternate_icons2 > weapon_icons -> m_cs2MeshDefs (Cs2MeshDefIndex)
void ItemSchema::ParseCs2MeshIcons(const KeyValue *alternateIconsKey)
{
    m_cs2MeshDefs.clear();
    m_cs2MeshItems.clear();
    const KeyValue *iconsKey = alternateIconsKey ? alternateIconsKey->GetSubkey("weapon_icons") : nullptr;
    if (!iconsKey)
    {
        return;
    }
    constexpr std::string_view prefix = "econ/default_generated/";
    for (const KeyValue &iconKey : *iconsKey)
    {
        const std::string_view keyText = iconKey.Name();
        uint64_t id = 0;
        const std::from_chars_result parsed = std::from_chars(keyText.data(), keyText.data() + keyText.size(), id);
        if (parsed.ec != std::errc{} || !id)
        {
            continue;
        }
        const uint32_t stockDef = static_cast<uint32_t>(id >> 16);
        const uint32_t kit = static_cast<uint32_t>((id & 0xffff) >> 2);
        if (!kit || !stockDef || stockDef >= 1000)
        {
            continue; // the CS2 Doppler knives (500+) have no 9000 + N item either; checked below
        }
        const auto mesh = m_itemInfo.find(9000 + stockDef);
        if (mesh == m_itemInfo.end() || mesh->second.m_name.empty() || !m_itemInfo.count(stockDef))
        {
            continue;
        }
        const std::string_view path = iconKey.GetString("icon_path");
        const std::string &meshName = mesh->second.m_name;
        if (path.size() > prefix.size() + meshName.size() && path.substr(0, prefix.size()) == prefix &&
            path.substr(prefix.size(), meshName.size()) == meshName && path[prefix.size() + meshName.size()] == '_')
        {
            m_cs2MeshDefs[(static_cast<uint64_t>(stockDef) << 32) | kit] = 9000 + stockDef;
            m_cs2MeshItems.insert(9000 + stockDef);
        }
    }
}

uint32_t ItemSchema::Cs2MeshDefIndex(uint32_t defIndex, uint32_t paintKit) const
{
    if (!paintKit || defIndex == 0 || defIndex >= 1000)
    {
        return defIndex;
    }
    const auto it = m_cs2MeshDefs.find((static_cast<uint64_t>(defIndex) << 32) | paintKit);
    return it == m_cs2MeshDefs.end() ? defIndex : it->second;
}

// paint kit "<name>" -> "<name>_cs2", where both exist (Cs2LookOf)
void ItemSchema::IndexCs2Looks()
{
    m_cs2Looks.clear();
    constexpr std::string_view tail = "_cs2";
    for (const auto &entry : m_paintKitInfo)
    {
        const std::string &name = entry.first;
        if (name.size() <= tail.size() || name.compare(name.size() - tail.size(), tail.size(), tail) != 0)
        {
            continue;
        }
        const auto stock = m_paintKitInfo.find(name.substr(0, name.size() - tail.size()));
        if (stock != m_paintKitInfo.end())
        {
            m_cs2Looks[stock->second.m_defIndex] = &entry.second;
        }
    }
}

const PaintKitInfo *ItemSchema::Cs2LookOf(const LootListItem &item) const
{
    if (item.type != LootListItemPaintable || !item.paintKitInfo || item.CaseRarity() != RarityUnusual)
    {
        return nullptr;
    }
    const auto it = m_cs2Looks.find(item.paintKitInfo->m_defIndex);
    return it == m_cs2Looks.end() ? nullptr : it->second;
}

uint32_t ItemSchema::StockDefIndex(uint32_t defIndex) const
{
    // Only the CS2-mesh items: the operation's 9901-9979 have stock 901-979 too.
    return m_cs2MeshItems.count(defIndex) ? defIndex - 9000 : defIndex;
}

// every paint kit with a "cs2_composite_name" (Cs2Items::SetCompositeNames)
std::vector<std::pair<uint32_t, std::string>> ItemSchema::PaintKitCompositeNames() const
{
    std::vector<std::pair<uint32_t, std::string>> out;
    for (const auto &entry : m_paintKitInfo)
    {
        if (!entry.second.m_compositeName.empty())
        {
            out.emplace_back(entry.second.m_defIndex, entry.second.m_compositeName);
        }
    }
    return out;
}

// every paint kit with a "cs2_seed_variant" (Cs2Items::SetSeedVariants)
std::vector<Cs2Items::SeedVariant> ItemSchema::PaintKitSeedVariants() const
{
    std::vector<Cs2Items::SeedVariant> out;
    for (const auto &entry : m_paintKitInfo)
    {
        const PaintKitInfo &info = entry.second;
        if (info.m_seedVariantOf)
        {
            Cs2Items::SeedVariant variant;
            variant.parent = info.m_seedVariantOf;
            variant.variant = info.m_defIndex;
            variant.draw = info.m_seedVariantDraw;
            variant.rollMin = info.m_seedVariantRollMin;
            variant.rollMax = info.m_seedVariantRollMax;
            variant.lo = info.m_seedVariantLo;
            variant.hi = info.m_seedVariantHi;
            out.push_back(variant);
        }
    }
    return out;
}

// every paint kit with a "cs2_overlay_model" (and material)
std::vector<PaintKitOverlay> ItemSchema::PaintKitOverlays() const
{
    std::vector<PaintKitOverlay> out;
    for (const auto &entry : m_paintKitInfo)
    {
        const PaintKitInfo &kit = entry.second;
        if (!kit.m_overlayModel.empty() && !kit.m_overlayMaterial.empty())
        {
            out.push_back(PaintKitOverlay{ kit.m_defIndex, kit.m_overlayModel, kit.m_overlayMaterial });
        }
    }
    return out;
}
