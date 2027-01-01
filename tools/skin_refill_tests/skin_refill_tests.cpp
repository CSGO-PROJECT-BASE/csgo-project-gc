// Tests for the skins put back after a texture reload (skin_refill_rules.h,
// 22 Dec 2026). Run build.bat.
//
//  1. Sizes: bytes of a mip and of a chain for the three kinds of stored
//     picture, where a mip starts, which stored mip fills a smaller picture.
//  2. Keys and sums.
//  3. Made-up code: each place is found only when it is there exactly once;
//     a jump into a place to change is seen.
//  4. The real materialsystem.dll files, read as plain files and laid out as
//     Windows loads them: both places found once, where they were read
//     (+3E88E the call, +3FB1D the end of Finalize), the call goes to +3F290,
//     the pushed text is the FAILURE line, nothing jumps into either.
//
// Give other materialsystem.dll paths as arguments to check those as well.

#include "../../skin_refill_rules.h"

#include <cstdio>
#include <string>
#include <vector>

using namespace SkinRefillRules;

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

static void Sizes()
{
    CHECK(Family(kFormatBgra8888) == 1);
    CHECK(Family(kFormatDxt1) == 2 && Family(kFormatDxt1Runtime) == 2);
    CHECK(Family(kFormatDxt5) == 3 && Family(kFormatDxt5Runtime) == 3);
    CHECK(Family(kFormatRgba8888) == 0); // on purpose
    CHECK(Family(14) == 0 && Family(-1) == 0 && Family(3) == 0);

    CHECK(MipBytes(kFormatBgra8888, 1024, 1024) == 4u * 1024 * 1024);
    CHECK(MipBytes(kFormatDxt5Runtime, 1024, 1024) == 1024u * 1024);
    CHECK(MipBytes(kFormatDxt1Runtime, 1024, 1024) == 512u * 1024);
    CHECK(MipBytes(kFormatDxt5, 2, 2) == 16 && MipBytes(kFormatDxt5, 1, 1) == 16 && MipBytes(kFormatDxt1, 1, 1) == 8);
    CHECK(MipBytes(kFormatDxt5, 8, 4) == 32);
    CHECK(MipBytes(kFormatBgra8888, 1, 1) == 4);
    CHECK(MipBytes(kFormatBgra8888, 0, 4) == 0 && MipBytes(kFormatBgra8888, 4, -1) == 0 && MipBytes(kFormatBgra8888, 8192, 4) == 0);
    CHECK(MipBytes(kFormatRgba8888, 4, 4) == 0);
    CHECK(MipBytes(kFormatBgra8888, 4096, 4096) == 64u * 1024 * 1024);

    CHECK(MipSize(1024, 0) == 1024 && MipSize(1024, 10) == 1 && MipSize(1024, 12) == 1 && MipSize(1, 0) == 1);

    // a 1024 chain has 11 mips: 4/3 of mip 0, about
    CHECK(ChainBytes(kFormatBgra8888, 1024, 1024, 11) == 5592404u); // (4^11 - 1) / 3 * 4
    CHECK(ChainBytes(kFormatBgra8888, 2048, 2048, 12) == 22369620u);
    CHECK(ChainBytes(kFormatDxt5Runtime, 1024, 1024, 11) == 1398128u); // 1024^2 .. 4^2 as blocks, then 16 + 16
    CHECK(ChainBytes(kFormatDxt1Runtime, 1024, 1024, 11) == 699064u);
    CHECK(ChainBytes(kFormatBgra8888, 1024, 1024, 1) == 4u * 1024 * 1024);
    CHECK(ChainBytes(kFormatBgra8888, 1024, 1024, 0) == 0 && ChainBytes(kFormatBgra8888, 1024, 1024, 14) == 0);
    CHECK(ChainBytes(kFormatRgba8888, 1024, 1024, 11) == 0);
    CHECK(ChainBytes(kFormatBgra8888, 1024, 512, 11) == 2796204u); // 1024x512 down to 1x1: the short side stops at 1

    CHECK(MipStart(kFormatBgra8888, 1024, 1024, 0) == 0);
    CHECK(MipStart(kFormatBgra8888, 1024, 1024, 1) == 4u * 1024 * 1024);
    CHECK(MipStart(kFormatBgra8888, 1024, 1024, 2) == 5u * 1024 * 1024);
    CHECK(MipStart(kFormatBgra8888, 1024, 1024, 11) == ChainBytes(kFormatBgra8888, 1024, 1024, 11));
    CHECK(MipStart(kFormatDxt5, 1024, 1024, 3) == 1024u * 1024 + 512 * 512 + 256 * 256);

    // which stored mip fills the picture asked for
    CHECK(SourceMip(1024, 1024, 11, 1024, 1024, 11) == 0);
    CHECK(SourceMip(1024, 1024, 11, 512, 512, 10) == 1);  // texture detail one step down
    CHECK(SourceMip(1024, 1024, 11, 256, 256, 9) == 2);
    CHECK(SourceMip(1024, 1024, 11, 1024, 1024, 1) == 0); // fewer mips asked: fine
    CHECK(SourceMip(1024, 1024, 11, 512, 512, 11) == -1); // more mips asked than stored below that size
    CHECK(SourceMip(1024, 1024, 11, 2048, 2048, 12) == -1); // bigger than stored
    CHECK(SourceMip(1024, 1024, 11, 1024, 512, 11) == -1); // another shape
    CHECK(SourceMip(1024, 1024, 11, 1, 1, 1) == 10);
    CHECK(SourceMip(1024, 1024, 11, 1, 1, 2) == -1);
    CHECK(SourceMip(1024, 1024, 1, 512, 512, 1) == -1); // only mip 0 stored
    CHECK(SourceMip(1024, 1024, 0, 1024, 1024, 1) == -1);
    CHECK(SourceMip(1024, 1024, 11, 0, 0, 1) == -1 && SourceMip(1024, 1024, 11, 1024, 1024, 0) == -1);
    CHECK(SourceMip(2048, 2048, 12, 1024, 1024, 11) == 1);
    CHECK(SourceMip(1024, 512, 11, 512, 256, 10) == 1);
    // every size of every chain: the bytes read for a smaller picture are exactly the tail of the stored chain
    for (int format : { kFormatBgra8888, kFormatDxt1Runtime, kFormatDxt5Runtime })
    {
        for (int log2 = 10; log2 <= 12; log2++)
        {
            const int size = 1 << log2, mips = log2 + 1;
            for (int drop = 0; drop < mips; drop++)
            {
                const int first = SourceMip(size, size, mips, size >> drop, size >> drop, mips - drop);
                CHECK(first == drop);
                CHECK(MipStart(format, size, size, first) + ChainBytes(format, size >> drop, size >> drop, mips - drop)
                      == ChainBytes(format, size, size, mips));
            }
        }
    }
}

