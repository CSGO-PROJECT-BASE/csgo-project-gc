// Tests for the room kept during a reload of every texture
// (client_texture_reload_room.h, 22 Dec 2026). Run build.bat.
//
//  1. When the switch goes back, and that the game's own later value is
//     never written over.
//  2. Made-up dll pictures: the switch is found only when every checked byte
//     is as read, and both addresses are sane.
//  3. The real shaderapidx9.dll files, read as plain files and laid out as
//     Windows loads them: the switch is found, sits in the dll's writable
//     data, starts at 0 in the file, and the game's own setter (table slot
//     277 of ShaderApi029) writes that same byte.
//
// Give other shaderapidx9.dll paths as arguments to check those as well.

#include "../../client_texture_reload_room.h"

#include <cstdio>
#include <string>
#include <vector>

using namespace TextureReloadRoom;

static int s_checks, s_failed;
#define CHECK(what)                                              \
    do                                                           \
    {                                                            \
        ++s_checks;                                              \
        if (!(what))                                             \
        {                                                        \
            ++s_failed;                                          \
            printf("FAILED line %d: %s\n", __LINE__, #what);     \
        }                                                        \
    } while (0)

static void Timing()
{
    CHECK(!PutBackNow(100, 100)); // the reload's own frame
    CHECK(!PutBackNow(100, 101));
    CHECK(!PutBackNow(100, 102));
    CHECK(PutBackNow(100, 103));
    CHECK(PutBackNow(100, 5000));
    CHECK(PutBackNow(100, 7));    // the count went backwards: never stay held
    CHECK(ShouldWriteBack(0, 1));
    CHECK(!ShouldWriteBack(0, 0)); // it was 0 before: nothing to write
    CHECK(!ShouldWriteBack(1, 1)); // the game wrote it itself meanwhile
    CHECK(!ShouldWriteBack(1, 0));
}

static void Put32(std::vector<uint8_t> &image, size_t at, uint32_t value)
{
    memcpy(image.data() + at, &value, 4);
}

static std::vector<uint8_t> MadeUp(uint32_t loadedAt, uint32_t switchOffset)
{
    std::vector<uint8_t> image(0xC0000, 0xCC);
    static const uint8_t code[] = { 0x80, 0x3D, 0, 0, 0, 0, 0x00, 0x89, 0x7D, 0xDC, 0x74, 0x17, 0x8D, 0x45, 0xDC, 0xB9,
        0, 0, 0, 0, 0x50, 0xE8, 0xFB, 0x45, 0xFF, 0xFF, 0x5F, 0x5E, 0x8B, 0xE5, 0x5D, 0x8B, 0xE3, 0x5B, 0xC3, 0x8B,
        0x07, 0x57, 0xFF, 0x50, 0x08 };
    memcpy(image.data() + kChoiceAt, code, sizeof(code));
    Put32(image, kChoiceAt + 2, loadedAt + switchOffset);
    Put32(image, kChoiceAt + 16, loadedAt + switchOffset - kListBeforeSwitch);
    return image;
}

static void MadeUpDlls()
{
    const uint32_t at = 0x5A000000, offset = 0xA9444;
    std::vector<uint8_t> good = MadeUp(at, offset);
    CHECK(FindSwitch(good.data(), good.size(), at) == at + offset);
    CHECK(FindSwitch(nullptr, good.size(), at) == 0);
    CHECK(FindSwitch(good.data(), kChoiceAt + kChoiceLength - 1, at) == 0); // too short
    // any one checked byte different: not found
    for (uint32_t i = 0; i < kChoiceLength; i++)
    {
        const bool address = (i >= 2 && i < 6) || (i >= 16 && i < 20) || (i >= 22 && i < 26);
        if (address)
        {
            continue;
        }
        std::vector<uint8_t> bad = good;
        bad[kChoiceAt + i] ^= 0x10;
        CHECK(FindSwitch(bad.data(), bad.size(), at) == 0);
    }
    {
        std::vector<uint8_t> bad = good; // the switch outside the dll
        Put32(bad, kChoiceAt + 2, at + 0xC0000);
        Put32(bad, kChoiceAt + 16, at + 0xC0000 - kListBeforeSwitch);
        CHECK(FindSwitch(bad.data(), bad.size(), at) == 0);
    }
    {
        std::vector<uint8_t> bad = good; // the switch below the dll
        Put32(bad, kChoiceAt + 2, at - 0x100);
        Put32(bad, kChoiceAt + 16, at - 0x100 - kListBeforeSwitch);
        CHECK(FindSwitch(bad.data(), bad.size(), at) == 0);
    }
    {
        std::vector<uint8_t> bad = good; // the switch inside the code
        Put32(bad, kChoiceAt + 2, at + 0x1000);
        Put32(bad, kChoiceAt + 16, at + 0x1000 - kListBeforeSwitch);
        CHECK(FindSwitch(bad.data(), bad.size(), at) == 0);
    }
    {
        std::vector<uint8_t> bad = good; // the list somewhere else
        Put32(bad, kChoiceAt + 16, at + offset - kListBeforeSwitch + 4);
        CHECK(FindSwitch(bad.data(), bad.size(), at) == 0);
    }
    // loaded somewhere else (addresses moved with it): found at the new place
    std::vector<uint8_t> moved = MadeUp(0x71230000, offset);
    CHECK(FindSwitch(moved.data(), moved.size(), 0x71230000) == 0x71230000 + offset);
    CHECK(FindSwitch(moved.data(), moved.size(), 0x10000000) == 0x71230000 + offset
        || FindSwitch(moved.data(), moved.size(), 0x10000000) == 0);
}

// ---- the real shaderapidx9.dll, read as a plain file ----

static bool RealDll(const char *path)
{
    FILE *file = fopen(path, "rb");
    if (!file)
    {
        printf("  %s: not there, skipped\n", path);
        return false;
    }
    std::vector<uint8_t> raw;
    uint8_t buffer[65536];
    size_t got;
    while ((got = fread(buffer, 1, sizeof(buffer), file)) > 0)
    {
        raw.insert(raw.end(), buffer, buffer + got);
    }
    fclose(file);
    CHECK(raw.size() > 0x1000);
    const uint32_t pe = ReadU32(raw.data() + 0x3C);
    CHECK(memcmp(raw.data() + pe, "PE\0\0", 4) == 0);
    const unsigned sections = raw[pe + 6] | raw[pe + 7] << 8;
    const unsigned optionalSize = raw[pe + 20] | raw[pe + 21] << 8;
    const uint32_t base = ReadU32(raw.data() + pe + 24 + 28);
    const uint32_t imageSize = ReadU32(raw.data() + pe + 0x50);
    std::vector<uint8_t> image(imageSize, 0);
    struct Section
    {
        uint32_t at, size, flags;
    };
    std::vector<Section> list;
    for (unsigned i = 0; i < sections; i++)
    {
        const uint8_t *entry = raw.data() + pe + 24 + optionalSize + i * 40;
        const uint32_t virtualSize = ReadU32(entry + 8), at = ReadU32(entry + 12);
        const uint32_t rawSize = ReadU32(entry + 16), rawAt = ReadU32(entry + 20);
        const uint32_t copy = rawSize < virtualSize ? rawSize : virtualSize;
        if (at + copy <= image.size() && rawAt + copy <= raw.size())
        {
            memcpy(image.data() + at, raw.data() + rawAt, copy);
        }
        list.push_back({ at, virtualSize, ReadU32(entry + 36) });
    }
    const uint32_t found = FindSwitch(image.data(), image.size(), base);
    CHECK(found != 0);
    if (!found)
    {
        printf("  %s: the switch was NOT found\n", path);
        return true;
    }
    const uint32_t offset = found - base;
    bool writableData = false;
    for (const Section &section : list)
    {
        if (offset >= section.at && offset < section.at + section.size)
        {
            // initialised or uninitialised data, readable and writable, not code
            writableData = (section.flags & 0x80000000u) && (section.flags & 0x40000000u) && !(section.flags & 0x20000020u);
        }
    }
    CHECK(writableData);
    CHECK(image[offset] == 0); // off until the game switches it on itself
    // The game's own setter, read on 22 Dec 2026 at + 0x2A510:
    //   push ebp / mov ebp,esp / mov al,[ebp+8] / mov [ecx+3728h],al
    // with ecx the object's second table pointer, which the set-up function
    // stores with "mov dword ptr [object+25Ch], table". So the byte it
    // writes is at (that pointer's address) + 0x3728: it must be our switch.
    static const uint8_t setter[] = { 0x55, 0x8B, 0xEC, 0x8A, 0x45, 0x08, 0x88, 0x81, 0x28, 0x37, 0x00, 0x00 };
    CHECK(memcmp(image.data() + 0x2A510, setter, sizeof(setter)) == 0);
    // find the table holding the setter (slot 277) and the place it is stored
    bool setterWritesIt = false;
    const uint32_t setterAt = base + 0x2A510;
    for (uint32_t at = 0x1000; at + 4 <= image.size() && !setterWritesIt; at += 4)
    {
        if (ReadU32(image.data() + at) != setterAt || at < 277 * 4)
        {
            continue;
        }
        const uint32_t table = base + at - 277 * 4;
        // "C7 05 <address> <table>": mov dword ptr [address], table
        for (uint32_t code = 0x1000; code + 10 <= kChoiceAt + 0x40000 && code + 10 <= image.size(); code++)
        {
            if (image[code] == 0xC7 && image[code + 1] == 0x05 && ReadU32(image.data() + code + 6) == table)
            {
                const uint32_t pointerAt = ReadU32(image.data() + code + 2);
                if (pointerAt + 0x3728 == found)
                {
                    setterWritesIt = true;
                    break;
                }
            }
        }
    }
    CHECK(setterWritesIt);
    printf("  %s: switch at + 0x%X, in writable data, 0 in the file, the game's own setter writes it: %s\n", path, offset,
        writableData && setterWritesIt && image[offset] == 0 ? "yes" : "NO");
    return true;
}

int main(int argc, char **argv)
{
    Timing();
    MadeUpDlls();
    printf("the real shaderapidx9.dll:\n");
    int real = 0;
    if (argc > 1)
    {
        for (int i = 1; i < argc; i++)
        {
            real += RealDll(argv[i]) ? 1 : 0;
        }
    }
    else
    {
        real += RealDll("C:\\CSGO Project\\bin\\shaderapidx9.dll") ? 1 : 0;
        real += RealDll("C:\\Program Files (x86)\\CSGO Project\\bin\\shaderapidx9.dll") ? 1 : 0;
        real += RealDll("A:\\Stock CSGO 2023\\bin\\shaderapidx9.dll") ? 1 : 0;
    }
    CHECK(real > 0);
    printf("%d checks, %d failed\n", s_checks, s_failed);
    return s_failed ? 1 : 0;
}
