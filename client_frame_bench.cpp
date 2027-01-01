#include "stdafx.h"
#include "client_frame_bench.h"
#include "platform.h"
#include "client_stickers.h" // ClientStickers::GlobalVars (gpGlobals)

// See client_frame_bench.h (2 Dec 2026).

#if defined(_WIN32) && !defined(_WIN64) && defined(_MSC_VER)

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>
#include <windows.h>
#include <tlhelp32.h>

namespace FrameBench
{

namespace
{

// --- settings -----------------------------------------------------------------

constexpr size_t kMaxFrames = 400000;    // samples, one a tick: 50 minutes at 128 tick; 4.8 MB while a run is on
constexpr double kPollMs = 250.0;        // how often the cvars are read
constexpr double kLongestRunS = 1200.0;  // a run left on this long is ended (a lost "cs_bench 2")
constexpr int kPickAfterMs = 2000;       // the busiest threads are picked this far in
constexpr size_t kSampledThreads = 4;    // the main thread and the three next busiest
constexpr size_t kStackScanBytes = 32 * 1024;
constexpr size_t kTopPlaces = 12;        // per thread, in the result file

// --- small helpers --------------------------------------------------------------

LARGE_INTEGER s_frequency;

long long Now()
{
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return now.QuadPart;
}

double MsBetween(long long from, long long to)
{
    return static_cast<double>(to - from) * 1000.0 / static_cast<double>(s_frequency.QuadPart);
}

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

bool ReadPointer(const void *at, void *&out)
{
    uint32_t word = 0;
    if (!ReadWord(reinterpret_cast<uintptr_t>(at), word))
    {
        return false;
    }
    out = reinterpret_cast<void *>(static_cast<uintptr_t>(word));
    return true;
}

// Up to 255 characters of a C string, or false if it cannot be read.
bool ReadText(const char *at, std::string &out)
{
    out.clear();
    if (!at)
    {
        return true;
    }
    for (int i = 0; i < 255; i++)
    {
        uint32_t word = 0;
        const uintptr_t address = reinterpret_cast<uintptr_t>(at + i);
        if (!ReadWord(address & ~uintptr_t{ 3 }, word))
        {
            return false;
        }
        const char c = static_cast<char>((word >> (8 * (address & 3))) & 0xFF);
        if (c == '\0')
        {
            return true;
        }
        out.push_back(c);
    }
    return true;
}

// --- the cvars the benchmark config makes with setinfo ---------------------------
// The engine's ICvar (vstdlib.dll, VEngineCvar007) FindVar, then the text the
// way client_progress.cpp reads its own: ConVar name at 12, m_pParent at 28,
// the parent's m_pszString at 36 (the 32-bit CS:GO ConVar).

constexpr uint32_t kFindVarSlot = 16 * 4;
void *s_cvars;

// Reads one console setting as text.
bool CvarText(const char *name, std::string &out)
{
    out.clear();
    if (!s_cvars)
    {
        HMODULE vstdlib = GetModuleHandleA("vstdlib.dll");
        using CreateInterfaceFn = void *(*)(const char *, int *);
        auto factory = vstdlib ? reinterpret_cast<CreateInterfaceFn>(reinterpret_cast<void *>(GetProcAddress(vstdlib, "CreateInterface")))
                               : nullptr;
        s_cvars = factory ? factory("VEngineCvar007", nullptr) : nullptr;
        if (!s_cvars)
        {
            return false;
        }
    }
    using FindVarFn = void *(__thiscall *)(void *, const char *);
    FindVarFn findVar = *reinterpret_cast<FindVarFn *>(*reinterpret_cast<uint8_t **>(s_cvars) + kFindVarSlot);
    void *var = findVar(s_cvars, name);
    if (!var)
    {
        return false;
    }
    void *namePointer = nullptr;
    std::string found;
    if (!ReadPointer(static_cast<uint8_t *>(var) + 12, namePointer) ||
        !ReadText(static_cast<const char *>(namePointer), found) || found != name)
    {
        return false;
    }
    void *parent = nullptr;
    if (!ReadPointer(static_cast<uint8_t *>(var) + 28, parent) || !parent)
    {
        return false;
    }
    void *text = nullptr;
    return ReadPointer(static_cast<uint8_t *>(parent) + 36, text) && ReadText(static_cast<const char *>(text), out);
}

// --- the game's program files ---------------------------------------------------

struct Module
{
    uintptr_t begin = 0;
    uintptr_t end = 0;
    uintptr_t codeBegin = 0;
    uintptr_t codeEnd = 0;
    std::string name;
    bool system = false; // Windows' own: time in these is put down to whoever called them
};
std::vector<Module> s_modules; // sorted by begin

bool IsSystemModule(const std::string &lower)
{
    static const char *const kSystem[] = { "ntdll.dll", "kernelbase.dll", "kernel32.dll", "win32u.dll", "user32.dll",
        "gdi32.dll", "gdi32full.dll", "msvcrt.dll", "ucrtbase.dll", "combase.dll", "rpcrt4.dll", "sechost.dll",
        "advapi32.dll", "ws2_32.dll", "mswsock.dll", "dxgi.dll", "d3d9.dll", "dwmapi.dll", "winmm.dll",
        "msvcp140.dll", "vcruntime140.dll", "shell32.dll", "ole32.dll", "imm32.dll" };
    for (const char *name : kSystem)
    {
        if (lower == name)
        {
            return true;
        }
    }
    return false;
}

// Finds where the code part of a loaded DLL starts and ends.
void CodeRange(Module &module)
{
    module.codeBegin = module.begin;
    module.codeEnd = module.end;
    __try
    {
        const uint8_t *base = reinterpret_cast<const uint8_t *>(module.begin);
        const IMAGE_DOS_HEADER *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE)
        {
            return;
        }
        const IMAGE_NT_HEADERS *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE)
        {
            return;
        }
        const IMAGE_SECTION_HEADER *section = IMAGE_FIRST_SECTION(nt);
        for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; i++, section++)
        {
            if (section->Characteristics & IMAGE_SCN_MEM_EXECUTE)
            {
                module.codeBegin = module.begin + section->VirtualAddress;
                module.codeEnd = module.codeBegin + section->Misc.VirtualSize;
                return;
            }
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
}

// Lists every DLL loaded in the game, so a sample can be given a name.
void ListModules()
{
    s_modules.clear();
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, GetCurrentProcessId());
    if (snapshot == INVALID_HANDLE_VALUE)
    {
        return;
    }
    MODULEENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Module32FirstW(snapshot, &entry); more; more = Module32NextW(snapshot, &entry))
    {
        Module module;
        module.begin = reinterpret_cast<uintptr_t>(entry.modBaseAddr);
        module.end = module.begin + entry.modBaseSize;
        char name[MAX_MODULE_NAME32 + 1] = {};
        WideCharToMultiByte(CP_UTF8, 0, entry.szModule, -1, name, sizeof(name) - 1, nullptr, nullptr);
        module.name = name;
        std::string lower = module.name;
        for (char &c : lower)
        {
            c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
        }
        module.system = IsSystemModule(lower);
        CodeRange(module);
        s_modules.push_back(module);
    }
    CloseHandle(snapshot);
    std::sort(s_modules.begin(), s_modules.end(), [](const Module &a, const Module &b) { return a.begin < b.begin; });
}