static void KeysAndSums()
{
    const uint64_t a = Key("weapon_ak47_cu_ak47_cobra_84", 5, 10);
    CHECK(a != 0);
    CHECK(a == Key("weapon_ak47_cu_ak47_cobra_84", 5, 10));
    CHECK(a != Key("weapon_ak47_cu_ak47_cobra_84", 1, 10)); // the exponent map of the same skin
    CHECK(a != Key("weapon_ak47_cu_ak47_cobra_84", 5, 11));
    CHECK(a != Key("weapon_ak47_cu_ak47_cobra_85", 5, 10));
    CHECK(Key("", 5, 10) != Key(nullptr, 1, 10));
    CHECK(Key(nullptr, 0, 0) != 0);
    CHECK(Key("ab", 5, 10) != Key("a", 5, 10));

    std::vector<uint8_t> bytes(100003);
    for (size_t i = 0; i < bytes.size(); i++)
    {
        bytes[i] = static_cast<uint8_t>(i * 31 + (i >> 8));
    }
    const uint32_t whole = Sum(bytes.data(), bytes.size());
    CHECK(whole == Sum(bytes.data(), bytes.size()));
    // summed in mips (parts that are whole words, as every mip is) gives the same as in one go
    uint32_t parts = Sum(bytes.data(), 65536);
    parts = Sum(bytes.data() + 65536, 16384, parts);
    parts = Sum(bytes.data() + 81920, bytes.size() - 81920, parts);
    CHECK(parts == whole);
    bytes[70000] ^= 1;
    CHECK(Sum(bytes.data(), bytes.size()) != whole);
    bytes[70000] ^= 1;
    bytes[100002] ^= 0x80; // the tail byte
    CHECK(Sum(bytes.data(), bytes.size()) != whole);
    CHECK(Sum(nullptr, 0) == 2166136261u);
    CHECK(sizeof(FileHead) == 40);
}

