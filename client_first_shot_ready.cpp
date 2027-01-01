#include "stdafx.h"
#include "client_first_shot_ready.h"
#include "client_winchance.h" // InGame, PlayingDemo
#include "config.h"
#include "platform.h"

// See client_first_shot_ready.h. The way of drawing comes from client_shader_warmup.cpp (24 Dec 2026, FPS copy),
// which was never run in a game; that one takes every effect material, this one a short list.
//
// Numbers read from materialsystem.dll (SHA-256 011e6fb57fa1856a, the same file as in the original game):
//   IMaterialSystem "VMaterialSystem080": 86 first, 87 next, 88 invalid, 89 get material, 115 the drawing object
//   drawing object (table +0x9ED88): 1 release, 40 set viewport, 41 get viewport (+0x3CB20, x y wide tall),
//     49 set fog mode (0 none, 1 linear), 53 get fog mode, 114 flat square (+0x3C290, 14 values), 119 save and
//     120 put back the drawing area (the game's own pair). All looked up in the queued one too (table +0x9A414).
//   material: 0 name, 12 hold, 13 let go, 21 has a proxy, 24 and 25 wants a copy of the screen, 42 is the error one
// The file is known by its build stamp and size, so a different file means nothing is drawn.
//
// Why the viewport is made 2 by 2 first: these materials read more values per corner than a flat square gives, so
// where the square lands is not certain. The card draws nothing outside the viewport, wherever it lands.

#if defined(_WIN32) && !defined(_WIN64) && defined(_MSC_VER)

#include <cstdint>
#include <cstring>
#include <iterator>
#include <windows.h>