// The module an address is in, or -1. No allocation: safe while a thread is stopped.
int ModuleOf(uintptr_t address)
{
    size_t low = 0;
    size_t high = s_modules.size();
    while (low < high)
    {
        const size_t middle = (low + high) / 2;
        if (s_modules[middle].end <= address)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    if (low < s_modules.size() && address >= s_modules[low].begin && address < s_modules[low].end)
    {
        return static_cast<int>(low);
    }
    return -1;
}

// Where the function holding an address starts, by the padding before it:
// Visual C++ puts each function on a 16-byte boundary with int3 bytes (0xCC)
// before it. Looked for up to 16 KB back; the address itself if not found.
uintptr_t FunctionStart(uintptr_t address)
{
    const int module = ModuleOf(address);
    if (module < 0)
    {
        return address;
    }
    const uintptr_t floor = (std::max)(s_modules[module].codeBegin, address > 0x4000 ? address - 0x4000 : 0);
    for (uintptr_t at = address & ~uintptr_t{ 0xF }; at > floor; at -= 16)
    {
        uint32_t before = 0;
        if (!ReadWord(at - 4, before))
        {
            break;
        }
        if ((before >> 24) == 0xCC) // the byte just before this 16-byte boundary
        {
            return at;
        }
    }
    return address;
}

std::string Describe(uintptr_t address)
{
    char text[128];
    const int module = ModuleOf(address);
    if (module < 0)
    {
        _snprintf_s(text, sizeof(text), _TRUNCATE, "0x%08X (outside any program file)", static_cast<unsigned>(address));
    }
    else
    {
        _snprintf_s(text, sizeof(text), _TRUNCATE, "%s+0x%X", s_modules[module].name.c_str(),
            static_cast<unsigned>(address - s_modules[module].begin));
    }
    return text;
}

// --- the game's threads -------------------------------------------------------

struct ThreadBasicInformation
{
    LONG exitStatus;
    PVOID tebBaseAddress;
    HANDLE uniqueProcess;
    HANDLE uniqueThread;
    ULONG_PTR affinityMask;
    LONG priority;
    LONG basePriority;
};
using NtQueryInformationThreadFn = LONG(NTAPI *)(HANDLE, ULONG, PVOID, ULONG, PULONG);
NtQueryInformationThreadFn s_ntQueryInformationThread;

struct Thread
{
    DWORD id = 0;
    HANDLE handle = nullptr;
    uintptr_t start = 0;     // where the thread began (says what it is)
    uintptr_t stackBase = 0; // the top of its stack
    uint64_t cpuAtStart = 0; // 100 ns units, user + kernel
    uint64_t cpuAtPick = 0;
    uint64_t cpuAtEnd = 0;
    int priority = 0;
    bool main = false;
};
std::vector<Thread> s_threads;
DWORD s_mainThreadId;
DWORD s_samplerThreadId;

uint64_t CpuTime(HANDLE thread)
{
    FILETIME created, exited, kernel, user;
    if (!GetThreadTimes(thread, &created, &exited, &kernel, &user))
    {
        return 0;
    }
    const uint64_t k = (static_cast<uint64_t>(kernel.dwHighDateTime) << 32) | kernel.dwLowDateTime;
    const uint64_t u = (static_cast<uint64_t>(user.dwHighDateTime) << 32) | user.dwLowDateTime;
    return k + u;
}

// Lists the threads of the game.
void ListThreads()
{
    for (Thread &thread : s_threads)
    {
        if (thread.handle)
        {
            CloseHandle(thread.handle);
        }
    }
    s_threads.clear();
    if (!s_ntQueryInformationThread)
    {
        s_ntQueryInformationThread = reinterpret_cast<NtQueryInformationThreadFn>(
            reinterpret_cast<void *>(GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryInformationThread")));
    }
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
    {
        return;
    }
    const DWORD process = GetCurrentProcessId();
    THREADENTRY32 entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Thread32First(snapshot, &entry); more; more = Thread32Next(snapshot, &entry))
    {
        if (entry.th32OwnerProcessID != process)
        {
            continue;
        }
        Thread thread;
        thread.id = entry.th32ThreadID;
        thread.main = thread.id == s_mainThreadId;
        thread.handle = OpenThread(THREAD_QUERY_INFORMATION | THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, thread.id);
        if (!thread.handle)
        {
            continue;
        }
        thread.priority = GetThreadPriority(thread.handle);
        if (s_ntQueryInformationThread)
        {
            PVOID start = nullptr;
            if (s_ntQueryInformationThread(thread.handle, 9 /* ThreadQuerySetWin32StartAddress */, &start, sizeof(start),
                    nullptr) >= 0)
            {
                thread.start = reinterpret_cast<uintptr_t>(start);
            }
            ThreadBasicInformation basic{};
            if (s_ntQueryInformationThread(thread.handle, 0 /* ThreadBasicInformation */, &basic, sizeof(basic), nullptr) >= 0 &&
                basic.tebBaseAddress)
            {
                uint32_t base = 0;
                if (ReadWord(reinterpret_cast<uintptr_t>(basic.tebBaseAddress) + 4, base)) // NT_TIB::StackBase
                {
                    thread.stackBase = base;
                }
            }
        }
        thread.cpuAtStart = CpuTime(thread.handle);
        s_threads.push_back(thread);
    }
    CloseHandle(snapshot);
}

// --- where the time goes (cs_bench_sample 1) ------------------------------------

struct Sampled
{
    size_t thread = 0;                                // index into s_threads
    uint32_t samples = 0;
    std::unordered_map<uint32_t, uint32_t> byModule;  // (module << 16) | (caller module + 1)
    std::unordered_map<uint32_t, uint32_t> byPlace;   // the address, to 16 bytes
    std::unordered_map<uint32_t, uint32_t> byCaller;  // for waits: the game's own return address
};
std::vector<Sampled> s_sampled;
HANDLE s_samplerThread;
std::atomic<bool> s_samplerRun{ false };
std::atomic<bool> s_sampleOn{ false };
uint32_t s_sampleRounds;
double s_sampleGapMs;

// Where one stopped thread is. Called between SuspendThread and ResumeThread:
// no allocation, no lock, nothing printed.
bool Peek(const Thread &thread, uint32_t &pc, uint32_t &caller)
{
    CONTEXT context{};
    context.ContextFlags = CONTEXT_CONTROL;
    if (!GetThreadContext(thread.handle, &context))
    {
        return false;
    }
    pc = context.Eip;
    caller = 0;
    const int module = ModuleOf(pc);
    if (module >= 0 && !s_modules[module].system)
    {
        return true;
    }
    // Inside Windows (a wait, a sleep, the driver's own calls into it): the
    // first return address on the stack that is in one of the game's files.
    const uintptr_t top = thread.stackBase ? std::min<uintptr_t>(thread.stackBase, context.Esp + kStackScanBytes)
                                           : context.Esp + 4096;
    for (uintptr_t at = context.Esp; at + 4 <= top; at += 4)
    {
        uint32_t word;
        if (!ReadWord(at, word))
        {
            break;
        }
        const int owner = ModuleOf(word);
        if (owner >= 0 && !s_modules[owner].system && word >= s_modules[owner].codeBegin && word < s_modules[owner].codeEnd)
        {
            caller = word;
            break;
        }
    }
    return true;
}

// Picks the busiest threads to look at.
void PickThreads()
{
    std::vector<std::pair<uint64_t, size_t>> busy;
    for (size_t i = 0; i < s_threads.size(); i++)
    {
        Thread &thread = s_threads[i];
        thread.cpuAtPick = CpuTime(thread.handle);
        if (thread.id == s_samplerThreadId)
        {
            continue;
        }
        const uint64_t used = thread.cpuAtPick - thread.cpuAtStart;
        busy.push_back({ thread.main ? ~uint64_t{ 0 } : used, i }); // the main thread always first
    }
    std::sort(busy.begin(), busy.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
    s_sampled.clear();
    for (size_t i = 0; i < busy.size() && s_sampled.size() < kSampledThreads; i++)
    {
        Sampled sampled;
        sampled.thread = busy[i].second;
        s_sampled.push_back(std::move(sampled));
    }
}

// The sampling thread: stops each chosen thread for a moment, notes where it
// was, and lets it go on.
DWORD WINAPI SamplerMain(void *)
{
    s_samplerThreadId = GetCurrentThreadId();
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    const long long began = Now();
    while (s_samplerRun.load() && MsBetween(began, Now()) < kPickAfterMs)
    {
        Sleep(10);
    }
    if (!s_samplerRun.load())
    {
        return 0;
    }
    PickThreads();
    const long long sampleFrom = Now();
    uint32_t rounds = 0;
    while (s_samplerRun.load())
    {
        Sleep(1);
        for (Sampled &sampled : s_sampled)
        {
            const Thread &thread = s_threads[sampled.thread];
            uint32_t pc = 0, caller = 0;
            bool took = false;
            if (SuspendThread(thread.handle) != static_cast<DWORD>(-1))
            {
                took = Peek(thread, pc, caller);
                ResumeThread(thread.handle);
            }
            if (!took)
            {
                continue;
            }
            // Counted after the thread runs again (these allocate).
            const int module = ModuleOf(pc);
            const int callerModule = caller ? ModuleOf(caller) : -1;
            const uint32_t key = (static_cast<uint32_t>(module & 0xFFFF) << 16) | static_cast<uint32_t>((callerModule + 1) & 0xFFFF);
            sampled.byModule[key]++;
            sampled.byPlace[pc & ~0xFu]++;
            if (caller)
            {
                sampled.byCaller[caller]++;
            }
            sampled.samples++;
        }
        rounds++;
    }
    s_sampleRounds = rounds;
    s_sampleGapMs = rounds ? MsBetween(sampleFrom, Now()) / rounds : 0.0;
    return 0;
}

// --- the run ------------------------------------------------------------------

// THE FRAMES ARE READ FROM THE ENGINE (fixed 2 Dec 2026, evening). The hook
// this runs from is called once a game TICK (128 a second), not once a frame,
// so timing its calls measured the tick rate. Now each tick reads the engine's
// own gpGlobals: framecount (how many frames have been drawn: exact average
// FPS and FPS every 10 seconds) and absoluteframetime (how long the frame just
// drawn took). That gives one frame time per tick, a fair sample of every
// frame, except that a tick lands in a long frame more often than in a short
// one; each sample is weighted by 1 / its length to undo that.
struct Sample
{
    float ms;     // absoluteframetime of the latest frame
    int frame;    // gpGlobals->framecount
    float second; // since the run began
};
std::atomic<bool> s_active{ false };
std::vector<Sample> s_frames;
int s_lastFrameCount;
int s_firstFrameCount;
bool s_haveGlobals;
long long s_lastFrame;
long long s_runBegan;
long long s_nextPoll;
std::string s_runName;

// Starts a benchmark run.
void Begin(bool sample)
{
    s_frames.clear();
    s_frames.reserve(kMaxFrames);
    s_mainThreadId = GetCurrentThreadId();
    s_samplerThreadId = 0;
    if (!CvarText("cs_bench_name", s_runName))
    {
        s_runName.clear();
    }
    ListModules();
    ListThreads();
    s_sampled.clear();
    s_sampleRounds = 0;
    s_sampleGapMs = 0.0;
    s_sampleOn = sample;
    if (sample)
    {
        s_samplerRun = true;
        s_samplerThread = CreateThread(nullptr, 256 * 1024, &SamplerMain, nullptr, 0, nullptr);
        if (!s_samplerThread)
        {
            s_samplerRun = false;
            s_sampleOn = false;
        }
    }
    s_runBegan = Now();
    s_lastFrame = s_runBegan;
    s_haveGlobals = false;
    if (const void *globals = ClientStickers::GlobalVars())
    {
        uint32_t frame = 0;
        if (ReadWord(reinterpret_cast<uintptr_t>(globals) + 4, frame))
        {
            s_firstFrameCount = static_cast<int>(frame);
            s_lastFrameCount = s_firstFrameCount;
            s_haveGlobals = true;
        }
    }
    if (!s_haveGlobals)
    {
        Platform::Print("fps bench: the engine's frame counter (gpGlobals) was not found, so frames cannot be counted\n");
    }
    s_active = true;
    Platform::Print("fps bench: started%s%s%s\n", s_runName.empty() ? "" : " (", s_runName.c_str(),
        s_runName.empty() ? "" : ")");
}

// Ends a benchmark run and writes the result.
void End()
{
    s_active = false;
    const long long ended = Now();
    if (s_samplerThread)
    {
        s_samplerRun = false;
        WaitForSingleObject(s_samplerThread, 5000);
        CloseHandle(s_samplerThread);
        s_samplerThread = nullptr;
    }
    for (Thread &thread : s_threads)
    {
        thread.cpuAtEnd = CpuTime(thread.handle);
    }
    const double seconds = MsBetween(s_runBegan, ended) / 1000.0;

    SYSTEMTIME time;
    GetLocalTime(&time);
    char stem[96];
    _snprintf_s(stem, sizeof(stem), _TRUNCATE, "csgo_gc/fps_bench_%04d%02d%02d_%02d%02d%02d", time.wYear, time.wMonth,
        time.wDay, time.wHour, time.wMinute, time.wSecond);

    // Exact: frames drawn over the whole run, from the engine's counter.
    const int lastFrame = s_frames.empty() ? s_firstFrameCount : s_frames.back().frame;
    const size_t frames = static_cast<size_t>((std::max)(0, lastFrame - s_firstFrameCount));
    const double averageFps = seconds > 0.0 ? static_cast<double>(frames) / seconds : 0.0;
    // Sampled frame times, slowest first, each weighted by 1 / its length.
    std::vector<float> slowFirst;
    slowFirst.reserve(s_frames.size());
    for (const Sample &sample : s_frames)
    {
        if (sample.ms > 0.0f)
        {
            slowFirst.push_back(sample.ms);
        }
    }
    std::sort(slowFirst.begin(), slowFirst.end(), [](float a, float b) { return a > b; });
    double weightTotal = 0.0;
    for (float ms : slowFirst)
    {
        weightTotal += 1.0 / ms;
    }
    // The average of the slowest share of frames, as FPS.
    const auto lowFps = [&](double share) {
        double weight = 0.0, time = 0.0;
        for (float ms : slowFirst)
        {
            weight += 1.0 / ms;
            time += 1.0; // weight x length
            if (weight >= share * weightTotal)
            {
                break;
            }
        }
        return time > 0.0 ? 1000.0 * weight / time : 0.0;
    };
    // The frame time a share of frames are slower than.
    const auto slowerThan = [&](double share) {
        double weight = 0.0;
        for (float ms : slowFirst)
        {
            weight += 1.0 / ms;
            if (weight >= share * weightTotal)
            {
                return static_cast<double>(ms);
            }
        }
        return slowFirst.empty() ? 0.0 : static_cast<double>(slowFirst.back());
    };
    const double median = slowerThan(0.5);
    double hitchWeight = 0.0;
    for (float ms : slowFirst)
    {
        if (median > 0.0 && ms > 2.0 * median)
        {
            hitchWeight += 1.0 / ms;
        }
    }
    const double hitches = weightTotal > 0.0 ? hitchWeight / weightTotal * static_cast<double>(frames) : 0.0;

    // Every sample, for graphs and run-to-run comparisons.
    {
        const std::string name = std::string(stem) + "_samples.csv";
        if (FILE *csv = fopen(name.c_str(), "w"))
        {
            fprintf(csv, "second,frame,frame_ms\n");
            for (const Sample &sample : s_frames)
            {
                fprintf(csv, "%.4f,%d,%.4f\n", sample.second, sample.frame - s_firstFrameCount, sample.ms);
            }
            fclose(csv);
        }
    }

    const std::string name = std::string(stem) + ".txt";
    FILE *out = fopen(name.c_str(), "w");
    if (!out)
    {
        Platform::Print("fps bench: could not write %s\n", name.c_str());
        return;
    }
    fprintf(out, "CS:GO Project FPS benchmark, %02d/%02d/%04d %02d:%02d:%02d\n", time.wDay, time.wMonth, time.wYear,
        time.wHour, time.wMinute, time.wSecond);
    if (!s_runName.empty())
    {
        fprintf(out, "Run: %s\n", s_runName.c_str());
    }
    fprintf(out, "%s\n\n", s_sampleOn.load() ? "Where-the-time-goes run: threads were sampled, so its FPS is a little lower than a normal run"
                                            : "Normal run (no sampling)");
    if (!s_haveGlobals)
    {
        fprintf(out, "THE ENGINE'S FRAME COUNTER WAS NOT FOUND: no FPS figures for this run.\n\n");
    }
    fprintf(out, "Frames:            %zu in %.1f seconds (frame times sampled %zu times)\n", frames, seconds, s_frames.size());
    fprintf(out, "Average FPS:       %.1f\n", averageFps);
    fprintf(out, "1%% low FPS:        %.1f  (the average of the slowest 1%% of frames)\n", lowFps(0.01));
    fprintf(out, "0.1%% low FPS:      %.1f  (the average of the slowest 0.1%% of frames)\n", lowFps(0.001));
    if (!slowFirst.empty())
    {
        fprintf(out, "Slowest frame seen: %.2f ms (%.0f FPS)\n", slowFirst.front(), 1000.0 / slowFirst.front());
    }
    fprintf(out, "Median frame:      %.3f ms (%.0f FPS)\n", median, median > 0.0 ? 1000.0 / median : 0.0);
    fprintf(out, "Frame time, 99th:  %.3f ms   99.9th: %.3f ms\n", slowerThan(0.01), slowerThan(0.001));
    fprintf(out, "Hitches:           about %.0f frames over twice the median\n\n", hitches);

    fprintf(out, "FPS every 10 seconds:\n");
    {
        int window = 0;
        int windowFrame = s_firstFrameCount;
        for (const Sample &sample : s_frames)
        {
            if (sample.second >= (window + 1) * 10.0f)
            {
                fprintf(out, "  %3d-%3d s  %d\n", window * 10, window * 10 + 10, (sample.frame - windowFrame) / 10);
                windowFrame = sample.frame;
                window++;
            }
        }
    }

    fprintf(out, "\nThe game's threads, by how busy they were during the run (100%% = one whole core):\n");
    {
        std::vector<const Thread *> list;
        for (const Thread &thread : s_threads)
        {
            list.push_back(&thread);
        }
        std::sort(list.begin(), list.end(), [](const Thread *a, const Thread *b) {
            return a->cpuAtEnd - a->cpuAtStart > b->cpuAtEnd - b->cpuAtStart;
        });
        int shown = 0;
        for (const Thread *thread : list)
        {
            const double busy = seconds > 0.0 ? static_cast<double>(thread->cpuAtEnd - thread->cpuAtStart) / 1e7 / seconds * 100.0 : 0.0;
            if (shown >= 16 || (busy < 0.5 && shown >= 6))
            {
                break;
            }
            fprintf(out, "  %5.1f%%  thread %5lu%s, started at %s, priority %d\n", busy, thread->id,
                thread->main ? " (the main thread)" : (thread->id == s_samplerThreadId ? " (this benchmark's sampler)" : ""),
                Describe(thread->start).c_str(), thread->priority);
            shown++;
        }
    }

    if (s_sampleOn.load())
    {
        fprintf(out, "\nWhere the busiest threads were (sampled about every %.1f ms, %u times each).\n", s_sampleGapMs, s_sampleRounds);
        fprintf(out, "\"waiting in X for Y\" means Windows' own code X, called by the game's file Y: usually a wait.\n");
        for (const Sampled &sampled : s_sampled)
        {
            const Thread &thread = s_threads[sampled.thread];
            if (sampled.samples == 0)
            {
                continue;
            }
            const double busy = seconds > 0.0 ? static_cast<double>(thread.cpuAtEnd - thread.cpuAtStart) / 1e7 / seconds * 100.0 : 0.0;
            fprintf(out, "\n  Thread %lu%s (%.1f%% busy, started at %s), %u samples:\n", thread.id,
                thread.main ? ", the main thread" : "", busy, Describe(thread.start).c_str(), sampled.samples);
            std::vector<std::pair<uint32_t, uint32_t>> modules(sampled.byModule.begin(), sampled.byModule.end());
            std::sort(modules.begin(), modules.end(), [](const auto &a, const auto &b) { return a.second > b.second; });
            for (const auto &[key, count] : modules)
            {
                const int module = static_cast<int>(static_cast<int16_t>(key >> 16));
                const int caller = static_cast<int>(key & 0xFFFF) - 1;
                const double share = 100.0 * count / sampled.samples;
                if (share < 0.5)
                {
                    break;
                }
                const char *moduleName = module >= 0 && module < static_cast<int>(s_modules.size()) ? s_modules[module].name.c_str()
                                                                                                    : "(outside any program file)";
                if (module >= 0 && module < static_cast<int>(s_modules.size()) && s_modules[module].system)
                {
                    fprintf(out, "    %5.1f%%  waiting in %s for %s\n", share, moduleName,
                        caller >= 0 && caller < static_cast<int>(s_modules.size()) ? s_modules[caller].name.c_str() : "(not found)");
                }
                else
                {
                    fprintf(out, "    %5.1f%%  running in %s\n", share, moduleName);
                }
            }
            std::vector<std::pair<uint32_t, uint32_t>> places(sampled.byPlace.begin(), sampled.byPlace.end());
            std::sort(places.begin(), places.end(), [](const auto &a, const auto &b) { return a.second > b.second; });
            fprintf(out, "    Busiest places:\n");
            for (size_t i = 0; i < places.size() && i < kTopPlaces; i++)
            {
                fprintf(out, "      %5.1f%%  %s\n", 100.0 * places[i].second / sampled.samples, Describe(places[i].first).c_str());
            }
            // The same, grouped into whole functions, for the three busiest files.
            {
                std::unordered_map<uint32_t, uint32_t> byFunction;
                for (const auto &[place, count] : sampled.byPlace)
                {
                    const int module = ModuleOf(place);
                    if (module >= 0 && !s_modules[module].system)
                    {
                        byFunction[static_cast<uint32_t>(FunctionStart(place))] += count;
                    }
                }
                std::vector<std::pair<uint32_t, uint32_t>> functions(byFunction.begin(), byFunction.end());
                std::sort(functions.begin(), functions.end(), [](const auto &a, const auto &b) { return a.second > b.second; });
                fprintf(out, "    Heaviest functions (start of each):\n");
                for (size_t i = 0; i < functions.size() && i < 25; i++)
                {
                    fprintf(out, "      %5.1f%%  %s\n", 100.0 * functions[i].second / sampled.samples, Describe(functions[i].first).c_str());
                }
            }
            std::vector<std::pair<uint32_t, uint32_t>> callers(sampled.byCaller.begin(), sampled.byCaller.end());
            std::sort(callers.begin(), callers.end(), [](const auto &a, const auto &b) { return a.second > b.second; });
            if (!callers.empty())
            {
                fprintf(out, "    Who called into Windows most:\n");
                for (size_t i = 0; i < callers.size() && i < kTopPlaces; i++)
                {
                    fprintf(out, "      %5.1f%%  %s\n", 100.0 * callers[i].second / sampled.samples, Describe(callers[i].first).c_str());
                }
            }
        }
    }
    fclose(out);
    Platform::Print("fps bench: %zu frames in %.1f s, average %.1f FPS, 1%% low %.1f; written to %s\n", frames, seconds,
        averageFps, lowFps(0.01), name.c_str());

    for (Thread &thread : s_threads)
    {
        if (thread.handle)
        {
            CloseHandle(thread.handle);
        }
    }
    s_threads.clear();
    s_sampled.clear();
    std::vector<Sample>().swap(s_frames); // give the memory back: the game is 32-bit
}

void Poll(long long now)
{
    std::string state;
    CvarText("cs_bench", state);
    if (!s_active.load())
    {
        if (state == "1")
        {
            std::string sample;
            CvarText("cs_bench_sample", sample);
            Begin(sample == "1");
        }
        return;
    }
    if (state == "2" || state == "0" || MsBetween(s_runBegan, now) > kLongestRunS * 1000.0)
    {
        End();
    }
}

} // namespace

// Called every tick: adds the length of the newest picture and starts or stops a
// run when asked.
void Update()
{
    if (s_frequency.QuadPart == 0)
    {
        QueryPerformanceFrequency(&s_frequency);
    }
    const long long now = Now();
    if (s_active.load(std::memory_order_relaxed) && s_haveGlobals && s_frames.size() < kMaxFrames)
    {
        // Once a tick: the latest frame's length, if a frame was drawn since the last tick.
        if (const void *globals = ClientStickers::GlobalVars())
        {
            uint32_t frame = 0, length = 0;
            if (ReadWord(reinterpret_cast<uintptr_t>(globals) + 4, frame) &&
                ReadWord(reinterpret_cast<uintptr_t>(globals) + 8, length) && static_cast<int>(frame) != s_lastFrameCount)
            {
                float seconds;
                memcpy(&seconds, &length, sizeof(seconds));
                s_frames.push_back({ seconds * 1000.0f, static_cast<int>(frame), static_cast<float>(MsBetween(s_runBegan, now) / 1000.0) });
                s_lastFrameCount = static_cast<int>(frame);
            }
        }
        s_lastFrame = now;
    }
    if (now >= s_nextPoll)
    {
        s_nextPoll = now + static_cast<long long>(kPollMs / 1000.0 * static_cast<double>(s_frequency.QuadPart));
        Poll(now); // Begin sets the first frame's start itself, after its own set-up
    }
}

} // namespace FrameBench

#else

namespace FrameBench
{
void Update()
{
}
} // namespace FrameBench

#endif
