#include "stdafx.h"
#include "client_fps_measure.h"

// See client_fps_measure.h (22 Dec 2026).

#if defined(_WIN32) && !defined(_WIN64) && defined(_MSC_VER)

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <windows.h>
#include "client_winchance.h" // RoundLive
#include "config.h"
#include "fps_measure_rules.h"
#include "platform.h"

namespace ClientFpsMeasure
{

namespace
{

// IVEngineClient (VEngineClient014), the slots other files here already use:
constexpr int kIsInGameSlot = 26;         // client_cache_limits_menu_flush.inc
constexpr int kIsLoadingSlot = 28;        // IsDrawingLoadingImage, same file
constexpr int kLevelNameShortSlot = 53;   // same file
constexpr int kIsPlayingDemoSlot = 82;    // client_winchance.cpp
constexpr int kCvarFindVarSlot = 16;      // ICvar::FindVar, client_progress_coach_cvars.inc

const char kReportFile[] = "csgo_gc/fps_report.txt";
const char kReportFileNew[] = "csgo_gc/fps_report.txt.new";

using CreateInterfaceFn = void *(__cdecl *)(const char *name, int *returnCode);

long long Clock()
{
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return now.QuadPart;
}

double ClockRate()
{
    LARGE_INTEGER rate;
    QueryPerformanceFrequency(&rate);
    return static_cast<double>(rate.QuadPart);
}

void *GameInterface(const char *dll, const char *name)
{
    HMODULE module = GetModuleHandleA(dll);
    auto factory = module ? reinterpret_cast<CreateInterfaceFn>(reinterpret_cast<void *>(GetProcAddress(module, "CreateInterface")))
                          : nullptr;
    return factory ? factory(name, nullptr) : nullptr;
}

// --- the settings that matter ---------------------------------------------------

struct Setting
{
    const char *cvar;
    void *found;
    char value[12];
};

Setting s_settings[] = {
    { "fps_max", nullptr, "" },
    { "mat_vsync", nullptr, "" },
    { "mat_queue_mode", nullptr, "" },    // multicore
    { "csm_quality_level", nullptr, "" }, // shadows
    { "gpu_mem_level", nullptr, "" },     // texture detail
    { "cpu_level", nullptr, "" },         // effect detail
    { "gpu_level", nullptr, "" },         // shader detail
    { "mat_antialias", nullptr, "" },
};

// The cvar's text, read the way client_progress_coach_cvars.inc does (parent
// at 28, name at 12, text at 36), inside a guard and with no question to
// Windows. "?" when it cannot be read.
bool CvarText(void *var, const char *name, char *raw, size_t room)
{
    __try
    {
        const uint8_t *parent = *reinterpret_cast<const uint8_t *const *>(static_cast<const uint8_t *>(var) + 28);
        const char *parentName = parent ? *reinterpret_cast<const char *const *>(parent + 12) : nullptr;
        if (!parentName || strcmp(parentName, name) != 0)
        {
            return false;
        }
        const char *text = *reinterpret_cast<const char *const *>(parent + 36);
        size_t length = 0;
        while (text && length + 1 < room && text[length])
        {
            raw[length] = text[length];
            length++;
        }
        raw[length] = '\0';
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

// Reads them all. True when any is not what it was at the last read.
bool ReadSettings()
{
    static void *s_cvars;
    if (!s_cvars)
    {
        s_cvars = GameInterface("vstdlib.dll", "VEngineCvar007");
    }
    bool different = false;
    for (Setting &setting : s_settings)
    {
        if (!setting.found && s_cvars)
        {
            using FindVarFn = void *(__thiscall *)(void *, const char *);
            setting.found = (*reinterpret_cast<FindVarFn **>(s_cvars))[kCvarFindVarSlot](s_cvars, setting.cvar);
        }
        char raw[32] = "";
        char value[sizeof(setting.value)];
        const bool read = setting.found && CvarText(setting.found, setting.cvar, raw, sizeof(raw));
        FpsMeasure::CleanWord(read ? raw : nullptr, value, sizeof(value));
        if (strcmp(value, setting.value) != 0)
        {
            different = true;
            memcpy(setting.value, value, sizeof(value));
        }
    }
    return different;
}

// --- the helper thread ----------------------------------------------------------

constexpr int kLines = 8;       // the last maps of this game run
constexpr size_t kLineRoom = 900;

struct Line
{
    long long id;
    char text[kLineRoom];
};

SRWLOCK s_lock = SRWLOCK_INIT;  // guards s_handed only
Line s_handed;                  // id 0 = nothing waiting
HANDLE s_wake;
volatile LONG s_measuring;      // a map is being measured
volatile LONG s_leastFreeMb;    // in this map, 0 = not known yet

void NoteFreeMemory()
{
    MEMORYSTATUSEX status;
    memset(&status, 0, sizeof(status));
    status.dwLength = sizeof(status);
    if (!GlobalMemoryStatusEx(&status))
    {
        return;
    }
    const LONG freeMb = static_cast<LONG>(status.ullAvailVirtual >> 20);
    const LONG least = InterlockedCompareExchange(&s_leastFreeMb, 0, 0);
    if (least == 0 || freeMb < least)
    {
        // a new map setting it to 0 in between wins
        InterlockedCompareExchange(&s_leastFreeMb, freeMb, least);
    }
}

// Writes the FPS report to a file next to the log.
void WriteReport(const Line *lines)
{
    FILE *file = fopen(kReportFileNew, "wb");
    if (!file)
    {
        return;
    }
    bool good = true;
    for (int i = 0; i < kLines; i++)
    {
        if (lines[i].id)
        {
            good = fprintf(file, "%s\n", lines[i].text) > 0 && good;
        }
    }
    good = fclose(file) == 0 && good;
    if (good)
    {
        MoveFileExA(kReportFileNew, kReportFile, MOVEFILE_REPLACE_EXISTING);
    }
}

// Background thread that writes the report, so the game never waits for the
// disk.
DWORD WINAPI Helper(void *)
{
    static Line s_lines[kLines]; // only this thread touches them; oldest first
    for (;;)
    {
        const bool measuring = InterlockedCompareExchange(&s_measuring, 0, 0) != 0;
        WaitForSingleObject(s_wake, measuring ? 10000 : INFINITE);
        if (InterlockedCompareExchange(&s_measuring, 0, 0))
        {
            NoteFreeMemory();
        }

        static Line s_taken;
        AcquireSRWLockExclusive(&s_lock);
        s_taken = s_handed;
        s_handed.id = 0;
        ReleaseSRWLockExclusive(&s_lock);
        if (!s_taken.id)
        {
            continue;
        }
        int place = 0;
        while (place < kLines && s_lines[place].id && s_lines[place].id != s_taken.id)
        {
            place++;
        }
        if (place == kLines)
        {
            memmove(&s_lines[0], &s_lines[1], sizeof(Line) * (kLines - 1));
            place = kLines - 1;
        }
        s_lines[place] = s_taken;
        WriteReport(s_lines);
    }
}

bool StartHelper()
{
    DeleteFileA(kReportFile); // the last game's; the launcher has read it
    s_wake = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    HANDLE thread = s_wake ? CreateThread(nullptr, 64 * 1024, Helper, nullptr, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr)
                           : nullptr;
    if (!thread)
    {
        return false;
    }
    SetThreadPriority(thread, THREAD_PRIORITY_BELOW_NORMAL);
    CloseHandle(thread);
    return true;
}

// --- the game thread ------------------------------------------------------------

FpsMeasure::Recorder s_recorder;
FpsMeasure::WriteGate s_writeGate;
void *s_engine;
int s_mode = -1; // -1 not decided, 0 off, 1 on, 2 on and timing itself
DWORD s_lastLook;
long long s_mapStarted; // unix time; 0 = no map
char s_map[48];
int s_width, s_height;
bool s_changed;

// True: put the frame right now.
int Decide()
{
    char share[4] = "";
    char filming[4] = "";
    GetEnvironmentVariableA("CS_FPS_SHARE", share, sizeof(share));
    GetEnvironmentVariableA("CS_MOVIE_FILMING", filming, sizeof(filming));
    const int config = GetConfig().FpsReport();
    if (!FpsMeasure::Wanted(config, share, filming))
    {
        // an earlier game's file must not be taken for this one's
        DeleteFileA(kReportFile);
        DeleteFileA(kReportFileNew);
        Platform::Print("fps report: off\n");
        return 0;
    }
    s_engine = GameInterface("engine.dll", "VEngineClient014");
    if (!s_engine || !StartHelper())
    {
        Platform::Print("fps report: off, the game's engine or the helper thread could not be had\n");
        return 0;
    }
    s_recorder = FpsMeasure::Recorder(ClockRate());
    Platform::Print("fps report: on (the player shares it; csgo_gc/fps_report.txt)\n");
    return config == 2 ? 2 : 1;
}

template <typename Answer>
Answer Ask(int slot)
{
    using Fn = Answer(__thiscall *)(void *);
    return (*reinterpret_cast<Fn **>(s_engine))[slot](s_engine);
}

// The game's own window in front? Its inner size as well.
bool InFront(int &width, int &height)
{
    HWND window = GetForegroundWindow();
    DWORD process = 0;
    if (!window || !GetWindowThreadProcessId(window, &process) || process != GetCurrentProcessId())
    {
        return false;
    }
    RECT inner;
    if (GetClientRect(window, &inner))
    {
        width = inner.right;
        height = inner.bottom;
    }
    return true;
}

// False when the helper had the lock: ask again at the next look.
bool HandOver(bool done)
{
    if (!TryAcquireSRWLockExclusive(&s_lock))
    {
        return false;
    }
    char settings[320] = "";
    size_t length = 0;
    for (const Setting &setting : s_settings)
    {
        length += static_cast<size_t>(snprintf(settings + length, sizeof(settings) - length, "%s%s=%s", length ? " " : "",
            setting.cvar, setting.value));
        if (length >= sizeof(settings))
        {
            break;
        }
    }
    FpsMeasure::Result result;
    result.started = s_mapStarted;
    result.done = done;
    result.changed = s_changed;
    result.map = s_map;
    result.width = s_width;
    result.height = s_height;
    result.leastFreeMb = static_cast<unsigned>(InterlockedCompareExchange(&s_leastFreeMb, 0, 0));
    result.settings = settings;
    // A line still waiting for the helper is replaced when it is this map's.
    // One of the map before (left a moment ago) is not thrown away.
    const bool room = s_handed.id == 0 || s_handed.id == s_mapStarted;
    if (room)
    {
        s_handed.id = FpsMeasure::WriteLine(s_handed.text, sizeof(s_handed.text), result,
                          s_recorder.Get(FpsMeasure::kLive), s_recorder.Get(FpsMeasure::kOther))
            ? s_mapStarted
            : 0;
    }
    ReleaseSRWLockExclusive(&s_lock);
    SetEvent(s_wake);
    return room;
}

bool AnythingCounted()
{
    return s_recorder.Get(FpsMeasure::kLive).pictures || s_recorder.Get(FpsMeasure::kOther).pictures;
}

// Returns false when the last line could not be handed over yet.
bool EndMap()
{
    if (s_mapStarted && AnythingCounted())
    {
        s_changed = ReadSettings() || s_changed;
        if (!HandOver(true))
        {
            return false;
        }
    }
    s_mapStarted = 0;
    s_map[0] = '\0';
    s_recorder.Reset();
    InterlockedExchange(&s_measuring, 0);
    return true;
}

// Starts measuring a new map: resets the numbers and notes the settings.
void StartMap(const char *map, DWORD now)
{
    const long long clock = static_cast<long long>(time(nullptr));
    static long long s_lastId;
    s_mapStarted = clock > s_lastId ? clock : s_lastId + 1; // two maps never share an id
    s_lastId = s_mapStarted;
    strncpy_s(s_map, map, _TRUNCATE);
    s_changed = false;
    s_width = 0;
    s_height = 0;
    ReadSettings();
    static bool s_saidNoRounds;
    if (!s_saidNoRounds && ClientWinChance::HearsRounds() < 0)
    {
        s_saidNoRounds = true;
        Platform::Print("fps report: the game's rounds cannot be heard (see \"win chance\" above), so no time counts as a "
                        "live round and matches give no figures\n");
    }
    s_writeGate.Started(now);
    InterlockedExchange(&s_leastFreeMb, 0);
    InterlockedExchange(&s_measuring, 1);
    SetEvent(s_wake);
}

// Checks which map is being played, and starts or ends a measurement when that
// changes.
void Look(DWORD now)
{
    FpsMeasure::State state;
    state.inGame = Ask<bool>(kIsInGameSlot) && !Ask<bool>(kIsLoadingSlot);
    state.recording = state.inGame && Ask<bool>(kIsPlayingDemoSlot);

    char map[sizeof(s_map)] = "";
    if (state.inGame && !state.recording)
    {
        FpsMeasure::CleanWord(Ask<const char *>(kLevelNameShortSlot), map, sizeof(map));
    }
    if (s_mapStarted && strcmp(map, s_map) != 0)
    {
        // left the map (or a recording began)
        s_recorder.Look(now, FpsMeasure::State{});
        if (!EndMap())
        {
            return; // the next look tries again
        }
    }
    if (!map[0])
    {
        s_recorder.Look(now, FpsMeasure::State{});
        return;
    }
    if (!s_mapStarted)
    {
        StartMap(map, now);
        s_recorder.Look(now, FpsMeasure::State{}); // starts the wait after a load
    }

    int width = 0, height = 0;
    state.inFront = InFront(width, height);
    state.roundLive = ClientWinChance::RoundLive();
    if (state.inFront && width >= 320 && height >= 200 && (width != s_width || height != s_height))
    {
        s_changed = s_changed || s_width != 0;
        s_width = width;
        s_height = height;
    }
    s_recorder.Look(now, state);

    if (s_writeGate.Due(now, state.roundLive))
    {
        s_changed = ReadSettings() || s_changed;
        if (AnythingCounted())
        {
            HandOver(false); // not now? then in three minutes, or on leaving
        }
    }
}

// "fps_report" "2" only: what all of this costs, once a minute in the log.
void TimeItself(long long began, bool looked, DWORD now)
{
    static double s_perTick = 1e9 / ClockRate();
    static double s_pictures, s_looks, s_worstLook;
    static unsigned s_pictureCount, s_lookCount;
    static DWORD s_saidAt = now;
    const double took = static_cast<double>(Clock() - began) * s_perTick;
    if (looked)
    {
        s_looks += took;
        s_lookCount++;
        s_worstLook = took > s_worstLook ? took : s_worstLook;
    }
    else
    {
        s_pictures += took;
        s_pictureCount++;
    }
    if (now - s_saidAt >= 60000 && s_pictureCount && s_lookCount)
    {
        Platform::Print("fps report: cost %.0f ns a picture (%u pictures), %.1f us a look (%u looks, worst %.1f us)\n",
            s_pictures / s_pictureCount, s_pictureCount, s_looks / s_lookCount / 1000.0, s_lookCount, s_worstLook / 1000.0);
        s_pictures = s_looks = s_worstLook = 0;
        s_pictureCount = s_lookCount = 0;
        s_saidAt = now;
    }
}

} // namespace

// Called for every picture drawn: adds how long it took to the numbers.
void Picture()
{
    if (s_mode == 0)
    {
        return;
    }
    if (s_mode < 0)
    {
        s_mode = Decide();
        return;
    }
    const long long began = Clock();
    s_recorder.Picture(began);
    const DWORD now = GetTickCount();
    const bool look = FpsMeasure::Recorder::LookDue(now, s_lastLook);
    if (look)
    {
        s_lastLook = now;
        Look(now);
    }
    if (s_mode == 2)
    {
        TimeItself(began, look, now);
    }
}

} // namespace ClientFpsMeasure

#else

namespace ClientFpsMeasure
{
void Picture()
{
}
} // namespace ClientFpsMeasure

#endif
