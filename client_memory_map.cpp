#include "stdafx.h"
#include "client_memory_map.h"
#include "config.h"
#include "platform.h"

// See client_memory_map.h (2 Dec 2026).
//
// WHO ASKED. KERNELBASE.dll's VirtualAlloc and VirtualFree are hooked (every
// program file's VirtualAlloc ends up there). A new block (MEM_RESERVE, or
// MEM_COMMIT with no address given) is noted with the program file that
// called VirtualAlloc and the first one on the call stack that is not a
// Windows or runtime file and not tier0.dll (the game's own memory manager,
// which asks for big blocks on behalf of everything). MEM_RELEASE forgets it.
//
// THE WINDOWS HEAP. Most of the game's memory turned out to be in Windows
// heaps, which grow through a call inside ntdll that VirtualAlloc never sees.
// So ntdll's RtlAllocateHeap, RtlReAllocateHeap and RtlFreeHeap are hooked
// too, and one allocation in 16 is followed: the ones whose address falls in
// a fixed sixteenth (a hash of the address), so a free is matched to its
// allocation without a lock on every call. A followed allocation keeps its
// size and the first program file on the stack that is not Windows, the
// runtime or tier0, until it is freed. The map multiplies what is still held
// by 16. HeapCreate is hooked to say which program file made each heap, and
// each heap's own totals come from HeapSummary.
//
// NEVER ALLOCATE OR ASK THE LOADER INSIDE A HOOK. The first heap build froze
// the game at start-up (2 Dec 2026): a hook held this file's lock while its
// std::unordered_map allocated, and the allocation needed a heap lock held by
// a thread that was itself waiting in a hook for this file's lock. So every
// table here is a fixed block taken once from VirtualAlloc before the hooks
// go in, the hooks only read and write those tables, and the list of program
// files is filled from Update (the game's main thread, outside any hook), not
// from inside a hook: an address in a program file loaded since the last
// refresh shows as "no program file" until the next one.
//
// The hooks only note; they never change what the hooked call does.
//
// FROM THE START (6 Dec 2026). The maps of 2 Dec put about 775 MB down as
// "not seen being made": the hooks only went in at the first game frame, so
// everything the engine, Direct3D and the graphics driver made while the game
// started up was missed. Now StartEarly, called from InstallGC before the
// engine starts, puts the hooks in first. What is still not seen is named by
// what it looks like when the map is written: graphics card memory the
// driver maps in (write-combined pages), Windows heap growth (a heap
// segment's 0xFFEEFFEE signature, with the heap it belongs to), the file
// behind each mapped block, and a list of what is left by size with the
// first bytes of each kind.

#if defined(_WIN32) && !defined(_WIN64) && defined(_MSC_VER)

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <vector>
#include <windows.h>
#include <tlhelp32.h>
#include <funchook.h>

namespace ClientMemoryMap
{

namespace
{

constexpr DWORD kLookMs = 10000;
constexpr DWORD kLeastBetweenMapsMs = 60000;
constexpr double kMb = 1048576.0;
constexpr unsigned kSampleEvery = 16;

// ---------------------------------------------------------------------------
// "This thread is inside one of our hooks already": a slot per thread,
// claimed with its thread id. Not __declspec(thread): implicit thread-local
// storage in a dll loaded after the game started is missing on some threads
// (a build crashed reading it, 2 Dec 2026), and TlsSetValue can allocate from
// the very heap being watched. Two threads landing on the same slot only means
// one of them is not followed for that call.
volatile LONG s_insideThreads[4096];

inline volatile LONG &InsideSlot(LONG thread)
{
    return s_insideThreads[(static_cast<DWORD>(thread) >> 2) & 4095];
}

inline bool Enter()
{
    const LONG thread = static_cast<LONG>(GetCurrentThreadId());
    return InterlockedCompareExchange(&InsideSlot(thread), thread, 0) == 0;
}

inline void Leave()
{
    const LONG thread = static_cast<LONG>(GetCurrentThreadId());
    InterlockedCompareExchange(&InsideSlot(thread), 0, thread);
}

// ---------------------------------------------------------------------------
// Program files: a fixed table, filled from Update. Entry 0 is "no program
// file". s_sorted holds the indexes sorted by start address for lookups.
struct ModuleEntry
{
    uintptr_t begin;
    uintptr_t end;
    bool plumbing; // Windows, the runtime, tier0 or the GC itself
    char name[48];
};

constexpr int kMostModules = 1024;
ModuleEntry *s_moduleTable;
uint16_t *s_sorted;
volatile LONG s_moduleCount; // entries in s_moduleTable, including entry 0
int s_sortedCount;
SRWLOCK s_moduleLock = SRWLOCK_INIT;

bool IsPlumbing(const char *name)
{
    static const char *const kPlumbing[] = { "kernelbase.dll", "kernel32.dll", "ntdll.dll", "tier0.dll",
        "ucrtbase.dll", "vcruntime140.dll", "msvcr100.dll", "msvcr120.dll", "msvcp140.dll", "csgc.dll" };
    for (const char *plumbing : kPlumbing)
    {
        if (_stricmp(name, plumbing) == 0)
        {
            return true;
        }
    }
    return false;
}

// Adds the program files loaded since the last call. Main thread only.
void RefreshModules()
{
    using EnumModulesFn = BOOL(WINAPI *)(HANDLE, HMODULE *, DWORD, LPDWORD);
    static EnumModulesFn enumModules = reinterpret_cast<EnumModulesFn>(
        reinterpret_cast<void *>(GetProcAddress(GetModuleHandleA("kernel32.dll"), "K32EnumProcessModules")));
    if (!enumModules || !s_moduleTable)
    {
        return;
    }
    static HMODULE list[kMostModules];
    DWORD needed = 0;
    if (!enumModules(GetCurrentProcess(), list, sizeof(list), &needed))
    {
        return;
    }
    const DWORD count = std::min<DWORD>(needed / sizeof(HMODULE), kMostModules);
    for (DWORD i = 0; i < count; ++i)
    {
        const uintptr_t begin = reinterpret_cast<uintptr_t>(list[i]);
        bool known = false;
        for (LONG m = 1; m < s_moduleCount; ++m)
        {
            if (s_moduleTable[m].begin == begin)
            {
                known = true;
                break;
            }
        }
        if (known || s_moduleCount >= kMostModules)
        {
            continue;
        }
        ModuleEntry entry{};
        char path[MAX_PATH];
        if (!GetModuleFileNameA(list[i], path, MAX_PATH))
        {
            continue;
        }
        const char *slash = strrchr(path, '\\');
        strncpy_s(entry.name, slash ? slash + 1 : path, _TRUNCATE);
        const IMAGE_DOS_HEADER *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(list[i]);
        const IMAGE_NT_HEADERS32 *nt =
            reinterpret_cast<const IMAGE_NT_HEADERS32 *>(reinterpret_cast<const uint8_t *>(list[i]) + dos->e_lfanew);
        entry.begin = begin;
        entry.end = begin + nt->OptionalHeader.SizeOfImage;
        entry.plumbing = IsPlumbing(entry.name);
        // The new entry goes in, then the sorted index is redone, under the
        // lock; nothing in here allocates.
        AcquireSRWLockExclusive(&s_moduleLock);
        for (LONG m = 1; m < s_moduleCount; ++m)
        {
            if (s_moduleTable[m].begin == begin)
            {
                known = true; // the load notification put it in meanwhile
                break;
            }
        }
        if (known || s_moduleCount >= kMostModules)
        {
            ReleaseSRWLockExclusive(&s_moduleLock);
            continue;
        }
        const LONG index = s_moduleCount;
        s_moduleTable[index] = entry;
        s_moduleCount = index + 1;
        int at = s_sortedCount;
        while (at > 0 && s_moduleTable[s_sorted[at - 1]].begin > entry.begin)
        {
            s_sorted[at] = s_sorted[at - 1];
            --at;
        }
        s_sorted[at] = static_cast<uint16_t>(index);
        ++s_sortedCount;
        ReleaseSRWLockExclusive(&s_moduleLock);
    }
}

// A program file as Windows loads it (6 Dec 2026). With the hooks in from
// the start, most program files load after them, and an address in one not
// yet in the table could not be named. Windows' DLL load notification hands
// over the start, size and name, so the entry goes in at once with no call
// into the loader and nothing allocated (it runs under the loader's lock).
struct LoaderString
{
    USHORT length;
    USHORT maximumLength;
    const wchar_t *buffer;
};
struct LoadedNotice
{
    ULONG flags;
    const LoaderString *fullName;
    const LoaderString *baseName;
    void *base;
    ULONG size;
};
using DllNotificationFn = VOID(CALLBACK *)(ULONG, const LoadedNotice *, PVOID);
using RegisterDllNotificationFn = LONG(NTAPI *)(ULONG, DllNotificationFn, PVOID, PVOID *);
void *s_dllCookie;

// Notes every DLL as it loads, so memory can be named after it.
VOID CALLBACK OnDllNotification(ULONG reason, const LoadedNotice *notice, PVOID)
{
    if (reason != 1 || !notice || !notice->base || !s_moduleTable) // 1: loaded
    {
        return;
    }
    const uintptr_t begin = reinterpret_cast<uintptr_t>(notice->base);
    ModuleEntry entry{};
    if (notice->baseName && notice->baseName->buffer)
    {
        const int chars = (std::min)(static_cast<int>(notice->baseName->length / sizeof(wchar_t)),
            static_cast<int>(sizeof(entry.name)) - 1);
        for (int i = 0; i < chars; ++i)
        {
            const wchar_t c = notice->baseName->buffer[i];
            entry.name[i] = c < 128 ? static_cast<char>(c) : '?';
        }
        entry.name[chars] = 0;
    }
    entry.begin = begin;
    entry.end = begin + notice->size;
    entry.plumbing = IsPlumbing(entry.name);
    AcquireSRWLockExclusive(&s_moduleLock);
    bool known = false;
    for (LONG m = 1; m < s_moduleCount; ++m)
    {
        if (s_moduleTable[m].begin == begin)
        {
            known = true;
            break;
        }
    }
    if (!known && s_moduleCount < kMostModules)
    {
        const LONG index = s_moduleCount;
        s_moduleTable[index] = entry;
        s_moduleCount = index + 1;
        int at = s_sortedCount;
        while (at > 0 && s_moduleTable[s_sorted[at - 1]].begin > entry.begin)
        {
            s_sorted[at] = s_sorted[at - 1];
            --at;
        }
        s_sorted[at] = static_cast<uint16_t>(index);
        ++s_sortedCount;
    }
    ReleaseSRWLockExclusive(&s_moduleLock);
}

// The module index for a code address; 0 when it is in none known yet.
uint16_t ModuleAt(const void *address)
{
    const uintptr_t at = reinterpret_cast<uintptr_t>(address);
    uint16_t found = 0;
    AcquireSRWLockShared(&s_moduleLock);
    int low = 0, high = s_sortedCount - 1, best = -1;
    while (low <= high)
    {
        const int mid = (low + high) / 2;
        if (s_moduleTable[s_sorted[mid]].begin <= at)
        {
            best = mid;
            low = mid + 1;
        }
        else
        {
            high = mid - 1;
        }
    }
    if (best >= 0 && at < s_moduleTable[s_sorted[best]].end)
    {
        found = s_sorted[best];
    }
    ReleaseSRWLockShared(&s_moduleLock);
    return found;
}

// VirtualAlloc's caller (the first frame outside kernelbase and kernel32)
// and the first program file on the stack that is not plumbing.
void WhoAsked(ULONG skip, uint16_t &asker, uint16_t &behind, uint32_t *sites = nullptr)
{
    void *frames[40];
    const USHORT count = RtlCaptureStackBackTrace(skip, 40, frames, nullptr);
    asker = 0;
    behind = 0;
    if (sites)
    {
        sites[0] = sites[1] = sites[2] = 0;
    }
    bool haveAsker = false;
    for (USHORT i = 0; i < count; ++i)
    {
        const uint16_t index = ModuleAt(frames[i]);
        if (index == 0)
        {
            continue;
        }
        const char *name = s_moduleTable[index].name;
        if (!haveAsker && _stricmp(name, "kernelbase.dll") != 0 && _stricmp(name, "kernel32.dll") != 0)
        {
            asker = index;
            haveAsker = true;
        }
        behind = index;
        if (!s_moduleTable[index].plumbing)
        {
            // The call sites: this frame, the one above it, and (6 Dec 2026)
            // the first frame further up that is in a different program file,
            // so a map says who asked the program file (who made the model
            // cache load, for example), not only which of its functions.
            if (sites)
            {
                // the first frame in this program file, then the first frame
                // in each of the next two different program files further up
                sites[0] = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(frames[i]));
                uint16_t last = index;
                int filled = 1;
                for (USHORT j = static_cast<USHORT>(i + 1); j < count && filled < 3; ++j)
                {
                    const uint16_t other = ModuleAt(frames[j]);
                    if (other && other != last && !s_moduleTable[other].plumbing)
                    {
                        sites[filled++] = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(frames[j]));
                        last = other;
                    }
                }
            }
            return;
        }
    }
}

