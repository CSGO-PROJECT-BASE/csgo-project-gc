#include "stdafx.h"
#include "silent_reload.h"
#include "config.h"
#include "gc_message.h"
#include "networking_shared.h"
#include "platform.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>

// See silent_reload.h for what this does and docs/SILENT_RELOAD.md for the
// reasoning and the numbers. The server half is built wherever the refund is
// (Windows csgc.dll for listen servers, the Linux csgo_gc.so); the client half
// only in the 32-bit Windows game.

#if defined(_WIN32) || defined(__linux__)

#include "refund.h"
#include "refund_sdk.h"

#if defined(_WIN32)
#include <windows.h>
#include "quick_table_look.h" // a look through the network tables without asking Windows (26 Dec 2026)
#else
#include <dlfcn.h>
#endif

using namespace RefundSdk;

namespace
{

#include "silent_reload_server_watch.inc" // server: who is holding R, and making a reload silent

#include "silent_reload_server_hearing.inc" // server: who gets sent a silent reload's sounds, and putting the hook in

#if defined(_WIN32)

#include "silent_reload_client_sound.inc" // the player's game: whose reload is silent, and which sounds are reload sounds

#include "silent_reload_radar_noise.inc" // the noise ring on the radar (footsteps, jumps, shots, knife, reload)

#include "silent_reload_client_hook.inc" // the player's game: the sound hook itself, the slowed animation, putting the hook in

#endif // _WIN32

} // namespace

namespace SilentReload
{

// Called every tick on the server: watches players who hold R for a silent
// reload.
void ServerUpdate()
{
    if (!GetConfig().SilentReloadEnabled() || !Refund::GetServerHost(s_serverHost) || !s_serverHost.enabled)
    {
        return;
    }
    if (!s_serverHost.edictList || !s_serverHost.globals || s_hookState < 0)
    {
        return;
    }
    ResolveOffsets();
    if (!s_offsetsOk)
    {
        s_hookState = -1;
        return;
    }
    if (s_hookState == 0)
    {
        TryHook();
    }
}

// From the refund's ServerActivate / LevelShutdown hooks.
void LevelChanged()
{
    for (Player &player : s_players)
    {
        player = Player{};
    }
#if defined(_WIN32)
    for (Verdict &verdict : s_verdicts)
    {
        verdict = Verdict{};
    }
    s_anyVerdict = false;
#endif
}

// Client half. Called every frame from the client's SteamAPI_RunCallbacks hook;
// puts the sound hook in once engine.dll is loaded. Empty everywhere except the
// 32-bit Windows game.
void ClientUpdate()
{
#if defined(_WIN32)
    if (!s_clientTried)
    {
        InstallClient();
    }
    uint8_t *own = RefreshOwnState();
    if (s_anyVerdict)
    {
        UpdateOwnAnimation();
        SweepVerdicts();
    }
    TrackOwnSteps(own);
    TrackOwnReload();
    PublishNoise();
#endif
}

// A k_EMsgNetworkSilentReload from our game server (networking_client.cpp).
void ClientMessage(GCMessageRead &message)
{
    const uint32_t version = message.ReadUint32();
    const uint32_t index = message.ReadUint32();
    const uint32_t ms = message.ReadUint32();
    const uint32_t volume = message.ReadUint32();
    const uint32_t level = message.ReadUint32();
    const uint32_t radius = message.ReadUint32();
    if (!message.IsValid() || version != kMessageVersion)
    {
        return;
    }
    // the animation speed, from 11 Dec 2026 servers only
    const uint32_t animRate = message.ReadUint32();
    const float speed = message.IsValid() ? animRate / 1000.0f : 0.0f;
#if defined(_WIN32)
    FindFields();
    ApplyVerdict(static_cast<int>(index), ms / 1000.0f, volume / 1000.0f, static_cast<int>(level),
        static_cast<float>(radius), speed);
#else
    (void)speed;
    (void)index;
    (void)ms;
    (void)volume;
    (void)level;
    (void)radius;
#endif
}

} // namespace SilentReload

#else // neither Windows nor Linux (the macOS build has no refund)

namespace SilentReload
{
void ServerUpdate() {}
void LevelChanged() {}
void ClientUpdate() {}
void ClientMessage(GCMessageRead &) {}
} // namespace SilentReload

#endif
