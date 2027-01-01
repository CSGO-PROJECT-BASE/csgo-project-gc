#include "stdafx.h"
#include "composite_fix.h"
#include "platform.h"
#include "config.h"
#include "client_stickers.h"
#include "patch_jump_check.h"

// The patch is written in 32-bit MSVC inline assembly (__declspec(naked) and
// __asm) and uses SEH (__try) to probe memory that may already be freed. It
// only has a target on the Windows x86 client, which is the only place
// materialsystem.dll runs a composite thread; every other build of csgo_gc
// (the 32-bit Linux .so for the dedicated servers, a hypothetical x64) gets
// the empty Update() at the bottom of this file and never scans anything.
#if defined(_MSC_VER) && defined(_M_IX86)

#include <cstdint>
#include <cstring>
#include <windows.h>
#include <tlhelp32.h>

// Background
// ----------
// CCompositeTextureGenerator runs "CompositeTextureGenerationThread", which
// pops an ICompositeTexture off its pending list and calls virtual slot 1 on
// it. Changing video settings while a map is loaded makes the material system
// release textures that are still on that list, and the engine goes ahead and
// destroys them anyway (materialsystem.dll even carries the warning string
// "Destroying a texture that is in the queue!"). The thread then calls through
// the freed object's vtable pointer and the process dies.
//
// The entry has already been unlinked from the list and the list spinlock has
// been released by the time the virtual call happens, so an entry that fails
// validation can simply be dropped: worst case one weapon finish does not get
// composited. That is what this patch does.
//
//   test esi, esi                 85 F6
//   je   drop                     74 ??      <- patched to jmp guard (with the
//   cmp  byte ptr [ebx+54h], 0    80 7B 54 00   cmp, 6 bytes, then a nop)
//   jne  exit                     75 ??      <- gives us the "exit" label
//   nop                           90         <- guard resumes here
//   mov  eax, [esi]               8B 06      <- RETRY LOOP HEAD, never touch
//   mov  ecx, esi                 8B CE
//   mov  eax, [eax+4]             8B 40 04
//   call eax                      FF D0
//   test al, al                   84 C0
//   jne  ...                      75 ??
//
// Fixed 29 Sep 2026: the first version put its 5 byte jump on the nop, which
// also overwrote "mov eax, [esi]". But a composite takes several passes, and
// after each unfinished pass the engine sleeps and jumps straight back to that
// "mov eax, [esi]" - into the middle of our jump. From the second pass on the
// thread ran garbage, so no skin or glove finish was ever painted (names and
// stickers still showed, because they do not go through this thread). The
// jump now sits on "je drop" + "cmp", which nothing jumps into, and every
// patch site is checked with NothingJumpsInto() before it is written.
//
// Added 4 Oct 2026: the check above only ran once, when the entry came off
// the list. Crash dumps from 30 Sep and 4 Oct 2026 (every one of them at the
// "call eax" below, return address materialsystem.dll+0x40B69) showed the
// texture being destroyed LATER, during the 1 ms sleep between two passes -
// which is what happens when the game is started with +connect and drops the
// main menu's skin textures to load the map. So the same loop is now guarded
// at every place it touches the entry again:
//
//   pass:  mov eax,[esi] / mov ecx,esi / mov eax,[eax+4] / call eax   (9 bytes)
//   step:  mov ecx,esi / call Step                                    (7 bytes)
//   wait:  cmp byte ptr [esi+271h],0 / je done / mov eax,[esi] /
//          mov ecx,esi / mov eax,[eax+4] / call eax                   (18 bytes)
//
// Each becomes a call to a stub that first checks the entry still has the
// vtable it had when it was dequeued. An entry that fails is dropped the same
// way as above. The loop heads are the first byte of the "pass" and "wait"
// patches, which is the one byte a jump may land on.