static void Put(std::vector<uint8_t> &code, size_t at, const int16_t *pattern, size_t length)
{
    for (size_t i = 0; i < length; i++)
    {
        code[at + i] = pattern[i] == kAny ? static_cast<uint8_t>(0x11 + i) : static_cast<uint8_t>(pattern[i]);
    }
}

static void MadeUpCode()
{
    std::vector<uint8_t> code(0x4000, 0xCC);
    const uint8_t *begin = code.data(), *end = begin + code.size();
    CHECK(FindOnce(begin, end, kSiteR, kSiteRLength) == -1);
    Put(code, 0x1000, kSiteR, kSiteRLength);
    Put(code, 0x2000, kSiteS, kSiteSLength);
    CHECK(FindOnce(begin, end, kSiteR, kSiteRLength) == 0x1000);
    CHECK(FindOnce(begin, end, kSiteS, kSiteSLength) == 0x2000);
    // every fixed byte matters
    for (size_t i = 0; i < kSiteRLength; i++)
    {
        std::vector<uint8_t> bad = code;
        bad[0x1000 + i] ^= 0x40;
        CHECK((FindOnce(bad.data(), bad.data() + bad.size(), kSiteR, kSiteRLength) == -1) == (kSiteR[i] != kAny));
    }
    for (size_t i = 0; i < kSiteSLength; i++)
    {
        std::vector<uint8_t> bad = code;
        bad[0x2000 + i] ^= 0x40;
        CHECK(FindOnce(bad.data(), bad.data() + bad.size(), kSiteS, kSiteSLength) == -1);
    }
    // twice is as bad as never
    {
        std::vector<uint8_t> twice = code;
        Put(twice, 0x3000, kSiteR, kSiteRLength);
        CHECK(FindOnce(twice.data(), twice.data() + twice.size(), kSiteR, kSiteRLength) == -1);
        Put(twice, 0x3100, kSiteS, kSiteSLength);
        CHECK(FindOnce(twice.data(), twice.data() + twice.size(), kSiteS, kSiteSLength) == -1);
    }
    // at the very end, and too short a range
    {
        std::vector<uint8_t> tail(0x100, 0xCC);
        Put(tail, tail.size() - kSiteSLength, kSiteS, kSiteSLength);
        CHECK(FindOnce(tail.data(), tail.data() + tail.size(), kSiteS, kSiteSLength) == static_cast<ptrdiff_t>(tail.size() - kSiteSLength));
        CHECK(FindOnce(tail.data(), tail.data() + tail.size() - 1, kSiteS, kSiteSLength) == -1);
        CHECK(FindOnce(tail.data(), tail.data() + 8, kSiteS, kSiteSLength) == -1);
        CHECK(FindOnce(nullptr, nullptr, kSiteS, kSiteSLength) == -1);
    }
    // jumps into a patch
    const uint8_t *patch = begin + 0x2000;
    CHECK(NothingJumpsInto(begin, end, patch, kSiteSPatchLength));
    {
        std::vector<uint8_t> bad = code; // a short jump from just before, into byte 2
        bad[0x1FF0] = 0x74;
        bad[0x1FF1] = static_cast<uint8_t>(0x2002 - 0x1FF2);
        CHECK(!NothingJumpsInto(bad.data(), bad.data() + bad.size(), bad.data() + 0x2000, kSiteSPatchLength));
        bad[0x1FF1] = static_cast<uint8_t>(0x2000 - 0x1FF2); // onto the first byte: fine
        CHECK(NothingJumpsInto(bad.data(), bad.data() + bad.size(), bad.data() + 0x2000, kSiteSPatchLength));
        bad[0x1FF1] = static_cast<uint8_t>(0x2006 - 0x1FF2); // just past it: fine
        CHECK(NothingJumpsInto(bad.data(), bad.data() + bad.size(), bad.data() + 0x2000, kSiteSPatchLength));
    }
    {
        std::vector<uint8_t> bad = code; // a near call from far away, into byte 5
        const int32_t rel = 0x2005 - (0x0100 + 5);
        bad[0x0100] = 0xE8;
        memcpy(bad.data() + 0x0101, &rel, 4);
        CHECK(!NothingJumpsInto(bad.data(), bad.data() + bad.size(), bad.data() + 0x2000, kSiteSPatchLength));
    }
    {
        std::vector<uint8_t> bad = code; // a long conditional jump from after, into byte 1
        const int32_t rel = 0x2001 - (0x3800 + 6);
        bad[0x3800] = 0x0F;
        bad[0x3801] = 0x85;
        memcpy(bad.data() + 0x3802, &rel, 4);
        CHECK(!NothingJumpsInto(bad.data(), bad.data() + bad.size(), bad.data() + 0x2000, kSiteSPatchLength));
    }
    {
        std::vector<uint8_t> bad = code; // the game's own je inside the R place targets past the call: fine
        CHECK(NothingJumpsInto(bad.data(), bad.data() + bad.size(), bad.data() + 0x1000 + kSiteRCall, 5));
    }
}

