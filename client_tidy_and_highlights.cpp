#include "stdafx.h"
#include "client_tidy_and_highlights.h"
#include "tidy_and_highlight_rules.h"
#include "config.h"
#include "platform.h"

// See client_tidy_and_highlights.h and tidy_and_highlight_rules.h.
//
// The 2023 build, checked 22 Dec 2026 (image bases 0x10000000):
//
// tier0.dll (sha256 c74788938d26...): the small block heap's "tidy every pool"
// (CSmallBlockHeap compact, thiscall, one stack argument, ret 4, returns the
// bytes freed) at +0xC110. It starts:
//   55 8B EC 83 EC 08 53 8B D9 56 89 5D F8 8D B3 A8 0E 00 00 89 75 FC
// Called from five places, all checked:
//   +0xB646, +0xB856, +0xBA66, +0xBB76: 8B CF 6A 01 E8 <to +0xC110>
//       (mov ecx,edi; push 1; call) in the alloc and realloc paths, each
//       followed by "test eax,eax": 0 means nothing freed and the request
//       goes on to the normal memory path, as it does today when a tidy-up
//       frees nothing.
//   +0xC100: 6A 00 E8 <to +0xC110> C3 (the public CompactHeap: push 0; call; ret)
// The main thread is tier0's own ThreadInMainThread export (checked true on
// our own main thread at install).
// The pools, for the stack each tidy-up needs (first code review, 22 Dec):
//   +0xC172: 81 C3 08 08 00 00 8D 77 2A 0F 1F 44 00 00 6A 00 8B CB E8 <to +0xCF20>
//            03 F8 83 C3 28 83 EE 01 75 ED
//            (42 pools from heap+0x808, 0x28 apart, each tidied by +0xCF20)
//   +0xCF2E: 83 7E 20 00, +0xCF8A: 8B 46 14 8D 34 85 0F 00 00 00 83 E6 F0
//            (+0xCF20 sets aside 3 lists of [pool+0x14] pages, 4 bytes each,
//            and its helper +0xD340 two more: 5 in all, tidy_and_highlight_rules.h)
//
// engine.dll (sha256 bcca98731eab...): CDemoPlayer's packet reader, +0xBEDC3:
// (only its first call is pointed into csgc.dll; the scan itself is hooked at
// its own start, below.)
//   8B CB E8 <to +0xC2890> 8B CB E8 <to +0xC2C50> 80 BB 15 09 00 00 00
// +0xC2890 GetImportantGameEventIDs (its "Couldn't get descriptor" text),
//   builds the important event kinds list only while its count (+0x8C4) is 0:
//   55 8B EC 83 EC 28 8B C1 89 45 FC 83 B8 C4 08 00 00 00 0F 85
// +0xC2C50 ScanForImportantTicks (its "failed to create table" and "Failed to
//   read demo header while scanning for important ticks" texts): returns at
//   once when found ticks (+0x8D8) > 0 or the list count (+0x8C4) is 0;
//   otherwise re-reads the whole recording:
//   55 8B EC 83 E4 F0 81 EC 98 01 00 00 56 57 8B F9 89 7C 24 08 83 BF D8 08 00 00 00
//   0F 8F 4F 0A 00 00 83 BF C4 08 00 00 00 0F 84 42 0A 00 00
//   Its first 6 bytes (push ebp; mov ebp,esp; and esp,-16) become a jump into
//   csgc.dll and one NOP (E9 <to ScanEntryStub> 90). The stub asks ScanGate; yes runs those three instructions and
//   jumps on to +0xC2C56, no returns at once (thiscall, no stack arguments,
//   the function's own way out at +0xC36C0 is a plain ret).
// +0xBD7C1 in StopPlayback ("Demo playback finished") empties both counts:
//   C7 86 D8 08 00 00 00 00 00 00 C7 86 C4 08 00 00 00 00 00 00
// Both functions are called only from the packet reader, on the main thread.

