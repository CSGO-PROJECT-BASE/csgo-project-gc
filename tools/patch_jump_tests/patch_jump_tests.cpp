// Tests for patch_jump_check.h (29 Dec 2026). Run build.bat (about 5 minutes,
// one core, low priority). The first argument is a materialsystem.dll, any
// others are more copies of the same file for part 5.
//
//  1. Every place Windows may load the file at (50000000 to 7FEF0000): the old
//     rule and the new one for each of the 14 spots our parts change. The new
//     one must never refuse; the old one shows how often each part was off.
//  2. Real jumps planted around and far from every spot, at a good place and
//     at two bad ones: every one must still be refused.
//  3. The calls we have written close by, with every distance to our code.
//  4. A missing or damaged list of addresses gives the old answer.
//  5. The file as Windows itself loads it (none of its code is run).

#include "../../patch_jump_check.h"

#include <cstdio>
#include <cstdlib>
#include <vector>
#include <windows.h>

using namespace PatchJumpCheck;

static int s_checks, s_failed;
#define CHECK(what)                                                              \
    do                                                                           \
    {                                                                            \
        ++s_checks;                                                              \
        if (!(what) && ++s_failed <= 20)                                         \
            printf("FAILED line %d: %s\n", __LINE__, #what);                     \
    } while (0)

struct Spot
{
    const char *name;
    uint32_t at;
    size_t length;
    uint8_t first[2]; // so a wrong place is noticed
};
// In the order our parts write them.
static const Spot s_spots[] = {
    { "crash guard", 0x40B57, 6, { 0x74, 0 } },
    { "crash guard, retry", 0x40B60, 9, { 0x8B, 0x06 } },
    { "crash guard, work", 0x40B6D, 7, { 0x8B, 0xCE } },
    { "crash guard, wait", 0x40B97, 18, { 0x80, 0xBE } },
    { "give-up note 1", 0x3EDB1, 10, { 0xC7, 0x87 } },
    { "give-up note 2", 0x3F66C, 10, { 0xC7, 0x87 } },
    { "skin reuse", 0, 6, { 0x83, 0x7E } }, // found below
    { "1024 skins A", 0x3FABF, 15, { 0x33, 0xC0 } },
    { "1024 skins B", 0x3ED5F, 6, { 0x0F, 0x95 } },
    { "1024 skins C", 0x3F11B, 8, { 0x33, 0xC0 } },
    { "smaller sizes", 0x3F0A1, 6, { 0xFF, 0x90 } },
    { "shared cores", 0x3F12C, 5, { 0xE8, 0 } },
    { "skin refill R", 0x3E88E, 5, { 0xE8, 0 } },
    { "skin refill S", 0x3FB1D, 6, { 0x8B, 0x8F } },
};
constexpr size_t kSpots = sizeof(s_spots) / sizeof(s_spots[0]);
static uint32_t s_at[kSpots];

// The rule as it was in composite_fix.cpp and skin_quality.cpp until 29 Dec 2026.
static bool OldRule(const uint8_t *code, const uint8_t *codeEnd, const uint8_t *patch, size_t length)
{
    const uint8_t *inside = patch + 1, *insideEnd = patch + length;
    const uint8_t *nearBegin = patch - 130 > code ? patch - 130 : code;
    const uint8_t *nearEnd = patch + length + 130 < codeEnd - 2 ? patch + length + 130 : codeEnd - 2;
    for (const uint8_t *at = nearBegin; at < nearEnd; at++)
    {
        if (at >= patch && at < insideEnd)
            continue;
        const uint8_t op = at[0];
        if ((op >= 0x70 && op <= 0x7F) || op == 0xEB || (op >= 0xE0 && op <= 0xE3))
        {
            const uint8_t *target = at + 2 + static_cast<int8_t>(at[1]);
            if (target >= inside && target < insideEnd)
                return false;
        }
    }
    for (const uint8_t *at = code; at + 6 <= codeEnd; at++)
    {
        if (at >= patch && at < insideEnd)
            continue;
        const uint8_t *target = nullptr;
        if (at[0] == 0xE8 || at[0] == 0xE9)
            target = at + 5 + static_cast<int32_t>(Read32(at + 1));
        else if (at[0] == 0x0F && at[1] >= 0x80 && at[1] <= 0x8F)
            target = at + 6 + static_cast<int32_t>(Read32(at + 2));
        if (target && target >= inside && target < insideEnd)
            return false;
    }
    return true;
}

static std::vector<uint8_t> s_image;
static uint32_t s_base, s_code, s_codeEnd;
static std::vector<uint32_t> s_filled; // where the addresses are

static bool Load(const char *path)
{
    FILE *file = fopen(path, "rb");
    if (!file)
        return false;
    std::vector<uint8_t> raw(4 * 1024 * 1024);
    raw.resize(fread(raw.data(), 1, raw.size(), file));
    fclose(file);
    if (raw.size() < 0x1000)
        return false;
    const uint32_t header = Read32(raw.data() + 0x3C);
    const uint8_t *nt = raw.data() + header;
    s_base = Read32(nt + 0x34);
    s_image.assign(Read32(nt + 0x50), 0);
    memcpy(s_image.data(), raw.data(), Read32(nt + 0x54));
    for (unsigned i = 0; i < Read16(nt + 6); i++)
    {
        const uint8_t *section = nt + 24 + Read16(nt + 20) + 40 * i;
        const uint32_t size = Read32(section + 8), at = Read32(section + 12), rawSize = Read32(section + 16);
        memcpy(s_image.data() + at, raw.data() + Read32(section + 20), rawSize < size ? rawSize : size);
        if (memcmp(section, ".text", 5) == 0)
        {
            s_code = at;
            s_codeEnd = at + size;
        }
    }
    const uint32_t list = Read32(nt + 24 + 96 + 40), listSize = Read32(nt + 24 + 96 + 44);
    for (uint32_t offset = 0; offset + 8 <= listSize;)
    {
        const uint32_t page = Read32(s_image.data() + list + offset), block = Read32(s_image.data() + list + offset + 4);
        if (block < 8)
            break;
        for (uint32_t entry = 8; entry < block; entry += 2)
        {
            const uint16_t value = Read16(s_image.data() + list + offset + entry);
            if (value >> 12 == 3)
                s_filled.push_back(page + (value & 0xFFF));
        }
        offset += block;
    }
    return true;
}

static void MoveTo(std::vector<uint8_t> &image, uint32_t from, uint32_t to)
{
    for (const uint32_t at : s_filled)
    {
        const uint32_t value = Read32(image.data() + at) + (to - from);
        memcpy(image.data() + at, &value, 4);
    }
}

static void Put32(uint8_t *at, int32_t value)
{
    memcpy(at, &value, 4);
}

int main(int argc, char **argv)
{
    SetPriorityClass(GetCurrentProcess(), IDLE_PRIORITY_CLASS);
    if (argc < 2 || !Load(argv[1]))
    {
        printf("Give the path of a materialsystem.dll\n");
        return 2;
    }
    printf("%zu addresses that Windows fills in\n", s_filled.size());
    CHECK(s_filled.size() > 10000);
    // skin reuse's spot, by its bytes
    int found = 0;
    static const int16_t keep[] = { 0x83, 0x7E, 0x08, 0x01, 0x75, -1, 0x8B, 0x06, 0x8B, 0xCE, 0x8B, 0x00, 0xFF, 0xD0, 0x84, 0xC0,
        0x74, -1, 0x83, 0xC8, 0xFF, 0xF0, 0x0F, 0xC1, 0x46, 0x08 };
    for (size_t i = 0; i < kSpots; i++)
        s_at[i] = s_spots[i].at;
    for (uint32_t at = s_code; at + 26 < s_codeEnd; at++)
    {
        size_t i = 0;
        while (i < 26 && (keep[i] < 0 || s_image[at + i] == keep[i]))
            i++;
        if (i == 26)
        {
            s_at[6] = at;
            found++;
        }
    }
    CHECK(found == 1);
    for (size_t i = 0; i < kSpots; i++)
    {
        CHECK(s_image[s_at[i]] == s_spots[i].first[0]);
        CHECK(!s_spots[i].first[1] || s_image[s_at[i] + 1] == s_spots[i].first[1]);
    }
    const Addresses addresses = FindAddresses(s_image.data());
    CHECK(addresses.list != nullptr);
    {
        // the list is read right: byte for byte against the test's own reading, over all the code
        std::vector<uint8_t> marked(s_image.size() + 8, 0);
        for (const uint32_t at : s_filled)
            for (int i = 0; i < 4; i++)
                marked[at + i] = 1;
        for (const Spot &spot : s_spots)
        {
            const uint32_t at = s_at[&spot - s_spots];
            for (uint32_t a = at - 300; a < at + 300; a++)
                CHECK(TouchesAddress(addresses, s_image.data() + a, 1) == (marked[a] != 0));
        }
    }

    // 1. every place
    const uint8_t *code = s_image.data() + s_code, *codeEnd = s_image.data() + s_codeEnd;
    unsigned oldRefused[kSpots] = {}, newRefused[kSpots] = {}, places = 0, skinsOff = 0;
    uint32_t now = s_base;
    for (uint32_t base = 0x50000000; base < 0x7FF00000; base += 0x10000, places++)
    {
        MoveTo(s_image, now, base);
        now = base;
        bool off = false;
        for (size_t i = 0; i < kSpots; i++)
        {
            const uint8_t *patch = s_image.data() + s_at[i];
            const bool oldFree = OldRule(code, codeEnd, patch, s_spots[i].length);
            const bool newFree = NothingJumpsInto(code, codeEnd, patch, s_spots[i].length, addresses);
            oldRefused[i] += !oldFree;
            newRefused[i] += !newFree;
            off |= !oldFree && i >= 7 && i <= 9;
        }
        skinsOff += off;
        if (base == 0x51650000 || base == 0x51DA0000)
            CHECK(off); // the two bad places seen in the logs
        if (base == 0x51EA0000 || base == 0x51E40000)
            CHECK(!off); // and two good ones
    }
    printf("\n1. %u places. Refused by the old rule / by the new one:\n", places);
    CHECK(places == 12272);
    for (size_t i = 0; i < kSpots; i++)
    {
        printf("   %-20s +%05X  %4u (%.1f in 100)  /  %u\n", s_spots[i].name, s_at[i], oldRefused[i], 100.0 * oldRefused[i] / places, newRefused[i]);
        CHECK(newRefused[i] == 0);
    }
    printf("   the 1024 skins as a whole: %u (%.1f in 100)\n", skinsOff, 100.0 * skinsOff / places);

    // 2. real jumps, planted where no address is
    unsigned planted = 0, passedOver = 0;
    for (const uint32_t base : { 0x51EA0000u, 0x51650000u, 0x6DE00000u })
    {
        MoveTo(s_image, now, base);
        now = base;
        for (size_t i = 0; i < kSpots; i++)
        {
            uint8_t *patch = s_image.data() + s_at[i];
            const int length = static_cast<int>(s_spots[i].length);
            const auto test = [&](uint8_t *at, const uint8_t *bytes, int size, bool free)
            {
                if (at + size > patch && at < patch + length)
                    return;
                if (TouchesAddress(addresses, at, size))
                {
                    passedOver++; // a real jump cannot be here
                    return;
                }
                uint8_t keepBytes[6];
                memcpy(keepBytes, at, size);
                memcpy(at, bytes, size);
                // only the code around the planted jump: the whole file was read in part 1
                const uint8_t *from = at < patch ? at : patch, *to = at < patch ? patch + length : at + size;
                CHECK(NothingJumpsInto(from, to, patch, length, addresses) == free);
                memcpy(at, keepBytes, size);
                planted++;
            };
            for (int into = 0; into <= length; into++) // 0 and `length` are allowed
            {
                const bool free = into == 0 || into == length;
                for (int from = -160; from < length + 160; from++)
                {
                    const int distance = into - (from + 2);
                    if (distance < -128 || distance > 127)
                        continue;
                    for (const int op : { 0x70, 0x74, 0x75, 0x7F, 0xEB, 0xE0, 0xE3 })
                    {
                        const uint8_t bytes[2] = { static_cast<uint8_t>(op), static_cast<uint8_t>(distance) };
                        if (!free)
                            test(patch + from, bytes, 2, false);
                    }
                }
                for (const int from : { -0x3000, -0x200, -40, -20, 40, 0x200, 0x3000 })
                {
                    uint8_t bytes[6] = { 0xE8 };
                    Put32(bytes + 1, into - (from + 5));
                    if (!free)
                    {
                        test(patch + from, bytes, 5, false);
                        bytes[0] = 0xE9;
                        test(patch + from, bytes, 5, false);
                    }
                    bytes[0] = 0x0F;
                    bytes[1] = 0x84;
                    Put32(bytes + 2, into - (from + 6));
                    if (!free)
                        test(patch + from, bytes, 6, false);
                }
            }
        }
    }
    printf("\n2. %u real jumps planted, all must be refused (%u places left out, an address is there)\n", planted, passedOver);
    CHECK(planted > 50000);
    // onto the first byte and just past the end is fine, on made-up code
    {
        std::vector<uint8_t> plain(0x400, 0xCC);
        uint8_t *patch = plain.data() + 0x200;
        for (const int into : { 0, 1, 5, 6 })
        {
            plain[0x1F0] = 0x74;
            plain[0x1F1] = static_cast<uint8_t>(0x200 + into - 0x1F2);
            CHECK(NothingJumpsInto(plain.data(), plain.data() + plain.size(), patch, 6) == (into == 0 || into == 6));
        }
        plain[0x1F0] = 0xE8; // a wild distance
        Put32(plain.data() + 0x1F1, INT32_MIN);
        CHECK(NothingJumpsInto(plain.data(), plain.data() + plain.size(), patch, 6));
    }

    // 3. our own calls close by
    MoveTo(s_image, now, 0x51EA0000);
    now = 0x51EA0000;
    printf("\n3. Our own calls close by, 200000 distances to our code. Refused without / with remembering them:\n");
    unsigned withoutAll = 0;
    const std::vector<uint8_t> clean = s_image;
    for (size_t i = 0; i < kSpots; i++)
    {
        std::vector<size_t> before;
        for (size_t j = 0; j < i; j++)
            if (abs(static_cast<int>(s_at[j]) - static_cast<int>(s_at[i])) < 160)
                before.push_back(j);
        if (before.empty())
            continue;
        const uint8_t *patch = s_image.data() + s_at[i];
        unsigned without = 0, with = 0;
        srand(1);
        for (int n = 0; n < 200000; n++)
        {
            const uint32_t ours = 0x10000000u + ((static_cast<uint32_t>(rand()) << 15 | rand()) & 0x3FFFFFFF);
            s_ours.count = 0;
            for (const size_t j : before)
            {
                uint8_t *at = s_image.data() + s_at[j];
                memset(at, 0x90, s_spots[j].length);
                at[0] = j == 0 ? 0xE9 : 0xE8;
                Put32(at + 1, static_cast<int32_t>(ours + 0x40 * static_cast<uint32_t>(j) - (now + s_at[j] + 5)));
            }
            const uint8_t *from = patch - 300, *to = patch + 300;
            without += !NothingJumpsInto(from, to, patch, s_spots[i].length, addresses);
            for (const size_t j : before)
                Remember(s_image.data() + s_at[j], s_spots[j].length);
            with += !NothingJumpsInto(from, to, patch, s_spots[i].length, addresses);
        }
        s_ours.count = 0;
        s_image = clean;
        printf("   %-20s %zu before it  %5u (%.2f in 100)  /  %u\n", s_spots[i].name, before.size(), without, without / 2000.0, with);
        CHECK(with == 0);
        withoutAll += without;
    }
    // a real jump beside our own call is still refused, and a full memory is only stricter
    {
        std::vector<uint8_t> plain(0x400, 0xCC);
        Remember(plain.data() + 0x1E0, 6);
        plain[0x1F0] = 0x74;
        plain[0x1F1] = 0x10;
        CHECK(!NothingJumpsInto(plain.data(), plain.data() + plain.size(), plain.data() + 0x200, 6));
        for (int n = 0; n < 100; n++)
            Remember(plain.data() + 0x300, 6);
        CHECK(s_ours.count == Ours::kMost);
        Remember(plain.data() + 0x1F0, 2);
        CHECK(!NothingJumpsInto(plain.data(), plain.data() + plain.size(), plain.data() + 0x200, 6));
        s_ours.count = 0;
    }

    // 4. no list, or a damaged one: the old answer, at a bad place
    MoveTo(s_image, now, 0x51650000);
    now = 0x51650000;
    {
        const uint8_t *patch = s_image.data() + s_at[7];
        code = s_image.data() + s_code;
        codeEnd = s_image.data() + s_codeEnd;
        CHECK(!OldRule(code, codeEnd, patch, 15));
        CHECK(!NothingJumpsInto(code, codeEnd, patch, 15));
        CHECK(NothingJumpsInto(code, codeEnd, patch, 15, FindAddresses(s_image.data())));
        const uint32_t nt = Read32(s_image.data() + 0x3C), entry = nt + 24 + 96 + 40;
        const uint32_t list = Read32(s_image.data() + entry);
        const auto broken = [&](uint32_t at, uint32_t value)
        {
            const uint32_t was = Read32(s_image.data() + at);
            Put32(s_image.data() + at, static_cast<int32_t>(value));
            CHECK(!NothingJumpsInto(code, codeEnd, patch, 15, FindAddresses(s_image.data())));
            Put32(s_image.data() + at, static_cast<int32_t>(was));
        };
        broken(entry, 0);                    // no list
        broken(entry, 0xFFFFFFF0);           // outside the file
        broken(entry + 4, 0);                // no size
        broken(entry + 4, 0x7FFFFFFF);       // too big
        broken(nt, 0);                       // not a program file
        broken(0, 0);                        //
        broken(nt + 24 + 92, 2);             // too few entries
        broken(list + 4, 0);                 // a block of nothing (would never end)
        broken(list + 4, 0xFFFFFFFF);        // a block past the end
        CHECK(FindAddresses(nullptr).list == nullptr);
    }
    printf("\n4. Missing and damaged lists tried\n");

    // 5. as Windows loads it
    printf("\n5. As Windows loads it today (old rule / new rule, spots refused):\n");
    for (int i = 1; i < argc; i++)
    {
        HMODULE module = LoadLibraryExA(argv[i], nullptr, DONT_RESOLVE_DLL_REFERENCES);
        if (!module)
        {
            printf("   not loaded: %s\n", argv[i]);
            continue;
        }
        const uint8_t *image = reinterpret_cast<const uint8_t *>(module);
        const Addresses real = FindAddresses(image);
        CHECK(real.list != nullptr);
        unsigned oldOff = 0, newOff = 0;
        for (size_t spot = 0; spot < kSpots; spot++)
        {
            CHECK(image[s_at[spot]] == s_spots[spot].first[0]);
            oldOff += !OldRule(image + s_code, image + s_codeEnd, image + s_at[spot], s_spots[spot].length);
            newOff += !NothingJumpsInto(image + s_code, image + s_codeEnd, image + s_at[spot], s_spots[spot].length, real);
        }
        CHECK(newOff == 0);
        printf("   %p  %u / %u  %s\n", static_cast<void *>(module), oldOff, newOff, argv[i]);
    }

    printf("\n%d checks, %d failed\n", s_checks, s_failed);
    return s_failed ? 1 : 0;
}
