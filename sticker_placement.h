#pragma once

// Free sticker placement, stored on the item (13 Oct 2026).
//
// Each sticker slot gets one extra item attribute, "sticker slot N placement"
// (def index 280 + N, stored_as_integer 1, defined in items_game.txt), holding
// the whole placement packed into 32 bits:
//
//   bit  31     set (0 = no placement: the game's own spot)
//   bits 0-8    across, signed, eighths of a unit    -32 .. +31.875
//   bits 9-16   up, signed, eighths of a unit        -16 .. +15.875
//   bits 17-23  rotate, 128 steps of 2.8125 degrees  0 .. 357.1875
//   bits 24-30  size, steps of 0.0125 from 0.5       0.5 .. 2.0 (0-120)
//
// One attribute per slot because an item may only carry 32 attributes over
// the network (MAX_ATTRIBUTES_PER_ITEM, fixed in both binaries), and a
// stickered StatTrak skin already uses about fifteen.
//
// The placement is COSMETIC and not part of the voucher: every value a
// 32-bit number can hold decodes to something inside the ranges above, so a
// tampered item can only do what the editor allows.
//
// across/up/rotate are in what you see: across = towards the sticker's right,
// up = towards its top, rotate = clockwise; size 1 = the game's size. The same
// numbers mean the same thing in first and third person (client_stickers.cpp).
//
// Since 20 Oct 2026 the packed attribute is only the copy OTHER players'
// clients get (and what a client falls back on). The placement itself is four
// floats, kept by the GC with the item and saved through the launcher and the
// host as text (ToText / FromText below): the "sticker_placements" block of
// the item's inventory.txt entry, "<slot>" "<across> <up> <rotate> <size>".
// The editor steps as finely as it likes (ctrl), the ranges are the ones
// above (AcrossMax, UpMax, SizeMin..SizeMax, rotate 0..360).
//
// No dependencies: compiled into csgo_gc (client and server) and meant to be
// shared with the host/launcher, so every side packs and unpacks the same way.

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace StickerPlacement
{

constexpr uint32_t AttributeSlot0 = 280; // + slot, slots 0-9 (280-289)
constexpr int Slots = 10;

// The sticker attributes of a slot: id, wear, scale, rotation. Slots 0-5 are
// the schema's own, 113 + 4N (137 on are tournament attributes); slots 6-9
// were added as 300 + 4(N - 6) ("sticker slot 6 id" .. "sticker slot 9
// rotation"). The client finds them by name, so only the GC needs this.
constexpr uint32_t StickerAttributeId0 = 113;
constexpr uint32_t StickerAttributeId6 = 300;
constexpr int StickerAttributeIsWear = 1;   // + this: wear; 2 scale; 3 rotation
inline uint32_t StickerAttribute(uint32_t slot, int kind = 0)
{
    return (slot < 6 ? StickerAttributeId0 + slot * 4 : StickerAttributeId6 + (slot - 6) * 4) + static_cast<uint32_t>(kind);
}
// The slot of a sticker id attribute, or -1
inline int StickerSlotOfAttribute(uint32_t def)
{
    if (def >= StickerAttributeId0 && def < StickerAttributeId0 + 6 * 4 && (def - StickerAttributeId0) % 4 == 0)
    {
        return static_cast<int>((def - StickerAttributeId0) / 4);
    }
    if (def >= StickerAttributeId6 && def < StickerAttributeId6 + 4 * 4 && (def - StickerAttributeId6) % 4 == 0)
    {
        return 6 + static_cast<int>((def - StickerAttributeId6) / 4);
    }
    return -1;
}
constexpr uint32_t SetBit = 0x80000000u;

constexpr float AcrossMax = 32.0f;
constexpr float UpMax = 16.0f;
constexpr float SizeMin = 0.5f;
constexpr float SizeMax = 2.0f;
constexpr float RotateStep = 360.0f / 128.0f;
// 0.0125 so that 1 (the game's size) is exact: 0.5 + 40 steps. It was 1.5/127
// until 14 Oct 2026, which made 1 read back as 0.996 (nothing stored yet then).
constexpr float SizeStep = 0.0125f;
constexpr int SizeSteps = 120;

struct Value
{
    float across = 0.0f;
    float up = 0.0f;
    float rotate = 0.0f;
    float size = 1.0f;
};

inline int ClampInt(int value, int low, int high)
{
    return value < low ? low : (value > high ? high : value);
}

inline uint32_t Encode(const Value &value)
{
    const int across = ClampInt(static_cast<int>(std::lround(value.across * 8.0f)), -256, 255);
    const int up = ClampInt(static_cast<int>(std::lround(value.up * 8.0f)), -128, 127);

    float degrees = std::fmod(value.rotate, 360.0f);
    if (degrees < 0.0f)
    {
        degrees += 360.0f;
    }
    const int rotate = static_cast<int>(std::lround(degrees / RotateStep)) & 0x7F;

    const int size = ClampInt(static_cast<int>(std::lround((value.size - SizeMin) / SizeStep)), 0, SizeSteps);

    return SetBit | (static_cast<uint32_t>(across) & 0x1FF) | ((static_cast<uint32_t>(up) & 0xFF) << 9)
        | (static_cast<uint32_t>(rotate) << 17) | (static_cast<uint32_t>(size) << 24);
}

// Turns the packed number of a sticker place back into place, size and turn.
inline bool Decode(uint32_t packed, Value &out)
{
    if (!(packed & SetBit))
    {
        return false;
    }

    int across = static_cast<int>(packed & 0x1FF);
    if (across & 0x100)
    {
        across -= 0x200;
    }
    int up = static_cast<int>((packed >> 9) & 0xFF);
    if (up & 0x80)
    {
        up -= 0x100;
    }

    out.across = static_cast<float>(across) / 8.0f;
    out.up = static_cast<float>(up) / 8.0f;
    out.rotate = static_cast<float>((packed >> 17) & 0x7F) * RotateStep;
    const int size = static_cast<int>((packed >> 24) & 0x7F);
    out.size = SizeMin + static_cast<float>(size < SizeSteps ? size : SizeSteps) * SizeStep;
    return true;
}

// The inventory.txt block that carries the exact placements of an item.
constexpr const char *FileBlock = "sticker_placements";

// "<across> <up> <rotate> <size>", four decimals: what the file, the
// launcher and the host carry. `out` must hold 64 characters.
inline void ToText(const Value &value, char *out, size_t size)
{
    snprintf(out, size, "%.4f %.4f %.4f %.4f", static_cast<double>(value.across), static_cast<double>(value.up),
        static_cast<double>(value.rotate), static_cast<double>(value.size));
}

// Reads the text form back, clamped to the ranges; false for anything else
// (then nothing is placed: the game's own spot).
inline bool FromText(const char *text, Value &out)
{
    float across = 0.0f, up = 0.0f, rotate = 0.0f, size = 1.0f;
    if (!text || sscanf(text, "%f %f %f %f", &across, &up, &rotate, &size) != 4)
    {
        return false;
    }
    if (!(across == across) || !(up == up) || !(rotate == rotate) || !(size == size)) // NaN
    {
        return false;
    }
    out.across = across < -AcrossMax ? -AcrossMax : (across > AcrossMax ? AcrossMax : across);
    out.up = up < -UpMax ? -UpMax : (up > UpMax ? UpMax : up);
    rotate = std::fmod(rotate, 360.0f);
    out.rotate = rotate < 0.0f ? rotate + 360.0f : rotate;
    out.size = size < SizeMin ? SizeMin : (size > SizeMax ? SizeMax : size);
    return true;
}

} // namespace StickerPlacement
