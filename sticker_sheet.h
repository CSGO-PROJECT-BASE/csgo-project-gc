#pragma once

// The exact sticker placements, shared with the match (21 Oct 2026).
//
// A placement is four floats per slot, kept by the owner's GC with the item
// (sticker_placement.h). What reaches OTHER players through the game is only
// the packed copy on the item (attribute 280 + slot: an eighth of a unit and
// 2.8 degrees a step), and on a gun with ten stickers even that may not fit
// the 32 attributes an item can carry over the network. So the exact floats
// travel beside the game, on csgo_gc's own channel:
//
//   owner's GC  --k_EMsgNetworkStickerSheet-->  server's GC
//   server's GC --k_EMsgNetworkStickerSheets--> every other player's GC
//
// The owner sends a sheet of every placed sticker on its EQUIPPED items
// (the only ones anyone else sees) when its cache goes to the server and
// whenever the sheet changes. The server passes on only entries for items
// that owner is showing the match, in slots that hold a sticker -- so a sheet
// can move no one's stickers but the sender's own -- and gives a player who
// joins every sheet it holds. The receiving GC hands the placements to the
// game's sticker code (ClientStickers::SetOthersPlacements) and has the
// sticker models for them made ahead of time (ClientStickers::Prewarm), so
// nobody's first look at a craft costs a frame.
//
// Placements are cosmetic and every value is clamped to what the editor
// allows (Clean), so a tampered sheet can only do what the editor can.
//
// Old servers log the client's sheet once as an unhandled message and drop
// it; old clients log the server's the same way. Neither breaks.
//
// Header-only: included by the client GC, the server GC and the inventory.

#include "gc_message.h"
#include "sticker_placement.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

namespace StickerSheet
{

constexpr uint32_t Version = 1;

// 64 equipped items of ten slots: far past any real loadout, and a sheet
// this size is still only ~20 KB.
constexpr uint32_t MaxEntries = 640;

struct Entry
{
    uint64_t itemId = 0;
    uint32_t defIndex = 0;
    uint32_t slot = 0;
    StickerPlacement::Value value;
};

inline bool Less(const Entry &a, const Entry &b)
{
    return a.itemId != b.itemId ? a.itemId < b.itemId : a.slot < b.slot;
}

inline bool SameEntry(const Entry &a, const Entry &b)
{
    return a.itemId == b.itemId && a.defIndex == b.defIndex && a.slot == b.slot && a.value.across == b.value.across
        && a.value.up == b.value.up && a.value.rotate == b.value.rotate && a.value.size == b.value.size;
}

inline bool Same(const std::vector<Entry> &a, const std::vector<Entry> &b)
{
    if (a.size() != b.size())
    {
        return false;
    }
    for (size_t i = 0; i < a.size(); i++)
    {
        if (!SameEntry(a[i], b[i]))
        {
            return false;
        }
    }
    return true;
}

// Clamped to the editor's ranges (as StickerPlacement::FromText does); false
// for an entry that cannot be one (no item, no such slot, not a number).
inline bool Clean(Entry &entry)
{
    StickerPlacement::Value &v = entry.value;
    if (!entry.itemId || entry.slot >= static_cast<uint32_t>(StickerPlacement::Slots))
    {
        return false;
    }
    if (!(v.across == v.across) || !(v.up == v.up) || !(v.rotate == v.rotate) || !(v.size == v.size)) // NaN
    {
        return false;
    }
    using namespace StickerPlacement;
    v.across = v.across < -AcrossMax ? -AcrossMax : (v.across > AcrossMax ? AcrossMax : v.across);
    v.up = v.up < -UpMax ? -UpMax : (v.up > UpMax ? UpMax : v.up);
    if (!(v.rotate >= 0.0f && v.rotate < 360.0f))
    {
        float degrees = std::fmod(v.rotate, 360.0f);
        if (!(degrees == degrees))
        {
            return false; // infinite
        }
        v.rotate = degrees < 0.0f ? degrees + 360.0f : degrees;
    }
    v.size = v.size < SizeMin ? SizeMin : (v.size > SizeMax ? SizeMax : v.size);
    return true;
}

inline void WriteFloat(GCMessageWrite &write, float value)
{
    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));
    write.WriteUint32(bits);
}

inline float ReadFloat(GCMessageRead &read)
{
    const uint32_t bits = read.ReadUint32();
    float value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

// count, then per entry: item id, definition, slot, across, up, rotate, size
inline void WriteEntries(GCMessageWrite &write, const std::vector<Entry> &entries)
{
    const uint32_t count = static_cast<uint32_t>(std::min<size_t>(entries.size(), MaxEntries));
    write.WriteUint32(count);
    for (uint32_t i = 0; i < count; i++)
    {
        const Entry &entry = entries[i];
        write.WriteUint64(entry.itemId);
        write.WriteUint32(entry.defIndex);
        write.WriteUint32(entry.slot);
        WriteFloat(write, entry.value.across);
        WriteFloat(write, entry.value.up);
        WriteFloat(write, entry.value.rotate);
        WriteFloat(write, entry.value.size);
    }
}

// Reads what WriteEntries wrote; the entries that cannot be one are dropped,
// the rest clamped and sorted. False for a malformed message.
inline bool ReadEntries(GCMessageRead &read, std::vector<Entry> &entries)
{
    entries.clear();
    const uint32_t count = read.ReadUint32();
    if (!read.IsValid() || count > MaxEntries)
    {
        return false;
    }
    entries.reserve(count);
    for (uint32_t i = 0; i < count; i++)
    {
        Entry entry;
        entry.itemId = read.ReadUint64();
        entry.defIndex = read.ReadUint32();
        entry.slot = read.ReadUint32();
        entry.value.across = ReadFloat(read);
        entry.value.up = ReadFloat(read);
        entry.value.rotate = ReadFloat(read);
        entry.value.size = ReadFloat(read);
        if (!read.IsValid())
        {
            entries.clear();
            return false;
        }
        if (Clean(entry))
        {
            entries.push_back(entry);
        }
    }
    std::sort(entries.begin(), entries.end(), Less);
    return true;
}

} // namespace StickerSheet
