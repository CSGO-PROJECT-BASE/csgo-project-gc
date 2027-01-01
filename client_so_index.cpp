#include "stdafx.h"
#include "client_so_index.h"
#include "config.h"
#include "platform.h"

// See client_so_index.h (14 Nov 2026).
//
// WHAT THE GAME DOES (client.dll, 2023 build; offsets from the image base)
//
// CSharedObjectTypeCache::FindSharedObjectIndex (fn 0x82E900), thiscall,
// one argument (the CSharedObject to look for), ret 4; returns the slot or -1:
//
//     82E90E  39 70 18        cmp [eax+18h], esi      ; m_vecObjects.Count()
//     82E913  8B 40 04        mov eax, [eax+4]        ; m_vecObjects.Base()
//     82E916  8B 1C B0        mov ebx, [eax+esi*4]
//     82E91D  FF 50 04        call [eax+4]            ; GetTypeID(), both sides
//     82E936  8B 40 14        mov eax, [eax+14h]      ; BIsKeyLess, both ways
//
// Its four callers (0x82E869 RemoveObject, 0x82EC08 FindSharedObject,
// 0x833235 and 0x8333E3 the SO-cache message handlers) each check the slot
// against Count() and read Base()[slot]; none needs more than the slot.
//
// AddObject (fn 0x82E840) is CUtlVector::InsertBefore(Count(), obj) (fn
// 0x827710): objects are only ever added at the end. RemoveObject shifts the
// rest down and decrements the count.
//
// CEconItem::BIsKeyLess (fn 0x6D9B60) compares the 64-bit item id at +8
// (low) and +0Ch (high).

#if defined(_WIN32) && !defined(_WIN64) && defined(_MSC_VER)

#include <chrono>
#include <cstring>
#include <unordered_map>
#include <vector>
#include <windows.h>

