#include "stdafx.h"
#include "client_clean_exit.h"
#include "clean_exit_rules.h"
#include "client_quit_timer.h" // the wait for the last file writes (29 Dec 2026)
#include "config.h"
#include "platform.h"

// See client_clean_exit.h.
//
// The 2023 build, checked 21 Dec 2026 (image bases 0x10000000):
//
// materialsystem.dll (sha256 011e6fb57fa1...): VMaterialSystem080 is
// CMaterialSystem, its table 0x1009A80C; entry 4 is Shutdown, 0x10017DF0,
// the function on the crash stack (return address +0x17EC4). It starts:
//   56 8B F1 57 8B 8E 34 2E 00 00 85 C9 74 22 8B 01 6A FF FF 50 14
//
// engine.dll (sha256 bcca98731eab...): the host state, CHostState, at
// 0x105AA950 (current state, +0) and 0x105AA954 (next state, +4). Read from
// three places in the engine's code, all checked:
//   "quit" / "exit" (0x1022FD60): call; mov ecx,[next]; test al,al;
//       mov edx,6; cmovne ecx,edx; mov [next],ecx; ret
//   "_restart" (0x1022FD80): mov dword [next],7; ret
//   the frame's check (0x102318FA): mov ecx,[current]; cmp ecx,6; je; cmp ecx,7; je; mov eax,[next]
// Closing the window sets 6 the same way (0x101B0B4B and two more).
// After "_restart" the stock launcher (launcher.dll 0x10004A1A, return value 2)
// runs the whole engine again inside this process, so 7 must not end it.

#if defined(_WIN32) && !defined(_WIN64)

#include <windows.h>
#include <cstring>