namespace ClientFirstShotReady
{

namespace
{

// What the shots of all guns, their hits on every surface and blood draw. Made from the game's own effect files
// (particles/weapons/cs_weapon_fx.pcf, impact_fx.pcf, blood) and items_game.txt. The game's own names.
const char *const kMaterials[] = {
    "particle/particle_muzzleflashx",
    "particle/vistasmokev1/vistasmokev4_nearcull",
    "particle/particle_glow_04",
    "particle/particle_spark",
    "particle/fire_particle_4/fire_particle_4",
    "particle/particle_flares/particle_flare_004",
    "particle/vistasmokev1/vistasmokev1_emods",
    "particle/vistasmokev1/vistasmokev1",
    "particle/smoke1/smoke1",
    "particle/particle_glow_04_additive",
    "particle/particle_muzzleflash2",
    "particle/particle_muzzleflash4",
    "particle/particle_flares/particle_flare_004b_mod_ob",
    "particle/beam_smoke_01",
    "particle/muzzleflashcloud",
    "particle/beam_taser",
    "particle/bendibeam",
    "effects/fleck_cement1",
    "particle/particle_smokegrenade",
    "particle/particle_debris_burst/particle_debris_burst_001",
    "effects/spark",
    "particle/particle_glow_03",
    "particle/star_ob",
    "particle/impact/fleks",
    "particle/vistasmokev1/vistasmokev1_emods_impactdust",
    "particle/particle_smokegrenade_sc",
    "particle/particle_debris_burst/particle_debris_burst_002_add",
    "particle/sparks/sparks",
    "particle/particle_flares/particle_flare_001_nodepth_noz",
    "particle/vistasmokev1/vistasmokev4_emods_nocull",
    "particle/dirt_splash/dirt_splash",
    "particle/particle_smokegrenade2",
    "particle/particle_debris_burst/particle_debris_burst_002",
    "particle/water_splash/water_splash",
    "particle/particle_ring_wave_12",
    "particle/particle_glow_01",
    "particle/headshot/headshot",
    "particle/pebble1/particle_pebble_1",
    "particle/spray1/spray1",
    "particle/blood_core",
    "effects/blood_drop",
    "particle/smoke1/smoke1_nearcull2",
};
constexpr int kCount = static_cast<int>(std::size(kMaterials));

constexpr DWORD kFileStamp = 0x63DC3DE4; // materialsystem.dll's build stamp
constexpr DWORD kFileSize = 0x114000;    // and its size in memory

constexpr int kStageDrawingStarts = 5; // FRAME_RENDER_START
constexpr int kMsFirstMaterial = 86, kMsNextMaterial = 87, kMsInvalidMaterial = 88, kMsGetMaterial = 89;
constexpr int kMsGetRenderContext = 115;
constexpr int kCtxRelease = 1, kCtxViewport = 40, kCtxGetViewport = 41, kCtxFogMode = 49, kCtxFlatSquare = 114;
constexpr int kCtxGetFogMode = 53, kCtxSaveArea = 119, kCtxPutAreaBack = 120;
constexpr int kMatGetName = 0, kMatHold = 12, kMatLetGo = 13, kMatHasProxy = 21, kMatScreenA = 24, kMatScreenB = 25;
constexpr int kMatIsError = 42;

constexpr int kPicturesBefore = 5;     // pictures of the map before the first
constexpr int kPerPicture = 2;         // materials a picture (each drawn twice)
constexpr int kTestEvery = 20;         // "2": one material every so many pictures
constexpr unsigned kFreeFloorMb = 500; // nothing under this much free memory

enum class State
{
    Unknown,
    Off,
    On,
};

State s_state = State::Unknown;
int s_mode;
void *s_materials;
void *s_found[kCount]; // held from the look until drawn
int s_next;            // the next of the list
bool s_looked, s_finished, s_inMap;
int s_pictures, s_drawn, s_leftOut;
unsigned s_freeAtStart;
double s_ms;

template <typename T> T Slot(void *object, int index)
{
    return reinterpret_cast<T>((*reinterpret_cast<void ***>(object))[index]);
}

unsigned FreeMb()
{
    MEMORYSTATUSEX status{};
    status.dwLength = sizeof(status);
    return GlobalMemoryStatusEx(&status) ? static_cast<unsigned>(status.ullAvailVirtual >> 20) : 0u; // not known: none
}

double NowMs()
{
    LARGE_INTEGER frequency, now;
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&now);
    return static_cast<double>(now.QuadPart) * 1000.0 / static_cast<double>(frequency.QuadPart);
}

// Seconds since 1970, to put the log lines beside the frame times of a test.
double WallSeconds()
{
    FILETIME time;
    GetSystemTimeAsFileTime(&time);
    const uint64_t ticks = (static_cast<uint64_t>(time.dwHighDateTime) << 32) | time.dwLowDateTime;
    return static_cast<double>(ticks) / 1.0e7 - 11644473600.0;
}

// The game's name against ours: any case, either slash.
bool SameName(const char *game, const char *ours)
{
    for (; *game && *ours; game++, ours++)
    {
        const char g = *game == '\\' ? '/' : static_cast<char>(*game >= 'A' && *game <= 'Z' ? *game + 32 : *game);
        if (g != *ours)
        {
            return false;
        }
    }
    return !*game && !*ours;
}

// Checks that everything the first shot warm-up needs is there, then turns it
// on.
void Start()
{
    s_state = State::Off;
    s_mode = GetConfig().FirstShotReady();
    if (s_mode != 1 && s_mode != 2)
    {
        return; // off says nothing
    }
    HMODULE module = GetModuleHandleA("materialsystem.dll");
    const auto *base = reinterpret_cast<const uint8_t *>(module);
    const auto *header = module
        ? reinterpret_cast<const IMAGE_NT_HEADERS *>(base + reinterpret_cast<const IMAGE_DOS_HEADER *>(base)->e_lfanew)
        : nullptr;
    if (!header || header->FileHeader.TimeDateStamp != kFileStamp || header->OptionalHeader.SizeOfImage != kFileSize)
    {
        Platform::Print("first shot ready: off, materialsystem.dll is not the file this was made for\n");
        return;
    }
    using CreateInterfaceFn = void *(__cdecl *)(const char *, int *);
    auto factory = reinterpret_cast<CreateInterfaceFn>(reinterpret_cast<void *>(GetProcAddress(module, "CreateInterface")));
    s_materials = factory ? factory("VMaterialSystem080", nullptr) : nullptr;
    if (!s_materials)
    {
        Platform::Print("first shot ready: off, the game's materials were not found\n");
        return;
    }
    s_state = State::On;
    Platform::Print("first shot ready: on (\"first_shot_ready\" \"%d\"), %d effect materials\n", s_mode, kCount);
}

// One walk through the materials the game has loaded; ours are held. Loads nothing.
void Look()
{
    auto next = Slot<unsigned short(__thiscall *)(void *, unsigned short)>(s_materials, kMsNextMaterial);
    auto get = Slot<void *(__thiscall *)(void *, unsigned short)>(s_materials, kMsGetMaterial);
    const auto end = Slot<unsigned short(__thiscall *)(void *)>(s_materials, kMsInvalidMaterial)(s_materials);
    auto handle = Slot<unsigned short(__thiscall *)(void *)>(s_materials, kMsFirstMaterial)(s_materials);
    for (int guard = 0; handle != end && guard < 70000; handle = next(s_materials, handle), guard++)
    {
        void *material = get(s_materials, handle);
        const char *name = material ? Slot<const char *(__thiscall *)(void *)>(material, kMatGetName)(material) : nullptr;
        if (!name || (_strnicmp(name, "particle", 8) != 0 && _strnicmp(name, "effects", 7) != 0))
        {
            continue;
        }
        for (int i = 0; i < kCount; i++)
        {
            if (!s_found[i] && SameName(name, kMaterials[i]))
            {
                Slot<void(__thiscall *)(void *)>(material, kMatHold)(material);
                s_found[i] = material;
                break;
            }
        }
    }
}

void LetGo(int i)
{
    if (s_found[i])
    {
        Slot<void(__thiscall *)(void *)>(s_found[i], kMatLetGo)(s_found[i]);
        s_found[i] = nullptr;
    }
}

bool Drawable(void *material)
{
    return !Slot<bool(__thiscall *)(void *)>(material, kMatIsError)(material)
        && !Slot<bool(__thiscall *)(void *)>(material, kMatHasProxy)(material)
        && !Slot<bool(__thiscall *)(void *, bool)>(material, kMatScreenA)(material, false)
        && !Slot<bool(__thiscall *)(void *, bool)>(material, kMatScreenB)(material, false);
}

// The next few of the list, in the corner the picture is about to be drawn over.
void DrawSome(int howMany)
{
    void *context = Slot<void *(__thiscall *)(void *)>(s_materials, kMsGetRenderContext)(s_materials);
    if (!context)
    {
        return;
    }
    auto viewport = Slot<void(__thiscall *)(void *, int, int, int, int)>(context, kCtxViewport);
    auto fogMode = Slot<void(__thiscall *)(void *, int)>(context, kCtxFogMode);
    auto square = Slot<void(__thiscall *)(void *, void *, int, int, int, int, float, float, float, float, int, int, void *,
        int, int)>(context, kCtxFlatSquare);
    int x = 0, y = 0, wide = 0, tall = 0;
    Slot<void(__thiscall *)(void *, int *, int *, int *, int *)>(context, kCtxGetViewport)(context, &x, &y, &wide, &tall);
    if (wide > 2 && tall > 2) // else not a picture of the screen: these wait for the next one
    {
        const int oldFog = Slot<int(__thiscall *)(void *)>(context, kCtxGetFogMode)(context);
        Slot<void(__thiscall *)(void *)>(context, kCtxSaveArea)(context);
        viewport(context, 0, 0, 2, 2);
        for (; howMany > 0 && s_next < kCount; s_next++)
        {
            void *material = s_found[s_next];
            const bool draw = material && Drawable(material);
            if (draw)
            {
                for (int fog = 0; fog <= 1; fog++)
                {
                    fogMode(context, fog);
                    square(context, material, 0, 0, 2, 2, 0.0f, 0.0f, 1.0f, 1.0f, 2, 2, nullptr, 1, 1);
                }
                s_drawn++;
                howMany--;
            }
            else
            {
                s_leftOut++;
            }
            if (s_mode == 2)
            {
                Platform::Print("first shot ready: %.3f picture %d, %s %s\n", WallSeconds(), s_pictures, kMaterials[s_next],
                    draw ? "drawn" : material ? "left out (not a plain one)" : "not loaded by this map");
            }
            LetGo(s_next);
        }
        fogMode(context, oldFog);
        Slot<void(__thiscall *)(void *)>(context, kCtxPutAreaBack)(context);
    }
    Slot<int(__thiscall *)(void *)>(context, kCtxRelease)(context);
}

void LeaveMap()
{
    for (int i = 0; i < kCount; i++)
    {
        LetGo(i);
    }
    s_inMap = s_looked = s_finished = false;
    s_next = s_pictures = s_drawn = s_leftOut = 0;
    s_ms = 0;
}

} // namespace

