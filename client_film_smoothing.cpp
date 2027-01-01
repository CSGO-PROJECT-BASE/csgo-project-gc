// Keeps the camera gliding while a film is made slower than real time, so
// montages do not flicker. Only while a recording plays and host_framerate is
// set.

#include "stdafx.h"
#include "client_film_smoothing.h"

#if defined(_WIN32) && !defined(_WIN64)

#include <windows.h>
#include <cstdlib>
#include <cstring>
#include "client_winchance.h"
#include "platform.h"

// See client_film_smoothing.h.
//
// engine.dll (the 2023 build), checked 30 Dec 2026: CNetChan's table entry 22,
// GetTimeSinceLastReceived, 0x10256D30, starts:
//   55 8B EC 51                 push ebp / mov ebp,esp / push ecx
//   F3 0F 10 81 [offset]        movss xmm0,[ecx+0x10C]   last heard, a float
//   F2 0F 10 0D [address]       movsd xmm1,[net_time]    now, a double
//   0F 5A C0 F2 0F 5C C8        now minus last heard
// The offset and the address are taken from there.

namespace ClientFilmSmoothing
{

namespace
{

constexpr int kEngineGetNetChannelInfo = 78;
constexpr int kNetTimeSinceLastReceived = 22;
constexpr int kCvarFindVar = 16;
constexpr int kConVarParent = 28;
constexpr int kConVarText = 36;

using CreateInterfaceFn = void *(__cdecl *)(const char *name, int *returnCode);

bool s_lookedUp;
bool s_gaveUp;
bool s_told;
void *s_engine;
const uint8_t *s_hostFramerate; // the parent ConVar
const uint8_t *s_engineBegin;
const uint8_t *s_engineEnd;
void **s_table;                 // the connection class whose function was checked
uint32_t s_lastHeardOffset;
const double *s_now;

void *Interface(const char *module, const char *name)
{
    HMODULE handle = GetModuleHandleA(module);
    auto factory = handle
        ? reinterpret_cast<CreateInterfaceFn>(reinterpret_cast<void *>(GetProcAddress(handle, "CreateInterface")))
        : nullptr;
    return factory ? factory(name, nullptr) : nullptr;
}

bool InEngine(const void *address, size_t size)
{
    const auto *at = static_cast<const uint8_t *>(address);
    return at >= s_engineBegin && at < s_engineEnd && size <= static_cast<size_t>(s_engineEnd - at);
}

// Finds the engine interfaces this needs.
bool LookUp()
{
    if (s_lookedUp)
    {
        return s_engine && s_hostFramerate;
    }
    s_lookedUp = true;
    HMODULE engine = GetModuleHandleA("engine.dll");
    void *cvars = Interface("vstdlib.dll", "VEngineCvar007");
    if (!engine || !cvars)
    {
        return false;
    }
    s_engineBegin = reinterpret_cast<const uint8_t *>(engine);
    const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(s_engineBegin);
    const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(s_engineBegin + dos->e_lfanew);
    s_engineEnd = s_engineBegin + nt->OptionalHeader.SizeOfImage;

    using FindVarFn = void *(__thiscall *)(void *, const char *);
    const auto *var = static_cast<const uint8_t *>(
        (*reinterpret_cast<FindVarFn **>(cvars))[kCvarFindVar](cvars, "host_framerate"));
    s_hostFramerate = var ? *reinterpret_cast<const uint8_t *const *>(var + kConVarParent) : nullptr;
    s_engine = Interface("engine.dll", "VEngineClient014");
    return s_engine && s_hostFramerate;
}

// host_framerate is only ever set while a film is made.
bool Filming()
{
    const char *text = *reinterpret_cast<const char *const *>(s_hostFramerate + kConVarText);
    return text && atof(text) > 0.0;
}

// Takes the two places out of the connection's own function, once a class.
bool CheckTable(void **table)
{
    if (table == s_table)
    {
        return true;
    }
    if (!InEngine(table, (kNetTimeSinceLastReceived + 1) * sizeof(void *)))
    {
        return false;
    }
    const auto *code = static_cast<const uint8_t *>(table[kNetTimeSinceLastReceived]);
    static const uint8_t kStart[] = { 0x55, 0x8B, 0xEC, 0x51, 0xF3, 0x0F, 0x10, 0x81 };
    static const uint8_t kMiddle[] = { 0xF2, 0x0F, 0x10, 0x0D };
    static const uint8_t kAfter[] = { 0x0F, 0x5A, 0xC0, 0xF2, 0x0F, 0x5C, 0xC8 };
    if (!InEngine(code, 27) || memcmp(code, kStart, sizeof(kStart)) != 0
        || memcmp(code + 12, kMiddle, sizeof(kMiddle)) != 0 || memcmp(code + 20, kAfter, sizeof(kAfter)) != 0)
    {
        return false;
    }
    uint32_t offset;
    const double *now;
    memcpy(&offset, code + 8, sizeof(offset));
    memcpy(&now, code + 16, sizeof(now));
    if (offset == 0 || offset > 0x4000 || (offset & 3) != 0 || !InEngine(now, sizeof(*now)))
    {
        return false;
    }
    s_lastHeardOffset = offset;
    s_now = now;
    s_table = table;
    return true;
}

} // namespace

// Main thread, before the game draws a picture (client_paused_frames.cpp).
void BeforePicture()
{
    if (s_gaveUp || !ClientWinChance::PlayingDemo())
    {
        return;
    }
    if (!LookUp())
    {
        s_gaveUp = true;
        Platform::Print("film smoothing: not on, the game's parts were not found; films are as before\n");
        return;
    }
    if (!Filming())
    {
        return;
    }
    using GetNetChannelInfoFn = void *(__thiscall *)(void *);
    void *connection = (*reinterpret_cast<GetNetChannelInfoFn **>(s_engine))[kEngineGetNetChannelInfo](s_engine);
    if (!connection)
    {
        return;
    }
    if (!CheckTable(*reinterpret_cast<void ***>(connection)))
    {
        s_gaveUp = true;
        Platform::Print("film smoothing: not on, the connection does not look as expected; films are as before\n");
        return;
    }
    const float now = static_cast<float>(*s_now);
    memcpy(static_cast<uint8_t *>(connection) + s_lastHeardOffset, &now, sizeof(now));
    if (!s_told)
    {
        s_told = true;
        Platform::Print("film smoothing: on while this film is made (the camera keeps gliding however slowly it is drawn)\n");
    }
}

} // namespace ClientFilmSmoothing

#else

namespace ClientFilmSmoothing
{
void BeforePicture()
{
}
} // namespace ClientFilmSmoothing

#endif
