#include "stdafx.h"
#include "hotspot_sampler.h"
#include "platform.h"

// See hotspot_sampler.h (14 Nov 2026).

#if defined(_WIN32) && !defined(_WIN64) && defined(_MSC_VER)

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <windows.h>

namespace HotspotSampler
{

namespace
{

using Clock = std::chrono::steady_clock;

constexpr int kStartAfterMs = 250;      // only messages slower than this are sampled
constexpr int kGapMs = 5;               // between two samples
constexpr double kReportFromMs = 1000.0;
constexpr int kMaxReports = 3;
constexpr size_t kMaxSamples = 24000;   // two minutes at 5 ms
constexpr size_t kStackHits = 16;       // return addresses kept per sample
constexpr size_t kStackScanBytes = 64 * 1024;
constexpr size_t kTopPc = 25;
constexpr size_t kTopStack = 40;

struct Module
{
    const char *name;
    uintptr_t textBegin = 0;
    uintptr_t textEnd = 0;
};

// The modules a long SO-cache message can be in. csgc.dll is ours.
Module s_modules[] = {
    { "client.dll" }, { "engine.dll" }, { "tier0.dll" }, { "vstdlib.dll" }, { "materialsystem.dll" },
    { "panorama.dll" }, { "panoramauiclient.dll" }, { "localize.dll" }, { "filesystem_stdio.dll" },
    { "steamclient.dll" }, { "csgc.dll" }, { "ntdll.dll" }, { "KERNELBASE.dll" }, { "ucrtbase.dll" },
};
constexpr size_t kModuleCount = sizeof(s_modules) / sizeof(s_modules[0]);
bool s_haveClient;

// Fixed buffers: filled while the game's thread is stopped, read after.
uint32_t s_pc[kMaxSamples];
uint32_t s_stack[kMaxSamples][kStackHits];
uint8_t s_stackCount[kMaxSamples];

HANDLE s_gameThread;
HANDLE s_samplerThread;
HANDLE s_wake;
uintptr_t s_stackBase;          // the game thread's stack top (its TEB)
std::atomic<bool> s_active{ false };
std::atomic<bool> s_busy{ false }; // the sampler is inside one sample
std::atomic<size_t> s_samples{ 0 };
Clock::time_point s_began;
int s_reports;
bool s_broken;

// Finds where the code part of a loaded DLL starts and ends.
bool TextRange(HMODULE module, uintptr_t &begin, uintptr_t &end)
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
            begin = reinterpret_cast<uintptr_t>(base) + section->VirtualAddress;
            end = begin + section->Misc.VirtualSize;
            return true;
        }
    }
    return false;
}

void FindModules()
{
    for (Module &module : s_modules)
    {
        if (module.textBegin)
        {
            continue;
        }
        if (HMODULE handle = GetModuleHandleA(module.name))
        {
            TextRange(handle, module.textBegin, module.textEnd);
        }
    }
    s_haveClient = s_modules[0].textBegin != 0;
}

int ModuleOf(uintptr_t address)
{
    for (size_t i = 0; i < kModuleCount; i++)
    {
        if (address >= s_modules[i].textBegin && address < s_modules[i].textEnd)
        {
            return static_cast<int>(i);
        }
    }
    return -1;
}

// Reads one word of the stopped thread's stack. The stack is the thread's
// own committed memory between esp and its base, but a guard against a
// stale range costs nothing.
bool ReadWord(uintptr_t at, uint32_t &out)
{
    __try
    {
        out = *reinterpret_cast<const volatile uint32_t *>(at);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

// One sample. Called with the game thread stopped: no allocation, no lock,
// no printing in here.
void TakeSample()
{
    const size_t index = s_samples.load(std::memory_order_relaxed);
    if (index >= kMaxSamples)
    {
        return;
    }
    CONTEXT context{};
    context.ContextFlags = CONTEXT_CONTROL;
    if (!GetThreadContext(s_gameThread, &context))
    {
        return;
    }
    s_pc[index] = context.Eip;
    uint8_t hits = 0;
    const uintptr_t top = std::min<uintptr_t>(s_stackBase, context.Esp + kStackScanBytes);
    for (uintptr_t at = context.Esp; at + 4 <= top && hits < kStackHits; at += 4)
    {
        uint32_t word;
        if (!ReadWord(at, word))
        {
            break;
        }
        if (ModuleOf(word) >= 0)
        {
            s_stack[index][hits++] = word;
        }
    }
    s_stackCount[index] = hits;
    s_samples.store(index + 1, std::memory_order_relaxed);
}

// Background thread that notes where the main thread is, many times a second,
// for the report.
DWORD WINAPI SamplerMain(void *)
{
    for (;;)
    {
        WaitForSingleObject(s_wake, INFINITE);
        while (s_active.load())
        {
            Sleep(kGapMs);
            if (!s_active.load())
            {
                break;
            }
            const auto elapsed =
                std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - s_began).count();
            if (elapsed < kStartAfterMs)
            {
                continue;
            }
            s_busy.store(true);
            if (s_active.load() && SuspendThread(s_gameThread) != static_cast<DWORD>(-1))
            {
                TakeSample();
                ResumeThread(s_gameThread);
            }
            s_busy.store(false);
        }
    }
}

// Starts the sampler. It is a tool for finding slow code and does nothing unless
// asked for.
bool Start()
{
    if (s_samplerThread || s_broken)
    {
        return !s_broken;
    }
    if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &s_gameThread,
            THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, 0))
    {
        s_broken = true;
        Platform::Print("hotspot: could not open the game's thread, the sampler is off\n");
        return false;
    }
    s_stackBase = reinterpret_cast<uintptr_t>(reinterpret_cast<NT_TIB *>(NtCurrentTeb())->StackBase);
    s_wake = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    s_samplerThread = s_wake ? CreateThread(nullptr, 64 * 1024, &SamplerMain, nullptr, 0, nullptr) : nullptr;
    if (!s_samplerThread)
    {
        s_broken = true;
        Platform::Print("hotspot: could not start the sampler thread, the sampler is off\n");
        return false;
    }
    return true;
}