#if defined(_WIN32) && !defined(_WIN64)

#include <windows.h>
#include <cstring>

namespace ClientTidyAndHighlights
{

namespace
{

using namespace TidyAndHighlights;

// ---- tier0.dll ----
constexpr uint32_t kTidyRva = 0xC110;
const uint8_t kTidyStart[] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x08, 0x53, 0x8B, 0xD9, 0x56, 0x89, 0x5D, 0xF8, 0x8D, 0xB3,
    0xA8, 0x0E, 0x00, 0x00, 0x89, 0x75, 0xFC };
struct TidyCaller
{
    uint32_t rva;      // where the checked bytes start
    uint8_t lead[4];   // the bytes before the call
    int leadLength;
    bool retAfter;     // a "ret" (C3) right after the call
};
const TidyCaller kTidyCallers[] = {
    { 0xB646, { 0x8B, 0xCF, 0x6A, 0x01 }, 4, false },
    { 0xB856, { 0x8B, 0xCF, 0x6A, 0x01 }, 4, false },
    { 0xBA66, { 0x8B, 0xCF, 0x6A, 0x01 }, 4, false },
    { 0xBB76, { 0x8B, 0xCF, 0x6A, 0x01 }, 4, false },
    { 0xC100, { 0x6A, 0x00 }, 2, true },
};
constexpr int kTidyCallerCount = sizeof(kTidyCallers) / sizeof(kTidyCallers[0]);

// ---- engine.dll ----
constexpr uint32_t kReaderRva = 0xBEDC3;
constexpr uint32_t kEventListRva = 0xC2890;
constexpr uint32_t kScanRva = 0xC2C50;
constexpr uint32_t kStopClearRva = 0xBD7C1;
constexpr uint32_t kListCountOffset = 0x8C4;
constexpr uint32_t kFoundCountOffset = 0x8D8;
const uint8_t kEventListStart[] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x28, 0x8B, 0xC1, 0x89, 0x45, 0xFC, 0x83, 0xB8, 0xC4, 0x08,
    0x00, 0x00, 0x00, 0x0F, 0x85 };
const uint8_t kScanStart[] = { 0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0, 0x81, 0xEC, 0x98, 0x01, 0x00, 0x00, 0x56, 0x57, 0x8B,
    0xF9, 0x89, 0x7C, 0x24, 0x08, 0x83, 0xBF, 0xD8, 0x08, 0x00, 0x00, 0x00, 0x0F, 0x8F, 0x4F, 0x0A, 0x00, 0x00, 0x83,
    0xBF, 0xC4, 0x08, 0x00, 0x00, 0x00, 0x0F, 0x84, 0x42, 0x0A, 0x00, 0x00 };
const uint8_t kPoolLoop[] = { 0x81, 0xC3, 0x08, 0x08, 0x00, 0x00, 0x8D, 0x77, 0x2A, 0x0F, 0x1F, 0x44, 0x00, 0x00, 0x6A, 0x00,
    0x8B, 0xCB };
constexpr uint32_t kPoolLoopRva = 0xC172;
constexpr uint32_t kPoolTidyRva = 0xCF20;
const uint8_t kPoolLoopEnd[] = { 0x03, 0xF8, 0x83, 0xC3, 0x28, 0x83, 0xEE, 0x01, 0x75, 0xED };
const uint8_t kPoolTidyA[] = { 0x83, 0x7E, 0x20, 0x00 };
const uint8_t kPoolTidyB[] = { 0x8B, 0x46, 0x14, 0x8D, 0x34, 0x85, 0x0F, 0x00, 0x00, 0x00, 0x83, 0xE6, 0xF0 };
constexpr uint32_t kPoolsOffset = 0x808;
constexpr uint32_t kPoolStride = 0x28;
constexpr int kPoolCount = 0x2A;
constexpr uint32_t kPoolPagesOffset = 0x14;
constexpr uint32_t kScanResumeRva = 0xC2C56;
constexpr uint32_t kScanExitRva = 0xC36C0;
const uint8_t kStopClear[] = { 0xC7, 0x86, 0xD8, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xC7, 0x86, 0xC4, 0x08, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00 };

