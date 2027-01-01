#include "stdafx.h"
#include "client_paused_frames.h"
#include "client_film_smoothing.h"
#include "paused_frame_gate.h"
#include "platform.h"

// See client_paused_frames.h.
//
// client.dll (the 2023 build, image base 0x10000000), checked 21 Dec 2026:
//   VClient018 is g_HLClient (0x14DFFE80), its table 0x10BBF924.
//   Entry 37, CHLClient::FrameStageNotify, 0x10262B20, starts:
//     55 8B EC                  push ebp / mov ebp,esp
//     8B 0D xx xx xx xx         mov ecx,[...]
//     8B 01 8B 80 74 01 00 00   the engine call before the switch
//     FF D0 A2 xx xx xx xx
//     8B 45 08 83 F8 07         mov eax,[stage] / cmp eax,7
// engine.dll calls it with 5 (FRAME_RENDER_START) before drawing the view and
// with 6 (FRAME_RENDER_END) after it, from the same drawing function
// (0x10137346 and 0x101373D2), which runs for every drawn picture, paused or
// not. Entry 37 is checked to be in client.dll's code and to start with the
// bytes above (the x's are not compared); otherwise nothing is hooked.

#if defined(_WIN32) && !defined(_WIN64)

#include <windows.h>
#include <cstring>
#include "client_movie_layers.h"
#include "client_first_shot_ready.h"
#include "client_item_prewarm.h"
#include "client_stickers.h"
#include "client_winchance.h"
#if defined(CSGC_FPS_MEASURE)
#include "client_fps_measure.h"
#endif

namespace ClientPausedFrames
{

namespace
{

constexpr int kFrameStageNotifySlot = 37;
constexpr int kFrameRenderEnd = 6;

// What entry 37 must start with; 0x100 = any byte.
const uint16_t kFrameStageNotifyStart[] = { 0x55, 0x8B, 0xEC, 0x8B, 0x0D, 0x100, 0x100, 0x100, 0x100, 0x8B, 0x01, 0x8B,
    0x80, 0x74, 0x01, 0x00, 0x00, 0xFF, 0xD0, 0xA2, 0x100, 0x100, 0x100, 0x100, 0x8B, 0x45, 0x08, 0x83, 0xF8, 0x07 };

using CreateInterfaceFn = void *(__cdecl *)(const char *name, int *returnCode);
using FrameStageNotifyFn = void(__thiscall *)(void *self, int stage);

PausedFrameGate s_gate;
FrameStageNotifyFn s_og;
DWORD s_mainThread;
bool s_done;      // hooked, or given up
bool s_inside;    // the four pieces are running from a picture
DWORD s_lastTry;
int s_tries;
unsigned s_runs;  // pictures the four pieces ran from, for the log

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

void RunPictureWork()
{
    // the same order as in the callbacks hook (steam_hook.cpp)
    ClientMovieLayers::Update();
    ClientStickers::Update();
    ClientItemPrewarm::Update();
}

// Runs for every stage of every picture: skips the expensive work while a
// recording is paused.
void __fastcall Hk_FrameStageNotify(void *self, void *, int stage)
{
    if (stage == 5 && GetCurrentThreadId() == s_mainThread) ClientFilmSmoothing::BeforePicture(); // 30 Dec 2026, no flicker in films
    s_og(self, stage);
    ClientFirstShotReady::Stage(stage); // 30 Dec 2026, "first_shot_ready"
    if (stage != kFrameRenderEnd || s_inside || GetCurrentThreadId() != s_mainThread)
    {
        return;
    }
#if defined(CSGC_FPS_MEASURE)
    // 22 Dec 2026: how the game runs, counted only when the player shares it
    // (client_fps_measure.h). One clock reading and one store a picture.
    ClientFpsMeasure::Picture();
#endif
    if (!s_gate.DrawEnd(GetTickCount(), [] { return ClientWinChance::InGame() && ClientWinChance::PlayingDemo(); }))
    {
        return;
    }
    s_inside = true;
    if (s_runs++ == 0)
    {
        Platform::Print("paused frames: the game draws with no frame ticking (a paused recording): skins, stickers, "
                        "charms and bots' skins go on being made from the drawn pictures\n");
    }
    RunPictureWork();
    s_inside = false;
}

// Finds the game's frame function and points it at ours.
void Install()
{
    HMODULE client = GetModuleHandleA("client.dll");
    if (!client)
    {
        return;
    }
    s_done = true; // one go once client.dll is there
    auto factory = reinterpret_cast<CreateInterfaceFn>(reinterpret_cast<void *>(GetProcAddress(client, "CreateInterface")));
    void *baseClient = factory ? factory("VClient018", nullptr) : nullptr;
    void **table = baseClient && Readable(baseClient, 4) ? *reinterpret_cast<void ***>(baseClient) : nullptr;
    const char *why = nullptr;
    if (!table || !Readable(table + kFrameStageNotifySlot, sizeof(void *)))
    {
        why = "the game client's table";
    }
    else if (!InCode(client, table[kFrameStageNotifySlot]))
    {
        why = "entry 37 (already pointing out of client.dll)";
    }
    else
    {
        const uint8_t *code = static_cast<const uint8_t *>(table[kFrameStageNotifySlot]);
        if (!Readable(code, sizeof(kFrameStageNotifyStart) / sizeof(kFrameStageNotifyStart[0])))
        {
            why = "FrameStageNotify (not readable)";
        }
        for (size_t i = 0; !why && i < sizeof(kFrameStageNotifyStart) / sizeof(kFrameStageNotifyStart[0]); i++)
        {
            if (kFrameStageNotifyStart[i] <= 0xFF && code[i] != kFrameStageNotifyStart[i])
            {
                why = "FrameStageNotify's first bytes";
            }
        }
    }
    DWORD old;
    if (!why && !VirtualProtect(table + kFrameStageNotifySlot, sizeof(void *), PAGE_READWRITE, &old))
    {
        why = "the table could not be written";
    }
    if (why)
    {
        Platform::Print("paused frames: not hooked, %s does not match this client.dll; a paused recording makes "
                        "nothing new, as before\n", why);
        return;
    }
    s_mainThread = GetCurrentThreadId();
    s_og = reinterpret_cast<FrameStageNotifyFn>(table[kFrameStageNotifySlot]);
    table[kFrameStageNotifySlot] = reinterpret_cast<void *>(&Hk_FrameStageNotify);
    VirtualProtect(table + kFrameStageNotifySlot, sizeof(void *), old, &old);
    Platform::Print("paused frames: hooked (skins and charms keep coming while a recording is paused)\n");
}

} // namespace

// From the Steam callbacks hook, each run, before the four pieces. Puts the hook
// in when client.dll is there (tried every 500 ms). True: leave the four pieces
// out this run.
bool SkipPictureWork()
{
    if (!s_done)
    {
        // not every frame: GetModuleHandle takes the loader lock
        const DWORD now = GetTickCount();
        if (s_tries < 600 && now - s_lastTry >= 500)
        {
            s_lastTry = now;
            s_tries++;
            Install();
        }
    }
    return s_gate.Callbacks(GetTickCount());
}

} // namespace ClientPausedFrames

#else

namespace ClientPausedFrames
{
bool SkipPictureWork()
{
    return false;
}
} // namespace ClientPausedFrames

#endif