namespace
{

const uint8_t kPattern[] = {
    0x85, 0xF6, 0x74, 0x00, 0x80, 0x7B, 0x54, 0x00, 0x75, 0x00, 0x90,
    0x8B, 0x06, 0x8B, 0xCE, 0x8B, 0x40, 0x04, 0xFF, 0xD0, 0x84, 0xC0, 0x75, 0x00,
};

// 0 = must match, 1 = wildcard (relative displacements)
const uint8_t kMask[] = {
    0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1,
};

constexpr size_t kPatchOffset = 2; // je drop
constexpr size_t kPatchLength = 6; // je drop (2) + cmp byte ptr [ebx+54h], 0 (4)
constexpr size_t kResumeOffset = 10; // the nop just before the retry loop head
constexpr size_t kPassOffset = 11; // the retry loop head: mov eax, [esi]
constexpr size_t kPassLength = 9; // ... up to and including call eax

// Straight after kPattern:
//   mov  ecx, esi                 8B CE
//   call Step                     E8 ?? ?? ?? ??
//   push 1                        6A 01      <- not patched, only checked
const uint8_t kStepPattern[] = {
    0x8B, 0xCE, 0xE8, 0x00, 0x00, 0x00, 0x00, 0x6A, 0x01,
};

const uint8_t kStepMask[] = {
    0, 0, 0, 1, 1, 1, 1, 0, 0,
};

constexpr size_t kStepLength = 7;

// A little further on, the loop that waits on a finished entry:
//   cmp  byte ptr [esi+????h], 0  80 BE ?? ?? 00 00 00
//   je   done                     74 ??
//   mov  eax, [esi]               8B 06
//   mov  ecx, esi                 8B CE
//   mov  eax, [eax+4]             8B 40 04
//   call eax                      FF D0
//   test al, al                   84 C0      <- not patched, only checked
//   je   done                     74 ??
const uint8_t kWaitPattern[] = {
    0x80, 0xBE, 0x00, 0x00, 0x00, 0x00, 0x00, 0x74, 0x00,
    0x8B, 0x06, 0x8B, 0xCE, 0x8B, 0x40, 0x04, 0xFF, 0xD0,
    0x84, 0xC0, 0x74, 0x00,
};

const uint8_t kWaitMask[] = {
    0, 0, 1, 1, 0, 0, 0, 0, 1,
    0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 1,
};

constexpr size_t kWaitLength = 18;
constexpr size_t kWaitSearchReach = 0x100; // how far past kPattern to look

// Both composite give-up paths look like:
//   call dword ptr [Warning]      FF 15 ?? ?? ?? ??
//   add  esp, 4                   83 C4 04
//   mov  [edi+224h], 0Ch          C7 87 24 02 00 00 0C 00 00 00
// State 0Ch is "composite finished"; reaching it from here means the texture
// was never actually rendered.
const uint8_t kGiveUpPattern[] = {
    0xFF, 0x15, 0x00, 0x00, 0x00, 0x00, 0x83, 0xC4, 0x04,
    0xC7, 0x87, 0x24, 0x02, 0x00, 0x00, 0x0C, 0x00, 0x00, 0x00,
};

const uint8_t kGiveUpMask[] = {
    0, 0, 1, 1, 1, 1, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
};

constexpr size_t kGiveUpPatchOffset = 9; // the mov, 10 bytes of room for a call

uintptr_t s_imageBegin;
uintptr_t s_imageEnd;
PatchJumpCheck::Addresses s_addresses; // what Windows filled in when it loaded materialsystem.dll
uintptr_t s_codeBegin;
uintptr_t s_codeEnd;

void *s_resume;
void *s_drop;
void *s_exit;
void *s_step; // the engine's "do one pass of work on this entry" function

// Offset of the byte the wait loop reads from the entry (0x271 in this build).
uint32_t s_waitFlagOffset;

// The vtable the entry now being worked on had when it was dequeued. Only the
// generator thread reads or writes it, and it handles one entry at a time.
const void *const *volatile s_entryVtable;

bool InImage(const void *address)
{
    uintptr_t value = reinterpret_cast<uintptr_t>(address);
    return value >= s_imageBegin && value < s_imageEnd;
}

bool InCode(const void *address)
{
    uintptr_t value = reinterpret_cast<uintptr_t>(address);
    return value >= s_codeBegin && value < s_codeEnd;
}

} // namespace

