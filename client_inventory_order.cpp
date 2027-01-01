#include "stdafx.h"
#include "client_inventory_order.h"
#include "platform.h"

#include <mutex>

// WHAT THE GAME DOES (client.dll, 2023 build)
//
// CUiComponent_Inventory keeps a table of sort methods -- inv_sort_age (id 0),
// inv_sort_alpha (1), inv_sort_rarity (2), inv_sort_slot (3), inv_sort_collection
// (4), inv_sort_equipped (5) -- and the saved one, cl_inventory_saved_sort2,
// defaults to inv_sort_age. Its lists are sorted with one comparator:
//
//     int __fastcall Compare(CEconItemView **a, CEconItemView **b, int sortId)
//
// which answers -1 when a goes first, 1 when b does, 0 when they tie. For sort
// id 0 it reads both items' 64-bit ids through the IEconItemInterface at
// offset 12 of the view (slot 14 of that vtable: GetItemID) and puts the
// bigger first. Every other sort id falls back to other ids on a tie (name,
// then wear; rarity, then quality ...) and never to 0, so taking over sort id
// 0 alone leaves the rest exactly as it was.
//
// The hook below answers sort id 0 from the GC's table of acquisition times
// and hands every other call -- and sort id 0 before the table has arrived --
// to the untouched original.
//
// THE CALLING CONVENTION IS NOT __fastcall (21 Oct 2026). It looks like it --
// a in ecx, b in edx, the sort id on the stack -- but the comparator returns
// with a plain `ret` and every one of its 20 callers pops the sort id itself
// (`add esp, 4` / `add esp, 14h` straight after the call): link-time code
// generation gave it a custom convention, caller-cleans. The first version
// declared the hook __fastcall, which MSVC returns from with `ret 4`, so every
// sorted pair left the caller's stack four bytes out and the game died the
// first time the inventory was sorted, with nothing in the log. The hook is
// now entered through a naked thunk that takes the game's own convention, and
// the original is called through another; neither leaves the stack changed.

namespace ClientInventoryOrder
{

namespace
{
std::mutex s_tableMutex;
std::unordered_map<uint64_t, int64_t> s_acquiredByItemId;
bool s_haveTable;
} // namespace

void Publish(const std::unordered_map<uint64_t, int64_t> &acquiredByItemId)
{
    std::lock_guard<std::mutex> lock(s_tableMutex);
    s_acquiredByItemId = acquiredByItemId;
    s_haveTable = true;
}

} // namespace ClientInventoryOrder

#if defined(_WIN32) && !defined(_WIN64) && defined(_MSC_VER)

#include "config.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <windows.h>

