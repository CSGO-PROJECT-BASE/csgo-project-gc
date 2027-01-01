// Tests for the sound that follows the Windows playback device
// (client_sound_device_rules.h, 22 Dec 2026). Run build.bat.
//
//  1. When a restart is asked for: the wait for Windows to go quiet, "gone"
//     at once, "moved" only between rounds, never while a map loads, the
//     rest after a restart.
//  2. Made-up engine pictures: the flag and the device list are found only
//     when all three places are there once, agree, and sit in the data.
//  3. The real engine.dll files, read as plain files and laid out as Windows
//     loads them: the flag and list are found where they were read
//     (engine + 0x38FD714 and + 0x6653B8), both in the writable data.
//  4. Which entry of the engine's list is the device in use.
//
// Give other engine.dll paths as arguments to check those as well.

#include "../../client_sound_device_rules.h"

#include <cstdio>
#include <string>
#include <vector>

using namespace SoundDeviceRules;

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
    State s;
    CHECK(!RestartNow(s, 1000, false, false)); // nothing waiting

    // gone: after the quiet time, even in a live round
    Note(s, Change::Gone, 10000);
    CHECK(!RestartNow(s, 10000, true, false));
    CHECK(!RestartNow(s, 10000 + kQuietMs - 1, true, false));
    CHECK(RestartNow(s, 10000 + kQuietMs, true, false));
    CHECK(!RestartNow(s, 10000 + kQuietMs, true, true)); // never while loading
    CHECK(!RestartNow(s, 10000 + 60000, false, true));
    // more notes keep it waiting
    Note(s, Change::Moved, 11000);
    CHECK(s.waiting == Change::Gone); // the lesser kind does not replace it
    CHECK(!RestartNow(s, 11000 + kQuietMs - 1, true, false));
    CHECK(RestartNow(s, 11000 + kQuietMs, true, false));
    Restarted(s, 12500);
    CHECK(s.waiting == Change::None);
    CHECK(!RestartNow(s, 20000, false, false));

    // a flap straight after a restart waits out the rest
    Note(s, Change::Gone, 12600);
    CHECK(!RestartNow(s, 12600 + kQuietMs, false, false));
    CHECK(!RestartNow(s, 12500 + kRestMs - 1, false, false));
    CHECK(RestartNow(s, 12500 + kRestMs, false, false));
    Restarted(s, 17500);

    // moved: waits for the round to end
    Note(s, Change::Moved, 100000);
    CHECK(!RestartNow(s, 100000 + kQuietMs - 1, false, false));
    CHECK(RestartNow(s, 100000 + kQuietMs, false, false));
    CHECK(!RestartNow(s, 100000 + kQuietMs, true, false));
    static_assert(kMovedLongestWaitMs >= 210000, "longer than any round (about 155 s)");
    CHECK(!RestartNow(s, 100000 + 155000, true, false));                 // the longest real round: still waiting
    CHECK(!RestartNow(s, 100000 + kMovedLongestWaitMs - 1, true, false));
    CHECK(RestartNow(s, 100000 + kMovedLongestWaitMs, true, false));     // a round never ending
    CHECK(!RestartNow(s, 100000 + kMovedLongestWaitMs, true, true));     // but not into a load
    // moved, then gone: gone wins and is not held for the round
    Note(s, Change::Gone, 101000);
    CHECK(s.waiting == Change::Gone);
    CHECK(s.firstNoteMs == 100000);
    CHECK(RestartNow(s, 101000 + kQuietMs, true, false));
    // forgotten: nothing
    Forget(s);
    CHECK(!RestartNow(s, 200000, false, false));
    Note(s, Change::None, 200000);
    CHECK(s.waiting == Change::None);

    // going back to a device that was lost: steady for 20 s, at most twice a game, never mid-round with sound
    CHECK(MayFollowBack(false, 5000, 0, 0, false, true) == FollowBack::Plain);
    CHECK(MayFollowBack(false, 5000, 0, 99, true, true) == FollowBack::Plain);  // a plain change is never limited
    CHECK(MayFollowBack(true, 100000 + kSteadyMs - 1, 100000, 0, false, true) == FollowBack::Wait);
    CHECK(MayFollowBack(true, 100000 + kSteadyMs, 100000, 0, false, true) == FollowBack::Go);
    CHECK(MayFollowBack(true, 100000 + kSteadyMs, 100000, kMostFollowBacks - 1, false, true) == FollowBack::Go);
    CHECK(MayFollowBack(true, 100000 + kSteadyMs, 100000, kMostFollowBacks, false, true) == FollowBack::Never);
    CHECK(MayFollowBack(true, 100000, 100000, kMostFollowBacks, false, true) == FollowBack::Never); // the limit comes before the wait
    CHECK(MayFollowBack(true, 5000, 0xFFFFF000u, 0, false, true) == FollowBack::Wait);       // the clock going round
    CHECK(MayFollowBack(true, 25000, 0xFFFFF000u, 0, false, true) == FollowBack::Go);
    // review of 23 Dec, 1: steady but a round is live: waits, however long the change has waited already
    CHECK(MayFollowBack(true, 100000 + kSteadyMs, 100000, 0, true, true) == FollowBack::Wait);
    CHECK(MayFollowBack(true, 100000 + kMovedLongestWaitMs + kSteadyMs, 100000, 0, true, true) == FollowBack::Wait);
    CHECK(MayFollowBack(true, 100000 + kMovedLongestWaitMs + kSteadyMs, 100000, 0, false, true) == FollowBack::Go);
    // review of 23 Dec, 2: the game has no device and the one Windows has now is the one that dropped
    CHECK(MayFollowBack(true, 100000 + 1000, 100000, 0, false, false) == FollowBack::Wait);   // not at once
    CHECK(MayFollowBack(true, 100000 + kSteadyMs, 100000, 0, true, false) == FollowBack::Go); // silent anyway: no need to wait for the round
    CHECK(MayFollowBack(true, 100000 + kSteadyMs, 100000, kMostFollowBacks, true, false) == FollowBack::Never);
    CHECK(MayFollowBack(false, 100000, 100000, kMostFollowBacks, true, false) == FollowBack::Plain); // a new device that never dropped: at once
    static_assert(kMostFollowBacks == 2 && kSteadyMs == 20000, "the limit the owner's team agreed on 23 Dec 2026");

    // the clock going round (49 days): differences still work
    State w;
    Note(w, Change::Gone, 0xFFFFFF00u);
    CHECK(!RestartNow(w, 0xFFFFFF00u + 100, false, false));
    CHECK(RestartNow(w, 0xFFFFFF00u + kQuietMs, false, false)); // past zero
    Restarted(w, 0xFFFFFF00u + kQuietMs);
    Note(w, Change::Moved, 0xFFFFFF00u + kQuietMs + 10);
    CHECK(!RestartNow(w, 0xFFFFFF00u + kQuietMs + kQuietMs + 10, false, false)); // still resting
    CHECK(RestartNow(w, 0xFFFFFF00u + kQuietMs + kRestMs, false, false));
}

