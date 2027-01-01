#pragma once

// May this spot in the game's code be changed? (29 Dec 2026)
//
// Before one of our parts replaces bytes in a game file, nothing may jump into
// the middle of them (their first byte is fine). The search reads raw bytes
// instead of decoding instructions, so it can see a jump that is not there.
// That only ever refuses a change, but two kinds of bytes differ from start to
// start, and with them a part of ours switched itself off on some starts:
//
//   1. Addresses that Windows fills in for the place the file is loaded at.
//      With materialsystem.dll at 51650000 two of them held the bytes "73 51",
//      which reads as a short jump into the patch: the 1024 skins stayed DXT
//      in every start of 29 Dec 2026.
//   2. The calls we have already written close by, whose distance to our own
//      code changes with both loading places.
//
// Neither can be part of a jump of the game: a jump holds a distance, never an
// address, so Windows never fills in a byte of one, and our own calls go to our
// own code. A find that touches such bytes is not counted, as long as they still
// hold an address inside the file: another program may have written a jump of its
// own over them, and that one is real. (Known gap: a jump over only the low
// bytes of an address leaves it inside the file, and is still passed over.)
// Everything else is refused exactly as
// before. If the file's list of addresses cannot be read,
// nothing is left out of the count, which is the old, stricter behaviour.
//
// No Windows in here, so tools/patch_jump_tests can run it at a desk. Call it
// from one thread only (our parts install from the game's main thread).

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace PatchJumpCheck
{

// Where a loaded file keeps the list of addresses Windows filled in.
struct Addresses
{
    const uint8_t *image = nullptr;
    const uint8_t *list = nullptr;
    size_t size = 0;
    uint32_t base = 0; // the place the addresses are filled in for
    uint32_t imageSize = 0;
};

inline uint32_t Read32(const uint8_t *at)
{
    uint32_t value;
    memcpy(&value, at, sizeof(value));
    return value;
}

inline uint16_t Read16(const uint8_t *at)
{
    uint16_t value;
    memcpy(&value, at, sizeof(value));
    return value;
}

// `image` is a 32-bit file as Windows has laid it out in memory.
inline Addresses FindAddresses(const uint8_t *image)
{
    Addresses none;
    if (!image || Read16(image) != 0x5A4D) // MZ
    {
        return none;
    }
    const uint32_t header = Read32(image + 0x3C);
    if (header < 0x40 || header > 0x800)
    {
        return none;
    }
    const uint8_t *nt = image + header, *optional = nt + 24;
    if (Read32(nt) != 0x4550 || Read16(optional) != 0x10B || Read32(optional + 92) < 6) // PE, 32-bit, has the entry
    {
        return none;
    }
    const uint32_t imageSize = Read32(optional + 56);
    const uint32_t at = Read32(optional + 96 + 5 * 8), size = Read32(optional + 96 + 5 * 8 + 4);
    if (!at || !size || at >= imageSize || size > imageSize - at)
    {
        return none;
    }
    Addresses found;
    found.image = image;
    found.list = image + at;
    found.size = size;
    found.base = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(image));
    found.imageSize = imageSize;
    return found;
}

// True when Windows filled in any of the `length` bytes at `at` and every
// address they touch still points into the file. One that does not has been
// written over since, so the bytes may be a real jump: false.
inline bool TouchesAddress(const Addresses &addresses, const uint8_t *at, size_t length)
{
    if (!addresses.list || at < addresses.image)
    {
        return false;
    }
    const size_t begin = static_cast<size_t>(at - addresses.image), end = begin + length;
    bool touches = false;
    for (size_t offset = 0; offset + 8 <= addresses.size;)
    {
        const size_t page = Read32(addresses.list + offset), block = Read32(addresses.list + offset + 4);
        if (block < 8 || block > addresses.size - offset)
        {
            return false; // not a list we understand: leave nothing out
        }
        if (page < end && page + 0x1000 + 4 > begin)
        {
            for (size_t entry = 8; entry + 2 <= block; entry += 2)
            {
                const uint16_t value = Read16(addresses.list + offset + entry);
                const size_t address = page + (value & 0xFFF);
                if ((value >> 12) == 3 && address < end && address + 4 > begin) // 3: a whole 32-bit address
                {
                    if (address + 4 > addresses.imageSize
                        || Read32(addresses.image + address) - addresses.base >= addresses.imageSize)
                    {
                        return false;
                    }
                    touches = true;
                }
            }
        }
        offset += block;
    }
    return touches;
}

