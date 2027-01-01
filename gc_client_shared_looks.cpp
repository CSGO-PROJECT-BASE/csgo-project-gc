// Sticker placements, other players' skins and the menu charm, passed on so they are ready before they are
// seen.
// Part of the class in gc_client.h; split out of gc_client.cpp on 19 Dec 2026.

#include "stdafx.h"
#include "gc_client.h"
#include "game_stats.h"
#include "graffiti.h"
#include "keyvalue.h"
#include "mint_bridge.h"
#include "networking_shared.h"
#include "random.h"
#include "client_stickers.h"
#include "client_item_prewarm.h"
#include "client_progress.h" // the after-match coach for the stats screen (2 Nov 2026)
#include "cs2_items.h"
#include "item_looks.h"
#include "charm_placement.h" // the main menu's charm (PushMenuCharms, 7 Dec 2026)

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem> // 7 Oct 2026: the price sheet's "has it changed" check

// Exact sticker placements, shared with the match (sticker_sheet.h, 21 Oct
// 2026).
void ClientGC::UpdateStickerSheet(bool resend)
{
    std::vector<StickerSheet::Entry> entries;
    m_inventory.BuildStickerSheet(entries);
    const bool changed = !StickerSheet::Same(entries, m_stickerSheet);
    if (changed)
    {
        m_stickerSheet = entries;
        // the player's own crafts too: a craft made in the launcher's sticker
        // studio has never been seen in the game, and its first deploy would
        // otherwise make its models
        PrewarmStickers(entries);
    }
    // (a resend is the server asking for our cache: sent whether or not the
    // session flag is up yet -- the main thread raises it a moment after the
    // handshake, and the cache itself is never held back for it either)
    if (resend || (changed && ServerSessionActive()))
    {
        GCMessageWrite write{ k_EMsgNetworkStickerSheet };
        write.WriteUint32(StickerSheet::Version);
        StickerSheet::WriteEntries(write, entries);
        PostToHost(HostEvent::NetMessage, 0, write.Data(), write.Size());
    }
}

// Another player's sheet, from the server: their placed stickers drawn from
// the exact placements, and their models made ahead of time.
void ClientGC::StickerSheets(GCMessageRead &messageRead)
{
    const uint32_t version = messageRead.ReadUint32();
    const uint64_t owner = messageRead.ReadUint64();
    std::vector<StickerSheet::Entry> entries;
    if (!messageRead.IsValid() || !owner || version != StickerSheet::Version
        || !StickerSheet::ReadEntries(messageRead, entries))
    {
        Platform::Print("ClientGC: a sticker sheet from the server could not be read (version %u), ignoring it\n", version);
        return;
    }
    if (owner == m_steamId)
    {
        return; // our own: we know it better
    }
    std::vector<ClientStickers::OtherPlacement> placements;
    placements.reserve(entries.size());
    for (const StickerSheet::Entry &entry : entries)
    {
        ClientStickers::OtherPlacement placed;
        placed.itemId = entry.itemId;
        placed.slot = entry.slot;
        placed.value = entry.value;
        placements.push_back(placed);
    }
    ClientStickers::SetOthersPlacements(owner, placements);
    PrewarmStickers(entries);
    Platform::Print("ClientGC: %llu's sticker placements: %u\n", static_cast<unsigned long long>(owner),
        static_cast<unsigned>(entries.size()));
}

// Another player's item looks, from the server: their skins and sticker
// materials made ahead of time (ClientItemPrewarm).
void ClientGC::ReceiveItemLooks(GCMessageRead &messageRead)
{
    const uint32_t version = messageRead.ReadUint32();
    const uint64_t owner = messageRead.ReadUint64();
    std::vector<ItemLooks::Look> looks;
    if (!messageRead.IsValid() || !owner || version != ItemLooks::Version || !ItemLooks::ReadLooks(messageRead, looks))
    {
        Platform::Print("ClientGC: item looks from the server could not be read (version %u), ignoring them\n", version);
        return;
    }
    if (owner == m_steamId)
    {
        return; // our own: the game makes those itself
    }
    PrewarmLooks(owner, looks);
}

