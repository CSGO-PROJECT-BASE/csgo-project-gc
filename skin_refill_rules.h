#pragma once

// The sums of skin_refill.cpp, with nothing of Windows or the game in them,
// so tools/skin_refill_tests can run them at a desk. See skin_refill.h.

#include <cstddef>
#include <cstdint>
#include <cstring>

#include "patch_jump_check.h"

namespace SkinRefillRules
{

// ImageFormat values a composite's stored picture can have.
constexpr int kFormatRgba8888 = 0;
constexpr int kFormatBgra8888 = 12;
constexpr int kFormatDxt1 = 13;
constexpr int kFormatDxt5 = 15;
constexpr int kFormatDxt1Runtime = 0x41;
constexpr int kFormatDxt5Runtime = 0x42;

// Formats whose bytes are laid out the same way: 1 = four bytes a texel in
// B,G,R,A order, 2 = DXT1 blocks, 3 = DXT5 blocks, 0 = not one we copy.
// (RGBA8888 is left out on purpose: skin_quality.cpp's header explains that
// the game's "RGBA8888" scratch holds BGRA bytes; a stored result never has
// that label, and guessing which order one holds is how skins turn blue.)
inline int Family(int format)
{
    switch (format)
    {
    case kFormatBgra8888:
        return 1;
    case kFormatDxt1:
    case kFormatDxt1Runtime:
        return 2;
    case kFormatDxt5:
    case kFormatDxt5Runtime:
        return 3;
    default:
        return 0;
    }
}

// Bytes of one mip of that size. 0 = a format or size we do not copy.
inline uint32_t MipBytes(int format, int width, int height)
{
    if (width < 1 || height < 1 || width > 4096 || height > 4096)
    {
        return 0;
    }
    const uint32_t w = static_cast<uint32_t>(width), h = static_cast<uint32_t>(height);
    switch (Family(format))
    {
    case 1:
        return w * h * 4;
    case 2:
        return ((w + 3) / 4) * ((h + 3) / 4) * 8;
    case 3:
        return ((w + 3) / 4) * ((h + 3) / 4) * 16;
    default:
        return 0;
    }
}

inline int MipSize(int size, int mip)
{
    const int s = size >> mip;
    return s < 1 ? 1 : s;
}

// Bytes of a whole chain; 0 if any part is not one we copy.
inline uint32_t ChainBytes(int format, int width, int height, int mips)
{
    if (mips < 1 || mips > 13)
    {
        return 0;
    }
    uint32_t total = 0;
    for (int i = 0; i < mips; i++)
    {
        const uint32_t one = MipBytes(format, MipSize(width, i), MipSize(height, i));
        if (!one)
        {
            return 0;
        }
        total += one;
    }
    return total;
}

// Where a mip starts inside a chain stored mip 0 first.
inline uint32_t MipStart(int format, int width, int height, int mip)
{
    uint32_t at = 0;
    for (int i = 0; i < mip; i++)
    {
        at += MipBytes(format, MipSize(width, i), MipSize(height, i));
    }
    return at;
}

// The game hands the regenerator a picture to fill that may be smaller than
// the one stored (texture detail below High drops the biggest mips). Which
// stored mip is the asked picture's mip 0? -1 = the stored chain cannot fill
// it (bigger than stored, another shape, or mips asked that were not stored).
inline int SourceMip(int storedWidth, int storedHeight, int storedMips, int askedWidth, int askedHeight, int askedMips)
{
    if (storedMips < 1 || askedMips < 1 || askedWidth < 1 || askedHeight < 1)
    {
        return -1;
    }
    for (int i = 0; i < storedMips; i++)
    {
        if (MipSize(storedWidth, i) == askedWidth && MipSize(storedHeight, i) == askedHeight)
        {
            if (i > 0 && (MipSize(storedWidth, i - 1) == askedWidth && MipSize(storedHeight, i - 1) == askedHeight))
            {
                return -1; // cannot happen going down a chain, kept for nonsense input
            }
            return i + askedMips <= storedMips ? i : -1;
        }
    }
    return -1;
}

// One number for "this composite": its name, kind and size. FNV-1a, 64 bit.
inline uint64_t Key(const char *name, int kind, int sizeLog2)
{
    uint64_t hash = 1469598103934665603ull;
    auto add = [&hash](uint8_t byte) {
        hash ^= byte;
        hash *= 1099511628211ull;
    };
    for (size_t i = 0; name && name[i] && i < 512; i++)
    {
        add(static_cast<uint8_t>(name[i]));
    }
    add(0);
    add(static_cast<uint8_t>(kind));
    add(static_cast<uint8_t>(sizeLog2));
    return hash ? hash : 1;
}

// --- the two places in materialsystem.dll ----------------------------------------
//
// R, the regenerator's give-up (fn +3E6D0, CCompositeTextureResult's
// RegenerateTextureBits): no stored picture, or one of another size.
//
//   A1 ?? ?? ?? ??        mov  eax, [g_pCVar-like object]
//   B9 ?? ?? ?? ??        mov  ecx, that object
//   FF 50 34              call [eax+34h]            ; is the debug print on?
//   85 C0 / 74 0A         test eax, eax / je +10
//   68 ?? ?? ?? ??        push "TextureGeneration: FAILURE: resulting vtf size missmatch, forcing regenerate.\n"
//   FF D7                 call edi                  ; Warning
//   83 C4 04              add  esp, 4
//   8B 4E 08              mov  ecx, [esi+8]         ; the composite
//   E8 ?? ?? ?? ??        call ForceRegenerate      <- +1Eh, the call we redirect (5 bytes)
//   5B 5F 5E 8B E5 5D C2 0C 00                      ; pop ebx, edi, esi / leave / ret 0Ch
//
// S, the end of Finalize (fn +3FA60): the stored picture is destroyed once
// the texture has been made from it.
//
//   8B 8F 58 02 00 00           mov  ecx, [edi+258h]   <- +0, the 6 bytes we replace with a call
//   C6 87 71 02 00 00 00        mov  byte [edi+271h], 0
//   85 C9 / 74 10               test ecx, ecx / je +16
//   8B 01 / 6A 01 / FF 10       mov eax, [ecx] / push 1 / call [eax]   ; delete it
//   C7 87 58 02 00 00 00 00 00 00   mov [edi+258h], 0
//   5F C3                       pop edi / ret

constexpr int16_t kAny = -1;
const int16_t kSiteR[] = {
    0xA1, kAny, kAny, kAny, kAny, 0xB9, kAny, kAny, kAny, kAny, 0xFF, 0x50, 0x34, 0x85, 0xC0, 0x74, 0x0A,
    0x68, kAny, kAny, kAny, kAny, 0xFF, 0xD7, 0x83, 0xC4, 0x04, 0x8B, 0x4E, 0x08,
    0xE8, kAny, kAny, kAny, kAny, 0x5B, 0x5F, 0x5E, 0x8B, 0xE5, 0x5D, 0xC2, 0x0C, 0x00,
};
constexpr size_t kSiteRLength = sizeof(kSiteR) / sizeof(kSiteR[0]);
constexpr size_t kSiteRText = 18;  // the pushed text's address
constexpr size_t kSiteRCall = 30;  // the E8
constexpr size_t kSiteRVtfArg = 0x0C; // the picture to fill is the function's second argument, [ebp+0Ch]
const char kSiteRWords[] = "TextureGeneration: FAILURE: resulting vtf size missmatch";

const int16_t kSiteS[] = {
    0x8B, 0x8F, 0x58, 0x02, 0x00, 0x00, 0xC6, 0x87, 0x71, 0x02, 0x00, 0x00, 0x00, 0x85, 0xC9, 0x74, 0x10,
    0x8B, 0x01, 0x6A, 0x01, 0xFF, 0x10, 0xC7, 0x87, 0x58, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x5F, 0xC3,
};
constexpr size_t kSiteSLength = sizeof(kSiteS) / sizeof(kSiteS[0]);
constexpr size_t kSiteSPatchLength = 6;

// The offset of the one place the pattern matches in [begin, end), or -1 for
// none or more than one.
inline ptrdiff_t FindOnce(const uint8_t *begin, const uint8_t *end, const int16_t *pattern, size_t length)
{
    ptrdiff_t found = -1;
    if (!begin || !end || static_cast<size_t>(end - begin) < length)
    {
        return -1;
    }
    for (const uint8_t *at = begin; at + length <= end; at++)
    {
        size_t i = 0;
        for (; i < length; i++)
        {
            if (pattern[i] != kAny && at[i] != static_cast<uint8_t>(pattern[i]))
            {
                break;
            }
        }
        if (i == length)
        {
            if (found >= 0)
            {
                return -1;
            }
            found = at - begin;
        }
    }
    return found;
}

// No jump anywhere in the code may land inside a patch (its first byte is fine).
using PatchJumpCheck::NothingJumpsInto;

// Disk room (23 Dec 2026, from the review). The copies are a nicety, so they
// never take a player's last room: this much stays free after what is about
// to be used. If Windows will not say how much is free, carry on as before
// (a write that fails is counted and the game repaints, nothing breaks).
constexpr uint64_t kDiskKeepFree = 768ull * 1024 * 1024;
inline bool DiskRoom(bool known, uint64_t freeBytes, uint64_t wanted)
{
    return !known || (freeBytes >= kDiskKeepFree && freeBytes - kDiskKeepFree >= wanted);
}

// What is on disk in front of each stored chain.
struct FileHead
{
    uint32_t magic;   // kMagic
    uint32_t format;
    uint32_t width;
    uint32_t height;
    uint32_t mips;
    uint32_t bytes;   // of the chain that follows
    uint64_t key;
    uint32_t sum;     // of the chain's bytes (Sum)
    uint32_t spare;
};
constexpr uint32_t kMagic = 0x31525343; // "CSR1"

// A quick sum to catch a file that is not what was written (not security).
inline uint32_t Sum(const uint8_t *bytes, size_t count, uint32_t sum = 2166136261u)
{
    // four lanes of FNV over whole words, then the tail: a full 5 MB chain in about a millisecond
    size_t i = 0;
    for (; i + 4 <= count; i += 4)
    {
        uint32_t word;
        memcpy(&word, bytes + i, 4);
        sum = (sum ^ word) * 16777619u;
    }
    for (; i < count; i++)
    {
        sum = (sum ^ bytes[i]) * 16777619u;
    }
    return sum;
}

} // namespace SkinRefillRules