static void Entries()
{
    CHECK(EngineDeviceEntry(7, 3, 0) == 3);
    CHECK(EngineDeviceEntry(7, 0, 0) == 0);
    CHECK(EngineDeviceEntry(7, 6, 0) == 6);
    CHECK(EngineDeviceEntry(7, 7, 0) == -2);          // past the end
    CHECK(EngineDeviceEntry(7, 0xFFFFFFFFu, 0) == -2); // "none" as the engine writes it
    CHECK(EngineDeviceEntry(0, 0, 0) == -2);
    CHECK(EngineDeviceEntry(kMostDevices + 1, 0, 0) == -2);
    CHECK(EngineDeviceEntry(kMostDevices, kMostDevices - 1, 0) == static_cast<int>(kMostDevices - 1));
    CHECK(EngineDeviceEntry(7, 3, 1) == -1);  // the player's pick
    CHECK(EngineDeviceEntry(0, 99, 1) == -1); // whatever the rest says
}

static void Put32(std::vector<uint8_t> &image, size_t at, uint32_t value)
{
    memcpy(image.data() + at, &value, 4);
}

constexpr uint32_t kCodeStart = 0x1000, kCodeEnd = 0x9000, kDataStart = 0xA000, kDataEnd = 0x20000;
constexpr uint32_t kErrorAt = 0x3000, kVoiceAt = 0x2F00, kReaderAt = 0x1800;

