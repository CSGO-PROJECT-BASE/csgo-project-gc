#include "stdafx.h"
#include "client_fast_cores.h"
#include "config.h"
#include "platform.h"

// See client_fast_cores.h (2 Dec 2026).

#if defined(_WIN32) && !defined(_WIN64) && defined(_MSC_VER)

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <vector>
#include <windows.h>

namespace ClientFastCores
{

namespace
{

constexpr DWORD kWaitMs = 5000; // after the first call: the game's own threads are all made by then

using GetSystemCpuSetInformationFn = BOOL(WINAPI *)(PSYSTEM_CPU_SET_INFORMATION, ULONG, PULONG, HANDLE, ULONG);
using SetThreadSelectedCpuSetsFn = BOOL(WINAPI *)(HANDLE, const ULONG *, ULONG);

DWORD s_firstCall;
bool s_done;

// What was chosen, so the benchmark can switch it off and on again with
// "setinfo cs_fast_cores 0" and "1" (3 Dec 2026, test only; nobody else sets it).
std::vector<ULONG> s_chosen;
SetThreadSelectedCpuSetsFn s_select;
bool s_on = true;
DWORD s_lastPoll;
void *s_cvars;

struct Core
{
    ULONG id;           // the CPU set id
    WORD group;
    BYTE logical;       // logical processor number in its group
    BYTE efficiency;    // higher is faster (Intel's fast cores)
    BYTE cacheIndex;    // which last-level cache it shares
    DWORD cacheKb = 0;  // that cache's size
};

// The size of the last-level (L3) cache each logical processor sits behind,
// keyed by (group << 8) | processor.
std::map<uint32_t, DWORD> CacheSizes()
{
    std::map<uint32_t, DWORD> sizes;
    DWORD length = 0;
    GetLogicalProcessorInformationEx(RelationCache, nullptr, &length);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || length == 0)
    {
        return sizes;
    }
    std::vector<uint8_t> buffer(length);
    auto *first = reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buffer.data());
    if (!GetLogicalProcessorInformationEx(RelationCache, first, &length))
    {
        return sizes;
    }
    for (DWORD at = 0; at + sizeof(DWORD) * 2 <= length;)
    {
        auto *entry = reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buffer.data() + at);
        if (entry->Size == 0)
        {
            break;
        }
        if (entry->Relationship == RelationCache && entry->Cache.Level == 3 && entry->Cache.Type != CacheInstruction)
        {
            const KAFFINITY mask = entry->Cache.GroupMask.Mask;
            for (unsigned bit = 0; bit < sizeof(KAFFINITY) * 8; bit++)
            {
                if (mask & (static_cast<KAFFINITY>(1) << bit))
                {
                    sizes[(static_cast<uint32_t>(entry->Cache.GroupMask.Group) << 8) | bit] = entry->Cache.CacheSize / 1024;
                }
            }
        }
        at += entry->Size;
    }
    return sizes;
}

