#include "stdafx.h"
#include "client_playerid.h"
#include "config.h"
#include "platform.h"

// WHAT THE GAME DOES (client.dll, 2023 build; offsets from the image base)
//
// C_CSPlayer::ClientThink (fn 0x3E2560) ends its per-player work with
//
//     3E3CD5  83 FA 02           cmp  edx, 2          ; mp_forcecamera != 2
//     3E3CD8  74 17              je   skip
//     3E3CDA  8B CE              mov  ecx, esi        ; the player
//     3E3CDC  E8 xx xx xx xx     call UpdateIDTarget  ; fn 0x3E6660
//     3E3CE1  80 BF D5 9A 00 00 00  cmp byte [edi+9AD5h], 0
//     3E3CE8  75 07              jne  ...
//     3E3CEA  8B CE              mov  ecx, esi
//
// UpdateIDTarget is a plain __thiscall with no stack arguments: it ends in a
// single bare `ret` (at 0x3E72FB), and the caller reads nothing it returns.
// That call is the only one to it in client.dll.
//
// The redirected call lands in Hk_UpdateIDTargetThunk with the player in ecx
// and the caller's return address on top of the stack. The thunk asks
// ShouldRun whether this interval has passed; if so it jumps to the original
// with ecx and the stack exactly as the game left them, so the original
// returns straight to ClientThink. If not, it returns at once. Either way
// esp is unchanged, as a no-argument thiscall requires.

#if defined(_WIN32) && !defined(_WIN64) && defined(_MSC_VER)

#include <chrono>
#include <cstring>
#include <windows.h>

namespace ClientPlayerId
{

namespace
{

void *s_original;  // UpdateIDTarget, untouched
bool s_installed;
bool s_givenUp;
std::chrono::steady_clock::time_point s_nextTry;

// The throttle, read once at install from config.txt.
int64_t s_intervalTicks;  // steady_clock ticks between runs; 0 = every call
void *s_lastPlayer;
std::chrono::steady_clock::time_point s_lastRun;

// For the occasional log line (cheap counters, game thread only).
uint32_t s_calls;
uint32_t s_ran;
std::chrono::steady_clock::time_point s_nextReport;

// The bytes around the call in ClientThink (see above), the call's target
// left out. Must match exactly once in client.dll's code.
const uint8_t kSiteBefore[] = { 0x83, 0xFA, 0x02, 0x74, 0x17, 0x8B, 0xCE, 0xE8 };
const uint8_t kSiteAfter[] = { 0x80, 0xBF, 0xD5, 0x9A, 0x00, 0x00, 0x00, 0x75, 0x07, 0x8B, 0xCE };

// UpdateIDTarget's first 32 bytes: push ebx / mov ebx,esp / sub esp,8 /
// and esp,-8 / add esp,4 / push ebp / mov ebp,[ebx+4] / mov [esp+4],ebp /
// mov ebp,esp / sub esp,130h / push esi / push edi / mov edi,ecx. Checked
// before anything is changed, so a different build is left alone.
const uint8_t kTargetStart[] = {
    0x53, 0x8B, 0xDC, 0x83, 0xEC, 0x08, 0x83, 0xE4, 0xF8, 0x83, 0xC4, 0x04, 0x55, 0x8B, 0x6B, 0x04,
    0x89, 0x6C, 0x24, 0x04, 0x8B, 0xEC, 0x81, 0xEC, 0x30, 0x01, 0x00, 0x00, 0x56, 0x57, 0x8B, 0xF9,
};

// Game thread only (ClientThink runs there), so no locking.
bool __cdecl ShouldRun(void *player)
{
    s_calls++;
    const auto now = std::chrono::steady_clock::now();

    bool run = true;
    if (s_intervalTicks > 0 && player == s_lastPlayer)
    {
        run = (now - s_lastRun).count() >= s_intervalTicks;
    }
    if (run)
    {
        s_ran++;
        s_lastRun = now;
        s_lastPlayer = player;
    }

    if (now >= s_nextReport)
    {
        if (s_calls)
        {
            Platform::Print("player id: ran %u of %u calls in the last 5 minutes\n", s_ran, s_calls);
        }
        s_calls = 0;
        s_ran = 0;
        s_nextReport = now + std::chrono::minutes{ 5 };
    }
    return run;
}

// Reached from the thunk through pointers, as the other thunks in this DLL
// reach theirs: inline assembly then needs no C++ names.
void *s_shouldRun = reinterpret_cast<void *>(&ShouldRun);

__declspec(naked) void Hk_UpdateIDTargetThunk()
{
    __asm
    {
        push ecx                    // keep the player for the original
        push ecx                    // ShouldRun(player)
        call dword ptr [s_shouldRun]
        add esp, 4
        pop ecx
        test al, al
        jz skip
        jmp dword ptr [s_original]  // ecx and the return address as the game left them
    skip:
        ret
    }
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

// Finds the place that shows a player's name under the crosshair and fixes it.
void Install()
{
    HMODULE client = GetModuleHandleA("client.dll");
    if (!client)
    {
        return; // not loaded yet
    }
    s_givenUp = true; // one attempt once the module is there; a failure is logged, not retried

    const int hz = GetConfig().PlayerIdHz();
    if (hz <= 0)
    {
        Platform::Print("player id: throttle off (\"playerid_hz\" \"0\"); the game runs it every frame\n");
        return;
    }

    uint8_t *begin = nullptr, *end = nullptr;
    if (!CodeRange(client, begin, end))
    {
        Platform::Print("player id: client.dll has no readable code section; left as it is\n");
        return;
    }

    // The call site, exactly once.
    constexpr size_t siteLength = sizeof(kSiteBefore) + 4 + sizeof(kSiteAfter);
    uint8_t *site = nullptr;
    for (uint8_t *at = begin; at + siteLength <= end; at++)
    {
        if (*at != kSiteBefore[0] || memcmp(at, kSiteBefore, sizeof(kSiteBefore)) != 0 ||
            memcmp(at + sizeof(kSiteBefore) + 4, kSiteAfter, sizeof(kSiteAfter)) != 0)
        {
            continue;
        }
        if (site)
        {
            Platform::Print("player id: the call in ClientThink was found twice; left as it is\n");
            return;
        }
        site = at;
    }
    if (!site)
    {
        Platform::Print("player id: the call in ClientThink was not found (a different client.dll?); left as it is\n");
        return;
    }

    uint8_t *call = site + sizeof(kSiteBefore) - 1; // the E8
    int32_t relative;
    memcpy(&relative, call + 1, sizeof(relative));
    uint8_t *target = call + 5 + relative;
    if (target < begin || target + sizeof(kTargetStart) > end ||
        memcmp(target, kTargetStart, sizeof(kTargetStart)) != 0)
    {
        Platform::Print("player id: the call in ClientThink does not lead to UpdateIDTarget as expected; left as it is\n");
        return;
    }

    s_intervalTicks = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
        std::chrono::nanoseconds{ 1000000000LL / hz }).count();
    s_original = target;
    s_nextReport = std::chrono::steady_clock::now() + std::chrono::minutes{ 5 };
    if (!RedirectCall(call, reinterpret_cast<const void *>(&Hk_UpdateIDTargetThunk)))
    {
        Platform::Print("player id: could not change the call; left as it is\n");
        return;
    }
    s_installed = true;
    Platform::Print("player id: UpdateIDTarget now runs at most %d times a second\n", hz);
}

} // namespace

void Update()
{
    if (s_installed || s_givenUp)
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

} // namespace ClientPlayerId

#else

namespace ClientPlayerId
{
void Update()
{
}
} // namespace ClientPlayerId

#endif
