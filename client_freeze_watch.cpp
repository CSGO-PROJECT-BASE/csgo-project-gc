#include "stdafx.h"
#include "client_freeze_watch.h"
#include "freeze_load_gate.h"
#include "client_quit_timer.h" // timed by the watch thread (29 Dec 2026)
#include "config.h"
#include "platform.h"

// See client_freeze_watch.h (5 Dec 2026).
//
// The dump is written with dbghelp's MiniDumpWriteDump from the watch thread,
// the same way a crash reporter writes one: dbghelp suspends the game's other
// threads while it reads their stacks and lets them go again afterwards, so
// a game that was only slow carries on as before. dbghelp.dll is loaded at
// start, never in the middle of a freeze, because loading a library takes the
// loader lock and a frozen thread might be holding it.
//
// The line in gc_log.txt goes through Platform::Print AFTER the dump is
// written: if a frozen thread happens to hold Print's lock, only this watch
// thread waits, and the dump is already on disk.

#if defined(_WIN32) && !defined(_WIN64) && defined(_MSC_VER)

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <windows.h>

namespace ClientFreezeWatch
{

namespace
{

constexpr int kMostDumpsPerGame = 3;
constexpr uint64_t kKeepDumpsMs = 7ull * 24 * 3600 * 1000;
// MINIDUMP_TYPE: MiniDumpWithUnloadedModules | MiniDumpWithIndirectlyReferencedMemory |
// MiniDumpWithThreadInfo. Every thread's stack plus the memory those stacks
// point at: enough to see what each thread is doing, a few MB.
constexpr int kDumpType = 0x20 | 0x40 | 0x1000;

using MiniDumpWriteDumpFn = BOOL(WINAPI *)(HANDLE, DWORD, HANDLE, int, void *, void *, void *);

// The freeze sampler (5 Dec 2026, second part). The one dump we had showed the
// main thread busy in engine.dll's own code at that instant, not waiting on
// anything, so a single snapshot cannot say what a freeze is spent on. Once
// the game has drawn no frame for a second, the watch thread stops the main
// thread every 10 ms, notes where it is and which return addresses sit on its
// stack, and lets it go again: the same small profiler as hotspot_sampler.cpp.
// When frames come back (or at the dump, for a game that never comes back),
// the busiest spots go to gc_log.txt as module+offset.
//
// Nothing is allocated, locked or printed while the main thread is stopped:
// the buffers below are fixed and filled in place.
constexpr DWORD kTickMs = 10;               // how often the watch thread looks
constexpr uint64_t kSampleFromMs = 1000;    // no frame for this long: start sampling
// A stall at least FreezeLoadGate::kReportFromMs (2.5 s) long gets a report;
// one during a map load only past 20 s (freeze_load_gate.h, 21 Dec 2026).
constexpr int kMostReportsPerGame = 6;
constexpr size_t kMaxSamples = 6000;        // a minute at 10 ms (about 400 KB in all)
constexpr size_t kStackHits = 16;           // return addresses kept per sample
constexpr size_t kStackScanBytes = 64 * 1024;
constexpr size_t kTopPc = 20;
constexpr size_t kTopStack = 30;

struct Module
{
    const char *name;
    uintptr_t base = 0;
    uintptr_t textBegin = 0;
    uintptr_t textEnd = 0;
};

// The modules a frame can be stuck in. csgc.dll is ours. Found on the main
// thread (FrameDone), never during a freeze: GetModuleHandle takes the loader
// lock, which a frozen thread might be holding.
Module s_modules[] = {
    { "client.dll" }, { "engine.dll" }, { "materialsystem.dll" }, { "shaderapidx9.dll" }, { "studiorender.dll" },
    { "tier0.dll" }, { "vstdlib.dll" }, { "datacache.dll" }, { "vphysics.dll" }, { "filesystem_stdio.dll" },
    { "panorama.dll" }, { "panoramauiclient.dll" }, { "inputsystem.dll" }, { "soundsystem.dll" },
    { "steamclient.dll" }, { "csgc.dll" }, { "d3d9.dll" }, { "ntdll.dll" }, { "KERNELBASE.dll" },
    { "kernel32.dll" }, { "ucrtbase.dll" }, { "win32u.dll" },
};
constexpr size_t kModuleCount = sizeof(s_modules) / sizeof(s_modules[0]);
std::atomic<bool> s_modulesReady{ false };
bool s_allModules; // every module in the list found: FindModules has nothing left to do

uint32_t s_pc[kMaxSamples];
uint32_t s_stack[kMaxSamples][kStackHits];
uint8_t s_stackCount[kMaxSamples];
size_t s_samples;

HANDLE s_mainThread;
uintptr_t s_mainStackBase;

std::atomic<uint64_t> s_lastFrameMs{ 0 }; // GetTickCount64() at the last frame
std::atomic<uint32_t> s_frames{ 0 };
// client.dll's gpGlobals pointer (21 Dec 2026): the drawn picture count is at +4
// in what it points at. Read only by the watch thread, through ReadWord.
std::atomic<uintptr_t> s_globalsPointer{ 0 };
bool s_started;
bool s_running;           // the watch thread was started; main thread only
DWORD s_mainThreadId;     // main thread only writes it, once
uint64_t s_thresholdMs;

// Is the engine loading? (21 Dec 2026, freeze_load_gate.h). Both addresses are
// taken from the engine's own IVEngineClient functions on the main thread
// (FindLoadSignals) and only read here, through ReadWord / ReadByte:
//   * slot 28, IsDrawingLoadingImage, is "mov al, [flag]; ret": the loading
//     screen flag (engine.dll+B6D60, flag at engine.dll+639616);
//   * slot 27, IsConnected, is "mov eax, [global]; cmp dword [eax+108h], 2;
//     setge al; ret": the client state's signon state (engine.dll+260F0).
// If the bytes differ (another engine.dll), that signal is left out.
std::atomic<uintptr_t> s_loadingFlag{ 0 };
std::atomic<uintptr_t> s_clientStateGlobal{ 0 };
// The game's window (22 Dec 2026, ScreenChangeGate in freeze_load_gate.h),
// found once on the main thread, read by the watch thread.
std::atomic<HWND> s_gameWindow{ nullptr };

// Style, inner size and minimised, straight from Windows: none of these
// calls sends anything to the game's thread, so the watch can never wait on it.
ScreenChangeGate::Window ReadGameWindow()
{
    ScreenChangeGate::Window window;
    const HWND handle = s_gameWindow.load();
    RECT inner{};
    if (!handle || !IsWindow(handle) || !GetClientRect(handle, &inner))
    {
        return window;
    }
    window.style = static_cast<unsigned long>(GetWindowLongW(handle, GWL_STYLE));
    window.width = inner.right - inner.left;
    window.height = inner.bottom - inner.top;
    window.minimised = IsIconic(handle) != FALSE;
    window.known = true;
    return window;
}

BOOL CALLBACK FindGameWindowStep(HWND handle, LPARAM found)
{
    char name[32];
    if (GetClassNameA(handle, name, sizeof(name)) && strcmp(name, "Valve001") == 0)
    {
        *reinterpret_cast<HWND *>(found) = handle;
        return FALSE;
    }
    return TRUE;
}
constexpr uint32_t kSignonOffset = 0x108;
MiniDumpWriteDumpFn s_writeDump;

// Deletes freeze files older than the limit, so they do not fill the disk.
void DeleteOldDumps()
{
    WIN32_FIND_DATAA found;
    HANDLE find = FindFirstFileA("csgo_gc\\freezes\\freeze_*.dmp", &found);
    if (find == INVALID_HANDLE_VALUE)
    {
        return;
    }
    FILETIME nowFile;
    GetSystemTimeAsFileTime(&nowFile);
    const uint64_t now = (static_cast<uint64_t>(nowFile.dwHighDateTime) << 32) | nowFile.dwLowDateTime;
    do
    {
        const uint64_t written =
            (static_cast<uint64_t>(found.ftLastWriteTime.dwHighDateTime) << 32) | found.ftLastWriteTime.dwLowDateTime;
        // FILETIME counts 100 ns steps
        if (now > written && (now - written) / 10000 > kKeepDumpsMs)
        {
            char path[MAX_PATH];
            snprintf(path, sizeof(path), "csgo_gc\\freezes\\%s", found.cFileName);
            DeleteFileA(path);
        }
    } while (FindNextFileA(find, &found));
    FindClose(find);
}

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

// Main thread only. Fills in the modules that have loaded since last time.
void FindModules()
{
    if (s_allModules)
    {
        return;
    }
    bool all = true;
    for (Module &module : s_modules)
    {
        if (module.textEnd)
        {
            continue;
        }
        uintptr_t begin = 0, end = 0;
        HMODULE handle = GetModuleHandleA(module.name);
        if (handle && TextRange(handle, begin, end))
        {
            module.base = reinterpret_cast<uintptr_t>(handle);
            module.textBegin = begin;
            module.textEnd = end; // written last: a module counts once its range is whole
        }
        else
        {
            all = false;
        }
    }
    s_modulesReady.store(true);
    s_allModules = all;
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

bool ReadByte(uintptr_t at, uint8_t &out)
{
    __try
    {
        out = *reinterpret_cast<const volatile uint8_t *>(at);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

// True while the engine shows its loading screen or is connecting to a game
// (signon 1 to 5) or changing level (7). 0 is the menu, 6 is in the game.
bool EngineLoading()
{
    const uintptr_t flag = s_loadingFlag.load();
    uint8_t drawing = 0;
    if (flag && ReadByte(flag, drawing) && drawing)
    {
        return true;
    }
    const uintptr_t global = s_clientStateGlobal.load();
    uint32_t state = 0, signon = 0;
    if (global && ReadWord(global, state) && state && ReadWord(state + kSignonOffset, signon))
    {
        return (signon >= 1 && signon <= 5) || signon == 7;
    }
    return false;
}

// The game's count of drawn pictures (gpGlobals->framecount), or false if it
// cannot be read (not found yet, or no map loaded).
bool ReadDrawnFrames(uint32_t &out)
{
    const uintptr_t pointer = s_globalsPointer.load();
    uint32_t globals = 0;
    return pointer && ReadWord(pointer, globals) && globals && ReadWord(globals + 4, out);
}

// One sample of the main thread. It is stopped for the length of this
// function: no allocation, no lock, no printing in here.
void TakeSampleStopped()
{
    if (s_samples >= kMaxSamples)
    {
        return;
    }
    CONTEXT context{};
    context.ContextFlags = CONTEXT_CONTROL;
    if (!GetThreadContext(s_mainThread, &context))
    {
        return;
    }
    const size_t index = s_samples;
    s_pc[index] = context.Eip;
    uint8_t hits = 0;
    const uintptr_t top = std::min<uintptr_t>(s_mainStackBase, context.Esp + kStackScanBytes);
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
    s_samples = index + 1;
}

void TakeSample()
{
    if (!s_mainThread || !s_modulesReady.load() || s_samples >= kMaxSamples)
    {
        return;
    }
    if (SuspendThread(s_mainThread) == static_cast<DWORD>(-1))
    {
        return;
    }
    TakeSampleStopped();
    ResumeThread(s_mainThread);
}

void Describe(uint32_t address, char *out, size_t size)
{
    const int module = ModuleOf(address);
    if (module < 0)
    {
        snprintf(out, size, "0x%08X (no known module)", address);
        return;
    }
    snprintf(out, size, "%s+0x%X", s_modules[module].name, static_cast<unsigned>(address - s_modules[module].base));
}

// Called with the main thread running. `ended` is false for the report
// written at the dump, while the game is still frozen.
void Report(double seconds, bool ended)
{
    const size_t samples = s_samples;
    if (samples < 20)
    {
        return;
    }
    std::unordered_map<uint32_t, uint32_t> pcCounts;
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
    if (ended)
    {
        Platform::Print("freeze: the game drew no frame for %.1f s, then carried on; where it was, from %zu samples "
                        "every %lu ms after the first second (send these lines to whoever looks after the game):\n",
            seconds, samples, static_cast<unsigned long>(kTickMs));
    }
    else
    {
        Platform::Print("freeze: no frame for %.0f s so far; where the game has been, from %zu samples every %lu ms "
                        "(send these lines to whoever looks after the game):\n",
            seconds, samples, static_cast<unsigned long>(kTickMs));
    }
    char where[96];
    for (const auto &[address, count] : top(pcCounts, kTopPc))
    {
        Describe(address, where, sizeof(where));
        Platform::Print("freeze: running in %s  %u (%.1f%%)\n", where, count, 100.0 * count / samples);
    }
    for (const auto &[address, count] : top(stackCounts, kTopStack))
    {
        Describe(address, where, sizeof(where));
        Platform::Print("freeze: on the stack %s  %u (%.1f%%)\n", where, count, 100.0 * count / samples);
    }
}

// Writes a small dump of the game to a file, to look at later.
bool WriteDump(char *pathOut, size_t pathSize)
{
    CreateDirectoryA("csgo_gc\\freezes", nullptr);
    SYSTEMTIME t;
    GetLocalTime(&t);
    snprintf(pathOut, pathSize, "csgo_gc\\freezes\\freeze_%04u-%02u-%02u_%02u-%02u-%02u.dmp", t.wYear, t.wMonth, t.wDay,
        t.wHour, t.wMinute, t.wSecond);
    HANDLE file = CreateFileA(pathOut, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
    {
        return false;
    }
    const BOOL ok = s_writeDump(GetCurrentProcess(), GetCurrentProcessId(), file, kDumpType, nullptr, nullptr, nullptr);
    CloseHandle(file);
    if (!ok)
    {
        DeleteFileA(pathOut);
    }
    return ok != FALSE;
}

// The watching thread: notices when no new picture was drawn for too long and
// takes samples of where the game is stuck.
DWORD WINAPI Watch(void *)
{
    int dumps = 0;
    int reports = 0;
    uint32_t dumpedAtFrame = ~0u;
    uint32_t stallFrame = ~0u;  // the frame count when this stall began
    uint64_t stallFrom = 0;     // the last frame's time when this stall began
    uint64_t stallLongest = 0;  // ms
    // The drawn picture count as last seen, when it last moved, and how many
    // times it has moved: added to the hook's own count and time below, so a
    // game still drawing (a paused recording) is never taken for a frozen one.
    bool haveDrawn = false;
    uint32_t drawnSeen = 0;
    uint64_t drawnMovedMs = 0;
    uint32_t drawnMoves = 0;
    FreezeLoadGate load; // is this stall a map load? (21 Dec 2026)
    ScreenChangeGate screen; // or a screen mode change / alt-tab back (22 Dec 2026)
    FirstFrameGate first; // nothing is a freeze before the first frame (23 Dec 2026)
    const uint64_t watchOnMs = GetTickCount64();
    for (;;)
    {
        Sleep(kTickMs);
        ClientQuitTimer::Tick(); // 29 Dec 2026: before anything that can skip the rest of a look
        const uint64_t hookLast = s_lastFrameMs.load();
        if (!hookLast)
        {
            continue; // no frame yet
        }
        const uint64_t now = GetTickCount64();
        const bool screenChange = screen.Look(ReadGameWindow());
        uint32_t drawn;
        if (ReadDrawnFrames(drawn))
        {
            if (haveDrawn && drawn != drawnSeen)
            {
                drawnMovedMs = now;
                drawnMoves++;
            }
            haveDrawn = true;
            drawnSeen = drawn;
        }
        const uint64_t last = drawnMovedMs > hookLast ? drawnMovedMs : hookLast;
        const uint32_t frames = s_frames.load() + drawnMoves;

        // 23 Dec 2026 (FirstFrameGate in freeze_load_gate.h): until a frame has
        // been drawn since the watch started, nothing is a freeze. A start that
        // draws nothing gets a plain line 30 s after the watch came on, and a
        // line and a dump at 90 s.
        const bool firstFrameSeen = first.Look(frames);
        load.Look(now, EngineLoading() || screenChange, firstFrameSeen);
        if (!firstFrameSeen)
        {
            const uint64_t sinceOnMs = now > watchOnMs ? now - watchOnMs : 0;
            const double seconds = static_cast<double>(sinceOnMs) / 1000.0;
            const FirstFrameGate::Note note = first.Waiting(sinceOnMs);
            if (note == FirstFrameGate::Note::Line)
            {
                Platform::Print("frames: stuck before the first frame? no frame drawn %.0f s after the freeze watch came "
                                "on (a line only; a dump at %u s)\n",
                    seconds, FirstFrameGate::kNoFirstFrameDumpMs / 1000);
            }
            else if (note == FirstFrameGate::Note::Dump)
            {
                char path[MAX_PATH];
                if (s_writeDump && dumps < kMostDumpsPerGame && WriteDump(path, sizeof(path)))
                {
                    dumps++;
                    Platform::Print("frames: STUCK BEFORE THE FIRST FRAME: no frame drawn %.0f s after the freeze watch "
                                    "came on; what every thread was doing is saved in %s (send it to whoever looks after the game)\n",
                        seconds, path);
                }
                else
                {
                    Platform::Print("frames: STUCK BEFORE THE FIRST FRAME: no frame drawn %.0f s after the freeze watch "
                                    "came on (no dump written)\n",
                        seconds);
                }
            }
            continue;
        }

        // A stall that has just ended: report it if it was long enough.
        if (stallFrame != ~0u && frames != stallFrame)
        {
            if (stallLongest >= load.ReportFromMs() && reports < kMostReportsPerGame)
            {
                reports++;
                // the stall ran from stallFrom to the frame that ended it
                const uint64_t length = last > stallFrom ? last - stallFrom : stallLongest;
                Report(static_cast<double>(length) / 1000.0, true);
            }
            stallFrame = ~0u;
            stallLongest = 0;
            s_samples = 0;
            load.StallEnds();
        }

        if (now < last || now - last < kSampleFromMs)
        {
            continue; // drawing
        }

        // No frame for over a second: a stall. Sample it.
        if (stallFrame == ~0u)
        {
            stallFrame = frames;
            stallFrom = last;
            s_samples = 0;
            load.StallBegins(last);
        }
        stallLongest = now - last;
        if (reports < kMostReportsPerGame)
        {
            TakeSample();
        }

        if (!s_writeDump || stallLongest < load.DumpFromMs(s_thresholdMs) || frames == dumpedAtFrame)
        {
            continue; // not long enough for a dump, or this freeze already has one
        }
        dumpedAtFrame = frames;
        if (dumps >= kMostDumpsPerGame)
        {
            continue;
        }
        dumps++;
        const double seconds = static_cast<double>(stallLongest) / 1000.0;
        char path[MAX_PATH];
        if (WriteDump(path, sizeof(path)))
        {
            Platform::Print("frames: the game has drawn no frame for %.0f s; what every thread was doing is saved in %s "
                            "(send it to whoever looks after the game)\n",
                seconds, path);
        }
        else
        {
            Platform::Print("frames: the game has drawn no frame for %.0f s; the freeze dump could not be written "
                            "(Windows error %lu)\n",
                seconds, GetLastError());
        }
        // In case the game never comes back and is closed in Task Manager:
        // what the samples show so far is in gc_log.txt either way.
        Report(seconds, false);
    }
}

// Main thread, once (Update). Finds the two engine values EngineLoading reads,
// from the engine's own functions, each checked byte for byte; a function that
// does not match leaves its value out, and the watch works as it did before.
void FindLoadSignals()
{
    // The game's window: made by this (the main) thread, class "Valve001".
    HWND window = nullptr;
    EnumThreadWindows(GetCurrentThreadId(), FindGameWindowStep, reinterpret_cast<LPARAM>(&window));
    s_gameWindow.store(window);
    Platform::Print(window ? "frames: screen mode changes and alt-tab back are left out of the freeze reports like map loads\n"
                           : "frames: the game window was not found; screen mode changes may show as freezes\n");

    using CreateInterfaceFn = void *(*)(const char *, int *);
    HMODULE engine = GetModuleHandleA("engine.dll");
    CreateInterfaceFn create =
        engine ? reinterpret_cast<CreateInterfaceFn>(reinterpret_cast<void *>(GetProcAddress(engine, "CreateInterface")))
               : nullptr;
    void *client = create ? create("VEngineClient014", nullptr) : nullptr;
    uintptr_t begin = 0, end = 0;
    if (!client || !TextRange(engine, begin, end))
    {
        Platform::Print("frames: map loads cannot be told apart (no engine interface); they may show as freezes\n");
        return;
    }
    const uintptr_t base = reinterpret_cast<uintptr_t>(engine);
    const IMAGE_NT_HEADERS *nt =
        reinterpret_cast<const IMAGE_NT_HEADERS *>(base + reinterpret_cast<const IMAGE_DOS_HEADER *>(base)->e_lfanew);
    const uintptr_t imageEnd = base + nt->OptionalHeader.SizeOfImage;
    const auto inImage = [&](uintptr_t at, size_t size) { return at >= base && at + size <= imageEnd; };
    const auto inText = [&](uintptr_t at, size_t size) { return at >= begin && at + size <= end; };
    void **table = *reinterpret_cast<void ***>(client);

    // slot 28, IsDrawingLoadingImage: A0 <flag> C3
    const uintptr_t loading = reinterpret_cast<uintptr_t>(table[28]);
    const uint8_t *code = reinterpret_cast<const uint8_t *>(loading);
    bool haveFlag = false;
    if (inText(loading, 6) && code[0] == 0xA0 && code[5] == 0xC3)
    {
        uintptr_t flag;
        memcpy(&flag, code + 1, 4);
        if (inImage(flag, 1))
        {
            s_loadingFlag.store(flag);
            haveFlag = true;
        }
    }

    // slot 27, IsConnected: A1 <global> 83 B8 08 01 00 00 02 0F 9D C0 C3
    static const uint8_t kAfter[] = { 0x83, 0xB8, 0x08, 0x01, 0x00, 0x00, 0x02, 0x0F, 0x9D, 0xC0, 0xC3 };
    const uintptr_t connected = reinterpret_cast<uintptr_t>(table[27]);
    code = reinterpret_cast<const uint8_t *>(connected);
    bool haveSignon = false;
    if (inText(connected, 5 + sizeof(kAfter)) && code[0] == 0xA1 && memcmp(code + 5, kAfter, sizeof(kAfter)) == 0)
    {
        uintptr_t global;
        memcpy(&global, code + 1, 4);
        if (inImage(global, 4))
        {
            s_clientStateGlobal.store(global);
            haveSignon = true;
        }
    }

    if (haveFlag || haveSignon)
    {
        Platform::Print("frames: map loads are left out of the freeze reports (%s%s%s): a stall during a load is "
                        "reported only past %u s and saved past %u s\n",
            haveFlag ? "loading screen" : "", haveFlag && haveSignon ? " and " : "", haveSignon ? "connection state" : "",
            FreezeLoadGate::kLoadReportFromMs / 1000, FreezeLoadGate::kLoadDumpMs / 1000);
    }
    else
    {
        Platform::Print("frames: map loads cannot be told apart (engine.dll is not the one expected); they may show as "
                        "freezes\n");
    }
}

} // namespace

void WatchDrawnFrames(void **globalsPointer)
{
    s_globalsPointer.store(reinterpret_cast<uintptr_t>(globalsPointer));
}

void FrameDone()
{
    s_lastFrameMs.store(GetTickCount64());
    const uint32_t frames = s_frames.fetch_add(1);
    if (s_started && (frames & 1023) == 0)
    {
        FindModules(); // modules that loaded since (client.dll is there from the start)
    }
}

// Called every tick on the main thread: tells the watcher the game is alive.
void Update()
{
    if (s_started)
    {
        return;
    }
    s_started = true;
    s_mainThreadId = GetCurrentThreadId(); // Update runs on the main thread
    const int seconds = GetConfig().FreezeDumpSeconds();
    if (seconds <= 0)
    {
        Platform::Print("frames: freeze watch off (freeze_dump_seconds 0)\n");
        return;
    }
    // Update runs on the main thread: this is the thread the sampler stops.
    if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &s_mainThread,
            THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, 0))
    {
        s_mainThread = nullptr;
        Platform::Print("frames: freeze sampler off (could not open the main thread)\n");
    }
    s_mainStackBase = reinterpret_cast<uintptr_t>(reinterpret_cast<NT_TIB *>(NtCurrentTeb())->StackBase);
    FindModules();
    FindLoadSignals(); // before the thread starts: it only reads what this found

    HMODULE dbghelp = LoadLibraryA("dbghelp.dll");
    s_writeDump = dbghelp ? reinterpret_cast<MiniDumpWriteDumpFn>(GetProcAddress(dbghelp, "MiniDumpWriteDump")) : nullptr;
    if (!s_writeDump)
    {
        Platform::Print("frames: freeze dumps off (dbghelp.dll has no MiniDumpWriteDump); the sampler still runs\n");
    }
    else
    {
        DeleteOldDumps();
    }
    s_thresholdMs = static_cast<uint64_t>(seconds) * 1000;
    HANDLE thread = CreateThread(nullptr, 64 * 1024, &Watch, nullptr, 0, nullptr);
    if (!thread)
    {
        Platform::Print("frames: freeze watch off (its thread could not start)\n");
        return;
    }
    CloseHandle(thread);
    s_running = true;
    Platform::Print("frames: freeze watch on: a stall over %.1f s gets a short report in this log; no frame for %d s "
                    "also saves what every thread is doing to csgo_gc\\freezes\\ (at most %d a game). Counted from the "
                    "first frame drawn after this line; before it, no frame for %u s gives a line and %u s a dump\n",
        static_cast<double>(FreezeLoadGate::kReportFromMs) / 1000.0, seconds, kMostDumpsPerGame,
        FirstFrameGate::kNoFirstFrameLineMs / 1000, FirstFrameGate::kNoFirstFrameDumpMs / 1000);
}

bool Running()
{
    return s_running;
}

bool OnMainThread()
{
    return s_mainThreadId != 0 && GetCurrentThreadId() == s_mainThreadId;
}

} // namespace ClientFreezeWatch

#else

namespace ClientFreezeWatch
{

void FrameDone()
{
}

void Update()
{
}

void WatchDrawnFrames(void **)
{
}

bool Running()
{
    return false;
}

bool OnMainThread()
{
    return false;
}

} // namespace ClientFreezeWatch

#endif