static std::vector<uint8_t> MadeUp(uint32_t loadedAt, uint32_t flagOffset, uint32_t listOffset)
{
    std::vector<uint8_t> image(0x20000, 0xCC);
    static const uint8_t error[] = { 0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF8, 0xB8, 0x01, 0x00, 0x00, 0x00, 0xB9, 0, 0, 0, 0,
        0x87, 0x01, 0xFF, 0x75, 0x0C, 0xA1, 0, 0, 0, 0, 0x68 };
    memcpy(image.data() + kErrorAt, error, sizeof(error));
    Put32(image, kErrorAt + 12, loadedAt + flagOffset);
    Put32(image, kErrorAt + 22, loadedAt + flagOffset);
    memcpy(image.data() + kVoiceAt, error, sizeof(error));
    image[kVoiceAt + 20] = 0x10;
    Put32(image, kVoiceAt + 12, loadedAt + flagOffset);
    Put32(image, kVoiceAt + 22, loadedAt + flagOffset);
    static const uint8_t reader[] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x08, 0x33, 0xC0, 0xB9, 0, 0, 0, 0, 0x53, 0x56, 0x87,
        0x01, 0x85, 0xC0, 0x75, 0x0C, 0x38, 0x05, 0xE9, 0xAF, 0x91, 0x13, 0x75, 0x04, 0x32, 0xDB, 0xEB, 0x02, 0xB3, 0x01,
        0x83, 0x3D, 0xDC, 0xB0, 0x91, 0x13, 0x00, 0x88, 0x5D, 0xFC, 0xC6, 0x05, 0xE9, 0xAF, 0x91, 0x13, 0x00, 0x74, 0x4E,
        0x81, 0x3D, 0, 0, 0, 0, 0x00, 0x01, 0x00, 0x00 };
    memcpy(image.data() + kReaderAt, reader, sizeof(reader));
    Put32(image, kReaderAt + 9, loadedAt + flagOffset);
    Put32(image, kReaderAt + 0x38, loadedAt + listOffset + kListStamp);
    return image;
}

static EngineSound Find(const std::vector<uint8_t> &image, uint32_t at)
{
    return FindEngineSound(image.data(), static_cast<uint32_t>(image.size()), at, kCodeStart, kCodeEnd, kDataStart, kDataEnd);
}