struct Loaded
{
    std::vector<uint8_t> image;
    uint32_t base = 0, codeStart = 0, codeEnd = 0;
    bool ok = false;
};

static uint32_t U32(const uint8_t *at)
{
    uint32_t value;
    memcpy(&value, at, 4);
    return value;
}

static Loaded Load(const std::string &path)
{
    Loaded out;
    FILE *file = fopen(path.c_str(), "rb");
    if (!file)
    {
        return out;
    }
    std::vector<uint8_t> raw;
    uint8_t chunk[65536];
    size_t got;
    while ((got = fread(chunk, 1, sizeof(chunk), file)) > 0)
    {
        raw.insert(raw.end(), chunk, chunk + got);
    }
    fclose(file);
    if (raw.size() < 0x400)
    {
        return out;
    }
    const uint32_t header = U32(raw.data() + 0x3C);
    if (header > raw.size() - 0x200 || memcmp(raw.data() + header, "PE\0\0", 4) != 0)
    {
        return out;
    }
    const uint16_t sections = static_cast<uint16_t>(raw[header + 6] | (raw[header + 7] << 8));
    const uint16_t optional = static_cast<uint16_t>(raw[header + 20] | (raw[header + 21] << 8));
    out.base = U32(raw.data() + header + 0x34);
    const uint32_t imageSize = U32(raw.data() + header + 0x50);
    out.image.assign(imageSize, 0);
    memcpy(out.image.data(), raw.data(), U32(raw.data() + header + 0x54));
    for (uint16_t i = 0; i < sections; i++)
    {
        const uint8_t *section = raw.data() + header + 24 + optional + 40 * i;
        const uint32_t virtualSize = U32(section + 8), at = U32(section + 12), rawSize = U32(section + 16), rawAt = U32(section + 20);
        const uint32_t copy = rawSize < virtualSize ? rawSize : virtualSize;
        if (at + copy <= imageSize && rawAt + copy <= raw.size())
        {
            memcpy(out.image.data() + at, raw.data() + rawAt, copy);
        }
        if (memcmp(section, ".text\0\0\0", 8) == 0)
        {
            out.codeStart = at;
            out.codeEnd = at + virtualSize;
        }
    }
    out.ok = out.codeEnd != 0;
    return out;
}