// The changes our parts have written, so the next check does not read them as
// the game's. More than fit are simply not remembered (stricter, never looser).
struct Ours
{
    static constexpr size_t kMost = 32;
    const uint8_t *at[kMost] = {};
    size_t length[kMost] = {};
    size_t count = 0;
};
inline Ours s_ours;

inline void Remember(const uint8_t *at, size_t length)
{
    if (s_ours.count < Ours::kMost)
    {
        s_ours.at[s_ours.count] = at;
        s_ours.length[s_ours.count] = length;
        s_ours.count++;
    }
}

inline bool TouchesOurs(const uint8_t *at, size_t length)
{
    for (size_t i = 0; i < s_ours.count; i++)
    {
        if (at < s_ours.at[i] + s_ours.length[i] && s_ours.at[i] < at + length)
        {
            return true;
        }
    }
    return false;
}

// What was passed over, for one line in the log. Our three parts each call
// PartDone once when they have finished; the last one gets the line to print,
// the others nullptr.
struct Passed
{
    unsigned addresses = 0, ours = 0, parts = 0;
};
inline Passed s_passed;

inline const char *PartDone(const void *image)
{
    static char line[200];
    if (++s_passed.parts != 3)
    {
        return nullptr;
    }
    snprintf(line, sizeof(line), "place check: materialsystem.dll at %08X, %u look-alike jumps passed over (%u in addresses, %u in our own calls)\n",
        static_cast<unsigned>(reinterpret_cast<uintptr_t>(image)), s_passed.addresses + s_passed.ours, s_passed.addresses, s_passed.ours);
    return line;
}

// True when no jump or call in the code lands inside the patch. Bytes inside
// the patch itself are the ones being replaced and are not looked at.
inline bool NothingJumpsInto(const uint8_t *codeBegin, const uint8_t *codeEnd, const uint8_t *patch, size_t length,
    const Addresses &addresses = Addresses())
{
    const uint8_t *insideEnd = patch + length;
    const auto lands = [&](const uint8_t *at, size_t size, int32_t distance)
    {
        // counted from the patch, so a wild distance cannot wrap a pointer
        const int64_t target = static_cast<int64_t>(at - patch) + static_cast<int64_t>(size) + distance;
        if (target <= 0 || target >= static_cast<int64_t>(length))
        {
            return false;
        }
        if (TouchesOurs(at, size))
        {
            s_passed.ours++;
            return false;
        }
        if (TouchesAddress(addresses, at, size))
        {
            s_passed.addresses++;
            return false;
        }
        return true;
    };
    for (const uint8_t *at = codeBegin; at + 2 <= codeEnd; at++)
    {
        if (at >= patch && at < insideEnd)
        {
            continue;
        }
        const uint8_t op = at[0];
        // short: jcc rel8, jmp rel8, loop/jecxz
        if (((op >= 0x70 && op <= 0x7F) || op == 0xEB || (op >= 0xE0 && op <= 0xE3)) && lands(at, 2, static_cast<int8_t>(at[1])))
        {
            return false;
        }
        // long: call/jmp rel32, jcc rel32
        if ((op == 0xE8 || op == 0xE9) && at + 5 <= codeEnd && lands(at, 5, static_cast<int32_t>(Read32(at + 1))))
        {
            return false;
        }
        if (op == 0x0F && at + 6 <= codeEnd && at[1] >= 0x80 && at[1] <= 0x8F && lands(at, 6, static_cast<int32_t>(Read32(at + 2))))
        {
            return false;
        }
    }
    return true;
}

} // namespace PatchJumpCheck