static void MadeUpDlls()
{
    const uint32_t at = 0x5A000000, flag = 0x1F714, list = 0xB3B8;
    std::vector<uint8_t> good = MadeUp(at, flag, list);
    CHECK(Find(good, at).flag == at + flag);
    CHECK(Find(good, at).list == at + list);
    CHECK(Find(good, 0x10000000).flag == 0); // loaded elsewhere than the code says: not in the data

    // every checked byte of the three places matters
    for (uint32_t place : { kErrorAt, kVoiceAt })
    {
        for (uint32_t i = 0; i < 22; i++)
        {
            if (i >= 12 && i < 16)
            {
                continue; // the address itself, tested below
            }
            std::vector<uint8_t> bad = good;
            bad[place + i] ^= 0x40;
            CHECK(Find(bad, at).flag == 0);
        }
    }
    for (uint32_t i = 0; i < 17; i++)
    {
        if (i >= 9 && i < 13)
        {
            continue;
        }
        std::vector<uint8_t> bad = good;
        bad[kReaderAt + i] ^= 0x40;
        CHECK(Find(bad, at).flag == 0);
    }
    for (uint32_t i : { 0x23u, 0x24u, 0x29u, 0x2Au, 0x2Bu, 0x2Cu, 0x2Du, 0x2Eu, 0x33u, 0x34u, 0x36u, 0x37u, 0x3Cu, 0x3Du, 0x3Eu, 0x3Fu })
    {
        std::vector<uint8_t> bad = good;
        bad[kReaderAt + i] ^= 0x40;
        CHECK(Find(bad, at).flag == 0);
        CHECK(Find(bad, at).list == 0);
    }
    // the three must name the same address
    {
        std::vector<uint8_t> bad = good;
        Put32(bad, kVoiceAt + 12, at + flag + 4);
        CHECK(Find(bad, at).flag == 0);
        bad = good;
        Put32(bad, kReaderAt + 9, at + flag + 4);
        CHECK(Find(bad, at).flag == 0);
        bad = good;
        Put32(bad, kErrorAt + 12, at + flag + 4);
        CHECK(Find(bad, at).flag == 0);
    }
    // a second copy of any place: not sure which is real, so nothing
    for (uint32_t place : { kErrorAt, kVoiceAt, kReaderAt })
    {
        std::vector<uint8_t> bad = good;
        memcpy(bad.data() + 0x6000, good.data() + place, 0x40);
        CHECK(Find(bad, at).flag == 0);
    }
    // a place outside the code is not looked at
    {
        std::vector<uint8_t> bad = good;
        memcpy(bad.data() + 0x9800, good.data() + kErrorAt, 0x40);
        CHECK(Find(bad, at).flag == at + flag);
    }
    // the flag must sit in the data, whole, on a 4-byte boundary
    CHECK(Find(MadeUp(at, kDataStart, list), at).flag == at + kDataStart);
    CHECK(Find(MadeUp(at, kDataStart - 4, list), at).flag == 0);
    CHECK(Find(MadeUp(at, kDataEnd - 4, list), at).flag == at + kDataEnd - 4);
    CHECK(Find(MadeUp(at, kDataEnd, list), at).flag == 0);
    CHECK(Find(MadeUp(at, flag + 1, list), at).flag == 0);
    CHECK(Find(MadeUp(at, 0x2000, list), at).flag == 0); // in the code
    // and so must the whole list
    CHECK(Find(MadeUp(at, flag, kDataStart), at).list == at + kDataStart);
    CHECK(Find(MadeUp(at, flag, kDataStart - 4), at).list == 0);
    CHECK(Find(MadeUp(at, flag, kDataEnd - kListSize), at).list == at + kDataEnd - kListSize);
    CHECK(Find(MadeUp(at, flag, kDataEnd - kListSize + 4), at).flag == 0);
    CHECK(Find(MadeUp(at, flag, list + 2), at).list == 0);
    // nonsense sizes
    CHECK(FindEngineSound(nullptr, 0x20000, at, kCodeStart, kCodeEnd, kDataStart, kDataEnd).flag == 0);
    CHECK(FindEngineSound(good.data(), 0x8000, at, kCodeStart, kCodeEnd, kDataStart, kDataEnd).flag == 0);
    CHECK(FindEngineSound(good.data(), 0x20000, at, kCodeEnd, kCodeStart, kDataStart, kDataEnd).flag == 0);
    CHECK(FindEngineSound(good.data(), 0x20000, at, kCodeStart, kCodeEnd, kDataEnd, kDataStart).flag == 0);
    CHECK(FindEngineSound(good.data(), 0x20000, at, kCodeStart, kCodeStart + 8, kDataStart, kDataEnd).flag == 0);
}