namespace ClientSoIndex
{

namespace
{

using Clock = std::chrono::steady_clock;
using FindFn = int(__thiscall *)(void *cache, void *object);

// FindSharedObjectIndex, whole: 0x6D bytes, no absolute addresses in it.
const uint8_t kFindIndex[] = {
    0x55, 0x8B, 0xEC, 0x51, 0x53, 0x8B, 0xC1, 0x56, 0x33, 0xF6, 0x89, 0x45, 0xFC, 0x57, 0x39, 0x70,
    0x18, 0x7E, 0x43, 0x8B, 0x40, 0x04, 0x8B, 0x1C, 0xB0, 0x8B, 0xCB, 0x8B, 0x03, 0xFF, 0x50, 0x04,
    0x8B, 0x4D, 0x08, 0x8B, 0xF8, 0x8B, 0x01, 0xFF, 0x50, 0x04, 0x3B, 0xF8, 0x75, 0x1F, 0x8B, 0x03,
    0x8B, 0xCB, 0x8B, 0x7D, 0x08, 0x57, 0x8B, 0x40, 0x14, 0xFF, 0xD0, 0x84, 0xC0, 0x75, 0x0E, 0x8B,
    0x07, 0x8B, 0xCF, 0x53, 0x8B, 0x40, 0x14, 0xFF, 0xD0, 0x84, 0xC0, 0x74, 0x15, 0x8B, 0x45, 0xFC,
    0x46, 0x3B, 0x70, 0x18, 0x7C, 0xBD, 0x5F, 0x5E, 0x83, 0xC8, 0xFF, 0x5B, 0x8B, 0xE5, 0x5D, 0xC2,
    0x04, 0x00, 0x5F, 0x8B, 0xC6, 0x5E, 0x5B, 0x8B, 0xE5, 0x5D, 0xC2, 0x04, 0x00,
};

// CEconItem::BIsKeyLess, whole: the key is the 64-bit id at +8 / +0Ch.
const uint8_t kItemKeyLess[] = {
    0x55, 0x8B, 0xEC, 0x8B, 0x55, 0x08, 0x8B, 0x41, 0x0C, 0x3B, 0x42, 0x0C, 0x77, 0x10, 0x72, 0x08,
    0x8B, 0x41, 0x08, 0x3B, 0x42, 0x08, 0x73, 0x06, 0xB0, 0x01, 0x5D, 0xC2, 0x04, 0x00, 0x32, 0xC0,
    0x5D, 0xC2, 0x04, 0x00,
};

constexpr size_t kCount = 0x18;  // the type cache's m_vecObjects.Count()
constexpr size_t kBase = 0x04;   // ... and Base()
constexpr int kKeyLessSlot = 5;  // vtable +14h

FindFn s_original;
bool s_installed;
bool s_givenUp;
Clock::time_point s_nextTry;

void *s_itemKeyLess;     // CEconItem::BIsKeyLess, once seen and checked
void *s_notItemKeyLess;  // the last key code seen that is NOT it (a cheap negative cache)

struct CacheIndex
{
    int indexed = 0;        // Base()[0 .. indexed) are in the table
    void *first = nullptr;  // Base()[0] when the table was last brought up to date
    void *last = nullptr;   // Base()[indexed - 1] then
    bool off = false;       // something not an item turned up: the game's walk for good
    std::unordered_map<uint64_t, int> slot;
};

// Keyed by the type cache. The game thread only, like the SO cache itself.
std::unordered_map<void *, CacheIndex> s_caches;

uint64_t s_hits, s_misses, s_rebuilds, s_staleHits, s_fallbacks;
uint64_t s_reportedHits, s_reportedMisses;
Clock::time_point s_nextReport;

void *KeyLessOf(void *object)
{
    void **vtable = *static_cast<void ***>(object);
    return vtable ? vtable[kKeyLessSlot] : nullptr;
}

uint64_t KeyOf(const void *object)
{
    const uint8_t *bytes = static_cast<const uint8_t *>(object);
    uint32_t low, high;
    memcpy(&low, bytes + 8, 4);
    memcpy(&high, bytes + 12, 4);
    return (static_cast<uint64_t>(high) << 32) | low;
}

// Whether this object's key code is CEconItem's (checked by its bytes the
// first time, then by address).
bool IsItem(void *object)
{
    void *keyLess = KeyLessOf(object);
    if (!keyLess)
    {
        return false;
    }
    if (keyLess == s_itemKeyLess)
    {
        return true;
    }
    if (s_itemKeyLess || keyLess == s_notItemKeyLess)
    {
        return false;
    }
    if (!IsBadReadPtr(keyLess, sizeof(kItemKeyLess)) && memcmp(keyLess, kItemKeyLess, sizeof(kItemKeyLess)) == 0)
    {
        s_itemKeyLess = keyLess;
        return true;
    }
    s_notItemKeyLess = keyLess;
    return false;
}

// Brings the table up to the list as it stands. False when the list holds
// something that is not an item (the cache then goes back to the game).
bool Sync(CacheIndex &index, void **base, int count)
{
    if (count < 0)
    {
        return false;
    }
    const bool appendedOnly = index.indexed <= count &&
        (index.indexed == 0 || (base[0] == index.first && base[index.indexed - 1] == index.last));
    if (!appendedOnly)
    {
        index.slot.clear();
        index.indexed = 0;
        s_rebuilds++;
    }
    if (index.indexed == 0 && count > 0)
    {
        index.slot.reserve(static_cast<size_t>(count) * 2);
    }
    for (int i = index.indexed; i < count; i++)
    {
        void *object = base[i];
        if (!object || !IsItem(object))
        {
            return false;
        }
        // emplace keeps the FIRST slot for a repeated id, as the game's walk would.
        index.slot.emplace(KeyOf(object), i);
    }
    index.indexed = count;
    index.first = count > 0 ? base[0] : nullptr;
    index.last = count > 0 ? base[count - 1] : nullptr;
    return true;
}

int Lookup(CacheIndex &index, void **base, int count, uint64_t key)
{
    const auto found = index.slot.find(key);
    if (found == index.slot.end())
    {
        return -1;
    }
    const int slot = found->second;
    if (slot < count && base[slot] && KeyOf(base[slot]) == key)
    {
        return slot;
    }
    return -2; // stale: the caller rebuilds
}

// Reached by the four redirected calls. __fastcall with a dummy second
// argument is the game's __thiscall exactly: the cache in ecx, the object on
// the stack, 4 bytes popped on return.
int __fastcall FindIndex(void *cache, void * /*edx*/, void *object)
{
    if (!cache || !object || !IsItem(object))
    {
        s_fallbacks++;
        return s_original(cache, object);
    }
    CacheIndex &index = s_caches[cache];
    if (index.off)
    {
        s_fallbacks++;
        return s_original(cache, object);
    }
    uint8_t *bytes = static_cast<uint8_t *>(cache);
    void **base = *reinterpret_cast<void ***>(bytes + kBase);
    const int count = *reinterpret_cast<int *>(bytes + kCount);
    if (!Sync(index, base, count))
    {
        index.off = true;
        index.slot.clear();
        Platform::Print("so index: a cache with something other than items in it; that cache is left to the game\n");
        s_fallbacks++;
        return s_original(cache, object);
    }
    const uint64_t key = KeyOf(object);
    int slot = Lookup(index, base, count, key);
    if (slot == -2)
    {
        // The list changed in a way the checks above did not see. Built again
        // from scratch, then asked once more.
        s_staleHits++;
        index.slot.clear();
        index.indexed = 0;
        if (!Sync(index, base, count))
        {
            index.off = true;
            index.slot.clear();
            s_fallbacks++;
            return s_original(cache, object);
        }
        slot = Lookup(index, base, count, key);
        if (slot == -2)
        {
            index.off = true; // cannot happen after a fresh build; never trust it again
            index.slot.clear();
            s_fallbacks++;
            return s_original(cache, object);
        }
    }
    if (slot < 0)
    {
        s_misses++;
    }
    else
    {
        s_hits++;
    }
    return slot;
}

// Finds where the code part of a loaded DLL starts and ends.
bool CodeRange(HMODULE module, uint8_t *&begin, uint8_t *&end)
{
    const uint8_t *base = reinterpret_cast<const uint8_t *>(module);
    const IMAGE_DOS_HEADER *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE)
    {
        return false;
    }
    const IMAGE_NT_HEADERS *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE)
    {
        return false;
    }
    const IMAGE_SECTION_HEADER *section = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; i++, section++)
    {
        if (memcmp(section->Name, ".text", 5) == 0)
        {
            begin = const_cast<uint8_t *>(base) + section->VirtualAddress;
            end = begin + section->Misc.VirtualSize;
            return true;
        }
    }
    return false;
}