using TidyFn = int(__thiscall *)(void *heap, int all);
using InMainThreadFn = bool (*)();
using DemoFn = void(__thiscall *)(void *player);
using StackLimitsFn = void(WINAPI *)(PULONG_PTR low, PULONG_PTR high);

TidyFn s_tidy;
InMainThreadFn s_inMainThread;
bool s_tidyOn = true;
StackLimitsFn s_stackLimits;
volatile LONG s_tidySkipped;
volatile LONG s_tidyOffMainRan;

// The helper thread that tidies for threads without stack room (22 Dec 2026,
// after game test 48 f). A thread asks by counting up s_helperAsked and
// waking the helper; the helper tidies, then sets s_helperDone to the last
// ask it covered and wakes everyone waiting on it (WaitOnAddress). A thread
// that has waited kHelperWaitMs goes on as "nothing freed"; the helper's
// tidy-up finishes by itself, it only touches tier0's own memory and the
// static counts here, never the asking thread's stack.
using WaitOnAddressFn = BOOL(WINAPI *)(volatile VOID *address, PVOID compare, SIZE_T size, DWORD milliseconds);
using WakeByAddressAllFn = void(WINAPI *)(PVOID address);
WaitOnAddressFn s_waitOnAddress;
WakeByAddressAllFn s_wakeAll;
HANDLE s_helperWake;            // auto-reset: there is an ask
bool s_helperReady;             // the helper thread is running
void *volatile s_helperHeap;    // tier0's small block heap (one per game)
volatile LONG s_helperAsked;    // asks so far
volatile LONG s_helperDone;     // the last ask the helper has answered
volatile LONG s_helperFreed;    // what the last tidy-up freed
volatile LONG s_helperWantAll;  // 1: an ask came from CompactHeap (argument 0)
volatile LONG s_handedOver;     // asks answered in time
volatile LONG s_handedFreed;    // ...of which the tidy-up freed something
volatile LONG s_handTimedOut;   // asks not answered in kHelperWaitMs
volatile LONG s_helperNoRoom;   // helper refused (its own stack check)
LONG s_tidySkippedPrinted;
DWORD s_tidyLastPrint;
bool s_tidyDone;

DemoFn s_eventList;
uintptr_t s_scanResume; // engine +0xC2C56
bool s_scanResultDue;   // a real scan ran; say what it found at the next call
DWORD s_scanStart;
bool s_scanOnce = true;
ScanMemory s_memory;
bool s_toldThisPlayback;
bool s_engineDone;

DWORD s_lastTry;
int s_tries;