// A dll file laid out as Windows loads it.
struct Loaded
{
    std::vector<uint8_t> image;
    uint32_t base = 0, codeStart = 0, codeEnd = 0, dataStart = 0, dataEnd = 0, dataFlags = 0;
    bool ok = false;
};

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
    const uint32_t header = ReadU32(raw.data() + 0x3C);
    if (header > raw.size() - 0x200 || memcmp(raw.data() + header, "PE\0\0", 4) != 0)
    {
        return out;
    }
    const uint16_t sections = static_cast<uint16_t>(raw[header + 6] | (raw[header + 7] << 8));
    const uint16_t optional = static_cast<uint16_t>(raw[header + 20] | (raw[header + 21] << 8));
    out.base = ReadU32(raw.data() + header + 0x34);
    const uint32_t imageSize = ReadU32(raw.data() + header + 0x50);
    out.image.assign(imageSize, 0);
    memcpy(out.image.data(), raw.data(), ReadU32(raw.data() + header + 0x54)); // the headers
    for (uint16_t i = 0; i < sections; i++)
    {
        const uint8_t *section = raw.data() + header + 24 + optional + 40 * i;
        const uint32_t virtualSize = ReadU32(section + 8), at = ReadU32(section + 12), rawSize = ReadU32(section + 16),
                       rawAt = ReadU32(section + 20);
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
        else if (memcmp(section, ".data\0\0\0", 8) == 0)
        {
            out.dataStart = at;
            out.dataEnd = at + virtualSize;
            out.dataFlags = ReadU32(section + 36);
        }
    }
    out.ok = out.codeEnd != 0 && out.dataEnd != 0;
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
    const uint32_t size = static_cast<uint32_t>(dll.image.size());
    const EngineSound found = FindEngineSound(dll.image.data(), size, dll.base, dll.codeStart, dll.codeEnd, dll.dataStart, dll.dataEnd);
    printf("%s: flag at engine + 0x%X, device list at engine + 0x%X\n", path.c_str(), found.flag ? found.flag - dll.base : 0,
        found.list ? found.list - dll.base : 0);
    CHECK(found.flag != 0);
    CHECK(found.list != 0);
    if (!found.flag || !found.list)
    {
        return;
    }
    CHECK((dll.dataFlags & 0x80000000u) != 0); // the data section is writable
    CHECK(found.flag - dll.base >= dll.dataStart && found.flag - dll.base + 4 <= dll.dataEnd);
    CHECK(found.list - dll.base >= dll.dataStart && found.list - dll.base + kListSize <= dll.dataEnd);
    if (knownBuild)
    {
        CHECK(found.flag - dll.base == 0x38FD714);
        CHECK(found.list - dll.base == 0x6653B8);
        // the engine's own function that hands out the device in use reads the same list:
        // engine + 0x2F7460 starts "80 3D <list + 34h> 00" (is a device picked?)
        const uint8_t *user = dll.image.data() + 0x2F7460;
        CHECK(user[0] == 0x80 && user[1] == 0x3D && ReadU32(user + 2) == found.list + kListPicked);
        // ... then "6A 01 68 <list + 38h> B9 <list>" (find the picked id in the list)
        CHECK(user[9] == 0x6A && user[11] == 0x68 && ReadU32(user + 12) == found.list + kListPickedId);
        CHECK(user[16] == 0xB9 && ReadU32(user + 17) == found.list);
        // ... else "69 05 <list + 18h> 04 03 00 00  03 05 <list + 04h>": the default entry, 304h each
        const uint8_t *byDefault = dll.image.data() + 0x2F748D;
        CHECK(byDefault[0] == 0x69 && byDefault[1] == 0x05 && ReadU32(byDefault + 2) == found.list + kListDefault);
        CHECK(ReadU32(byDefault + 6) == kEntrySize);
        CHECK(byDefault[10] == 0x03 && byDefault[11] == 0x05 && ReadU32(byDefault + 12) == found.list + kListEntries);
        // the flag is 0 in the file (nothing asked for at start)
        // (it lies past the part of the data kept in the file, which Windows fills with zeros)
        CHECK(ReadU32(dll.image.data() + (found.flag - dll.base)) == 0);
    }
    // the same picture with one byte of the reader changed finds nothing
    std::vector<uint8_t> bad = dll.image;
    for (uint32_t at = dll.codeStart; at + 0x40 <= dll.codeEnd; at++)
    {
        static const uint8_t start[] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x08, 0x33, 0xC0, 0xB9 };
        if (memcmp(bad.data() + at, start, sizeof(start)) == 0 && ReadU32(bad.data() + at + 9) == found.flag)
        {
            bad[at + 6] = 0x31;
            break;
        }
    }
    CHECK(FindEngineSound(bad.data(), size, dll.base, dll.codeStart, dll.codeEnd, dll.dataStart, dll.dataEnd).flag == 0);
}

int main(int argc, char **argv)
{
    Timing();
    Entries();
    MadeUpDlls();
    RealDll("C:\\CSGO Project\\bin\\engine.dll", true, true);
    RealDll("C:\\Program Files (x86)\\CSGO Project\\bin\\engine.dll", false, true);
    RealDll("A:\\Stock CSGO 2023\\bin\\engine.dll", false, true);
    for (int i = 1; i < argc; i++)
    {
        RealDll(argv[i], true, false);
    }
    printf("%d checks, %d failed\n", s_checks, s_failed);
    return s_failed ? 1 : 0;
}