// From the FrameStageNotify hook, main thread, after the game's own work for
// that stage.
void Stage(int stage)
{
    if (stage != kStageDrawingStarts || s_state == State::Off)
    {
        return;
    }
    if (s_state == State::Unknown)
    {
        Start();
        if (s_state != State::On)
        {
            return;
        }
    }
    if (!ClientWinChance::InGame())
    {
        if (s_inMap)
        {
            LeaveMap();
        }
        return;
    }
    if (!s_inMap)
    {
        s_inMap = true;
        s_freeAtStart = FreeMb();
        s_finished = ClientWinChance::PlayingDemo() || s_freeAtStart < kFreeFloorMb;
        if (s_finished)
        {
            Platform::Print("first shot ready: nothing this map (a recording, or only %u MB free)\n", s_freeAtStart);
        }
    }
    if (s_finished || ++s_pictures < kPicturesBefore || (s_mode == 2 && s_pictures % kTestEvery != 0))
    {
        return;
    }
    const double began = NowMs();
    if (!s_looked)
    {
        s_looked = true;
        Look();
    }
    DrawSome(s_mode == 2 ? 1 : kPerPicture);
    s_ms += NowMs() - began;
    if (s_next >= kCount)
    {
        s_finished = true;
        Platform::Print("first shot ready: %.3f done, %d drawn, %d left out, picture %d of the map, %.1f ms on the game's "
                        "own thread, free memory %u MB (%u MB when the map began)\n",
            WallSeconds(), s_drawn, s_leftOut, s_pictures, s_ms, FreeMb(), s_freeAtStart);
    }
}

void OnLevelShutdown()
{
    if (s_inMap)
    {
        LeaveMap();
    }
}

} // namespace ClientFirstShotReady

#else

namespace ClientFirstShotReady
{
void Stage(int)
{
}
void OnLevelShutdown()
{
}
} // namespace ClientFirstShotReady

#endif