namespace ClientInventoryOrder
{

namespace
{

using ItemIdFn = uint64_t(__thiscall *)(void *item);

// The game's comparator, untouched. Not a C function pointer type on purpose:
// its convention (ecx, edx, one stack argument the CALLER pops) has no name
// in C++, so it is only ever called through CallOriginal below.
void *s_original;
bool s_installed;
bool s_givenUp;
std::chrono::steady_clock::time_point s_nextTry;

// 14 Nov 2026: how often the game asks this sort to compare two items. With
// 5,585 items the game took 40 seconds to take in the inventory at start-up
// (385 items: 0.16 s), growing with the square of the item count. These say
// whether the game re-sorts the whole list for every item it adds, which
// would make this comparator the part that runs n-squared times.
std::atomic<uint64_t> s_compares{ 0 };
std::atomic<uint64_t> s_comparesFromTable{ 0 };
uint64_t s_reportedCompares;
std::chrono::steady_clock::time_point s_nextReport;

constexpr size_t kInterfaceOffset = 12;  // IEconItemInterface inside C_EconItemView
constexpr size_t kGetItemIdSlot = 14;    // its GetItemID (returns the 64-bit id in edx:eax)

// The comparator's first 57 bytes (up to the push of the "set item texture
// wear" string): push ebp / mov ebp,esp / and esp,-8 / sub esp,44h / push
// ebx,esi,edi / mov edi,ecx / mov ebx,edx / the two spills / the two null
// checks returning 1 and -1.
const uint8_t kComparatorStart[] = {
    0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF8, 0x83, 0xEC, 0x44, 0x53, 0x56, 0x57, 0x8B, 0xF9, 0x8B, 0xDA,
    0x89, 0x5C, 0x24, 0x18, 0x89, 0x7C, 0x24, 0x1C, 0x83, 0x3F, 0x00, 0x75, 0x0C, 0xB8, 0x01, 0x00,
    0x00, 0x00, 0x5F, 0x5E, 0x5B, 0x8B, 0xE5, 0x5D, 0xC3, 0x83, 0x3B, 0x00, 0x75, 0x0A, 0x83, 0xC8,
    0xFF, 0x5F, 0x5E, 0x5B, 0x8B, 0xE5, 0x5D, 0xC3, 0x68,
};

uint64_t ItemIdOf(void *view)
{
    if (!view)
    {
        return 0;
    }
    void *item = static_cast<uint8_t *>(view) + kInterfaceOffset;
    void **vtable = *static_cast<void ***>(item);
    if (!vtable || !vtable[kGetItemIdSlot])
    {
        return 0;
    }
    return reinterpret_cast<ItemIdFn>(vtable[kGetItemIdSlot])(item);
}

int64_t AcquiredOf(uint64_t itemId)
{
    const auto it = s_acquiredByItemId.find(itemId);
    return it == s_acquiredByItemId.end() ? 0 : it->second;
}

// The original, called the way the game calls it: a in ecx, b in edx, the
// sort id pushed and popped again here (the callee does not pop it).
__declspec(naked) int __cdecl CallOriginal(void ** /*a*/, void ** /*b*/, int /*sortId*/)
{
    __asm
    {
        mov ecx, [esp + 4]          // a
        mov edx, [esp + 8]          // b
        push dword ptr [esp + 12]   // sortId (the address is taken before the push)
        call dword ptr [s_original]
        add esp, 4
        ret
    }
}

// Puts two items in order: newest first, the same rule for every pair.
int __cdecl OrderCompare(void **a, void **b, int sortId)
{
    s_compares.fetch_add(1, std::memory_order_relaxed);
    if (sortId == 0 && a && b && *a && *b)
    {
        const uint64_t idA = ItemIdOf(*a);
        const uint64_t idB = ItemIdOf(*b);
        if (idA && idB)
        {
            bool haveTable = false;
            int64_t timeA = 0, timeB = 0;
            {
                std::lock_guard<std::mutex> lock(s_tableMutex);
                haveTable = s_haveTable;
                if (haveTable)
                {
                    timeA = AcquiredOf(idA);
                    timeB = AcquiredOf(idB);
                }
            }
            if (haveTable)
            {
                s_comparesFromTable.fetch_add(1, std::memory_order_relaxed);
                // ONE rule for every pair while the table is there: newest
                // acquisition first (an item with no time sits below every
                // dated one), then the newer id. Handing some pairs to the
                // game's own rule and answering others here could make the
                // order inconsistent, and a sort fed an inconsistent
                // comparator may walk off the end of its list.
                if (timeA != timeB)
                {
                    return timeA > timeB ? -1 : 1;
                }
                if (idA != idB)
                {
                    return idA > idB ? -1 : 1;
                }
                return 0;
            }
        }
    }
    return CallOriginal(a, b, sortId);
}

// Reached from the thunk through a pointer, as the sticker thunks reach
// theirs: inline assembly then needs no C++ name.
void *s_orderCompare = reinterpret_cast<void *>(&OrderCompare);

// What every redirected call lands in: the game's convention in, a plain
// __cdecl call to OrderCompare, the game's convention out. ecx = a, edx = b,
// [esp + 4] = sortId; the caller pops the sort id, so this returns with a
// bare `ret` and leaves esp exactly as it found it.
__declspec(naked) void Hk_CompareThunk()
{
    __asm
    {
        push dword ptr [esp + 4]    // sortId
        push edx                    // b
        push ecx                    // a
        call dword ptr [s_orderCompare]
        add esp, 12
        ret
    }
}

// client.dll's code section.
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

// Finds the game's own inventory sort and points it at ours.
void Install()
{
    HMODULE client = GetModuleHandleA("client.dll");
    if (!client)
    {
        return; // not loaded yet
    }
    s_givenUp = true; // one attempt once the module is there; a failure is logged, not retried

    if (!GetConfig().InventoryOrder())
    {
        Platform::Print("inventory order: off (\"inventory_order\" \"0\" in config.txt); the game's own order stays\n");
        return;
    }

    uint8_t *begin = nullptr, *end = nullptr;
    if (!CodeRange(client, begin, end))
    {
        Platform::Print("inventory order: client.dll has no readable code section; the game's own order stays\n");
        return;
    }

    // The comparator, exactly once.
    uint8_t *comparator = nullptr;
    for (uint8_t *at = begin; at + sizeof(kComparatorStart) <= end; at++)
    {
        if (*at == kComparatorStart[0] && memcmp(at, kComparatorStart, sizeof(kComparatorStart)) == 0)
        {
            if (comparator)
            {
                Platform::Print("inventory order: the client's inventory sort was found twice; the game's own order stays\n");
                return;
            }
            comparator = at;
        }
    }
    if (!comparator)
    {
        Platform::Print("inventory order: the client's inventory sort was not found (a different client.dll?); the game's own order stays\n");
        return;
    }

    // Every call to it. The sort routines call it from 16 places, it calls
    // itself from 3 (the tie-break chains) and one other caller remains; a
    // count far from that means a different build, which is left alone.
    std::vector<uint8_t *> calls;
    for (uint8_t *at = begin; at + 5 <= end; at++)
    {
        if (*at != 0xE8)
        {
            continue;
        }
        int32_t relative;
        memcpy(&relative, at + 1, sizeof(relative));
        if (at + 5 + relative == comparator)
        {
            calls.push_back(at);
        }
    }
    if (calls.size() < 8 || calls.size() > 40)
    {
        Platform::Print("inventory order: the client's inventory sort is called from %u places, not the 20 expected; the game's own order stays\n",
            static_cast<unsigned>(calls.size()));
        return;
    }

    s_original = comparator;
    size_t redirected = 0;
    for (uint8_t *call : calls)
    {
        if (RedirectCall(call, reinterpret_cast<const void *>(&Hk_CompareThunk)))
        {
            redirected++;
        }
    }
    s_installed = redirected > 0;
    Platform::Print("inventory order: the in-game \"Newest\" sort now follows acquisition time (%u of %u calls redirected)\n",
        static_cast<unsigned>(redirected), static_cast<unsigned>(calls.size()));
}

} // namespace

// 14 Nov 2026: the comparison count, at most every 2 seconds and only when
// it moved by a lot. A long start-up shows here as one big number straight
// after the game comes back from taking in the inventory.
static void Report()
{
    const auto now = std::chrono::steady_clock::now();
    if (now < s_nextReport)
    {
        return;
    }
    s_nextReport = now + std::chrono::seconds{ 2 };
    const uint64_t compares = s_compares.load(std::memory_order_relaxed);
    if (compares - s_reportedCompares < 10000)
    {
        return;
    }
    Platform::Print("inventory order: %llu comparisons since the last report (%llu of them answered from the "
                    "acquisition table, %llu in all)\n",
        static_cast<unsigned long long>(compares - s_reportedCompares),
        static_cast<unsigned long long>(s_comparesFromTable.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(compares));
    s_reportedCompares = compares;
}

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
    const auto now = std::chrono::steady_clock::now();
    if (now < s_nextTry)
    {
        return;
    }
    s_nextTry = now + std::chrono::seconds{ 2 };
    Install();
}

} // namespace ClientInventoryOrder

#else

namespace ClientInventoryOrder
{
void Update()
{
}
} // namespace ClientInventoryOrder

#endif