// Read-only sanity check on a dequeued composite texture. Never writes to the
// object, and swallows access violations in case the whole block is gone.
extern "C" bool __cdecl CompositeFix_EntryLooksValid(const void *object)
{
    __try
    {
        if (!object || (reinterpret_cast<uintptr_t>(object) & 3))
        {
            return false;
        }

        const void *const *vtable = *reinterpret_cast<const void *const *const *>(object);
        if ((reinterpret_cast<uintptr_t>(vtable) & 3) || !InImage(vtable))
        {
            return false;
        }

        if (!InCode(vtable[1]))
        {
            return false;
        }

        s_entryVtable = vtable;
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

// Asked before every later touch of the entry: is this still the object the
// check above let through? A destroyed texture's memory is either handed to
// something else or has its vtable pointer wound back to a base class, and
// both show up as a different first word.
extern "C" bool __cdecl CompositeFix_EntryStillValid(const void *object)
{
    const void *const *expected = s_entryVtable;
    if (!expected)
    {
        // the thread already held this entry when the guard went in
        return CompositeFix_EntryLooksValid(object);
    }

    __try
    {
        if (!object)
        {
            return false;
        }

        return *reinterpret_cast<const void *const *const *>(object) == expected;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

namespace
{

void ReportDestroyed(const void *object, const char *where)
{
    static long s_reported = 0;
    if (InterlockedIncrement(&s_reported) > 32)
    {
        return;
    }

    Platform::Print("composite fix: skin texture %p was destroyed while it was being painted (%s) - "
        "dropped it instead of crashing\n", object, where);
}

bool ReadWaitFlag(const void *object)
{
    __try
    {
        return reinterpret_cast<const uint8_t *>(object)[s_waitFlagOffset] != 0;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

// Virtual slot 1 of the entry, called through the vtable that was checked at
// dequeue time rather than through whatever the object holds right now.
bool CallSlotOne(void *object)
{
    using SlotOneFn = bool(__thiscall *)(void *);
    const void *const *vtable = s_entryVtable;
    return reinterpret_cast<SlotOneFn>(const_cast<void *>(vtable[1]))(object);
}

} // namespace

// Stands in for "mov eax,[esi]; mov ecx,esi; mov eax,[eax+4]; call eax" at the
// head of the retry loop. Returns what the engine's call returned (0 or 1), or
// -1 when the entry is gone and must be dropped.
extern "C" int __cdecl CompositeFix_Pass(void *object)
{
    if (!CompositeFix_EntryStillValid(object))
    {
        ReportDestroyed(object, "between passes");
        return -1;
    }

    return CallSlotOne(object) ? 1 : 0;
}

// Stands in for the whole test of the wait loop: "the entry's flag is set and
// slot 1 says yes". A destroyed entry answers no, which ends the wait the same
// way a finished one does.
extern "C" bool __cdecl CompositeFix_Wait(void *object)
{
    if (!CompositeFix_EntryStillValid(object))
    {
        ReportDestroyed(object, "while waiting on it");
        return false;
    }

    if (!ReadWaitFlag(object))
    {
        return false;
    }

    return CallSlotOne(object);
}

// Reports a composite that the material system gave up on. The engine marks
// such a texture "complete" (state 0xc) without ever rendering it, so the item
// keeps whatever was in its backing texture - which is what a skin with missing
// or wrong looking layers in the inventory preview is.
extern "C" void __cdecl CompositeFix_ReportGiveUp(void *object, int site)
{
    static long s_reported = 0;
    if (InterlockedIncrement(&s_reported) > 32)
    {
        return;
    }

    const char *name = "?";

    __try
    {
        const void *const *vtable = *reinterpret_cast<const void *const *const *>(object);
        if (InImage(vtable) && InCode(vtable[3]))
        {
            using NameFn = const char *(__thiscall *)(void *);
            const char *value = reinterpret_cast<NameFn>(const_cast<void *>(vtable[3]))(object);
            if (value)
            {
                name = value;
            }
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        name = "?";
    }

    Platform::Print("composite fix: gave up on composite %p (%s) - %s\n", object, name,
        site == 0 ? "no render target" : "compositing material is the error material");
}

namespace
{

// Replaces "je drop; cmp byte ptr [ebx+54h], 0" and does what the engine did
// there, with the validity check in between. esi is the dequeued entry, ebx
// the generator. The engine reloads eax and ecx after every target below.
__declspec(naked) void CompositeGuardStub()
{
    __asm
    {
        test esi, esi
        je   guard_drop
        push ecx
        push edx
        push esi
        call CompositeFix_EntryLooksValid
        add  esp, 4
        pop  edx
        pop  ecx
        test al, al
        je   guard_drop
        cmp  byte ptr [ebx + 0x54], 0
        jne  guard_exit
        jmp  dword ptr [s_resume]
    guard_drop:
        jmp  dword ptr [s_drop]
    guard_exit:
        jmp  dword ptr [s_exit]
    }
}

// Replaces the 9 bytes at the retry loop head with a call here. esi is the
// entry. On return the engine does "test al, al". A dead entry throws away
// the return address and leaves by the engine's own drop path, which does not
// touch the entry. The original call was free to change eax, ecx and edx, and
// the engine reloads them, so only those are used.
__declspec(naked) void CompositePassStub()
{
    __asm
    {
        push esi
        call CompositeFix_Pass
        add  esp, 4
        cmp  eax, -1
        je   pass_drop
        ret
    pass_drop:
        add  esp, 4
        jmp  dword ptr [s_drop]
    }
}

// Replaces "mov ecx, esi; call Step". A dead entry skips the work; the engine
// then sleeps and comes back round to the pass stub, which drops it.
__declspec(naked) void CompositeStepStub()
{
    __asm
    {
        push esi
        call CompositeFix_EntryStillValid
        add  esp, 4
        test al, al
        je   step_skip
        mov  ecx, esi
        jmp  dword ptr [s_step]
    step_skip:
        ret
    }
}

// Replaces the flag test and the virtual call of the wait loop. The engine
// carries on with "test al, al; je done".
__declspec(naked) void CompositeWaitStub()
{
    __asm
    {
        push esi
        call CompositeFix_Wait
        add  esp, 4
        ret
    }
}

// Both give-up sites end with "mov dword ptr [edi+224h], 0Ch" right after the
// Warning() call, so edi is the ICompositeTexture. The stubs replace that store
// with a call, log, and then perform the store themselves.
__declspec(naked) void GiveUpStubNoRenderTarget()
{
    __asm
    {
        pushad
        pushfd
        push 0
        push edi
        call CompositeFix_ReportGiveUp
        add  esp, 8
        popfd
        popad
        mov  dword ptr [edi + 0x224], 0xC
        ret
    }
}

__declspec(naked) void GiveUpStubErrorMaterial()
{
    __asm
    {
        pushad
        pushfd
        push 1
        push edi
        call CompositeFix_ReportGiveUp
        add  esp, 8
        popfd
        popad
        mov  dword ptr [edi + 0x224], 0xC
        ret
    }
}

// --- Skin reuse (6 Dec 2026) -------------------------------------------------
//
// Every frame the generator walks its list of finished skin textures. A skin
// that nothing but that list holds any more (its reference count is 1) is
// freed there and then:
//
//   cmp  dword ptr [esi+8], 1     83 7E 08 01   <- 6 bytes become "call
//   jne  next                     75 ??            KeepSkinStub; nop"
//   mov  eax, [esi]               8B 06
//   mov  ecx, esi                 8B CE
//   mov  eax, [eax]               8B 00
//   call eax                      FF D0         ; may it go?
//   test al, al                   84 C0
//   je   next                     74 ??
//   or   eax, -1                  83 C8 FF      ; the last Release
//   lock xadd [esi+8], eax        F0 0F C1 46 08
//
// When a round ends every gun is removed, its skin's count falls to 1, and
// the skin is freed a frame later. When the same gun is bought again the
// game's own lookup (GetCompositeTexture, which compares the skin, pattern,
// wear and size) finds nothing and paints it again from scratch. One
// player's online log showed 1,542 skins painted in 50 minutes, and Direct3D
// kept system memory for every one of them until the map changed.
//
// So a skin nobody holds is now kept for a while instead. The next gun with
// the same look gets the finished one straight from the game's own lookup.
// Only in a match, only while the game has memory to spare, at most
// "skins_reuse_keep" of them and about "skins_reuse_mb" in all. The one idle
// longest goes first. At the main menu, on a loading screen, or when memory
// runs low, they are freed exactly as the game always did.
uint8_t *s_keepNext; // where the engine goes when it leaves a skin alone

struct KeptSkin
{
    void *object;
    DWORD idleSince;
    DWORD lastSeen;
    unsigned kb;
    LONG mapGen; // s_mapGen when it was kept
};

constexpr size_t kKeptMax = 256;
KeptSkin s_kept[kKeptMax];
size_t s_keptCount;
unsigned s_keptKb;
DWORD s_keptPrunedAt;
CRITICAL_SECTION s_keepLock;
volatile LONG s_keepReady;

volatile LONG s_keepAllowed;  // set by Update(): switched on, in a match, memory to spare
volatile LONG s_keepCap;      // how many idle skins may be kept
volatile LONG s_keepBudgetKb; // and about how much memory they may hold

// A map change (6 Dec 2026 hotfix): on the second load of a map on the same
// server, with no trip to the main menu, the walls drew as big red and black
// blocks. Skins kept on the old map were still held when the new one loaded,
// because s_keepAllowed is only refreshed 4 times a second from the game's
// main thread and the load does not wait for it. Now the game's own
// LevelShutdown (OnLevelShutdown, through client_winchance.cpp) stops all
// keeping at once, every skin kept on the old map is freed exactly as the game
// always did, and nothing is kept again until the new map has been in for a
// few seconds. s_mapGen also tags every kept skin with the map it was kept on,
// so one from an older map is never held on to, whatever the timing.
volatile LONG s_mapChanging;   // set at LevelShutdown, cleared kKeepAfterLoadMs into the next map
volatile LONG s_mapGen;        // goes up by one at every LevelShutdown
volatile LONG s_skinsLetGoMap; // freed because the map changed

volatile LONG s_skinsReused;     // a kept skin taken by a gun again
volatile LONG s_skinsLetGoRoom;  // freed to keep under the count or the size limit
volatile LONG s_skinsLetGoOther; // freed at the menu, loading or low memory

// Rough memory a finished skin holds, from its size (the enum is log2 of the
// width: 9 = 512, 10 = 1024, 11 = 2048). Only 1024 skins are stored
// uncompressed (skins_lossless, 4 bytes a pixel); 512 and 2048 stay DXT5 (1
// byte a pixel). Mips add a third. Bots' guns seen in a match are mostly 512.
unsigned SkinKb(int sizeLog2)
{
    if (sizeLog2 < 6 || sizeLog2 > 12)
    {
        return 4096;
    }
    uint64_t pixels = 1ull << (2 * sizeLog2);
    uint64_t bytes = sizeLog2 == 10 ? pixels * 4 : pixels;
    return static_cast<unsigned>((bytes + bytes / 3) >> 10);
}

size_t FindKept(const void *object)
{
    for (size_t i = 0; i < s_keptCount; i++)
    {
        if (s_kept[i].object == object)
        {
            return i;
        }
    }
    return static_cast<size_t>(-1);
}

void RemoveKept(size_t at)
{
    s_keptKb -= s_kept[at].kb;
    s_kept[at] = s_kept[--s_keptCount];
}

// Entries the walk has not passed for a few seconds were freed some other
// way (video settings, the game shutting the generator down).
void PruneKept(DWORD now)
{
    if (s_keptPrunedAt && now - s_keptPrunedAt < 1000)
    {
        return;
    }
    s_keptPrunedAt = now;
    for (size_t i = s_keptCount; i-- > 0;)
    {
        if (now - s_kept[i].lastSeen > 3000)
        {
            RemoveKept(i);
        }
    }
}

} // namespace

// Called for every finished skin, every frame, in place of the engine's
// "cmp [esi+8], 1 / jne next". Returns 1 to go on to the engine's own free,
// 0 to leave the skin alone.
extern "C" int __cdecl CompositeFix_KeepOrFree(void *object)
{
    LONG refs = 0;
    int sizeLog2 = 0;
    __try
    {
        refs = *reinterpret_cast<volatile LONG *>(static_cast<uint8_t *>(object) + 8);
        sizeLog2 = *reinterpret_cast<int *>(static_cast<uint8_t *>(object) + 0x214);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return 0;
    }
    if (!s_keepReady)
    {
        return refs == 1 ? 1 : 0;
    }

    DWORD now = GetTickCount();
    int result = 0;
    EnterCriticalSection(&s_keepLock);
    size_t at = FindKept(object);
    if (refs != 1)
    {
        // in use: a gun holds it (if it was one of ours, it was used again)
        if (at != static_cast<size_t>(-1))
        {
            RemoveKept(at);
            InterlockedIncrement(&s_skinsReused);
        }
        result = 0;
    }
    else if (s_mapChanging || (at != static_cast<size_t>(-1) && s_kept[at].mapGen != s_mapGen))
    {
        // the map is changing, or it was kept on an earlier map: free it as
        // the game always did
        if (at != static_cast<size_t>(-1))
        {
            RemoveKept(at);
            InterlockedIncrement(&s_skinsLetGoMap);
        }
        result = 1;
    }
    else if (!s_keepAllowed)
    {
        if (at != static_cast<size_t>(-1))
        {
            RemoveKept(at);
            InterlockedIncrement(&s_skinsLetGoOther);
        }
        result = 1;
    }
    else
    {
        if (at == static_cast<size_t>(-1))
        {
            if (s_keptCount == kKeptMax)
            {
                LeaveCriticalSection(&s_keepLock);
                return 1;
            }
            at = s_keptCount++;
            s_kept[at].object = object;
            s_kept[at].idleSince = now;
            s_kept[at].kb = SkinKb(sizeLog2);
            s_kept[at].mapGen = s_mapGen;
            s_keptKb += s_kept[at].kb;
        }
        s_kept[at].lastSeen = now;

        if (s_keptCount > static_cast<size_t>(s_keepCap) || s_keptKb > static_cast<unsigned>(s_keepBudgetKb))
        {
            // over a limit: the one idle longest goes (one per visit; every
            // kept skin is visited every frame)
            size_t oldest = 0;
            for (size_t i = 1; i < s_keptCount; i++)
            {
                if (now - s_kept[i].idleSince > now - s_kept[oldest].idleSince)
                {
                    oldest = i;
                }
            }
            if (s_kept[oldest].object == object)
            {
                RemoveKept(oldest);
                InterlockedIncrement(&s_skinsLetGoRoom);
                result = 1;
            }
        }
    }
    PruneKept(now);
    LeaveCriticalSection(&s_keepLock);
    return result;
}

namespace
{

// Replaces "cmp dword ptr [esi+8], 1 / jne next" (6 bytes) with a call here
// and a nop. esi is the skin. Going on, the engine reloads eax and ecx; at
// "next" it reloads eax and edx. So only those three are used.
__declspec(naked) void KeepSkinStub()
{
    __asm
    {
        push esi
        call CompositeFix_KeepOrFree
        add  esp, 4
        test eax, eax
        je   keep_leave
        ret
    keep_leave:
        add  esp, 4
        jmp  dword ptr [s_keepNext]
    }
}

const uint8_t kKeepPattern[] = {
    0x83, 0x7E, 0x08, 0x01, 0x75, 0x00, 0x8B, 0x06, 0x8B, 0xCE, 0x8B, 0x00, 0xFF, 0xD0,
    0x84, 0xC0, 0x74, 0x00, 0x83, 0xC8, 0xFF, 0xF0, 0x0F, 0xC1, 0x46, 0x08,
};
const uint8_t kKeepMask[] = {
    0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0,
};
constexpr size_t kKeepLength = 6;

// Finds the skin painter's code inside the client DLL.
bool ResolveRanges(HMODULE module)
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

    s_imageBegin = reinterpret_cast<uintptr_t>(base);
    s_imageEnd = s_imageBegin + nt->OptionalHeader.SizeOfImage;
    s_addresses = PatchJumpCheck::FindAddresses(base);
    s_codeBegin = 0;
    s_codeEnd = 0;

    const IMAGE_SECTION_HEADER *section = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; i++, section++)
    {
        if (!(section->Characteristics & IMAGE_SCN_MEM_EXECUTE))
        {
            continue;
        }

        uintptr_t begin = s_imageBegin + section->VirtualAddress;
        uintptr_t end = begin + section->Misc.VirtualSize;

        if (!s_codeBegin || begin < s_codeBegin)
        {
            s_codeBegin = begin;
        }

        if (end > s_codeEnd)
        {
            s_codeEnd = end;
        }
    }

    return s_codeBegin && s_codeEnd > s_codeBegin;
}

// Collects up to `max` hits, in address order. Returns the number found, which
// callers compare against the count they expect so an unrecognised build is
// left alone rather than patched blind.
size_t FindPattern(const uint8_t *pattern, const uint8_t *mask, size_t length,
    uint8_t **results, size_t max)
{
    size_t count = 0;
    uint8_t *begin = reinterpret_cast<uint8_t *>(s_codeBegin);
    uint8_t *end = reinterpret_cast<uint8_t *>(s_codeEnd) - length;

    for (uint8_t *at = begin; at <= end; at++)
    {
        size_t i = 0;
        for (; i < length; i++)
        {
            if (!mask[i] && at[i] != pattern[i])
            {
                break;
            }
        }

        if (i != length)
        {
            continue;
        }

        if (count == max)
        {
            return max + 1;
        }

        results[count++] = at;
    }

    return count;
}

// A patch must never cover a spot the engine jumps to, or the jump lands in
// the middle of ours (that is what broke every skin on 28 Sep 2026). See
// patch_jump_check.h.
bool NothingJumpsInto(const uint8_t *patch, size_t length)
{
    return PatchJumpCheck::NothingJumpsInto(reinterpret_cast<const uint8_t *>(s_codeBegin),
        reinterpret_cast<const uint8_t *>(s_codeEnd), patch, length, s_addresses);
}

// Suspends every other thread in the process so the write cannot land in the
// middle of an instruction that is currently executing.
size_t SuspendOtherThreads(HANDLE *handles, size_t max)
{
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
    {
        return 0;
    }

    DWORD self = GetCurrentThreadId();
    DWORD process = GetCurrentProcessId();
    size_t count = 0;

    THREADENTRY32 entry{};
    entry.dwSize = sizeof(entry);

    if (Thread32First(snapshot, &entry))
    {
        do
        {
            if (entry.th32OwnerProcessID != process || entry.th32ThreadID == self)
            {
                continue;
            }

            if (count == max)
            {
                break;
            }

            HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE,
                entry.th32ThreadID);
            if (!thread)
            {
                continue;
            }

            if (SuspendThread(thread) == static_cast<DWORD>(-1))
            {
                CloseHandle(thread);
                continue;
            }

            handles[count++] = thread;
        } while (Thread32Next(snapshot, &entry));
    }

    CloseHandle(snapshot);
    return count;
}

void ResumeThreads(HANDLE *handles, size_t count)
{
    for (size_t i = 0; i < count; i++)
    {
        ResumeThread(handles[i]);
        CloseHandle(handles[i]);
    }
}

// True when a frozen thread is stopped part way through the bytes about to be
// replaced. Its next instruction would then start in the middle of the patch.
// Stopped exactly on the first byte is fine, that is the start of the patch.
bool AnyThreadInside(HANDLE *handles, size_t count, const uint8_t *at, size_t size)
{
    uintptr_t begin = reinterpret_cast<uintptr_t>(at);
    for (size_t i = 0; i < count; i++)
    {
        CONTEXT context{};
        context.ContextFlags = CONTEXT_CONTROL;
        if (!GetThreadContext(handles[i], &context))
        {
            continue;
        }

        if (context.Eip > begin && context.Eip < begin + size)
        {
            return true;
        }
    }

    return false;
}

// Applies `size` bytes at `at` with every other thread frozen, and only while
// none of them is part way through those bytes.
bool WritePatch(uint8_t *at, const uint8_t *bytes, size_t size, const char *what)
{
    DWORD old;
    if (!VirtualProtect(at, size, PAGE_EXECUTE_READWRITE, &old))
    {
        Platform::Print("composite fix: VirtualProtect for %s failed (%lu), skipped\n",
            what, GetLastError());
        return false;
    }

    HANDLE threads[256];
    bool written = false;

    for (int attempt = 0; attempt < 50 && !written; attempt++)
    {
        size_t suspended = SuspendOtherThreads(threads, 256);

        if (!AnyThreadInside(threads, suspended, at, size))
        {
            memcpy(at, bytes, size);
            PatchJumpCheck::Remember(at, size);
            written = true;
        }

        ResumeThreads(threads, suspended);

        if (!written)
        {
            Sleep(1);
        }
    }

    VirtualProtect(at, size, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, size);

    if (!written)
    {
        Platform::Print("composite fix: a thread stayed inside the %s spot, skipped\n", what);
    }

    return written;
}

// Fills `length` bytes with "call stub" followed by nops.
void MakeCall(uint8_t *out, size_t length, const uint8_t *patch, void (*stub)())
{
    memset(out, 0x90, length);
    out[0] = 0xE8;
    int32_t rel = static_cast<int32_t>(reinterpret_cast<const uint8_t *>(stub) - (patch + 5));
    memcpy(out + 1, &rel, sizeof(rel));
}

bool Matches(const uint8_t *at, const uint8_t *pattern, const uint8_t *mask, size_t length)
{
    if (reinterpret_cast<uintptr_t>(at) < s_codeBegin
        || reinterpret_cast<uintptr_t>(at) + length > s_codeEnd)
    {
        return false;
    }

    for (size_t i = 0; i < length; i++)
    {
        if (!mask[i] && at[i] != pattern[i])
        {
            return false;
        }
    }

    return true;
}

// Guards the places where the generator loop touches the entry again after
// the first check: the head of the retry loop, the work call after it, and the
// wait loop. `match` is where kPattern was found. Each of the three is written
// only if its bytes are the ones expected and nothing jumps into them.
void InstallRetryGuards(uint8_t *match)
{
    // 1. the retry loop head
    uint8_t *pass = match + kPassOffset;
    bool passDone = false;
    if (!NothingJumpsInto(pass, kPassLength))
    {
        Platform::Print("composite fix: something jumps into the retry spot at %p, skipped\n", pass);
    }
    else
    {
        uint8_t bytes[kPassLength];
        MakeCall(bytes, sizeof(bytes), pass, &CompositePassStub);
        passDone = WritePatch(pass, bytes, sizeof(bytes), "retry guard");
    }

    // 2. the work call straight after it
    uint8_t *step = match + sizeof(kPattern);
    bool stepDone = false;
    if (!Matches(step, kStepPattern, kStepMask, sizeof(kStepPattern)))
    {
        Platform::Print("composite fix: work call not where expected (unknown build), skipped\n");
    }
    else if (!NothingJumpsInto(step, kStepLength))
    {
        Platform::Print("composite fix: something jumps into the work call at %p, skipped\n", step);
    }
    else
    {
        int32_t rel;
        memcpy(&rel, step + 3, sizeof(rel));
        void *target = step + 7 + rel;
        if (!InCode(target))
        {
            Platform::Print("composite fix: work call target %p out of range, skipped\n", target);
        }
        else
        {
            s_step = target;
            uint8_t bytes[kStepLength];
            MakeCall(bytes, sizeof(bytes), step, &CompositeStepStub);
            stepDone = WritePatch(step, bytes, sizeof(bytes), "work call guard");
        }
    }

    // 3. the wait loop, a little further on
    uint8_t *wait = nullptr;
    for (uint8_t *at = step; at < match + sizeof(kPattern) + kWaitSearchReach; at++)
    {
        if (Matches(at, kWaitPattern, kWaitMask, sizeof(kWaitPattern)))
        {
            wait = at;
            break;
        }
    }

    bool waitDone = false;
    if (!wait)
    {
        Platform::Print("composite fix: wait loop not found (unknown build), skipped\n");
    }
    else if (!NothingJumpsInto(wait, kWaitLength))
    {
        Platform::Print("composite fix: something jumps into the wait loop at %p, skipped\n", wait);
    }
    else
    {
        memcpy(&s_waitFlagOffset, wait + 2, sizeof(s_waitFlagOffset));
        uint8_t bytes[kWaitLength];
        MakeCall(bytes, sizeof(bytes), wait, &CompositeWaitStub);
        waitDone = WritePatch(wait, bytes, sizeof(bytes), "wait guard");
    }

    Platform::Print("composite fix: re-checking the skin texture on every pass (retry %s, work %s, wait %s)\n",
        passDone ? "on" : "off", stepDone ? "on" : "off", waitDone ? "on" : "off");
}

// Returns where the generator loop was found once the guard is in, or nullptr.
uint8_t *InstallGuard()
{
    uint8_t *matches[1];
    if (FindPattern(kPattern, kMask, sizeof(kPattern), matches, 1) != 1)
    {
        Platform::Print("composite fix: generator loop not found (unknown build), skipped\n");
        return nullptr;
    }

    uint8_t *match = matches[0];
    uint8_t *patch = match + kPatchOffset;
    s_resume = match + kResumeOffset;
    // the "je" at match+2 already points at the drop-this-entry path
    s_drop = match + 4 + static_cast<int8_t>(match[3]);
    // and the "jne" at match+8 at the thread's way out
    s_exit = match + 10 + static_cast<int8_t>(match[9]);

    if (!InCode(s_drop) || !InCode(s_exit))
    {
        Platform::Print("composite fix: drop %p or exit %p out of range, skipped\n", s_drop, s_exit);
        return nullptr;
    }

    if (!NothingJumpsInto(patch, kPatchLength))
    {
        Platform::Print("composite fix: something jumps into the guard spot at %p, skipped\n", patch);
        return nullptr;
    }

    uint8_t jump[kPatchLength];
    memset(jump, 0x90, sizeof(jump));
    jump[0] = 0xE9;
    *reinterpret_cast<int32_t *>(jump + 1) =
        static_cast<int32_t>(reinterpret_cast<uint8_t *>(&CompositeGuardStub) - (patch + 5));

    if (!WritePatch(patch, jump, sizeof(jump), "generator guard"))
    {
        return nullptr;
    }

    Platform::Print("composite fix: guarded skin texture thread at %p (resume %p, drop %p, exit %p)\n",
        patch, s_resume, s_drop, s_exit);
    return match;
}

// Writes to the log when the game gives up on painting a skin, and why.
void InstallGiveUpReport()
{
    uint8_t *matches[2];
    size_t count = FindPattern(kGiveUpPattern, kGiveUpMask, sizeof(kGiveUpPattern), matches, 2);
    if (count != 2)
    {
        Platform::Print("composite fix: %zu give-up sites found (expected 2), reporting off\n",
            count);
        return;
    }

    // lowest address is the "could not find render target texture" path
    if (matches[0] > matches[1])
    {
        uint8_t *swap = matches[0];
        matches[0] = matches[1];
        matches[1] = swap;
    }

    uint8_t *stubs[2] = {
        reinterpret_cast<uint8_t *>(&GiveUpStubNoRenderTarget),
        reinterpret_cast<uint8_t *>(&GiveUpStubErrorMaterial),
    };

    for (size_t i = 0; i < 2; i++)
    {
        if (!NothingJumpsInto(matches[i] + kGiveUpPatchOffset, 10))
        {
            Platform::Print("composite fix: something jumps into give-up site %p, reporting off\n",
                matches[i] + kGiveUpPatchOffset);
            return;
        }
    }

    for (size_t i = 0; i < 2; i++)
    {
        uint8_t *patch = matches[i] + kGiveUpPatchOffset;

        uint8_t call[10];
        memset(call, 0x90, sizeof(call));
        call[0] = 0xE8;
        *reinterpret_cast<int32_t *>(call + 1) =
            static_cast<int32_t>(stubs[i] - (patch + 5));

        if (!WritePatch(patch, call, sizeof(call), "give-up report"))
        {
            return;
        }
    }

    Platform::Print("composite fix: reporting composite give-ups at %p and %p\n",
        matches[0] + kGiveUpPatchOffset, matches[1] + kGiveUpPatchOffset);
}

bool s_keepInstalled;

// 6 Dec 2026 play test: in a full Dust 2 bot match the game sat at 905 to 930
// MB free the whole time, so a 900 MB line paused the reuse in the middle of
// play. The kept skins themselves hold little (bots' guns are 512 DXT5 skins,
// about a third of a MB each).
constexpr unsigned kKeepStopMb = 800;   // under this, idle skins are freed as the game did
constexpr unsigned kKeepResumeMb = 900; // and kept again above this
constexpr DWORD kKeepAfterLoadMs = 5000; // after a map change, nothing kept until this long into the new map

// Stops the game throwing painted skins away between rounds.
void InstallKeepSkins()
{
    if (!GetConfig().SkinsReuse())
    {
        Platform::Print("skin reuse: off (skins_reuse 0); a skin nobody holds is freed as the game always did\n");
        return;
    }

    uint8_t *matches[2];
    size_t count = FindPattern(kKeepPattern, kKeepMask, sizeof(kKeepPattern), matches, 2);
    if (count != 1)
    {
        Platform::Print("skin reuse: the finished skin walk was found %zu times (expected once, a different "
                        "materialsystem.dll?); skins are freed as the game always did\n", count);
        return;
    }

    uint8_t *match = matches[0];
    // the "jne" and the "je" both go to the next skin in the walk
    uint8_t *next = match + 6 + static_cast<int8_t>(match[5]);
    uint8_t *alsoNext = match + 18 + static_cast<int8_t>(match[17]);
    if (next != alsoNext || !InCode(next))
    {
        Platform::Print("skin reuse: the walk's jumps are not as expected (%p, %p); skins are freed as the game always did\n",
            next, alsoNext);
        return;
    }

    if (!NothingJumpsInto(match, kKeepLength))
    {
        Platform::Print("skin reuse: something jumps into the walk at %p; skins are freed as the game always did\n", match);
        return;
    }

    s_keepNext = next;
    InitializeCriticalSection(&s_keepLock);
    InterlockedExchange(&s_keepReady, 1);

    uint8_t bytes[kKeepLength];
    MakeCall(bytes, sizeof(bytes), match, &KeepSkinStub);
    if (!WritePatch(match, bytes, sizeof(bytes), "skin reuse"))
    {
        return;
    }

    s_keepInstalled = true;
    Platform::Print("skin reuse: on at %p: a finished skin nobody holds is kept for the next gun with the same look "
                    "(in a match, up to %d skins and about %d MB, while the game has %u MB or more free)\n",
        match, GetConfig().SkinsReuseKeep(), GetConfig().SkinsReuseMb(), kKeepStopMb);
}

// Every frame, on the game's main thread: whether skins may be kept now.
constexpr int kIsInGameSlot = 26;        // IVEngineClient::IsInGame

// True while a match is being played.
bool InMatch()
{
    static bool s_tried = false;
    static void *s_engine = nullptr;
    if (!s_tried)
    {
        s_tried = true;
        HMODULE module = GetModuleHandleA("engine.dll");
        using CreateInterfaceFn = void *(*)(const char *, int *);
        CreateInterfaceFn create = module
            ? reinterpret_cast<CreateInterfaceFn>(reinterpret_cast<void *>(GetProcAddress(module, "CreateInterface")))
            : nullptr;
        s_engine = create ? create("VEngineClient014", nullptr) : nullptr;
    }
    if (!s_engine)
    {
        return false;
    }
    using BoolFn = bool(__thiscall *)(void *);
    __try
    {
        return (*reinterpret_cast<BoolFn **>(s_engine))[kIsInGameSlot](s_engine);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

// Stops all keeping at once: every kept skin is freed exactly as the game
// always did on its next visit, and nothing is kept again until the game has
// been in a match for a few seconds. Used when a map ends or loads, and when
// the game reloads every texture (16 Dec 2026, see the red and black walls
// in client_stickers.cpp's ReloadWatch).
void LetGoKept(const char *why)
{
    if (!s_keepInstalled)
    {
        return;
    }
    InterlockedExchange(&s_keepAllowed, 0);
    bool already = InterlockedExchange(&s_mapChanging, 1) != 0;
    InterlockedIncrement(&s_mapGen);
    EnterCriticalSection(&s_keepLock);
    size_t kept = s_keptCount;
    LeaveCriticalSection(&s_keepLock);
    if (!already)
    {
        Platform::Print("skin reuse: %s: %zu kept skins will be freed as the game always did, and nothing is kept "
                        "until %u s into the match\n",
            why, kept, kKeepAfterLoadMs / 1000);
    }
}

// Decides when kept skins may be let go: after a map, or when every texture was
// reloaded.
void UpdateKeepSkins()
{
    if (!s_keepInstalled)
    {
        return;
    }

    // the game reloaded every texture (alt-tab out of full screen, a video
    // setting): let go the same way as at a map change
    static long s_reloadsSeen;
    const long reloads = ClientStickers::GraphicsReloads();
    if (reloads != s_reloadsSeen)
    {
        s_reloadsSeen = reloads;
        LetGoKept("the game reloaded its textures");
    }

    static DWORD s_checkedAt = 0;
    static DWORD s_reportedAt = 0;
    static bool s_lowMemory = false;
    DWORD now = GetTickCount();
    if (s_checkedAt && now - s_checkedAt < 250)
    {
        return;
    }
    s_checkedAt = now;

    MEMORYSTATUSEX status = {};
    status.dwLength = sizeof(status);
    if (GlobalMemoryStatusEx(&status) && status.ullTotalVirtual != 0)
    {
        unsigned freeMb = static_cast<unsigned>(status.ullAvailVirtual >> 20);
        if (!s_lowMemory && freeMb < kKeepStopMb)
        {
            s_lowMemory = true;
            Platform::Print("skin reuse: paused, the game has %u MB of its memory left; skins nobody holds are freed again\n",
                freeMb);
        }
        else if (s_lowMemory && freeMb > kKeepResumeMb)
        {
            s_lowMemory = false;
            Platform::Print("skin reuse: on again, %u MB free\n", freeMb);
        }
    }

    const GCConfig &config = GetConfig();
    InterlockedExchange(&s_keepCap, config.SkinsReuseKeep());
    InterlockedExchange(&s_keepBudgetKb, config.SkinsReuseMb() * 1024);
    bool inMatch = InMatch();
    if (s_mapChanging)
    {
        // nothing is kept until the new map has been in for a few seconds
        static DWORD s_inMapSince = 0;
        if (!inMatch)
        {
            s_inMapSince = 0;
        }
        else if (!s_inMapSince)
        {
            s_inMapSince = now;
        }
        else if (now - s_inMapSince >= kKeepAfterLoadMs)
        {
            s_inMapSince = 0;
            InterlockedExchange(&s_mapChanging, 0);
            Platform::Print("skin reuse: the new map has been in for %u s, skins are kept again (%ld let go at the "
                            "map change)\n",
                kKeepAfterLoadMs / 1000, InterlockedExchange(&s_skinsLetGoMap, 0));
        }
    }
    InterlockedExchange(&s_keepAllowed, (inMatch && !s_lowMemory && !s_mapChanging) ? 1 : 0);

    if (!s_reportedAt)
    {
        s_reportedAt = now;
    }
    if (now - s_reportedAt >= 5 * 60 * 1000)
    {
        s_reportedAt = now;
        LONG reused = InterlockedExchange(&s_skinsReused, 0);
        LONG room = InterlockedExchange(&s_skinsLetGoRoom, 0);
        LONG other = InterlockedExchange(&s_skinsLetGoOther, 0);
        EnterCriticalSection(&s_keepLock);
        size_t kept = s_keptCount;
        unsigned keptMb = s_keptKb / 1024;
        LeaveCriticalSection(&s_keepLock);
        if (reused || room || other || kept)
        {
            Platform::Print("skin reuse: %zu finished skins kept now (about %u MB); in the last 5 minutes %ld were used "
                            "again instead of painted again, %ld let go to stay under the limit, %ld let go at the menu, "
                            "loading or low memory\n",
                kept, keptMb, reused, room, other);
        }
    }
}

void Install(HMODULE module)
{
    if (!ResolveRanges(module))
    {
        Platform::Print("composite fix: materialsystem.dll headers unreadable, skipped\n");
        return;
    }

    if (uint8_t *match = InstallGuard())
    {
        InstallRetryGuards(match);
    }

    InstallGiveUpReport();
    InstallKeepSkins();
}

} // namespace

namespace CompositeFix
{

bool KeptSkinsNow(unsigned &count, unsigned &mb)
{
    if (!s_keepReady)
    {
        return false;
    }
    count = static_cast<unsigned>(s_keptCount);
    mb = s_keptKb / 1024;
    return true;
}

void OnLevelShutdown()
{
    LetGoKept("a map is ending or loading");
}

// Called every tick: puts the skin fixes in once the DLL is loaded.
void Update()
{
    static bool s_done = false;
    if (s_done)
    {
        UpdateKeepSkins();
        return;
    }

    HMODULE module = GetModuleHandleA("materialsystem.dll");
    if (!module)
    {
        // dedicated servers never load it; keep looking on the client
        return;
    }

    s_done = true;
    Install(module);
    if (const char *line = PatchJumpCheck::PartDone(module))
    {
        Platform::Print("%s", line);
    }
}

} // namespace CompositeFix

#else // not the Windows x86 client build

namespace CompositeFix
{

void Update()
{
}

void OnLevelShutdown()
{
}

bool KeptSkinsNow(unsigned &, unsigned &)
{
    return false;
}

} // namespace CompositeFix

#endif
