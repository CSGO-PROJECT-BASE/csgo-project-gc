#include "stdafx.h"
#include "client_stats_look.h"
#include "platform.h"

// HOW IT WORKS
//
// THE BODY PICTURE. For each body part the game works out a colour from how
// much of the player's hits landed there (t, from 0 to 1):
//
//     v     = 60 + 195 * t
//     red   = (1 - t) * v
//     green = v                      <- written with "mov [ebp-3], al"
//     blue  = v/10 + (1 - t) * (v - v/10)   <- written with "mov [ebp-2], al"
//
// which runs from grey to bright green. Writing the last two the other way
// round gives grey to bright blue.
//
// THE WEAPON GRAPH. The game divides each weapon's kills-per-death by a fixed
// number ("max-weapon-kd", 2.0) and draws the result, cut off at the edge.
// Just after it has fetched that number it runs
//
//     mov eax, [ebx+20h] / lea esi, [ebx+20h]
//
// Those six bytes become a call to a small function in csgc.dll, which
// asks BestScore() for the best kills-per-death among the weapons about to
// be drawn, leaves that in place of the fixed number, and then does the two
// instructions it replaced.
//
// SAFETY. Both places are found by the exact bytes around them, and each
// must be found exactly once; otherwise that change is left out and the log
// says so. Nothing else in the game is touched.

#if defined(_WIN32) && !defined(_WIN64)

#include <chrono>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <windows.h>

#if defined(_MSC_VER) && defined(_M_IX86)
#define CS_STATS_LOOK_STUBS 1

extern "C" float __cdecl ClientStatsLook_BestScore(const uint8_t *graph);

// Body picture, first place. The game ran
//     mov [ebp-3],al   (green)  /  mov [ebp-4],cl   (red)
// and this stores the same value as blue instead.
__declspec(naked) void ClientStatsLook_BodyFirstStub()
{
    __asm
    {
        mov  byte ptr [ebp-2], al
        mov  byte ptr [ebp-4], cl
        ret
    }
}

// Body picture, second place. The game ran
//     cvttss2si eax,xmm4  /  mov [ebp-2],al   (blue)
// and this stores that value as green instead.
__declspec(naked) void ClientStatsLook_BodySecondStub()
{
    __asm
    {
        cvttss2si eax, xmm4
        mov  byte ptr [ebp-3], al
        ret
    }
}

// Weapon graph: leaves the best kills-per-death in xmm0 in place of the
// game's fixed number, then does the two instructions the call replaced.
__declspec(naked) void ClientStatsLook_GraphScaleStub()
{
    __asm
    {
        push ecx
        push edx
        push ebx
        call ClientStatsLook_BestScore
        add  esp, 4
        sub  esp, 4
        fstp dword ptr [esp]
        movss xmm0, dword ptr [esp]
        add  esp, 4
        pop  edx
        pop  ecx
        mov  eax, dword ptr [ebx+20h]
        lea  esi, [ebx+20h]
        ret
    }
}

// Weapon graph dots: stores the best kills-per-death where the game was
// about to store its fixed number. The graph object is at [esp+24h] in the
// game's code, which is [esp+34h] here (return address and three pushes).
__declspec(naked) void ClientStatsLook_GraphDotsStub()
{
    __asm
    {
        push eax
        push ecx
        push edx
        push dword ptr [esp+34h]
        call ClientStatsLook_BestScore
        add  esp, 4
        fstp dword ptr [esp+28h]
        pop  edx
        pop  ecx
        pop  eax
        ret
    }
}
#endif