void Report(double ms, uint32_t type, uint32_t bytes, size_t samples)
{
    // Where the game was: instruction pointers, to 16 bytes.
    std::unordered_map<uint32_t, uint32_t> pcCounts;
    // Which return addresses were on the stack: each counted once a sample.
    std::unordered_map<uint32_t, uint32_t> stackCounts;
    std::unordered_set<uint32_t> seen;
    for (size_t i = 0; i < samples; i++)
    {
        pcCounts[s_pc[i] & ~0xFu]++;
        seen.clear();
        for (uint8_t j = 0; j < s_stackCount[i]; j++)
        {
            if (seen.insert(s_stack[i][j]).second)
            {
                stackCounts[s_stack[i][j]]++;
            }
        }
    }
    const auto describe = [](uint32_t address, char *out, size_t size) {
        const int module = ModuleOf(address);
        if (module < 0)
        {
            snprintf(out, size, "0x%08X (no known module)", address);
            return;
        }
        HMODULE handle = GetModuleHandleA(s_modules[module].name);
        snprintf(out, size, "%s+0x%X", s_modules[module].name,
            static_cast<unsigned>(address - reinterpret_cast<uintptr_t>(handle)));
    };
    const auto top = [](const std::unordered_map<uint32_t, uint32_t> &counts, size_t most) {
        std::vector<std::pair<uint32_t, uint32_t>> list(counts.begin(), counts.end());
        std::sort(list.begin(), list.end(), [](const auto &a, const auto &b) {
            return a.second != b.second ? a.second > b.second : a.first < b.first;
        });
        if (list.size() > most)
        {
            list.resize(most);
        }
        return list;
    };

    Platform::Print("hotspot: the game took %.0f ms over GC message %u (%u bytes); %zu samples, every %d ms after "
                    "the first %d ms\n",
        ms, type, bytes, samples, kGapMs, kStartAfterMs);
    char where[96];
    for (const auto &[address, count] : top(pcCounts, kTopPc))
    {
        describe(address, where, sizeof(where));
        Platform::Print("hotspot: running in %s  %u (%.1f%%)\n", where, count, 100.0 * count / samples);
    }
    for (const auto &[address, count] : top(stackCounts, kTopStack))
    {
        describe(address, where, sizeof(where));
        Platform::Print("hotspot: on the stack %s  %u (%.1f%%)\n", where, count, 100.0 * count / samples);
    }
}

} // namespace

// The game's thread, just before it is handed a GC message.
void Begin()
{
    if (s_reports >= kMaxReports || s_broken)
    {
        return;
    }
    if (!s_haveClient)
    {
        FindModules();
    }
    if (!Start())
    {
        return;
    }
    s_samples.store(0);
    s_began = Clock::now();
    s_active.store(true);
    SetEvent(s_wake);
}

// The game's thread, straight after. `ms` is how long it took.
void End(double ms, uint32_t type, uint32_t bytes)
{
    if (!s_active.load())
    {
        return;
    }
    s_active.store(false);
    while (s_busy.load())
    {
        Sleep(0); // a sample in progress: it lets the game go when it is done
    }
    const size_t samples = s_samples.load();
    if (ms < kReportFromMs || samples < 20)
    {
        return;
    }
    s_reports++;
    Report(ms, type, bytes, samples);
}

} // namespace HotspotSampler

#else

namespace HotspotSampler
{
void Begin()
{
}

void End(double, uint32_t, uint32_t)
{
}
} // namespace HotspotSampler

#endif
