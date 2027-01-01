#pragma once

// What every player's equipped items look like, shared with the match so
// their skins and stickers can be made before anyone sees them (24 Oct 2026).
//
// The first time a client sees another player's gun, the game makes its
// skin (a composited texture and material) and two materials per sticker on
// the spot (CEconEntity::InitializeAttributes): measured at 58 ms in one
// frame on the owner's PC (ENGINE_PERFORMANCE.md, the item/sticker material hitch),
// and with ten sticker slots a gun has twice the sticker materials it had.
// The game itself does this ahead of time only for the player's own
// loadout. So the server's GC, which already notes what each client is
// showing the match (ServerGC::ShapeForGame), passes on to every other
// csgo_gc client the attributes those items reach the game with -- after
// FitNetworkedAttributes, so exactly what the client will be given -- and
// the client makes the same skins and sticker materials in a quiet moment
// (ClientItemPrewarm). The game then finds them already made.
//
//   server's GC --k_EMsgNetworkItemLooks--> every other player's GC
//
// Only items with a paint kit or a sticker, and only the attributes the
// materials are made from: the paint kit, its seed and wear, and each
// sticker slot's id, wear, scale and rotation. Nothing here is a secret: it
// is what the game shows every player anyway, a moment later.
//
// Old clients log the message once as unhandled and drop it. Neither side
// breaks.
//
// Header-only: included by the client GC and the server GC.

#include "gc_message.h"
#include "sticker_placement.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

namespace ItemLooks
{

constexpr uint32_t Version = 1;

// Per owner: both teams' loadouts are far below this.
constexpr uint32_t MaxLooks = 64;
// Per item: 3 for the paint, 4 for each of ten sticker slots.
constexpr uint32_t MaxAttributes = 43;

constexpr uint32_t AttributePaintKit = 6;  // "set item texture prefab"
constexpr uint32_t AttributeSeed = 7;      // "set item texture seed"
constexpr uint32_t AttributeWear = 8;      // "set item texture wear"

struct Attribute
{
    uint32_t defIndex = 0;
    uint32_t bits = 0; // the attribute's four value bytes, as the game is given them
};

struct Look
{
    uint64_t itemId = 0;
    uint32_t defIndex = 0;
    std::vector<Attribute> attributes; // sorted by defIndex
};

// One of the attributes the materials are made from.
inline bool Wanted(uint32_t def)
{
    if (def == AttributePaintKit || def == AttributeSeed || def == AttributeWear)
    {
        return true;
    }
    for (uint32_t slot = 0; slot < static_cast<uint32_t>(StickerPlacement::Slots); slot++)
    {
        for (int kind = 0; kind < 4; kind++)
        {
            if (def == StickerPlacement::StickerAttribute(slot, kind))
            {
                return true;
            }
        }
    }
    return false;
}

// Whether a look is worth making: a paint kit, or a sticker in any slot.
inline bool Worth(const Look &look)
{
    for (const Attribute &attribute : look.attributes)
    {
        if (attribute.bits == 0)
        {
            continue;
        }
        if (attribute.defIndex == AttributePaintKit)
        {
            return true;
        }
        if (StickerPlacement::StickerSlotOfAttribute(attribute.defIndex) >= 0)
        {
            return true;
        }
    }
    return false;
}

inline bool SameLook(const Look &a, const Look &b)
{
    if (a.itemId != b.itemId || a.defIndex != b.defIndex || a.attributes.size() != b.attributes.size())
    {
        return false;
    }
    for (size_t i = 0; i < a.attributes.size(); i++)
    {
        if (a.attributes[i].defIndex != b.attributes[i].defIndex || a.attributes[i].bits != b.attributes[i].bits)
        {
            return false;
        }
    }
    return true;
}

inline bool Same(const std::vector<Look> &a, const std::vector<Look> &b)
{
    if (a.size() != b.size())
    {
        return false;
    }
    for (size_t i = 0; i < a.size(); i++)
    {
        if (!SameLook(a[i], b[i]))
        {
            return false;
        }
    }
    return true;
}

inline void Sort(Look &look)
{
    std::sort(look.attributes.begin(), look.attributes.end(),
        [](const Attribute &x, const Attribute &y) { return x.defIndex < y.defIndex; });
}

// count, then per look: item id, definition, attribute count, then
// (definition, bits) per attribute
inline void WriteLooks(GCMessageWrite &write, const std::vector<Look> &looks)
{
    const uint32_t count = static_cast<uint32_t>(std::min<size_t>(looks.size(), MaxLooks));
    write.WriteUint32(count);
    for (uint32_t i = 0; i < count; i++)
    {
        const Look &look = looks[i];
        const uint32_t attributes = static_cast<uint32_t>(std::min<size_t>(look.attributes.size(), MaxAttributes));
        write.WriteUint64(look.itemId);
        write.WriteUint32(look.defIndex);
        write.WriteUint32(attributes);
        for (uint32_t a = 0; a < attributes; a++)
        {
            write.WriteUint32(look.attributes[a].defIndex);
            write.WriteUint32(look.attributes[a].bits);
        }
    }
}

// The look of an item as the game is given it (its four-byte wanted
// attributes, sorted). For the server's GC the item after
// FitNetworkedAttributes; for the client's solo test its own items.
inline Look LookOfItem(const CSOEconItem &item)
{
    Look look;
    look.itemId = item.id();
    look.defIndex = item.def_index();
    for (const CSOEconItemAttribute &attribute : item.attribute())
    {
        if (Wanted(attribute.def_index()) && attribute.value_bytes().size() == sizeof(uint32_t)
            && look.attributes.size() < MaxAttributes)
        {
            Attribute wanted;
            wanted.defIndex = attribute.def_index();
            memcpy(&wanted.bits, attribute.value_bytes().data(), sizeof(wanted.bits));
            look.attributes.push_back(wanted);
        }
    }
    Sort(look);
    return look;
}

// Reads what WriteLooks wrote, keeping only wanted attributes and looks
// worth making. False for a malformed message.
inline bool ReadLooks(GCMessageRead &read, std::vector<Look> &looks)
{
    looks.clear();
    const uint32_t count = read.ReadUint32();
    if (!read.IsValid() || count > MaxLooks)
    {
        return false;
    }
    looks.reserve(count);
    for (uint32_t i = 0; i < count; i++)
    {
        Look look;
        look.itemId = read.ReadUint64();
        look.defIndex = read.ReadUint32();
        const uint32_t attributes = read.ReadUint32();
        if (!read.IsValid() || attributes > MaxAttributes)
        {
            looks.clear();
            return false;
        }
        for (uint32_t a = 0; a < attributes; a++)
        {
            Attribute attribute;
            attribute.defIndex = read.ReadUint32();
            attribute.bits = read.ReadUint32();
            if (Wanted(attribute.defIndex))
            {
                look.attributes.push_back(attribute);
            }
        }
        if (!read.IsValid())
        {
            looks.clear();
            return false;
        }
        Sort(look);
        if (look.defIndex && Worth(look))
        {
            looks.push_back(std::move(look));
        }
    }
    return true;
}

} // namespace ItemLooks