static void RealDll(const std::string &path, bool mustBeThere, bool knownBuild)
{
    Loaded dll = Load(path);
    if (!dll.ok)
    {
        printf("%s: %s\n", path.c_str(), mustBeThere ? "NOT FOUND" : "not there, skipped");
        if (mustBeThere)
        {
            CHECK(dll.ok);
        }
        return;
    }
    const uint8_t *begin = dll.image.data() + dll.codeStart, *end = dll.image.data() + dll.codeEnd;
    const ptrdiff_t r = FindOnce(begin, end, kSiteR, kSiteRLength);
    const ptrdiff_t s = FindOnce(begin, end, kSiteS, kSiteSLength);
    CHECK(r >= 0);
    CHECK(s >= 0);
    if (r < 0 || s < 0)
    {
        printf("%s: places not found\n", path.c_str());
        return;
    }
    const uint32_t callAt = dll.codeStart + static_cast<uint32_t>(r) + kSiteRCall;
    const uint32_t saveAt = dll.codeStart + static_cast<uint32_t>(s);
    int32_t rel;
    memcpy(&rel, dll.image.data() + callAt + 1, 4);
    const uint32_t target = callAt + 5 + rel;
    printf("%s: the regenerator's call at +%X goes to +%X, the end of Finalize at +%X\n", path.c_str(), callAt, target, saveAt);
    CHECK(target >= dll.codeStart && target < dll.codeEnd);
    const uint32_t words = U32(begin + r + kSiteRText) - dll.base;
    CHECK(words + sizeof(kSiteRWords) < dll.image.size());
    CHECK(words + sizeof(kSiteRWords) < dll.image.size() && memcmp(dll.image.data() + words, kSiteRWords, sizeof(kSiteRWords) - 1) == 0);
    CHECK(NothingJumpsInto(begin, end, dll.image.data() + callAt, 5));
    CHECK(NothingJumpsInto(begin, end, dll.image.data() + saveAt, kSiteSPatchLength));
    if (knownBuild)
    {
        CHECK(callAt == 0x3E88E);
        CHECK(target == 0x3F290);
        CHECK(saveAt == 0x3FB1D);
        // the regenerator (fn +3E6D0) reads the picture to fill from its second argument before
        // anything writes it: "8B 75 0C" (mov esi, [ebp+0Ch]) at +3E73A, and the one write to
        // [ebp+0Ch] (C7 45 0C 00 00 00 00 at +3E76E) is past both jumps to the give-up
        CHECK(memcmp(dll.image.data() + 0x3E73A, "\x8B\x75\x0C", 3) == 0);
        CHECK(memcmp(dll.image.data() + 0x3E76E, "\xC7\x45\x0C\x00\x00\x00\x00", 7) == 0);
        CHECK(memcmp(dll.image.data() + 0x3E731, "\x0F\x84", 2) == 0 && 0x3E731 + 6 + static_cast<int32_t>(U32(dll.image.data() + 0x3E733)) == 0x3E870);
        CHECK(memcmp(dll.image.data() + 0x3E74C, "\x0F\x85", 2) == 0 && 0x3E74C + 6 + static_cast<int32_t>(U32(dll.image.data() + 0x3E74E)) == 0x3E867);
        CHECK(memcmp(dll.image.data() + 0x3E764, "\x0F\x8F", 2) == 0 && 0x3E764 + 6 + static_cast<int32_t>(U32(dll.image.data() + 0x3E766)) == 0x3E867);
        // the function is a standard frame that takes three arguments: 55 8B EC ... C2 0C 00
        CHECK(memcmp(dll.image.data() + 0x3E6D0, "\x55\x8B\xEC", 3) == 0);
    }
}

static void Disk()
{
    const uint64_t mb = 1024ull * 1024;
    CHECK(DiskRoom(false, 0, 256 * mb));                // Windows did not say: as before
    CHECK(DiskRoom(true, 1024 * mb, 256 * mb));         // exactly enough
    CHECK(!DiskRoom(true, 1024 * mb - 1, 256 * mb));
    CHECK(!DiskRoom(true, 0, 0));
    CHECK(!DiskRoom(true, 100 * mb, 1));                // under the room kept free: no wrap-around
    CHECK(DiskRoom(true, 768 * mb, 0));
    CHECK(DiskRoom(true, 500000 * mb, 24 * mb));
    CHECK(!DiskRoom(true, 780 * mb, 24 * mb));
}

int main(int argc, char **argv)
{
    Disk();
    Sizes();
    KeysAndSums();
    MadeUpCode();
    RealDll("C:\\CSGO Project\\bin\\materialsystem.dll", true, true);
    RealDll("C:\\Program Files (x86)\\CSGO Project\\bin\\materialsystem.dll", false, true);
    RealDll("A:\\Stock CSGO 2023\\bin\\materialsystem.dll", false, true);
    for (int i = 1; i < argc; i++)
    {
        RealDll(argv[i], true, false);
    }
    printf("%d checks, %d failed\n", s_checks, s_failed);
    return s_failed ? 1 : 0;
}