bool Readable(const void *address, size_t size)
{
    MEMORY_BASIC_INFORMATION info;
    if (!address || !VirtualQuery(address, &info, sizeof(info)) || info.State != MEM_COMMIT
        || (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
    {
        return false;
    }
    const uintptr_t end = reinterpret_cast<uintptr_t>(info.BaseAddress) + info.RegionSize;
    return reinterpret_cast<uintptr_t>(address) + size <= end;
}

bool InCode(HMODULE module, uintptr_t address, size_t size)
{
    const uint8_t *base = reinterpret_cast<const uint8_t *>(module);
    const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
    const uintptr_t begin = reinterpret_cast<uintptr_t>(base) + nt->OptionalHeader.BaseOfCode;
    return address >= begin && address + size <= begin + nt->OptionalHeader.SizeOfCode;
}

bool Matches(HMODULE module, uint32_t rva, const uint8_t *bytes, size_t size)
{
    const uint8_t *at = reinterpret_cast<const uint8_t *>(module) + rva;
    return InCode(module, reinterpret_cast<uintptr_t>(at), size) && Readable(at, size) && memcmp(at, bytes, size) == 0;
}

// Where the call at `call` (E8 rel32) goes, or 0 if it is not a plain call.
uintptr_t CallTarget(const uint8_t *call)
{
    if (!Readable(call, 5) || call[0] != 0xE8)
    {
        return 0;
    }
    int32_t relative;
    memcpy(&relative, call + 1, 4);
    return reinterpret_cast<uintptr_t>(call) + 5 + relative;
}

// Points the call at `call` (already checked to be E8) at `to`, which is in
// csgc.dll's code. Only the 4 destination bytes change, in one write.
bool PointCall(uint8_t *call, const void *to)
{
    DWORD old = 0;
    if (!VirtualProtect(call, 5, PAGE_EXECUTE_READWRITE, &old))
    {
        return false;
    }
    const LONG relative = static_cast<LONG>(reinterpret_cast<uintptr_t>(to) - (reinterpret_cast<uintptr_t>(call) + 5));
    InterlockedExchange(reinterpret_cast<volatile LONG *>(call + 1), relative);
    VirtualProtect(call, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), call, 5);
    return true;
}

int ReadCount(const void *player, uint32_t offset)
{
    int value = 0;
    memcpy(&value, static_cast<const uint8_t *>(player) + offset, sizeof(value));
    return value;
}

// ---- the hooks ----

unsigned BiggestPool(const void *heap)
{
    const uint8_t *pools = static_cast<const uint8_t *>(heap) + kPoolsOffset;
    unsigned biggest = 0;
    for (int i = 0; i < kPoolCount; ++i)
    {
        unsigned pages;
        memcpy(&pages, pools + i * kPoolStride + kPoolPagesOffset, sizeof(pages));
        biggest = pages > biggest ? pages : biggest;
    }
    return biggest;
}

// Background thread that tidies up while the main thread draws.
DWORD WINAPI TidyHelper(void *)
{
    for (;;)
    {
        WaitForSingleObject(s_helperWake, INFINITE);
        for (;;)
        {
            const LONG asked = InterlockedCompareExchange(&s_helperAsked, 0, 0);
            if (AskAnswered(static_cast<unsigned>(asked), static_cast<unsigned>(s_helperDone)))
            {
                break;
            }
            void *heap = s_helperHeap;
            const int all = InterlockedExchange(&s_helperWantAll, 0) ? 0 : 1;
            ULONG_PTR low = 0;
            ULONG_PTR high = 0;
            s_stackLimits(&low, &high);
            const uintptr_t here = reinterpret_cast<uintptr_t>(&low);
            const bool known = low != 0 && here > low && here <= high;
            int freed = 0;
            if (heap && HelperMayTidy(known, known ? static_cast<unsigned>(here - low) : 0, StackNeededForTidy(BiggestPool(heap))))
            {
                freed = s_tidy(heap, all);
            }
            else
            {
                InterlockedIncrement(&s_helperNoRoom);
            }
            InterlockedExchange(&s_helperFreed, freed);
            InterlockedExchange(&s_helperDone, asked);
            s_wakeAll(const_cast<LONG *>(&s_helperDone));
        }
    }
}

// A thread without stack room: ask the helper and wait for its answer.
int HandToHelper(void *heap, int all)
{
    s_helperHeap = heap;
    if (all == 0)
    {
        InterlockedExchange(&s_helperWantAll, 1);
    }
    const LONG mine = InterlockedIncrement(&s_helperAsked);
    SetEvent(s_helperWake);
    const DWORD start = GetTickCount();
    for (;;)
    {
        LONG done = s_helperDone;
        if (AskAnswered(static_cast<unsigned>(mine), static_cast<unsigned>(done)))
        {
            InterlockedIncrement(&s_handedOver);
            const LONG freed = s_helperFreed;
            if (freed)
            {
                InterlockedIncrement(&s_handedFreed);
            }
            return freed;
        }
        const DWORD waited = GetTickCount() - start;
        if (waited >= kHelperWaitMs)
        {
            InterlockedIncrement(&s_handTimedOut);
            return 0; // "nothing freed": the request takes the normal memory path
        }
        s_waitOnAddress(&s_helperDone, &done, sizeof(done), kHelperWaitMs - waited);
    }
}

// In place of tier0's "tidy every pool", on every thread that asks.
int __fastcall Hk_Tidy(void *heap, void *, int all)
{
    const bool onMain = s_inMainThread();
    bool stackKnown = false;
    unsigned stackLeft = 0;
    unsigned stackNeeded = 0;
    if (!onMain && s_tidyOn)
    {
        ULONG_PTR low = 0;
        ULONG_PTR high = 0;
        s_stackLimits(&low, &high);
        const uintptr_t here = reinterpret_cast<uintptr_t>(&low);
        stackKnown = low != 0 && here > low && here <= high;
        stackLeft = stackKnown ? static_cast<unsigned>(here - low) : 0;
        stackNeeded = StackNeededForTidy(BiggestPool(heap));
    }
    const TidyChoice choice = DecideTidy(s_tidyOn, onMain, stackKnown, stackLeft, stackNeeded, s_helperReady);
    if (choice == TidyChoice::RunStock)
    {
        if (!onMain && s_tidyOn)
        {
            InterlockedIncrement(&s_tidyOffMainRan);
        }
        return s_tidy(heap, all);
    }
    if (choice == TidyChoice::HandToHelper)
    {
        return HandToHelper(heap, all);
    }
    InterlockedIncrement(&s_tidySkipped);
    return 0; // "nothing freed": the request takes the normal memory path
}

void __fastcall Hk_EventList(void *player, void *)
{
    const int before = ReadCount(player, kListCountOffset);
    BeforeEventList(s_memory, player, before);
    if (before == 0)
    {
        s_toldThisPlayback = false;
    }
    s_eventList(player);
}

// Asked at the start of the engine's ScanForImportantTicks (main thread):
// true runs it, false returns at once.
bool __cdecl ScanGate(void *player)
{
    if (s_scanResultDue)
    {
        s_scanResultDue = false;
        if (!s_toldThisPlayback)
        {
            s_toldThisPlayback = true;
            const int foundNow = ReadCount(player, kFoundCountOffset);
            if (foundNow > 0)
            {
                Platform::Print("highlights: the recording's scan found %d important moments (%u ms)\n", foundNow,
                    static_cast<unsigned>(GetTickCount() - s_scanStart));
            }
            else
            {
                Platform::Print("highlights: the recording's scan found no kills or round events (%u ms); it is not "
                                "read again in this playback\n",
                    static_cast<unsigned>(GetTickCount() - s_scanStart));
            }
        }
    }
    const int found = ReadCount(player, kFoundCountOffset);
    const int kinds = ReadCount(player, kListCountOffset);
    const bool wasScanned = s_memory.player == player && s_memory.scanned;
    if (DecideScan(s_memory, s_scanOnce, player, found, kinds) == ScanChoice::SkipFoundNone)
    {
        return false;
    }
    if (s_memory.scanned && !wasScanned)
    {
        s_scanResultDue = true; // this call reads the recording
        s_scanStart = GetTickCount();
    }
    return true;
}

// The engine's ScanForImportantTicks now starts here (E9 from its first byte).
// ecx is the demo player; thiscall with no stack arguments.
__declspec(naked) void ScanEntryStub()
{
    __asm
    {
        push ecx
        push ecx
        call ScanGate
        add esp, 4
        pop ecx
        test al, al
        jz skip
        push ebp
        mov ebp, esp
        and esp, 0FFFFFFF0h
        jmp dword ptr [s_scanResume]
    skip:
        ret
    }
}

// ---- putting them in ----

// Puts our tidy-up in place of the game's, only when the helper thread runs.
void InstallTidy()
{
    HMODULE tier0 = GetModuleHandleA("tier0.dll");
    if (!tier0)
    {
        return;
    }
    s_tidyDone = true;
    s_tidyOn = GetConfig().TidyMainThreadOnly();
    if (!s_tidyOn)
    {
        Platform::Print("tidy-up: not hooked, switched off in config.txt (\"tidy_main_thread_only\" \"0\"); any thread may "
                        "tidy tier0's small-piece store, as before\n");
        return;
    }
    uint8_t *base = reinterpret_cast<uint8_t *>(tier0);
    const uintptr_t tidy = reinterpret_cast<uintptr_t>(base) + kTidyRva;
    const char *why = nullptr;
    s_inMainThread = reinterpret_cast<InMainThreadFn>(reinterpret_cast<void *>(GetProcAddress(tier0, "ThreadInMainThread")));
    s_stackLimits = reinterpret_cast<StackLimitsFn>(
        reinterpret_cast<void *>(GetProcAddress(GetModuleHandleA("kernel32.dll"), "GetCurrentThreadStackLimits")));
    if (!s_inMainThread)
    {
        why = "ThreadInMainThread (not exported)";
    }
    else if (!s_inMainThread())
    {
        why = "ThreadInMainThread (it says no on the game's main thread)";
    }
    else if (!s_stackLimits)
    {
        why = "GetCurrentThreadStackLimits (not in this Windows)";
    }
    else if (!Matches(tier0, kTidyRva, kTidyStart, sizeof(kTidyStart)))
    {
        why = "the tidy-up's first bytes (+0xC110)";
    }
    else if (!Matches(tier0, kPoolLoopRva, kPoolLoop, sizeof(kPoolLoop))
             || CallTarget(base + kPoolLoopRva + sizeof(kPoolLoop)) != reinterpret_cast<uintptr_t>(base) + kPoolTidyRva
             || !Matches(tier0, kPoolLoopRva + sizeof(kPoolLoop) + 5, kPoolLoopEnd, sizeof(kPoolLoopEnd))
             || !Matches(tier0, 0xCF2E, kPoolTidyA, sizeof(kPoolTidyA))
             || !Matches(tier0, 0xCF8A, kPoolTidyB, sizeof(kPoolTidyB)))
    {
        why = "the tidy-up's pools (+0xC172, +0xCF20)";
    }
    uint8_t *calls[kTidyCallerCount] = {};
    for (int i = 0; !why && i < kTidyCallerCount; ++i)
    {
        const TidyCaller &caller = kTidyCallers[i];
        uint8_t *at = base + caller.rva;
        const size_t length = caller.leadLength + 5 + (caller.retAfter ? 1 : 0);
        if (!InCode(tier0, reinterpret_cast<uintptr_t>(at), length) || !Readable(at, length)
            || memcmp(at, caller.lead, caller.leadLength) != 0 || CallTarget(at + caller.leadLength) != tidy
            || (caller.retAfter && at[caller.leadLength + 5] != 0xC3))
        {
            why = "a call to the tidy-up";
            break;
        }
        calls[i] = at + caller.leadLength;
    }
    if (why)
    {
        Platform::Print("tidy-up: not hooked, %s does not match this tier0.dll; any thread may tidy, as before\n", why);
        return;
    }
    s_tidy = reinterpret_cast<TidyFn>(tidy);
    // The helper, before any call is pointed at Hk_Tidy. Without it (no
    // WaitOnAddress before Windows 8, or the thread could not start) a thread
    // without room is told "nothing freed", as in the first version.
    HMODULE synch = GetModuleHandleA("kernelbase.dll");
    s_waitOnAddress = synch ? reinterpret_cast<WaitOnAddressFn>(reinterpret_cast<void *>(GetProcAddress(synch, "WaitOnAddress"))) : nullptr;
    s_wakeAll = synch ? reinterpret_cast<WakeByAddressAllFn>(reinterpret_cast<void *>(GetProcAddress(synch, "WakeByAddressAll"))) : nullptr;
    const char *helperWhy = nullptr;
    if (!s_waitOnAddress || !s_wakeAll)
    {
        helperWhy = "WaitOnAddress is not in this Windows";
    }
    else if (!(s_helperWake = CreateEventA(nullptr, FALSE, FALSE, nullptr)))
    {
        helperWhy = "its wake-up event could not be made";
    }
    else
    {
        HANDLE thread = CreateThread(nullptr, kHelperStackBytes, &TidyHelper, nullptr, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
        if (thread)
        {
            CloseHandle(thread);
            s_helperReady = true;
        }
        else
        {
            helperWhy = "its thread could not be started";
        }
    }
    int pointed = 0;
    for (int i = 0; i < kTidyCallerCount; ++i)
    {
        if (PointCall(calls[i], reinterpret_cast<const void *>(&Hk_Tidy)))
        {
            ++pointed;
        }
    }
    if (s_helperReady)
    {
        Platform::Print("tidy-up: hooked (%d of %d calls); the main thread and threads with stack room for the biggest pool "
                        "tidy tier0's small-piece store, others hand it to the tidy-up helper (1 MB stack) and wait\n",
            pointed, kTidyCallerCount);
    }
    else
    {
        Platform::Print("tidy-up: hooked (%d of %d calls); the main thread and threads with stack room for the biggest pool "
                        "tidy tier0's small-piece store, others take the normal memory path (no helper: %s)\n",
            pointed, kTidyCallerCount, helperWhy);
    }
}

// Puts our faster highlight scan in place of the game's.
void InstallScan()
{
    HMODULE engine = GetModuleHandleA("engine.dll");
    if (!engine)
    {
        return;
    }
    s_engineDone = true;
    s_scanOnce = GetConfig().HighlightScanOnce();
    if (!s_scanOnce)
    {
        Platform::Print("highlights: not hooked, switched off in config.txt (\"highlight_scan_once\" \"0\"); a recording "
                        "with no kills is scanned on every step, as before\n");
        return;
    }
    uint8_t *base = reinterpret_cast<uint8_t *>(engine);
    uint8_t *reader = base + kReaderRva;
    const char *why = nullptr;
    if (!InCode(engine, reinterpret_cast<uintptr_t>(reader), 21) || !Readable(reader, 21) || reader[0] != 0x8B
        || reader[1] != 0xCB || reader[7] != 0x8B || reader[8] != 0xCB || reader[14] != 0x80 || reader[15] != 0xBB
        || CallTarget(reader + 2) != reinterpret_cast<uintptr_t>(base) + kEventListRva
        || CallTarget(reader + 9) != reinterpret_cast<uintptr_t>(base) + kScanRva)
    {
        why = "the demo packet reader's two calls (+0xBEDC3)";
    }
    else if (!Matches(engine, kEventListRva, kEventListStart, sizeof(kEventListStart)))
    {
        why = "GetImportantGameEventIDs' first bytes (+0xC2890)";
    }
    else if (!Matches(engine, kScanRva, kScanStart, sizeof(kScanStart)))
    {
        why = "ScanForImportantTicks' first bytes (+0xC2C50)";
    }
    else if (!Matches(engine, kStopClearRva, kStopClear, sizeof(kStopClear)))
    {
        why = "StopPlayback's clearing of the highlights (+0xBD7C1)";
    }
    if (why)
    {
        Platform::Print("highlights: not hooked, %s does not match this engine.dll; the stock scan runs, as before\n", why);
        return;
    }
    uint8_t *scan = base + kScanRva;
    if (!Matches(engine, kScanExitRva, (const uint8_t *)"\x5F\x5E\x8B\xE5\x5D\xC3", 6))
    {
        Platform::Print("highlights: not hooked, the scan's way out (+0xC36C0) does not match this engine.dll; the stock "
                        "scan runs, as before\n");
        return;
    }
    s_eventList = reinterpret_cast<DemoFn>(base + kEventListRva);
    s_scanResume = reinterpret_cast<uintptr_t>(base) + kScanResumeRva;
    // The event list first: the scan's memory is reset there. Without it the
    // scan is left stock (a second playback would never be scanned).
    if (!PointCall(reader + 2, reinterpret_cast<const void *>(&Hk_EventList)))
    {
        Platform::Print("highlights: not hooked, the engine's code could not be written; the stock scan runs, as before\n");
        return;
    }
    // The scan's first 6 bytes: E9 <ScanEntryStub> 90. Written on the main
    // thread, the only one that runs the scan, so it is never half-written
    // while running.
    DWORD old = 0;
    if (!VirtualProtect(scan, 6, PAGE_EXECUTE_READWRITE, &old))
    {
        Platform::Print("highlights: only half hooked (the scan's start could not be written); the stock scan runs\n");
        return;
    }
    uint8_t jump[6];
    jump[0] = 0xE9;
    const int32_t relative =
        static_cast<int32_t>(reinterpret_cast<uintptr_t>(&ScanEntryStub) - (reinterpret_cast<uintptr_t>(scan) + 5));
    memcpy(jump + 1, &relative, 4);
    jump[5] = 0x90;
    memcpy(scan, jump, sizeof(jump));
    VirtualProtect(scan, 6, old, &old);
    FlushInstructionCache(GetCurrentProcess(), scan, 6);
    Platform::Print("highlights: hooked; a recording's scan for kills and round events runs once per playback\n");
}

} // namespace

void Update()
{
    if (s_tidyDone)
    {
        // What other threads' tidy-ups did: at 1, 10, 100, 1000 and at most
        // once a minute after that.
        const LONG skipped = InterlockedCompareExchange(&s_tidySkipped, 0, 0);
        const LONG ran = InterlockedCompareExchange(&s_tidyOffMainRan, 0, 0);
        const LONG handed = InterlockedCompareExchange(&s_handedOver, 0, 0);
        const LONG handedFreed = InterlockedCompareExchange(&s_handedFreed, 0, 0);
        const LONG late = InterlockedCompareExchange(&s_handTimedOut, 0, 0);
        const LONG noRoom = InterlockedCompareExchange(&s_helperNoRoom, 0, 0);
        const LONG total = skipped + ran + handed + late;
        if (total != s_tidySkippedPrinted)
        {
            const DWORD now = GetTickCount();
            const bool milestone = total == 1 || total == 10 || total == 100 || total == 1000;
            if (milestone || now - s_tidyLastPrint >= 60000)
            {
                s_tidySkippedPrinted = total;
                s_tidyLastPrint = now;
                Platform::Print("tidy-up: other threads so far: %ld handed to the helper (%ld freed something), %ld not "
                                "answered in time, %ld refused (too little stack, no helper), %ld tidied as stock; helper "
                                "said no room %ld times\n",
                    static_cast<long>(handed), static_cast<long>(handedFreed), static_cast<long>(late),
                    static_cast<long>(skipped), static_cast<long>(ran), static_cast<long>(noRoom));
            }
        }
    }
    if (s_tidyDone && s_engineDone)
    {
        return;
    }
    // not every frame: GetModuleHandle takes the loader lock
    const DWORD now = GetTickCount();
    if (s_tries < 600 && now - s_lastTry >= 500)
    {
        s_lastTry = now;
        s_tries++;
        if (!s_tidyDone)
        {
            InstallTidy();
        }
        if (!s_engineDone)
        {
            InstallScan();
        }
    }
}

} // namespace ClientTidyAndHighlights

#else

namespace ClientTidyAndHighlights
{
void Update()
{
}
} // namespace ClientTidyAndHighlights

#endif