bool RedirectCall(uint8_t *call, const void *to)
{
    DWORD oldProtect;
    if (!VirtualProtect(call + 1, 4, PAGE_EXECUTE_READWRITE, &oldProtect))
    {
        return false;
    }
    const int32_t relative = static_cast<int32_t>(static_cast<const uint8_t *>(to) - (call + 5));
    memcpy(call + 1, &relative, sizeof(relative));
    VirtualProtect(call + 1, 4, oldProtect, &oldProtect);
    FlushInstructionCache(GetCurrentProcess(), call, 5);
    return true;
}

// Gives the game a quick look-up table for items, so big inventories no longer
// slow the menus down.
void Install()
{
    HMODULE client = GetModuleHandleA("client.dll");
    if (!client)
    {
        return; // not loaded yet
    }
    s_givenUp = true; // one attempt once the module is there; a failure is logged, not retried

    if (!GetConfig().SoIndex())
    {
        Platform::Print("so index: off (\"so_index\" \"0\" in config.txt); item lookups walk the whole list as before\n");
        return;
    }

    uint8_t *begin = nullptr, *end = nullptr;
    if (!CodeRange(client, begin, end))
    {
        Platform::Print("so index: client.dll has no readable code section; item lookups stay as they were\n");
        return;
    }

    uint8_t *function = nullptr;
    for (uint8_t *at = begin; at + sizeof(kFindIndex) <= end; at++)
    {
        if (*at == kFindIndex[0] && memcmp(at, kFindIndex, sizeof(kFindIndex)) == 0)
        {
            if (function)
            {
                Platform::Print("so index: the SO cache lookup was found twice; item lookups stay as they were\n");
                return;
            }
            function = at;
        }
    }
    if (!function)
    {
        Platform::Print("so index: the SO cache lookup was not found (a different client.dll?); item lookups stay as "
                        "they were\n");
        return;
    }

    std::vector<uint8_t *> calls;
    for (uint8_t *at = begin; at + 5 <= end; at++)
    {
        if (*at != 0xE8)
        {
            continue;
        }
        int32_t relative;
        memcpy(&relative, at + 1, sizeof(relative));
        if (at + 5 + relative == function)
        {
            calls.push_back(at);
        }
    }
    if (calls.size() < 2 || calls.size() > 12)
    {
        Platform::Print("so index: the SO cache lookup is called from %u places, not the 4 expected; item lookups "
                        "stay as they were\n",
            static_cast<unsigned>(calls.size()));
        return;
    }

    s_original = reinterpret_cast<FindFn>(function);
    size_t redirected = 0;
    for (uint8_t *call : calls)
    {
        if (RedirectCall(call, reinterpret_cast<const void *>(&FindIndex)))
        {
            redirected++;
        }
    }
    s_installed = redirected > 0;
    Platform::Print("so index: item lookups in the SO cache now use an index (%u of %u calls redirected)\n",
        static_cast<unsigned>(redirected), static_cast<unsigned>(calls.size()));
}

// Writes to the log how many items are in the quick look-up table.
void Report()
{
    const auto now = Clock::now();
    if (now < s_nextReport)
    {
        return;
    }
    s_nextReport = now + std::chrono::seconds{ 60 };
    if (s_hits - s_reportedHits + s_misses - s_reportedMisses < 1000)
    {
        return;
    }
    size_t items = 0;
    for (const auto &[cache, index] : s_caches)
    {
        items += index.slot.size();
    }
    Platform::Print("so index: %llu found, %llu not there, %llu rebuilds, %llu stale, %llu left to the game; %zu "
                    "items in %zu cache(s)\n",
        static_cast<unsigned long long>(s_hits), static_cast<unsigned long long>(s_misses),
        static_cast<unsigned long long>(s_rebuilds), static_cast<unsigned long long>(s_staleHits),
        static_cast<unsigned long long>(s_fallbacks), items, s_caches.size());
    s_reportedHits = s_hits;
    s_reportedMisses = s_misses;
}

} // namespace

void Update()
{
    if (s_installed)
    {
        Report();
        return;
    }
    if (s_givenUp)
    {
        return;
    }
    const auto now = Clock::now();
    if (now < s_nextTry)
    {
        return;
    }
    s_nextTry = now + std::chrono::milliseconds{ 250 };
    Install();
}

} // namespace ClientSoIndex

#else

namespace ClientSoIndex
{
void Update()
{
}
} // namespace ClientSoIndex

#endif