namespace ClientCleanExit
{

namespace
{

constexpr int kShutdownSlot = 4;
constexpr uint32_t kQuitRva = 0x22FD60;
constexpr uint32_t kRestartRva = 0x22FD80;
constexpr uint32_t kFrameCheckRva = 0x2318FA;

const uint8_t kShutdownStart[] = { 0x56, 0x8B, 0xF1, 0x57, 0x8B, 0x8E, 0x34, 0x2E, 0x00, 0x00, 0x85, 0xC9, 0x74, 0x22,
    0x8B, 0x01, 0x6A, 0xFF, 0xFF, 0x50, 0x14 };

using CreateInterfaceFn = void *(__cdecl *)(const char *name, int *returnCode);
using ShutdownFn = void(__thiscall *)(void *self);

ShutdownFn s_og;
volatile const int *s_hostState;
volatile const int *s_hostNext;
volatile LONG s_gcOpen;
bool s_done;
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

bool InImage(HMODULE module, uintptr_t address, size_t size)
{
    const uint8_t *base = reinterpret_cast<const uint8_t *>(module);
    const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
    const uintptr_t begin = reinterpret_cast<uintptr_t>(base);
    return address >= begin && address + size <= begin + nt->OptionalHeader.SizeOfImage;
}

bool InCode(HMODULE module, const void *address)
{
    const uint8_t *base = reinterpret_cast<const uint8_t *>(module);
    const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
    const uint8_t *begin = base + nt->OptionalHeader.BaseOfCode;
    const uint8_t *end = begin + nt->OptionalHeader.SizeOfCode;
    const uint8_t *at = static_cast<const uint8_t *>(address);
    return at >= begin && at < end;
}

uint32_t Read32(const uint8_t *at)
{
    uint32_t value;
    memcpy(&value, at, 4);
    return value;
}

// The host state's two places, from the three bits of engine code above.
// False if any byte differs.
bool FindHostState(HMODULE engine)
{
    const uint8_t *base = reinterpret_cast<const uint8_t *>(engine);
    const uint8_t *quit = base + kQuitRva;
    const uint8_t *restart = base + kRestartRva;
    const uint8_t *frame = base + kFrameCheckRva;
    if (!Readable(quit, 28) || !Readable(restart, 11) || !Readable(frame, 21))
    {
        return false;
    }
    // quit: E8 ?? ?? ?? ?? 8B 0D [next] 84 C0 BA 06 00 00 00 0F 45 CA 89 0D [next] C3
    static const uint8_t quitMid[] = { 0x84, 0xC0, 0xBA, 0x06, 0x00, 0x00, 0x00, 0x0F, 0x45, 0xCA, 0x89, 0x0D };
    if (quit[0] != 0xE8 || quit[5] != 0x8B || quit[6] != 0x0D || memcmp(quit + 11, quitMid, sizeof(quitMid)) != 0
        || quit[27] != 0xC3)
    {
        return false;
    }
    const uint32_t next = Read32(quit + 7);
    if (Read32(quit + 23) != next)
    {
        return false;
    }
    // _restart: C7 05 [next] 07 00 00 00 C3
    if (restart[0] != 0xC7 || restart[1] != 0x05 || Read32(restart + 2) != next || Read32(restart + 6) != 7
        || restart[10] != 0xC3)
    {
        return false;
    }
    // frame: 8B 0D [current] 83 F9 06 74 ?? 83 F9 07 74 ?? A1 [next]
    if (frame[0] != 0x8B || frame[1] != 0x0D || frame[6] != 0x83 || frame[7] != 0xF9 || frame[8] != 0x06
        || frame[9] != 0x74 || frame[11] != 0x83 || frame[12] != 0xF9 || frame[13] != 0x07 || frame[14] != 0x74
        || frame[16] != 0xA1 || Read32(frame + 17) != next)
    {
        return false;
    }
    const uint32_t current = Read32(frame + 2);
    if (current + 4 != next || !InImage(engine, current, 8) || !Readable(reinterpret_cast<const void *>(current), 8))
    {
        return false;
    }
    s_hostState = reinterpret_cast<volatile const int *>(current);
    s_hostNext = reinterpret_cast<volatile const int *>(next);
    return true;
}

bool RelaunchUrlSet()
{
    HKEY key = nullptr;
    if (RegOpenKeyExA(HKEY_CURRENT_USER, "Software\\Valve\\Source", 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS)
    {
        return false;
    }
    DWORD type = 0;
    DWORD size = 0;
    const bool set = RegQueryValueExA(key, "Relaunch URL", nullptr, &type, nullptr, &size) == ERROR_SUCCESS && size > 1;
    RegCloseKey(key);
    return set;
}

bool MakeReslists()
{
    const char *line = GetCommandLineA();
    return line && strstr(line, "-makereslists") != nullptr;
}

CleanExit::Facts ReadFacts()
{
    CleanExit::Facts facts;
    facts.engineReadable = s_hostState && s_hostNext;
    if (facts.engineReadable)
    {
        facts.hostState = *s_hostState;
        facts.hostNextState = *s_hostNext;
    }
    facts.gcOpen = InterlockedCompareExchange(&s_gcOpen, 0, 0) != 0;
    facts.makeReslists = MakeReslists();
    facts.relaunchUrl = RelaunchUrlSet();
    return facts;
}

// Runs in place of the engine's shutdown call. Waits for config.cfg to be
// written, then ends the program.
void __fastcall Hk_Shutdown(void *self, void *)
{
    CleanExit::Facts facts = ReadFacts();
    facts.switchedOn = GetConfig().CleanExit();
    CleanExit::Answer answer = CleanExit::Decide(facts);
    // 29 Dec 2026: config.cfg may still be with the game's background writer.
    if (answer.choice == CleanExit::Choice::EndNow && !ClientQuitTimer::SavedBeforeCleanExit())
    {
        answer = { CleanExit::Choice::StockShutDown, "files are still being written" };
    }
    if (answer.choice == CleanExit::Choice::EndNow)
    {
        // gc_log.txt is flushed after every line (platform_windows.cpp).
        Platform::Print("clean exit: the game ends here, before the material system's shut down (host state %d, next %d): %s\n",
            facts.hostState, facts.hostNextState, answer.why);
        TerminateProcess(GetCurrentProcess(), 0);
    }
    Platform::Print("clean exit: the stock shut down goes on (host state %d, next %d): %s\n", facts.hostState,
        facts.hostNextState, answer.why);
    s_og(self);
}

// Finds the engine's shutdown call and points it at ours.
void Install()
{
    HMODULE materials = GetModuleHandleA("materialsystem.dll");
    HMODULE engine = GetModuleHandleA("engine.dll");
    if (!materials || !engine)
    {
        return;
    }
    s_done = true; // one go once both are there
    const char *why = nullptr;
    if (!FindHostState(engine))
    {
        why = "the engine's quit state (engine.dll bytes differ)";
    }
    auto factory = reinterpret_cast<CreateInterfaceFn>(reinterpret_cast<void *>(GetProcAddress(materials, "CreateInterface")));
    void *object = (!why && factory) ? factory("VMaterialSystem080", nullptr) : nullptr;
    void **table = object && Readable(object, 4) ? *reinterpret_cast<void ***>(object) : nullptr;
    if (!why && (!table || !Readable(table + kShutdownSlot, sizeof(void *))))
    {
        why = "the material system's table";
    }
    else if (!why && !InCode(materials, table[kShutdownSlot]))
    {
        why = "entry 4 (already pointing out of materialsystem.dll)";
    }
    else if (!why && (!Readable(table[kShutdownSlot], sizeof(kShutdownStart))
                         || memcmp(table[kShutdownSlot], kShutdownStart, sizeof(kShutdownStart)) != 0))
    {
        why = "Shutdown's first bytes";
    }
    DWORD old = 0;
    if (!why && !VirtualProtect(table + kShutdownSlot, sizeof(void *), PAGE_READWRITE, &old))
    {
        why = "the table could not be written";
    }
    if (why)
    {
        s_hostState = nullptr;
        s_hostNext = nullptr;
        Platform::Print("clean exit: not hooked, %s does not match this game; quitting uses the stock shut down, as before\n", why);
        return;
    }
    s_og = reinterpret_cast<ShutdownFn>(table[kShutdownSlot]);
    table[kShutdownSlot] = reinterpret_cast<void *>(&Hk_Shutdown);
    VirtualProtect(table + kShutdownSlot, sizeof(void *), old, &old);
    Platform::Print("clean exit: hooked (quitting ends the game once everything is saved, before the material system's shut down)\n");
}

} // namespace

void Update()
{
    if (s_done)
    {
        return;
    }
    // not every frame: GetModuleHandle takes the loader lock
    const DWORD now = GetTickCount();
    if (s_tries < 600 && now - s_lastTry >= 500)
    {
        s_lastTry = now;
        s_tries++;
        Install();
    }
}

bool QuittingToDesktop()
{
    CleanExit::Facts facts = ReadFacts();
    facts.switchedOn = true; // "clean_exit" is the other step's switch
    return CleanExit::Decide(facts).choice == CleanExit::Choice::EndNow;
}

void GcOpened()
{
    InterlockedExchange(&s_gcOpen, 1);
}

void GcClosed()
{
    InterlockedExchange(&s_gcOpen, 0);
}

} // namespace ClientCleanExit

#else

namespace ClientCleanExit
{
void Update()
{
}
bool QuittingToDesktop()
{
    return false;
}
void GcOpened()
{
}
void GcClosed()
{
}
} // namespace ClientCleanExit

#endif