// ---------------------------------------------------------------------------
// A fixed open-addressing table: key 0 is empty, key 1 a removed entry.
template <typename Value> struct FixedTable
{
    struct Slot
    {
        uintptr_t key;
        Value value;
    };
    Slot *slots = nullptr;
    uint32_t mask = 0;
    uint32_t used = 0; // live plus removed
    uint32_t live = 0;
    uint32_t dropped = 0; // inserts refused because the table was too full
    SRWLOCK lock = SRWLOCK_INIT;

    bool Create(uint32_t capacityPowerOfTwo)
    {
        slots = static_cast<Slot *>(
            VirtualAlloc(nullptr, sizeof(Slot) * capacityPowerOfTwo, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        mask = capacityPowerOfTwo - 1;
        return slots != nullptr;
    }

    static uint32_t Hash(uintptr_t key)
    {
        return static_cast<uint32_t>(key >> 3) * 2246822519u;
    }

    // Caller holds the lock exclusively.
    void Put(uintptr_t key, const Value &value)
    {
        uint32_t at = Hash(key) & mask;
        int removedAt = -1;
        for (uint32_t probe = 0; probe <= mask; ++probe, at = (at + 1) & mask)
        {
            if (slots[at].key == key)
            {
                slots[at].value = value;
                return;
            }
            if (slots[at].key == 1 && removedAt < 0)
            {
                removedAt = static_cast<int>(at);
            }
            if (slots[at].key == 0)
            {
                break;
            }
        }
        if (removedAt >= 0)
        {
            slots[removedAt].key = key;
            slots[removedAt].value = value;
            ++live;
            return;
        }
        if (used + 1 > (mask + 1) / 4 * 3)
        {
            ++dropped;
            return;
        }
        slots[at].key = key;
        slots[at].value = value;
        ++used;
        ++live;
    }

    // Caller holds the lock exclusively.
    void Remove(uintptr_t key)
    {
        uint32_t at = Hash(key) & mask;
        for (uint32_t probe = 0; probe <= mask; ++probe, at = (at + 1) & mask)
        {
            if (slots[at].key == key)
            {
                slots[at].key = 1;
                --live;
                return;
            }
            if (slots[at].key == 0)
            {
                return;
            }
        }
    }
};

struct BlockNote
{
    uint32_t size;
    uint16_t asker;
    uint16_t behind;
    uint32_t sites[3]; // return addresses: the first frame in "behind" and the two above it
};

struct HeapNote
{
    uint32_t size;
    uint16_t module;
    uint16_t heap; // index into s_heaps
};

FixedTable<BlockNote> s_blocks;     // VirtualAlloc blocks
FixedTable<HeapNote> s_heapSamples; // one heap allocation in 16

inline bool Followed(const void *address)
{
    return ((static_cast<uint32_t>(reinterpret_cast<uintptr_t>(address) >> 4) * 2654435761u) >> 28) == 0;
}

// Heaps seen, with the program file that made each (0 when made before the
// GC started). Slots are claimed with a compare-exchange, never freed.
constexpr int kMostHeaps = 256;
struct HeapEntry
{
    void *volatile heap;
    uint16_t maker;
};
HeapEntry s_heaps[kMostHeaps];

// Gives each Windows heap a small number.
uint16_t HeapIndex(void *heap)
{
    for (int i = 0; i < kMostHeaps; ++i)
    {
        void *current = s_heaps[i].heap;
        if (current == heap)
        {
            return static_cast<uint16_t>(i);
        }
        if (!current && !InterlockedCompareExchangePointer(&s_heaps[i].heap, heap, nullptr))
        {
            return static_cast<uint16_t>(i);
        }
        if (s_heaps[i].heap == heap)
        {
            return static_cast<uint16_t>(i);
        }
    }
    return kMostHeaps - 1;
}

// ---------------------------------------------------------------------------
using VirtualAllocFn = LPVOID(WINAPI *)(LPVOID, SIZE_T, DWORD, DWORD);
using VirtualFreeFn = BOOL(WINAPI *)(LPVOID, SIZE_T, DWORD);
using RtlAllocateHeapFn = PVOID(NTAPI *)(PVOID, ULONG, SIZE_T);
using RtlReAllocateHeapFn = PVOID(NTAPI *)(PVOID, ULONG, PVOID, SIZE_T);
using RtlFreeHeapFn = BOOLEAN(NTAPI *)(PVOID, ULONG, PVOID);
using HeapCreateFn = HANDLE(WINAPI *)(DWORD, SIZE_T, SIZE_T);
using NtAllocateVirtualMemoryFn = LONG(NTAPI *)(HANDLE, PVOID *, ULONG_PTR, PSIZE_T, ULONG, ULONG);
using NtFreeVirtualMemoryFn = LONG(NTAPI *)(HANDLE, PVOID *, PSIZE_T, ULONG);

NtAllocateVirtualMemoryFn s_ntAllocateVirtualMemory;
NtFreeVirtualMemoryFn s_ntFreeVirtualMemory;
VirtualAllocFn s_virtualAlloc;
VirtualFreeFn s_virtualFree;
RtlAllocateHeapFn s_rtlAllocateHeap;
RtlReAllocateHeapFn s_rtlReAllocateHeap;
RtlFreeHeapFn s_rtlFreeHeap;
HeapCreateFn s_heapCreate;

void FollowAllocation(PVOID heap, void *block, SIZE_T size)
{
    uint16_t asker, behind;
    WhoAsked(3, asker, behind);
    const HeapNote note{ static_cast<uint32_t>(size), behind, HeapIndex(heap) };
    AcquireSRWLockExclusive(&s_heapSamples.lock);
    s_heapSamples.Put(reinterpret_cast<uintptr_t>(block), note);
    ReleaseSRWLockExclusive(&s_heapSamples.lock);
}

void ForgetAllocation(void *block)
{
    AcquireSRWLockExclusive(&s_heapSamples.lock);
    s_heapSamples.Remove(reinterpret_cast<uintptr_t>(block));
    ReleaseSRWLockExclusive(&s_heapSamples.lock);
}

PVOID NTAPI HookedRtlAllocateHeap(PVOID heap, ULONG flags, SIZE_T size)
{
    PVOID block = s_rtlAllocateHeap(heap, flags, size);
    if (block && Followed(block) && Enter())
    {
        FollowAllocation(heap, block, size);
        Leave();
    }
    return block;
}

PVOID NTAPI HookedRtlReAllocateHeap(PVOID heap, ULONG flags, PVOID old, SIZE_T size)
{
    PVOID block = s_rtlReAllocateHeap(heap, flags, old, size);
    if (block && Enter())
    {
        if (old && Followed(old))
        {
            ForgetAllocation(old);
        }
        if (Followed(block))
        {
            FollowAllocation(heap, block, size);
        }
        Leave();
    }
    return block;
}

BOOLEAN NTAPI HookedRtlFreeHeap(PVOID heap, ULONG flags, PVOID block)
{
    if (block && Followed(block) && Enter())
    {
        ForgetAllocation(block);
        Leave();
    }
    return s_rtlFreeHeap(heap, flags, block);
}

HANDLE WINAPI HookedHeapCreate(DWORD options, SIZE_T initial, SIZE_T maximum)
{
    HANDLE heap = s_heapCreate(options, initial, maximum);
    if (heap && Enter())
    {
        uint16_t asker, behind;
        WhoAsked(1, asker, behind);
        s_heaps[HeapIndex(heap)].maker = behind;
        Leave();
    }
    return heap;
}

// Every new block made from user mode, including the ones the Windows heap
// and graphics drivers make without VirtualAlloc. A block VirtualAlloc made
// is noted here first and then again, with the better names, by
// HookedVirtualAlloc once VirtualAlloc returns.
LONG NTAPI HookedNtAllocateVirtualMemory(HANDLE process, PVOID *base, ULONG_PTR zeroBits, PSIZE_T size, ULONG type,
    ULONG protect)
{
    void *asked = base ? *base : nullptr;
    const LONG status = s_ntAllocateVirtualMemory(process, base, zeroBits, size, type, protect);
    if (status >= 0 && base && *base && size && ((type & MEM_RESERVE) || !asked) && process == GetCurrentProcess() &&
        Enter())
    {
        BlockNote note{ static_cast<uint32_t>(*size), 0, 0, { 0, 0, 0 } };
        WhoAsked(2, note.asker, note.behind, note.sites);
        AcquireSRWLockExclusive(&s_blocks.lock);
        s_blocks.Put(reinterpret_cast<uintptr_t>(*base), note);
        ReleaseSRWLockExclusive(&s_blocks.lock);
        Leave();
    }
    return status;
}

LONG NTAPI HookedNtFreeVirtualMemory(HANDLE process, PVOID *base, PSIZE_T size, ULONG type)
{
    void *freed = base ? *base : nullptr;
    const LONG status = s_ntFreeVirtualMemory(process, base, size, type);
    if (status >= 0 && freed && (type & MEM_RELEASE) && process == GetCurrentProcess() && Enter())
    {
        AcquireSRWLockExclusive(&s_blocks.lock);
        s_blocks.Remove(reinterpret_cast<uintptr_t>(freed));
        ReleaseSRWLockExclusive(&s_blocks.lock);
        Leave();
    }
    return status;
}

LPVOID WINAPI HookedVirtualAlloc(LPVOID address, SIZE_T size, DWORD type, DWORD protect)
{
    LPVOID block = s_virtualAlloc(address, size, type, protect);
    if (block && ((type & MEM_RESERVE) || !address) && Enter())
    {
        BlockNote note{ static_cast<uint32_t>(size), 0, 0, { 0, 0, 0 } };
        WhoAsked(2, note.asker, note.behind, note.sites);
        AcquireSRWLockExclusive(&s_blocks.lock);
        s_blocks.Put(reinterpret_cast<uintptr_t>(block), note);
        ReleaseSRWLockExclusive(&s_blocks.lock);
        Leave();
    }
    return block;
}

BOOL WINAPI HookedVirtualFree(LPVOID address, SIZE_T size, DWORD type)
{
    const BOOL done = s_virtualFree(address, size, type);
    if (done && (type & MEM_RELEASE) && Enter())
    {
        AcquireSRWLockExclusive(&s_blocks.lock);
        s_blocks.Remove(reinterpret_cast<uintptr_t>(address));
        ReleaseSRWLockExclusive(&s_blocks.lock);
        Leave();
    }
    return done;
}

bool Hook(void *target, void *hook, void **original)
{
    funchook_t *funchook = funchook_create();
    if (!funchook)
    {
        return false;
    }
    void *temp = target;
    if (funchook_prepare(funchook, &temp, hook) != 0)
    {
        funchook_destroy(funchook);
        return false;
    }
    *original = temp;
    return funchook_install(funchook, 0) == 0;
}

bool s_checked, s_on;
DWORD s_lookedAt, s_wroteAt, s_refreshedAt;
uint64_t s_highest;

// PANORAMA'S OWN PIECES (2 Dec 2026). The memory map names a block after
// whoever asked for it first, and the 192 KB blocks named after panorama's
// renderer turned out to hold other things by the time the map was written
// (the game's allocator hands blocks on). So panorama's piece allocator
// itself is watched: every new piece (panorama.dll+155610, called with the
// chain as "this" and the size wanted) is counted against its chain, and
// when the map is written each chain is walked from its newest piece, which
// gives exactly what panorama holds right now.
constexpr uint32_t kPanoramaNewPiece = 0x155610;
constexpr int kMostChains = 4096;
struct ChainNote
{
    void *chain;
    uint32_t pieces; // pieces made for it so far
    uint64_t bytes;  // bytes asked for so far
};
ChainNote s_chains[kMostChains];
int s_chainCount;
bool s_chainsFull;
SRWLOCK s_chainLock = SRWLOCK_INIT;
using NewPieceFn = void *(__thiscall *)(void *, int);
NewPieceFn s_newPiece;
bool s_panoramaTried;

// Counts memory the engine's small-block allocator takes.
void *__fastcall HookedNewPiece(void *chain, void * /*edx*/, int size)
{
    void *piece = s_newPiece(chain, size);
    AcquireSRWLockExclusive(&s_chainLock);
    int i = 0;
    for (; i < s_chainCount && s_chains[i].chain != chain; ++i)
    {
    }
    if (i == s_chainCount)
    {
        if (s_chainCount < kMostChains)
        {
            s_chains[s_chainCount++] = ChainNote{ chain, 0, 0 };
        }
        else
        {
            s_chainsFull = true;
            i = -1;
        }
    }
    if (i >= 0)
    {
        ++s_chains[i].pieces;
        s_chains[i].bytes += static_cast<uint32_t>(size);
    }
    ReleaseSRWLockExclusive(&s_chainLock);
    return piece;
}

bool Hook(void *target, void *hook, void **original);

// Counts memory the menus (Panorama) take, once that DLL is loaded.
void TryHookPanorama()
{
    if (s_panoramaTried)
    {
        return;
    }
    HMODULE panorama = GetModuleHandleA("panorama.dll");
    if (!panorama)
    {
        return;
    }
    s_panoramaTried = true;
    uint8_t *target = reinterpret_cast<uint8_t *>(panorama) + kPanoramaNewPiece;
    static const uint8_t kExpected[] = { 0x55, 0x8B, 0xEC, 0x56, 0x8B, 0xF1, 0x57, 0x8B, 0x7D, 0x08 };
    if (memcmp(target, kExpected, sizeof(kExpected)) != 0)
    {
        Platform::Print("memory map: panorama's piece allocator not where expected; not watched\n");
        return;
    }
    const bool ok = Hook(target, reinterpret_cast<void *>(&HookedNewPiece), reinterpret_cast<void **>(&s_newPiece));
    Platform::Print("memory map: panorama's piece allocator %s\n", ok ? "watched" : "could not be watched");
}

// Walks one chain (newest piece first; each piece starts with the next
// older piece, then the bytes still free in it). False if the chain has gone.
bool WalkChain(void *chain, uint32_t &pieces, uint64_t &freeBytes, uint32_t &pieceSize)
{
    pieces = 0;
    freeBytes = 0;
    pieceSize = 0;
    __try
    {
        pieceSize = static_cast<const uint32_t *>(chain)[1];
        const uint32_t *piece = *static_cast<const uint32_t *const *>(chain);
        while (piece && pieces < 200000)
        {
            ++pieces;
            freeBytes += piece[1] & ~7u;
            piece = reinterpret_cast<const uint32_t *>(static_cast<uintptr_t>(piece[0]));
        }
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

// Puts the counters on the memory functions.
void InstallHooks()
{
    s_moduleTable = static_cast<ModuleEntry *>(
        VirtualAlloc(nullptr, sizeof(ModuleEntry) * kMostModules, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    s_sorted = static_cast<uint16_t *>(
        VirtualAlloc(nullptr, sizeof(uint16_t) * kMostModules, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (!s_moduleTable || !s_sorted || !s_blocks.Create(1u << 16) || !s_heapSamples.Create(1u << 19))
    {
        Platform::Print("memory map: could not set aside its tables; off\n");
        s_on = false;
        return;
    }
    strcpy_s(s_moduleTable[0].name, "no program file");
    s_moduleCount = 1;
    RefreshModules();
    {
        RegisterDllNotificationFn registerNotification = reinterpret_cast<RegisterDllNotificationFn>(
            reinterpret_cast<void *>(GetProcAddress(GetModuleHandleA("ntdll.dll"), "LdrRegisterDllNotification")));
        if (!registerNotification || registerNotification(0, &OnDllNotification, nullptr, &s_dllCookie) < 0)
        {
            Platform::Print("memory map: program files loaded from now on are only named at the next look\n");
        }
    }

    HMODULE kernelbase = GetModuleHandleA("kernelbase.dll");
    HMODULE ntdll = GetModuleHandleA("ntdll.dll");
    auto find = [](HMODULE module, const char *name) {
        return module ? reinterpret_cast<void *>(GetProcAddress(module, name)) : nullptr;
    };
    void *alloc = find(kernelbase, "VirtualAlloc");
    void *release = find(kernelbase, "VirtualFree");
    void *heapCreate = find(kernelbase, "HeapCreate");
    void *heapAlloc = find(ntdll, "RtlAllocateHeap");
    void *heapReAlloc = find(ntdll, "RtlReAllocateHeap");
    void *heapFree = find(ntdll, "RtlFreeHeap");
    void *ntAlloc = find(ntdll, "NtAllocateVirtualMemory");
    void *ntFree = find(ntdll, "NtFreeVirtualMemory");
    const bool ntWatched = ntAlloc && ntFree &&
        Hook(ntFree, reinterpret_cast<void *>(&HookedNtFreeVirtualMemory), reinterpret_cast<void **>(&s_ntFreeVirtualMemory)) &&
        Hook(ntAlloc, reinterpret_cast<void *>(&HookedNtAllocateVirtualMemory),
            reinterpret_cast<void **>(&s_ntAllocateVirtualMemory));
    const bool blocksWatched = alloc && release &&
        Hook(alloc, reinterpret_cast<void *>(&HookedVirtualAlloc), reinterpret_cast<void **>(&s_virtualAlloc)) &&
        Hook(release, reinterpret_cast<void *>(&HookedVirtualFree), reinterpret_cast<void **>(&s_virtualFree));
    // The free hook goes in before the allocation hook, so nothing followed
    // can be freed unseen.
    const bool heapsWatched = heapCreate && heapAlloc && heapReAlloc && heapFree &&
        Hook(heapCreate, reinterpret_cast<void *>(&HookedHeapCreate), reinterpret_cast<void **>(&s_heapCreate)) &&
        Hook(heapFree, reinterpret_cast<void *>(&HookedRtlFreeHeap), reinterpret_cast<void **>(&s_rtlFreeHeap)) &&
        Hook(heapReAlloc, reinterpret_cast<void *>(&HookedRtlReAllocateHeap),
            reinterpret_cast<void **>(&s_rtlReAllocateHeap)) &&
        Hook(heapAlloc, reinterpret_cast<void *>(&HookedRtlAllocateHeap), reinterpret_cast<void **>(&s_rtlAllocateHeap));
    Platform::Print("memory map: on (test only); csgo_gc/memory_map.txt is written at each new memory high%s%s%s\n",
        blocksWatched ? "" : " (VirtualAlloc could not be watched)", ntWatched ? "" : " (NtAllocateVirtualMemory could not be watched)",
        heapsWatched ? "" : " (the Windows heap could not be watched)");
}

// ---------------------------------------------------------------------------
// HeapSummary (Windows 7 and later), looked up so the build does not depend
// on the Windows version the headers target.
struct HeapTotals
{
    DWORD cb;
    SIZE_T cbAllocated;
    SIZE_T cbCommitted;
    SIZE_T cbReserved;
    SIZE_T cbMaxReserve;
};
using HeapSummaryFn = BOOL(WINAPI *)(HANDLE, DWORD, HeapTotals *);

struct Block
{
    uintptr_t base = 0;
    uint64_t committed = 0;
    uint64_t reserved = 0;
    DWORD type = 0;
    bool guard = false;
    bool writeCombined = false; // a committed part has PAGE_WRITECOMBINE (graphics card memory)
    bool noCache = false;       // a committed part has PAGE_NOCACHE
    DWORD firstProtect = 0;     // the protection of its first committed part
};

// The heap a block belongs to when it starts like a Windows heap segment
// (32-bit _HEAP_SEGMENT: SegmentSignature 0xFFEEFFEE at +8, the heap at
// +0x18; the heap's own first block starts the same way). Kept apart from
// WriteMapInner because __try cannot sit in a function with C++ objects.
bool HeapOfSegment(uintptr_t base, uintptr_t &heap)
{
    heap = 0;
    __try
    {
        const uint32_t *words = reinterpret_cast<const uint32_t *>(base);
        if (words[2] != 0xFFEEFFEEu)
        {
            return false;
        }
        heap = words[6];
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

// The first four words of a block, if they can be read.
bool FirstWords(uintptr_t base, uint32_t (&words)[4])
{
    __try
    {
        const uint32_t *at = reinterpret_cast<const uint32_t *>(base);
        for (int i = 0; i < 4; ++i)
        {
            words[i] = at[i];
        }
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

struct Owner
{
    uint64_t committed = 0, reserved = 0;
    int blocks = 0;
};

const char *NameOf(uint16_t index)
{
    return s_moduleTable[index < s_moduleCount ? index : 0].name;
}

// A thread can end between the snapshot and this look, and its TEB goes with
// it: reading a gone TEB ended the game while the map was written during a
// map load (6 Dec 2026, exit code 100). So the read is guarded.
void ThreadStackSize(PVOID teb, uint64_t &reserved, uint64_t &committed)
{
    reserved = committed = 0;
    if (!teb)
    {
        return;
    }
    __try
    {
        MEMORY_BASIC_INFORMATION tebInfo;
        if (VirtualQuery(teb, &tebInfo, sizeof(tebInfo)) != sizeof(tebInfo) || tebInfo.State != MEM_COMMIT)
        {
            return;
        }
        const uintptr_t stackLimit = reinterpret_cast<const volatile uintptr_t *>(teb)[2]; // NT_TIB StackLimit
        MEMORY_BASIC_INFORMATION info;
        if (!stackLimit || VirtualQuery(reinterpret_cast<LPCVOID>(stackLimit), &info, sizeof(info)) != sizeof(info))
        {
            return;
        }
        uintptr_t at = reinterpret_cast<uintptr_t>(info.AllocationBase);
        const uintptr_t base = at;
        MEMORY_BASIC_INFORMATION part;
        while (VirtualQuery(reinterpret_cast<LPCVOID>(at), &part, sizeof(part)) == sizeof(part) &&
               reinterpret_cast<uintptr_t>(part.AllocationBase) == base && part.RegionSize)
        {
            reserved += part.RegionSize;
            if (part.State == MEM_COMMIT)
            {
                committed += part.RegionSize;
            }
            at += part.RegionSize;
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        reserved = committed = 0;
    }
}

void WriteMapInner(uint64_t inUse)
{
    RefreshModules();

    // The whole address space.
    std::map<uintptr_t, Block> blocks;
    std::vector<uint64_t> frees;
    uint64_t total[3][2] = {};
    uint64_t freeTotal = 0;
    uintptr_t address = 0x10000;
    MEMORY_BASIC_INFORMATION info;
    while (address < 0xFFFF0000u && VirtualQuery(reinterpret_cast<LPCVOID>(address), &info, sizeof(info)) == sizeof(info))
    {
        const uintptr_t base = reinterpret_cast<uintptr_t>(info.BaseAddress);
        const uintptr_t size = info.RegionSize;
        if (info.State == MEM_FREE)
        {
            frees.push_back(size);
            freeTotal += size;
        }
        else
        {
            const int kind = info.Type == MEM_IMAGE ? 0 : (info.Type == MEM_MAPPED ? 1 : 2);
            Block &block = blocks[reinterpret_cast<uintptr_t>(info.AllocationBase)];
            block.base = reinterpret_cast<uintptr_t>(info.AllocationBase);
            block.type = info.Type;
            if (info.State == MEM_COMMIT)
            {
                block.committed += size;
                total[kind][0] += size;
                if (info.Protect & PAGE_GUARD)
                {
                    block.guard = true;
                }
                if (info.Protect & PAGE_WRITECOMBINE)
                {
                    block.writeCombined = true;
                }
                if (info.Protect & PAGE_NOCACHE)
                {
                    block.noCache = true;
                }
                if (!block.firstProtect)
                {
                    block.firstProtect = info.Protect;
                }
            }
            else
            {
                block.reserved += size;
                total[kind][1] += size;
            }
        }
        if (base + size <= address)
        {
            break;
        }
        address = base + size;
    }

    std::vector<HANDLE> heaps(256);
    const DWORD heapCount = GetProcessHeaps(static_cast<DWORD>(heaps.size()), heaps.data());
    heaps.resize(std::min<DWORD>(heapCount, 256));

    // A copy of the VirtualAlloc notes, taken under the lock into a buffer
    // sized before the lock is taken (nothing allocates under it).
    struct Copied
    {
        uintptr_t key;
        BlockNote note;
    };
    std::vector<Copied> copied(s_blocks.mask + 1);
    size_t copiedCount = 0;
    AcquireSRWLockShared(&s_blocks.lock);
    for (uint32_t i = 0; i <= s_blocks.mask; ++i)
    {
        if (s_blocks.slots[i].key > 1)
        {
            copied[copiedCount++] = Copied{ s_blocks.slots[i].key, s_blocks.slots[i].value };
        }
    }
    ReleaseSRWLockShared(&s_blocks.lock);
    std::map<uintptr_t, BlockNote> noted;
    for (size_t i = 0; i < copiedCount; ++i)
    {
        noted[copied[i].key] = copied[i].note;
    }
    copied.clear();
    copied.shrink_to_fit();

    // Owner of each block.
    std::map<std::string, Owner> owners;
    std::vector<std::pair<const Block *, std::string>> named;
    std::vector<const Block *> unseen; // still "not seen being made" (6 Dec 2026)
    for (auto &pair : blocks)
    {
        const Block &block = pair.second;
        std::string owner;
        if (block.type == MEM_IMAGE)
        {
            owner = "program files (the exe and dlls themselves)";
        }
        else if (block.type == MEM_MAPPED)
        {
            // the file behind it, when there is one (6 Dec 2026)
            using MappedNameFn = DWORD(WINAPI *)(HANDLE, LPVOID, LPSTR, DWORD);
            static MappedNameFn mappedName = reinterpret_cast<MappedNameFn>(
                reinterpret_cast<void *>(GetProcAddress(GetModuleHandleA("kernel32.dll"), "K32GetMappedFileNameA")));
            char path[MAX_PATH] = "";
            if (mappedName && mappedName(GetCurrentProcess(), reinterpret_cast<LPVOID>(block.base), path, MAX_PATH))
            {
                const char *slash = strrchr(path, '\\');
                owner = block.committed + block.reserved >= 1048576u
                    ? std::string("mapped file ") + (slash ? slash + 1 : path)
                    : std::string("mapped files under 1 MB each");
            }
            else
            {
                owner = "shared memory with no file behind it (another program, an overlay or the driver)";
            }
        }
        else if (block.writeCombined && noted.find(block.base) == noted.end())
        {
            owner = "graphics card memory mapped in by the driver (write-combined, not seen being made)";
        }
        else if (std::find(heaps.begin(), heaps.end(), reinterpret_cast<HANDLE>(block.base)) != heaps.end())
        {
            owner = "Windows heap (first block of a heap)";
        }
        else
        {
            auto it = noted.find(block.base);
            if (it != noted.end())
            {
                owner = std::string("asked for by ") + NameOf(it->second.asker);
                if (it->second.behind && it->second.behind != it->second.asker)
                {
                    owner += std::string(" for ") + NameOf(it->second.behind);
                }
            }
            else if (block.guard && block.committed + block.reserved <= 64u * 1048576u)
            {
                owner = "thread stack";
            }
            else
            {
                uintptr_t heap = 0;
                if (block.committed && HeapOfSegment(block.base, heap))
                {
                    if (reinterpret_cast<HANDLE>(heap) == GetProcessHeap())
                    {
                        owner = "Windows heap growth: the process's own heap";
                    }
                    else
                    {
                        owner = "Windows heap growth: another heap";
                        for (int i = 0; i < kMostHeaps; ++i)
                        {
                            if (reinterpret_cast<uintptr_t>(s_heaps[i].heap) == heap && s_heaps[i].maker)
                            {
                                owner = std::string("Windows heap growth: a heap made by ") + NameOf(s_heaps[i].maker);
                                break;
                            }
                        }
                    }
                }
                else if (block.noCache)
                {
                    owner = "uncached memory a driver mapped in (not seen being made)";
                }
                else
                {
                    owner = "not seen being made (made before the GC started, or by Windows or a driver)";
                    unseen.push_back(&block);
                }
            }
        }
        Owner &o = owners[owner];
        o.committed += block.committed;
        o.reserved += block.reserved;
        ++o.blocks;
        named.emplace_back(&block, owner);
    }

    // Heap allocations still held, by heap and program file. The sums go
    // into a fixed grid sized before the lock is taken (heaps past the 63rd
    // share the last row).
    constexpr int kHeapRows = 64;
    std::vector<uint64_t> grid(static_cast<size_t>(kHeapRows) * kMostModules, 0);
    uint32_t live = 0, dropped = 0;
    AcquireSRWLockShared(&s_heapSamples.lock);
    for (uint32_t i = 0; i <= s_heapSamples.mask; ++i)
    {
        if (s_heapSamples.slots[i].key <= 1)
        {
            continue;
        }
        const HeapNote &note = s_heapSamples.slots[i].value;
        const int row = note.heap < kHeapRows ? note.heap : kHeapRows - 1;
        const int column = note.module < kMostModules ? note.module : 0;
        grid[static_cast<size_t>(row) * kMostModules + column] += note.size;
    }
    live = s_heapSamples.live;
    dropped = s_heapSamples.dropped;
    ReleaseSRWLockShared(&s_heapSamples.lock);
    struct Sum
    {
        uint16_t heap;
        uint16_t module;
        uint64_t bytes;
    };
    std::vector<Sum> sums;
    for (int row = 0; row < kHeapRows; ++row)
    {
        for (int column = 0; column < kMostModules; ++column)
        {
            const uint64_t bytes = grid[static_cast<size_t>(row) * kMostModules + column];
            if (bytes)
            {
                sums.push_back(Sum{ static_cast<uint16_t>(row), static_cast<uint16_t>(column), bytes });
            }
        }
    }
    std::sort(sums.begin(), sums.end(), [](const Sum &a, const Sum &b) { return a.bytes > b.bytes; });

    FILE *file = fopen("csgo_gc/memory_map.txt", "w");
    if (!file)
    {
        return;
    }
    SYSTEMTIME now;
    GetLocalTime(&now);
    fprintf(file, "CS:GO Project memory map at %02d:%02d:%02d, %.0f MB of the game's address space taken (a new high)\n\n",
        now.wHour, now.wMinute, now.wSecond, inUse / kMb);
    const char *kinds[3] = { "program files", "mapped files", "private" };
    for (int k = 0; k < 3; ++k)
    {
        fprintf(file, "%-14s in use %8.1f MB   set aside %8.1f MB\n", kinds[k], total[k][0] / kMb, total[k][1] / kMb);
    }
    std::sort(frees.begin(), frees.end(), std::greater<uint64_t>());
    fprintf(file, "free           %8.1f MB; biggest free gaps (MB):", freeTotal / kMb);
    for (size_t i = 0; i < frees.size() && i < 12; ++i)
    {
        fprintf(file, " %.1f", frees[i] / kMb);
    }

    fprintf(file, "\n\nBY OWNER (biggest first)\n");
    std::vector<std::pair<std::string, Owner>> sorted(owners.begin(), owners.end());
    std::sort(sorted.begin(), sorted.end(), [](const auto &a, const auto &b) {
        return a.second.committed + a.second.reserved > b.second.committed + b.second.reserved;
    });
    for (const auto &o : sorted)
    {
        fprintf(file, "  in use %8.1f MB  set aside %7.1f MB  %5d blocks  %s\n", o.second.committed / kMb,
            o.second.reserved / kMb, o.second.blocks, o.first.c_str());
    }

    // Call sites for the biggest program files' blocks still held: which
    // function asked (as program file + offset, for looking up in the file).
    {
        struct Site
        {
            uint32_t a, b, c;
            uint64_t bytes;
            uint32_t count, smallest, biggest;
            uint16_t behind;
        };
        std::vector<Site> sites;
        std::map<uint16_t, uint64_t> perModule;
        for (const auto &pair : blocks)
        {
            auto it = noted.find(pair.first);
            if (it == noted.end() || !it->second.behind)
            {
                continue;
            }
            perModule[it->second.behind] += pair.second.committed;
        }
        auto where = [](uint32_t address) {
            char text[80];
            const uint16_t index = ModuleAt(reinterpret_cast<const void *>(static_cast<uintptr_t>(address)));
            if (!address)
            {
                return std::string("-");
            }
            _snprintf_s(text, sizeof(text), _TRUNCATE, "%s+%X", NameOf(index),
                static_cast<unsigned>(address - (index ? s_moduleTable[index].begin : 0)));
            return std::string(text);
        };
        std::vector<std::pair<uint64_t, uint16_t>> modules;
        for (const auto &m : perModule)
        {
            modules.emplace_back(m.second, m.first);
        }
        std::sort(modules.begin(), modules.end(), std::greater<std::pair<uint64_t, uint16_t>>());
        for (size_t m = 0; m < modules.size() && m < 5; ++m)
        {
            const uint16_t module = modules[m].second;
            std::map<std::tuple<uint32_t, uint32_t, uint32_t>, Site> bySite;
            for (const auto &pair : blocks)
            {
                auto it = noted.find(pair.first);
                if (it == noted.end() || it->second.behind != module)
                {
                    continue;
                }
                const BlockNote &note = it->second;
                Site &site = bySite[std::make_tuple(note.sites[0], note.sites[1], note.sites[2])];
                site.a = note.sites[0];
                site.b = note.sites[1];
                site.c = note.sites[2];
                site.bytes += pair.second.committed;
                const uint32_t size = static_cast<uint32_t>(pair.second.committed);
                site.smallest = site.count ? (std::min)(site.smallest, size) : size;
                site.biggest = (std::max)(site.biggest, size);
                ++site.count;
            }
            std::vector<Site> list;
            for (const auto &entry : bySite)
            {
                list.push_back(entry.second);
            }
            std::sort(list.begin(), list.end(), [](const Site &x, const Site &y) { return x.bytes > y.bytes; });
            fprintf(file, "\nWHERE IN %s (%.1f MB held in big blocks; biggest call sites first; then the first caller in each of the next two program files up the stack)\n", NameOf(module),
                modules[m].first / kMb);
            for (size_t i = 0; i < list.size() && i < 15; ++i)
            {
                fprintf(file, "  %8.1f MB  %5u blocks  %7u to %8u bytes  %s <- %s <- %s\n", list[i].bytes / kMb, list[i].count,
                    list[i].smallest, list[i].biggest, where(list[i].a).c_str(), where(list[i].b).c_str(),
                    where(list[i].c).c_str());
            }
        }
    }

    // PANORAMA COMMAND MEMORY (2 Dec 2026). Panorama's renderer takes its
    // per-frame objects from a chain of 192 KB pieces (panorama.dll+1555C0,
    // new piece at +155610). Each piece starts with: the next (older) piece,
    // how many bytes are still free in it, and a "keep" flag. This walks the
    // pieces the memory map saw being asked for there and works out how many
    // separate chains there are (one per renderer), how long each is and how
    // full the pieces are, so it shows whether the memory is a few chains
    // that grew very long or many renderers each holding a mostly empty piece.
    {
        const uintptr_t panorama = reinterpret_cast<uintptr_t>(GetModuleHandleA("panorama.dll"));
        std::vector<uintptr_t> pieces;
        std::map<uint32_t, uint32_t> byCaller;
        if (panorama)
        {
            for (const auto &pair : blocks)
            {
                auto it = noted.find(pair.first);
                if (it != noted.end() && it->second.sites[0] == panorama + 0x155632)
                {
                    pieces.push_back(pair.first);
                    ++byCaller[it->second.sites[2] ? it->second.sites[2] - static_cast<uint32_t>(panorama) : 0];
                }
            }
        }
        auto readWord = [](uintptr_t address, uint32_t &out) -> bool {
            MEMORY_BASIC_INFORMATION info;
            if (VirtualQuery(reinterpret_cast<LPCVOID>(address), &info, sizeof(info)) != sizeof(info) ||
                info.State != MEM_COMMIT || (info.Protect & PAGE_GUARD) ||
                !(info.Protect & (PAGE_READWRITE | PAGE_READONLY | PAGE_EXECUTE_READWRITE)))
            {
                return false;
            }
            out = *reinterpret_cast<const uint32_t *>(address);
            return true;
        };
        // Where in the block the piece starts (the game's allocator may put a
        // small header first): the offset at which most pieces look right.
        std::set<uintptr_t> bases(pieces.begin(), pieces.end());
        const uint32_t offsets[] = { 0, 8, 16, 32, 48, 64 };
        uint32_t bestOffset = 0;
        size_t bestScore = 0;
        for (uint32_t off : offsets)
        {
            size_t score = 0;
            for (uintptr_t base : pieces)
            {
                uint32_t next = 0, left = 0;
                if (readWord(base + off, next) && readWord(base + off + 4, left) && left <= 0x30000 &&
                    (next == 0 || bases.count(next - off)))
                {
                    ++score;
                }
            }
            if (score > bestScore)
            {
                bestScore = score;
                bestOffset = off;
            }
        }
        std::map<uintptr_t, uintptr_t> nextOf;
        std::set<uintptr_t> pointedAt;
        uint64_t used = 0;
        uint32_t fill[5] = {};
        uint32_t kept = 0;
        for (uintptr_t base : pieces)
        {
            uint32_t next = 0, left = 0, flag = 0;
            if (!readWord(base + bestOffset, next) || !readWord(base + bestOffset + 4, left))
            {
                continue;
            }
            readWord(base + bestOffset + 8, flag);
            if (flag & 0xff)
            {
                ++kept;
            }
            left &= ~7u;
            const uint32_t room = 0x30000 - 0x10;
            const uint32_t taken = left < room ? room - left : 0;
            used += taken;
            ++fill[(std::min)(4u, taken * 4 / room)];
            if (next && bases.count(next - bestOffset))
            {
                nextOf[base] = next - bestOffset;
                pointedAt.insert(next - bestOffset);
            }
        }
        // Chains: start at each piece nothing points to (the newest of its
        // chain) and follow it to the end.
        std::vector<uint32_t> lengths;
        for (uintptr_t base : pieces)
        {
            if (pointedAt.count(base))
            {
                continue;
            }
            uint32_t length = 0;
            uintptr_t at = base;
            std::set<uintptr_t> seen;
            while (at && !seen.count(at) && length < 100000)
            {
                seen.insert(at);
                ++length;
                auto it = nextOf.find(at);
                at = it == nextOf.end() ? 0 : it->second;
            }
            lengths.push_back(length);
        }
        std::sort(lengths.begin(), lengths.end(), std::greater<uint32_t>());
        fprintf(file, "\nPANORAMA COMMAND MEMORY (%zu pieces of 192 KB, %.1f MB; pieces start %u bytes into their block, %zu of them look right)\n",
            pieces.size(), pieces.size() * 0.1875, bestOffset, bestScore);
        fprintf(file, "  bytes actually taken in them: %.1f MB; pieces marked keep: %u\n", used / kMb, kept);
        fprintf(file, "  how full: under 25%% %u, 25-50%% %u, 50-75%% %u, 75-100%% %u, full %u\n", fill[0], fill[1], fill[2],
            fill[3], fill[4]);
        fprintf(file, "  separate chains: %zu; longest:", lengths.size());
        for (size_t i = 0; i < lengths.size() && i < 12; ++i)
        {
            fprintf(file, " %u", lengths[i]);
        }
        size_t singles = 0;
        for (uint32_t length : lengths)
        {
            singles += length == 1;
        }
        fprintf(file, "; chains of one piece: %zu\n", singles);
        for (const auto &caller : byCaller)
        {
            fprintf(file, "  %5u pieces asked for from panorama.dll+%X\n", caller.second, caller.first);
        }
        for (size_t i = 0; i < pieces.size() && i < 6; ++i)
        {
            uint32_t w[8] = {};
            for (int k = 0; k < 8; ++k)
            {
                readWord(pieces[i] + k * 4, w[k]);
            }
            fprintf(file, "  piece %08x starts %08x %08x %08x %08x %08x %08x %08x %08x\n", static_cast<unsigned>(pieces[i]), w[0],
                w[1], w[2], w[3], w[4], w[5], w[6], w[7]);
        }
    }

    {
        ChainNote chains[kMostChains];
        int count = 0;
        bool full = false;
        AcquireSRWLockShared(&s_chainLock);
        count = s_chainCount;
        full = s_chainsFull;
        memcpy(chains, s_chains, sizeof(ChainNote) * count);
        ReleaseSRWLockShared(&s_chainLock);
        struct Live
        {
            void *chain;
            uint32_t pieces;
            uint64_t held;
            uint64_t freeBytes;
            uint32_t made;
        };
        std::vector<Live> liveChains;
        uint64_t heldAll = 0, freeAll = 0;
        uint32_t gone = 0;
        for (int i = 0; i < count; ++i)
        {
            uint32_t pieces = 0, pieceSize = 0;
            uint64_t freeBytes = 0;
            if (!WalkChain(chains[i].chain, pieces, freeBytes, pieceSize) || pieceSize > 0x1000000)
            {
                ++gone;
                continue;
            }
            const uint64_t held = static_cast<uint64_t>(pieces) * pieceSize;
            liveChains.push_back(Live{ chains[i].chain, pieces, held, freeBytes, chains[i].pieces });
            heldAll += held;
            freeAll += freeBytes;
        }
        std::sort(liveChains.begin(), liveChains.end(), [](const Live &a, const Live &b) { return a.held > b.held; });
        fprintf(file, "\nPANORAMA'S PIECES, WATCHED DIRECTLY (%d chains seen%s, %u of them unreadable now)\n", count,
            full ? ", TABLE FULL" : "", gone);
        fprintf(file, "  held now: %.1f MB in pieces, of which %.1f MB still free inside them\n", heldAll / kMb, freeAll / kMb);
        for (size_t i = 0; i < liveChains.size() && i < 15; ++i)
        {
            fprintf(file, "  chain %08x: %u pieces now, %.1f MB, %.1f MB of it free; %u pieces made for it since the start\n",
                static_cast<unsigned>(reinterpret_cast<uintptr_t>(liveChains[i].chain)), liveChains[i].pieces, liveChains[i].held / kMb,
                liveChains[i].freeBytes / kMb, liveChains[i].made);
        }
    }

    fprintf(file, "\nWINDOWS HEAPS (biggest first)\n");
    HeapSummaryFn heapSummary = reinterpret_cast<HeapSummaryFn>(
        reinterpret_cast<void *>(GetProcAddress(GetModuleHandleA("kernel32.dll"), "HeapSummary")));
    std::vector<std::pair<HANDLE, HeapTotals>> summaries;
    for (HANDLE heap : heaps)
    {
        HeapTotals summary;
        memset(&summary, 0, sizeof(summary));
        summary.cb = sizeof(summary);
        if (heapSummary && heapSummary(heap, 0, &summary))
        {
            summaries.emplace_back(heap, summary);
        }
    }
    std::sort(summaries.begin(), summaries.end(),
        [](const auto &a, const auto &b) { return a.second.cbCommitted > b.second.cbCommitted; });
    for (const auto &entry : summaries)
    {
        std::string who;
        if (entry.first == GetProcessHeap())
        {
            who = "the process's own heap (malloc and new in most program files)";
        }
        else
        {
            who = "made before the GC started";
            for (int i = 0; i < kMostHeaps; ++i)
            {
                if (s_heaps[i].heap == entry.first && s_heaps[i].maker)
                {
                    who = std::string("made by ") + NameOf(s_heaps[i].maker);
                    break;
                }
            }
        }
        fprintf(file, "  %08x  holding %8.1f MB  in use %8.1f MB  set aside %7.1f MB  %s\n",
            static_cast<unsigned>(reinterpret_cast<uintptr_t>(entry.first)), entry.second.cbAllocated / kMb,
            entry.second.cbCommitted / kMb, (entry.second.cbReserved - entry.second.cbCommitted) / kMb, who.c_str());
    }

    fprintf(file, "\nWHO HOLDS THE HEAPS (one allocation in %u followed, times %u; %u followed now%s)\n", kSampleEvery,
        kSampleEvery, live, dropped ? ", TABLE FULL so these are low" : "");
    for (size_t i = 0; i < sums.size() && i < 50; ++i)
    {
        void *heap = sums[i].heap < kMostHeaps ? s_heaps[sums[i].heap].heap : nullptr;
        fprintf(file, "  about %8.1f MB  in heap %08x  for %s\n", sums[i].bytes * kSampleEvery / kMb,
            static_cast<unsigned>(reinterpret_cast<uintptr_t>(heap)), NameOf(sums[i].module));
    }

    std::sort(named.begin(), named.end(), [](const auto &a, const auto &b) {
        return a.first->committed + a.first->reserved > b.first->committed + b.first->reserved;
    });
    // What is still not seen being made, by size, so each kind can be told
    // apart by its size, how much of it is in use and its first bytes.
    {
        struct Kind
        {
            uint64_t size;
            DWORD protect;
            uint32_t count;
            uint64_t committed, reserved;
            uintptr_t example;
        };
        std::vector<Kind> blockKinds;
        uint64_t unseenCommitted = 0, unseenReserved = 0;
        for (const Block *block : unseen)
        {
            unseenCommitted += block->committed;
            unseenReserved += block->reserved;
            const uint64_t size = block->committed + block->reserved;
            bool found = false;
            for (Kind &kind : blockKinds)
            {
                if (kind.size == size && kind.protect == block->firstProtect)
                {
                    ++kind.count;
                    kind.committed += block->committed;
                    kind.reserved += block->reserved;
                    found = true;
                    break;
                }
            }
            if (!found)
            {
                blockKinds.push_back(Kind{ size, block->firstProtect, 1, block->committed, block->reserved, block->base });
            }
        }
        std::sort(blockKinds.begin(), blockKinds.end(),
            [](const Kind &a, const Kind &b) { return a.committed + a.reserved > b.committed + b.reserved; });
        fprintf(file, "\nNOT SEEN BEING MADE, BY SIZE (%zu blocks, in use %.1f MB, set aside %.1f MB; biggest kinds first)\n",
            unseen.size(), unseenCommitted / kMb, unseenReserved / kMb);
        for (size_t i = 0; i < blockKinds.size() && i < 30; ++i)
        {
            const Kind &kind = blockKinds[i];
            char look[80] = "";
            uint32_t words[4];
            if (kind.committed && (kind.protect & (PAGE_READWRITE | PAGE_READONLY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_READ)) &&
                !(kind.protect & PAGE_GUARD) && FirstWords(kind.example, words))
            {
                _snprintf_s(look, sizeof(look), _TRUNCATE, ", the first at %08x starts %08x %08x %08x %08x",
                    static_cast<unsigned>(kind.example), words[0], words[1], words[2], words[3]);
            }
            else
            {
                _snprintf_s(look, sizeof(look), _TRUNCATE, ", the first at %08x", static_cast<unsigned>(kind.example));
            }
            fprintf(file, "  %5u x %9.2f MB  in use %8.1f MB  set aside %7.1f MB  protect %03lx%s\n", kind.count,
                kind.size / kMb, kind.committed / kMb, kind.reserved / kMb, kind.protect, look);
        }
    }

    // THREADS (6 Dec 2026). Every thread keeps its stack's whole size set
    // aside in the game's 4 GB, used or not, and the maps showed about 220
    // threads holding about 135 MB. Grouped here by where each thread starts.
    {
        struct ThreadGroup
        {
            std::string where;
            unsigned count = 0;
            uint64_t reserved = 0;
            uint64_t committed = 0;
        };
        std::map<std::string, ThreadGroup> groups;
        using QueryThreadFn = LONG(WINAPI *)(HANDLE, int, PVOID, ULONG, PULONG);
        struct BasicThreadInfo
        {
            LONG exitStatus;
            PVOID teb;
            PVOID process;
            PVOID thread;
            ULONG_PTR affinity;
            LONG priority;
            LONG basePriority;
        };
        QueryThreadFn query = reinterpret_cast<QueryThreadFn>(
            reinterpret_cast<void *>(GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryInformationThread")));
        HANDLE snap = query ? CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0) : INVALID_HANDLE_VALUE;
        unsigned threadCount = 0;
        uint64_t totalReserved = 0;
        if (snap != INVALID_HANDLE_VALUE)
        {
            THREADENTRY32 entry = { sizeof(entry) };
            const DWORD self = GetCurrentProcessId();
            for (BOOL more = Thread32First(snap, &entry); more; more = Thread32Next(snap, &entry))
            {
                if (entry.th32OwnerProcessID != self)
                {
                    continue;
                }
                HANDLE thread = OpenThread(THREAD_QUERY_INFORMATION, FALSE, entry.th32ThreadID);
                if (!thread)
                {
                    continue;
                }
                uintptr_t start = 0;
                BasicThreadInfo basic = {};
                query(thread, 9, &start, sizeof(start), nullptr); // ThreadQuerySetWin32StartAddress
                query(thread, 0, &basic, sizeof(basic), nullptr); // ThreadBasicInformation
                CloseHandle(thread);
                char where[160] = "unknown start";
                HMODULE module = nullptr;
                if (start && GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                 reinterpret_cast<LPCSTR>(start), &module) && module)
                {
                    char path[MAX_PATH] = "";
                    GetModuleFileNameA(module, path, MAX_PATH);
                    const char *leaf = strrchr(path, '\\');
                    _snprintf_s(where, sizeof(where), _TRUNCATE, "%s+%X", leaf ? leaf + 1 : path,
                        static_cast<unsigned>(start - reinterpret_cast<uintptr_t>(module)));
                }
                else if (start)
                {
                    _snprintf_s(where, sizeof(where), _TRUNCATE, "%08x (no program file)", static_cast<unsigned>(start));
                }
                uint64_t reserved = 0, committed = 0;
                ThreadStackSize(basic.teb, reserved, committed);
                ThreadGroup &group = groups[where];
                group.where = where;
                ++group.count;
                group.reserved += reserved;
                group.committed += committed;
                ++threadCount;
                totalReserved += reserved;
            }
            CloseHandle(snap);
        }
        std::vector<const ThreadGroup *> groupsBySize;
        for (const auto &g : groups)
        {
            groupsBySize.push_back(&g.second);
        }
        std::sort(groupsBySize.begin(), groupsBySize.end(),
            [](const ThreadGroup *a, const ThreadGroup *b) { return a->reserved > b->reserved; });
        fprintf(file, "\nTHREADS BY WHERE THEY START (%u threads, their stacks %.1f MB of the address space)\n", threadCount,
            totalReserved / kMb);
        for (size_t i = 0; i < groupsBySize.size() && i < 40; ++i)
        {
            fprintf(file, "  %4u threads  stacks %7.1f MB (in use %5.1f MB)  %s\n", groupsBySize[i]->count, groupsBySize[i]->reserved / kMb,
                groupsBySize[i]->committed / kMb, groupsBySize[i]->where.c_str());
        }
    }

    fprintf(file, "\nBIGGEST 40 BLOCKS\n");
    for (size_t i = 0; i < named.size() && i < 40; ++i)
    {
        MEMORY_BASIC_INFORMATION first;
        char look[64] = "";
        if (VirtualQuery(reinterpret_cast<LPCVOID>(named[i].first->base), &first, sizeof(first)) == sizeof(first) &&
            first.State == MEM_COMMIT && named[i].first->type == MEM_PRIVATE &&
            (first.Protect & (PAGE_READWRITE | PAGE_READONLY | PAGE_EXECUTE_READWRITE)) && !(first.Protect & PAGE_GUARD))
        {
            const uint32_t *words = reinterpret_cast<const uint32_t *>(named[i].first->base);
            _snprintf_s(look, sizeof(look), _TRUNCATE, " [protect %lx, starts %08x %08x %08x %08x]", first.Protect, words[0],
                words[1], words[2], words[3]);
        }
        fprintf(file, "  %08x  in use %7.1f MB  set aside %7.1f MB  %s%s\n", static_cast<unsigned>(named[i].first->base),
            named[i].first->committed / kMb, named[i].first->reserved / kMb, named[i].second.c_str(), look);
    }
    fclose(file);
    char copyName[64];
    _snprintf_s(copyName, sizeof(copyName), _TRUNCATE, "csgo_gc/memory_map_%02d%02d%02d.txt", now.wHour, now.wMinute,
        now.wSecond);
    CopyFileA("csgo_gc/memory_map.txt", copyName, FALSE);
    Platform::Print("memory map: written at a new high of %.0f MB (csgo_gc/memory_map.txt)\n", inUse / kMb);
}

// Writing the map allocates, so the hooks are told to stand aside on this
// thread for the whole of it.
void WriteMap(uint64_t inUse)
{
    while (!Enter())
    {
        Sleep(0);
    }
    WriteMapInner(inUse);
    Leave();
}

} // namespace

void StartEarly()
{
    if (s_checked)
    {
        return;
    }
    s_checked = true;
    s_on = GetConfig().MemoryMap();
    if (s_on)
    {
        InstallHooks();
        Platform::Print("memory map: hooks in before the engine started (6 Dec 2026)\n");
    }
}

// Called every tick: writes the memory map to a file when asked.
void Update()
{
    if (!s_checked)
    {
        s_checked = true;
        s_on = GetConfig().MemoryMap();
        if (s_on)
        {
            InstallHooks();
        }
    }
    if (!s_on)
    {
        return;
    }
    const DWORD now = GetTickCount();
    if (now - s_lookedAt < kLookMs)
    {
        return;
    }
    s_lookedAt = now;
    // New program files, so the hooks can name them (outside any hook).
    if (Enter())
    {
        RefreshModules();
        TryHookPanorama();
        Leave();
    }
    MEMORYSTATUSEX status;
    memset(&status, 0, sizeof(status));
    status.dwLength = sizeof(status);
    if (!GlobalMemoryStatusEx(&status))
    {
        return;
    }
    const uint64_t inUse = status.ullTotalVirtual - status.ullAvailVirtual;
    // A new high by at least 32 MB, and not more than once a minute. Or on
    // request: a file named csgo_gc/memory_map_now.txt makes it write at once
    // (and is then deleted), so a test can measure before and after a change.
    const bool asked = GetFileAttributesA("csgo_gc/memory_map_now.txt") != INVALID_FILE_ATTRIBUTES;
    if (asked)
    {
        DeleteFileA("csgo_gc/memory_map_now.txt");
        s_highest = (std::max)(s_highest, inUse);
        s_wroteAt = now ? now : 1;
        WriteMap(inUse);
        return;
    }
    if (inUse > s_highest + 32u * 1048576u && (!s_wroteAt || now - s_wroteAt >= kLeastBetweenMapsMs))
    {
        s_highest = inUse;
        s_wroteAt = now ? now : 1;
        WriteMap(inUse);
    }
}

} // namespace ClientMemoryMap

#else

namespace ClientMemoryMap
{
void StartEarly()
{
}

void Update()
{
}
} // namespace ClientMemoryMap

#endif