// Moves the game's main thread to the processor's fast cores, unless the player
// set the cores themselves.
void Apply()
{
    if (!GetConfig().FastCores())
    {
        Platform::Print("fast cores: off (\"fast_cores\" \"0\")\n");
        return;
    }
    HMODULE kernel = GetModuleHandleA("kernel32.dll");
    auto getSets = kernel ? reinterpret_cast<GetSystemCpuSetInformationFn>(
                                reinterpret_cast<void *>(GetProcAddress(kernel, "GetSystemCpuSetInformation")))
                          : nullptr;
    auto selectSets = kernel ? reinterpret_cast<SetThreadSelectedCpuSetsFn>(
                                   reinterpret_cast<void *>(GetProcAddress(kernel, "SetThreadSelectedCpuSets")))
                             : nullptr;
    if (!getSets || !selectSets)
    {
        Platform::Print("fast cores: this Windows has no CPU sets, nothing changed\n");
        return;
    }

    // A player who set the game's affinity themselves keeps it.
    DWORD_PTR processMask = 0, systemMask = 0;
    if (GetProcessAffinityMask(GetCurrentProcess(), &processMask, &systemMask) && processMask != systemMask)
    {
        Platform::Print("fast cores: the game's affinity was set by hand, nothing changed\n");
        return;
    }

    ULONG length = 0;
    getSets(nullptr, 0, &length, GetCurrentProcess(), 0);
    if (length == 0)
    {
        return;
    }
    std::vector<uint8_t> buffer(length);
    if (!getSets(reinterpret_cast<PSYSTEM_CPU_SET_INFORMATION>(buffer.data()), length, &length, GetCurrentProcess(), 0))
    {
        return;
    }
    const std::map<uint32_t, DWORD> cacheSizes = CacheSizes();
    std::vector<Core> cores;
    for (ULONG at = 0; at + sizeof(DWORD) * 2 <= length;)
    {
        auto *entry = reinterpret_cast<PSYSTEM_CPU_SET_INFORMATION>(buffer.data() + at);
        if (entry->Size == 0)
        {
            break;
        }
        // Parked cores are kept: a fast core Windows has parked for a moment is still a fast core.
        if (entry->Type == CpuSetInformation && !entry->CpuSet.Allocated)
        {
            Core core;
            core.id = entry->CpuSet.Id;
            core.group = entry->CpuSet.Group;
            core.logical = entry->CpuSet.LogicalProcessorIndex;
            core.efficiency = entry->CpuSet.EfficiencyClass;
            core.cacheIndex = entry->CpuSet.LastLevelCacheIndex;
            const auto found = cacheSizes.find((static_cast<uint32_t>(core.group) << 8) | core.logical);
            core.cacheKb = found != cacheSizes.end() ? found->second : 0;
            cores.push_back(core);
        }
        at += entry->Size;
    }
    if (cores.size() < 2)
    {
        return;
    }

    // The fastest cores: the highest efficiency class, then of those the
    // biggest last-level cache.
    BYTE bestEfficiency = 0;
    for (const Core &core : cores)
    {
        bestEfficiency = (std::max)(bestEfficiency, core.efficiency);
    }
    DWORD bestCache = 0;
    for (const Core &core : cores)
    {
        if (core.efficiency == bestEfficiency)
        {
            bestCache = (std::max)(bestCache, core.cacheKb);
        }
    }
    std::vector<ULONG> chosen;
    for (const Core &core : cores)
    {
        if (core.efficiency == bestEfficiency && core.cacheKb == bestCache)
        {
            chosen.push_back(core.id);
        }
    }
    const bool hybrid = std::any_of(cores.begin(), cores.end(), [&](const Core &c) { return c.efficiency != bestEfficiency; });
    const bool splitCache = std::any_of(cores.begin(), cores.end(),
        [&](const Core &c) { return c.efficiency == bestEfficiency && c.cacheKb != bestCache; });
    if (chosen.empty() || chosen.size() == cores.size())
    {
        Platform::Print("fast cores: all %u logical processors are alike, nothing changed\n", static_cast<unsigned>(cores.size()));
        return;
    }
    // Never squeeze the main thread onto too few: at least two logical processors.
    if (chosen.size() < 2)
    {
        Platform::Print("fast cores: only %u fast logical processor, nothing changed\n", static_cast<unsigned>(chosen.size()));
        return;
    }
    if (!selectSets(GetCurrentThread(), chosen.data(), static_cast<ULONG>(chosen.size())))
    {
        Platform::Print("fast cores: Windows refused the CPU sets (error %lu), nothing changed\n", GetLastError());
        return;
    }
    s_chosen = chosen;
    s_select = selectSets;
    Platform::Print("fast cores: the main thread prefers %u of %u logical processors (%s%s%s)\n",
        static_cast<unsigned>(chosen.size()), static_cast<unsigned>(cores.size()), hybrid ? "the fast cores" : "",
        hybrid && splitCache ? ", " : "", splitCache ? "the half with the bigger cache" : "");
}

// The first character of a cvar's text, or 0 (the 32-bit CS:GO ConVar: name
// at 12, m_pParent at 28, the parent's text at 36).
char CvarFirstChar(const char *name)
{
    if (!s_cvars)
    {
        HMODULE vstdlib = GetModuleHandleA("vstdlib.dll");
        using CreateInterfaceFn = void *(*)(const char *, int *);
        auto factory = vstdlib ? reinterpret_cast<CreateInterfaceFn>(reinterpret_cast<void *>(GetProcAddress(vstdlib, "CreateInterface")))
                               : nullptr;
        s_cvars = factory ? factory("VEngineCvar007", nullptr) : nullptr;
        if (!s_cvars)
        {
            return 0;
        }
    }
    using FindVarFn = void *(__thiscall *)(void *, const char *);
    FindVarFn findVar = *reinterpret_cast<FindVarFn *>(*reinterpret_cast<uint8_t **>(s_cvars) + 16 * 4);
    uint8_t *var = static_cast<uint8_t *>(findVar(s_cvars, name));
    if (!var)
    {
        return 0;
    }
    __try
    {
        const char *actual = *reinterpret_cast<const char *const *>(var + 12);
        if (!actual || strcmp(actual, name) != 0)
        {
            return 0;
        }
        const uint8_t *parent = *reinterpret_cast<const uint8_t *const *>(var + 28);
        const char *text = parent ? *reinterpret_cast<const char *const *>(parent + 36) : nullptr;
        return text ? text[0] : 0;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return 0;
    }
}

// Watches the console switch cs_fast_cores, so it can be turned off and on while
// playing.
void PollSwitch()
{
    const DWORD now = GetTickCount();
    if (now - s_lastPoll < 200)
    {
        return;
    }
    s_lastPoll = now;
    const bool want = CvarFirstChar("cs_fast_cores") != '0';
    if (want == s_on)
    {
        return;
    }
    s_on = want;
    if (want)
    {
        s_select(GetCurrentThread(), s_chosen.data(), static_cast<ULONG>(s_chosen.size()));
    }
    else
    {
        s_select(GetCurrentThread(), nullptr, 0); // no preference: any processor, as Windows likes
    }
    Platform::Print("fast cores: switched %s (cs_fast_cores)\n", want ? "on" : "off");
}

} // namespace

// Called every tick: reads the switch and applies it again when needed.
void Update()
{
    if (s_done)
    {
        if (s_select)
        {
            PollSwitch();
        }
        return;
    }
    const DWORD now = GetTickCount();
    if (s_firstCall == 0)
    {
        s_firstCall = now ? now : 1;
        return;
    }
    if (now - s_firstCall < kWaitMs)
    {
        return;
    }
    s_done = true;
    Apply();
}

} // namespace ClientFastCores

#else

namespace ClientFastCores
{
void Update()
{
}
} // namespace ClientFastCores

#endif