namespace
{

using Clock = std::chrono::steady_clock;

bool Readable(const void *address, size_t size)
{
    MEMORY_BASIC_INFORMATION info;
    if (!address || !VirtualQuery(address, &info, sizeof(info)))
    {
        return false;
    }
    if (info.State != MEM_COMMIT || !info.Protect || (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
    {
        return false;
    }
    const uintptr_t end = reinterpret_cast<uintptr_t>(info.BaseAddress) + info.RegionSize;
    return reinterpret_cast<uintptr_t>(address) + size <= end;
}

// Finds where the code part of a loaded DLL starts and ends.
bool CodeRange(HMODULE module, uint8_t *&begin, uint8_t *&end)
{
    uint8_t *base = reinterpret_cast<uint8_t *>(module);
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
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++, section++)
    {
        if (!memcmp(section->Name, ".text", 5))
        {
            begin = base + section->VirtualAddress;
            end = begin + section->Misc.VirtualSize;
            return true;
        }
    }
    return false;
}

// Finds a run of bytes that must appear exactly once. -1 in the pattern
// stands for "any byte".
uint8_t *FindOnce(uint8_t *begin, uint8_t *end, const int *pattern, size_t length)
{
    uint8_t *found = nullptr;
    for (uint8_t *at = begin; at + length <= end; at++)
    {
        size_t i = 0;
        while (i < length && (pattern[i] < 0 || at[i] == static_cast<uint8_t>(pattern[i])))
        {
            i++;
        }
        if (i == length)
        {
            if (found)
            {
                return nullptr;
            }
            found = at;
        }
    }
    return found;
}

bool Write(uint8_t *address, const uint8_t *bytes, size_t length)
{
    DWORD oldProtect;
    if (!VirtualProtect(address, length, PAGE_EXECUTE_READWRITE, &oldProtect))
    {
        return false;
    }
    memcpy(address, bytes, length);
    VirtualProtect(address, length, oldProtect, &oldProtect);
    FlushInstructionCache(GetCurrentProcess(), address, length);
    return true;
}

#ifdef CS_STATS_LOOK_STUBS
// Writes "call stub" over `length` bytes at `site` (five for the call, the
// rest filled with "do nothing" bytes).
bool WriteCall(uint8_t *site, void (*stub)(), size_t length)
{
    uint8_t bytes[8] = { 0xE8, 0, 0, 0, 0, 0x90, 0x90, 0x90 };
    if (length < 5 || length > sizeof(bytes))
    {
        return false;
    }
    const int32_t relative = static_cast<int32_t>(reinterpret_cast<uint8_t *>(stub) - (site + 5));
    memcpy(bytes + 1, &relative, sizeof(relative));
    return Write(site, bytes, length);
}
#endif

// --- the body picture ------------------------------------------------------------

void BlueBodyPicture(uint8_t *begin, uint8_t *end)
{
    // mov [ebp-3],al / mov [ebp-4],cl / mov ecx,[...] / push 0 / push 1 /
    // mulss xmm4,xmm2 / push offset "Other textures" / push [ebx+8] /
    // addss xmm4,xmm0 / cvttss2si eax,xmm4 / mov [ebp-2],al
    static const int pattern[] = { 0x88, 0x45, 0xFD, 0x88, 0x4D, 0xFC, 0x8B, 0x0D, -1, -1, -1, -1, 0x6A, 0x00,
        0x6A, 0x01, 0xF3, 0x0F, 0x59, 0xE2, 0x68, -1, -1, -1, -1, 0xFF, 0x73, 0x08, 0xF3, 0x0F, 0x58, 0xE0,
        0xF3, 0x0F, 0x2C, 0xC4, 0x88, 0x45, 0xFE };
    const size_t length = sizeof(pattern) / sizeof(pattern[0]);

    uint8_t *at = FindOnce(begin, end, pattern, length);
    if (!at)
    {
        Platform::Print("stats look: the body picture's colour code was not found, it stays green\n");
        return;
    }

#ifdef CS_STATS_LOOK_STUBS
    // Green goes where blue went, and blue where green went. The first six
    // bytes (two stores) and the last seven (a convert and a store) each
    // become a call into csgc.dll that does the same work with the other
    // colour. Checked against client.dll: nothing in the game jumps into
    // the middle of either place.
    if (WriteCall(at, &ClientStatsLook_BodyFirstStub, 6)
        && WriteCall(at + length - 7, &ClientStatsLook_BodySecondStub, 7))
    {
        Platform::Print("stats look: the body picture is blue\n");
    }
#else
    Platform::Print("stats look: not built with MSVC, the body picture stays green\n");
#endif
}

// --- the weapon graph ------------------------------------------------------------

// The best kills-per-death among the weapons the graph is about to draw.
// `graph` is the game's weapon graph object: which weapon group is chosen is
// at +30h, and each group keeps its weapons' figures as a list of floats
// (the list at +98h, how many at +A4h, 14h bytes a group).
float __cdecl BestScore(const uint8_t *graph)
{
    const float fallback = 2.0f; // what the game used
    if (!Readable(graph, 0x34))
    {
        return fallback;
    }

    int group;
    memcpy(&group, graph + 0x30, sizeof(group));
    if (group < 0 || group > 16)
    {
        return fallback;
    }

    const uint8_t *entry = graph + group * 0x14;
    if (!Readable(entry + 0x98, 0x10))
    {
        return fallback;
    }
    const float *scores;
    int count;
    memcpy(&scores, entry + 0x98, sizeof(scores));
    memcpy(&count, entry + 0xA4, sizeof(count));
    if (count <= 0 || count > 64 || !Readable(scores, static_cast<size_t>(count) * sizeof(float)))
    {
        return fallback;
    }

    float best = 0.0f;
    for (int i = 0; i < count; i++)
    {
        if (scores[i] > best && scores[i] < 100000.0f)
        {
            best = scores[i];
        }
    }
    // Nothing above zero: keep the game's number so nothing is divided by 0.
    return best > 0.01f ? best : fallback;
}

void ScaleWeaponGraph(uint8_t *begin, uint8_t *end)
{
    // cvtsd2ss xmm0,xmm0 / jmp +8 / movss xmm0,[fixed 2.0] /
    // mov eax,[ebx+20h] / lea esi,[ebx+20h] / movss [ebp-8],xmm0
    static const int pattern[] = { 0xF2, 0x0F, 0x5A, 0xC0, 0xEB, 0x08, 0xF3, 0x0F, 0x10, 0x05, -1, -1, -1, -1,
        0x8B, 0x43, 0x20, 0x8D, 0x73, 0x20, 0xF3, 0x0F, 0x11, 0x45, 0xF8 };
    uint8_t *at = FindOnce(begin, end, pattern, sizeof(pattern) / sizeof(pattern[0]));
    if (!at)
    {
        Platform::Print("stats look: the weapon graph's scale was not found, it stays as it was\n");
        return;
    }
    uint8_t *site = at + 14; // the two instructions being replaced (6 bytes)

#ifdef CS_STATS_LOOK_STUBS
    // call ClientStatsLook_GraphScaleStub / nop, over the six bytes
    if (WriteCall(site, &ClientStatsLook_GraphScaleStub, 6))
    {
        Platform::Print("stats look: the weapon graph is scaled to the best weapon\n");
    }
#else
    (void)site;
    Platform::Print("stats look: not built with MSVC, the weapon graph stays as it was\n");
#endif
}

// The dots on the weapon graph are placed by a second piece of the game's
// code, which fetches the same fixed number for itself. It stores it with
//
//     movss [esp+18h], xmm0
//
// and those six bytes become a call to a piece of code made here that stores
// the best kills-per-death there instead, so the dots sit on the corners of
// the shape. The graph object is at [esp+24h] at that point.
void ScaleWeaponGraphDots(uint8_t *begin, uint8_t *end)
{
    // cvtsd2ss xmm0,xmm0 / jmp +8 / movss xmm0,[fixed 2.0] / mov ecx,[esp+14h] /
    // push 0 / push offset "spokeidx" / movss [esp+18h],xmm0
    static const int pattern[] = { 0xF2, 0x0F, 0x5A, 0xC0, 0xEB, 0x08, 0xF3, 0x0F, 0x10, 0x05, -1, -1, -1, -1,
        0x8B, 0x4C, 0x24, 0x14, 0x6A, 0x00, 0x68, -1, -1, -1, -1, 0xF3, 0x0F, 0x11, 0x44, 0x24, 0x18 };
    uint8_t *at = FindOnce(begin, end, pattern, sizeof(pattern) / sizeof(pattern[0]));
    if (!at)
    {
        Platform::Print("stats look: the weapon graph's dots were not found, they stay as they were\n");
        return;
    }
    uint8_t *site = at + 25; // movss [esp+18h],xmm0 (6 bytes)

#ifdef CS_STATS_LOOK_STUBS
    // call ClientStatsLook_GraphDotsStub / nop, over the six bytes
    if (WriteCall(site, &ClientStatsLook_GraphDotsStub, 6))
    {
        Platform::Print("stats look: the weapon graph's dots are scaled to the best weapon\n");
    }
#else
    (void)site;
    Platform::Print("stats look: not built with MSVC, the weapon graph's dots stay as they were\n");
#endif
}

} // namespace

#ifdef CS_STATS_LOOK_STUBS
extern "C" float __cdecl ClientStatsLook_BestScore(const uint8_t *graph)
{
    return BestScore(graph);
}
#endif

namespace ClientStatsLook
{

// Called every tick: sets up the look of the stats screen once the game's DLL is
// loaded.
void Update()
{
    static bool s_done;
    if (s_done)
    {
        return;
    }

    // not every frame: GetModuleHandle takes the loader lock
    static Clock::time_point nextAttempt;
    const auto now = Clock::now();
    if (now < nextAttempt)
    {
        return;
    }
    nextAttempt = now + std::chrono::milliseconds{ 500 };

    HMODULE client = GetModuleHandleA("client.dll");
    if (!client)
    {
        return; // a dedicated server never loads client.dll
    }

    s_done = true;

    uint8_t *begin = nullptr, *end = nullptr;
    if (!CodeRange(client, begin, end))
    {
        Platform::Print("stats look: client.dll could not be read, nothing changed\n");
        return;
    }

    BlueBodyPicture(begin, end);
    ScaleWeaponGraph(begin, end);
    ScaleWeaponGraphDots(begin, end);
}

} // namespace ClientStatsLook

#else // not the 32-bit Windows game

namespace ClientStatsLook
{

void Update()
{
}

} // namespace ClientStatsLook

#endif