// Gets other players' guns ready before they are seen, from the look list the
// server sends.
void ClientGC::PrewarmLooks(uint64_t owner, const std::vector<ItemLooks::Look> &looks) const
{
    std::vector<ClientItemPrewarm::Look> made;
    made.reserve(looks.size());
    for (const ItemLooks::Look &look : looks)
    {
        // a gun, a knife or a painted item (gloves); not an agent's patches
        const ItemInfo *info = m_inventory.GetItemSchema().ItemInfoByDefIndex(look.defIndex);
        ClientItemPrewarm::Look out;
        out.defIndex = look.defIndex;
        for (const ItemLooks::Attribute &attribute : look.attributes)
        {
            char name[48] = {};
            if (attribute.defIndex == ItemLooks::AttributePaintKit)
            {
                snprintf(name, sizeof(name), "set item texture prefab");
                out.painted = out.painted || attribute.bits != 0;
            }
            else if (attribute.defIndex == ItemLooks::AttributeSeed)
            {
                snprintf(name, sizeof(name), "set item texture seed");
            }
            else if (attribute.defIndex == ItemLooks::AttributeWear)
            {
                snprintf(name, sizeof(name), "set item texture wear");
            }
            else
            {
                static const char *const kinds[] = { "id", "wear", "scale", "rotation" };
                for (uint32_t slot = 0; slot < static_cast<uint32_t>(StickerPlacement::Slots) && !name[0]; slot++)
                {
                    for (int kind = 0; kind < 4; kind++)
                    {
                        if (attribute.defIndex == StickerPlacement::StickerAttribute(slot, kind))
                        {
                            snprintf(name, sizeof(name), "sticker slot %u %s", slot, kinds[kind]);
                            break;
                        }
                    }
                }
            }
            if (name[0])
            {
                out.attributes.emplace_back(name, attribute.bits);
            }
        }
        if (!info || (info->m_viewModel.empty() && !out.painted))
        {
            continue;
        }
        // 5 Dec 2026: which side can use it, so only the side the owner is on
        // gets made (ClientItemPrewarm). Both when the schema names neither.
        if (info->m_usedByTerrorists || info->m_usedByCounterTerrorists)
        {
            out.forT = info->m_usedByTerrorists;
            out.forCT = info->m_usedByCounterTerrorists;
        }
        made.push_back(std::move(out));
    }
    Platform::Print("ClientGC: %llu's item looks: %u (%u to make)\n", static_cast<unsigned long long>(owner),
        static_cast<unsigned>(looks.size()), static_cast<unsigned>(made.size()));
    ClientItemPrewarm::SetLooks(owner, std::move(made));
}

// The charm on each equipped gun, by the gun's model (7 Dec 2026). The main menu's agent holds one of
// the player's equipped guns, but the game draws it with nothing that says which item it is: the
// client side (ClientStickers) matches the model it draws to these, and hangs that gun's charm on it.
void ClientGC::PushMenuCharms() const
{
    std::vector<ClientStickers::MenuCharm> charms;
    m_inventory.ForEachEquippedItem([&](const CSOEconItem &item) {
        ClientStickers::MenuCharm charm;
        for (const CSOEconItemAttribute &attribute : item.attribute())
        {
            uint32_t value = 0;
            if (attribute.value_bytes().size() != sizeof(value))
            {
                continue;
            }
            memcpy(&value, attribute.value_bytes().data(), sizeof(value));
            if (attribute.def_index() == CharmPlacement::AttributeId)
            {
                charm.charmId = value;
            }
            else if (attribute.def_index() == CharmPlacement::AttributeSticker)
            {
                charm.sticker = value;
            }
            else if (attribute.def_index() == CharmPlacement::AttributePlacement)
            {
                charm.placement = value;
            }
        }
        if (!charm.charmId)
        {
            return;
        }
        const ItemInfo *info = m_inventory.GetItemSchema().ItemInfoByDefIndex(item.def_index());
        if (!info || info->m_viewModel.empty())
        {
            return;
        }
        charm.viewModel = info->m_viewModel;
        for (const CSOEconItemEquipped &equipped : item.equipped_state())
        {
            charm.teams |= 1u << (equipped.new_class() & 31);
        }
        charms.push_back(std::move(charm));
    });
    ClientStickers::SetMenuCharms(std::move(charms));
}

// Gets other players' sticker models ready before they are seen.
void ClientGC::PrewarmStickers(const std::vector<StickerSheet::Entry> &entries) const
{
    std::vector<ClientStickers::PrewarmJob> jobs;
    for (const StickerSheet::Entry &entry : entries)
    {
        const ItemInfo *info = m_inventory.GetItemSchema().ItemInfoByDefIndex(entry.defIndex);
        if (!info || info->m_viewModel.empty() || info->m_stickerGeometry[entry.slot].empty())
        {
            continue;
        }
        ClientStickers::PrewarmJob job;
        job.gunModel = info->m_viewModel;
        for (int slot = 0; slot < StickerPlacement::Slots; slot++)
        {
            job.geometry[slot] = info->m_stickerGeometry[slot];
        }
        job.slot = entry.slot;
        job.value = entry.value;
        jobs.push_back(std::move(job));
    }
    ClientStickers::Prewarm(std::move(jobs));
}
