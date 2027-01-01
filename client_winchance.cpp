#include "stdafx.h"
#include "client_winchance.h"
#include "client_first_shot_ready.h"
#include "composite_fix.h"
#include "platform.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

// ===========================================================================
// The round and the message (no Windows in this half)
// ===========================================================================

namespace WinChance
{

#include "client_winchance_round.inc" // the sums: following a round, the chance after each kill and bomb event, the message

} // namespace WinChance

// ===========================================================================
// The game side (32-bit Windows game only)
// ===========================================================================

#if defined(_WIN32) && !defined(_WIN64)

#include <chrono>
#include <windows.h>
#include "quick_table_look.h" // a look through the network tables without asking Windows (26 Dec 2026)

namespace
{

#include "client_winchance_game_events.inc" // the game side: what each side bought, hearing the round's events, sending the graph

#include "client_winchance_install.inc" // start-up: finding the game's code, the map-change hook, switching the graph on

} // namespace

namespace ClientWinChance
{

// Called every tick: sets the win chance graph up once the game's DLL is loaded.
void Update()
{
    static bool s_done;
    static bool s_enabled;
    if (s_done)
    {
        if (s_enabled && s_sendPending && Clock::now() >= s_sendAt)
        {
            s_sendPending = false;
            Send();
        }
        return;
    }

    // not every frame: GetModuleHandle takes the loader lock
    static Clock::time_point nextAttempt;
    const auto now = Clock::now();
    if (now < nextAttempt)
    {
        return;
    }
    nextAttempt = now + std::chrono::milliseconds{ 500 };

    HMODULE client = GetModuleHandleA("client.dll");
    if (!client || !GetModuleHandleA("engine.dll"))
    {
        // a dedicated server never loads client.dll; keep looking on the client
        return;
    }

    s_done = true;
    s_enabled = Install(client);
    if (!s_hearsRounds)
    {
        s_hearsRounds = -1;
    }
}

bool RoundLive()
{
    return s_liveRound.Live(Seconds());
}

int HearsRounds()
{
    return s_hearsRounds;
}

void SetLevelChangeCallback(void (*callback)())
{
    s_levelChangeCallback = callback;
}

// Which side a player is on, by Steam id: 2 = T, 3 = CT, 0 = not known (not
// spawned or moved to a team on this map yet, a spectator, or the events are not
// being heard).
int TeamOf(uint64_t xuid)
{
    if (xuid == 0)
    {
        return 0;
    }
    for (const SideSeen &side : s_sides)
    {
        if (side.xuid == xuid)
        {
            return side.team;
        }
    }
    return 0;
}

bool InGame()
{
    if (!s_engine)
    {
        return true;
    }
    using IsInGameFn = bool(__thiscall *)(void *);
    return (*reinterpret_cast<IsInGameFn **>(s_engine))[26](s_engine); // IVEngineClient::IsInGame
}

bool PlayingDemo()
{
    if (!s_engine)
    {
        return false;
    }
    using IsPlayingDemoFn = bool(__thiscall *)(void *);
    // IVEngineClient::IsPlayingDemo: the slot client_progress and client_movie_layers already ask
    return (*reinterpret_cast<IsPlayingDemoFn **>(s_engine))[82](s_engine);
}

} // namespace ClientWinChance

#else // not the 32-bit Windows game

namespace ClientWinChance
{

void Update()
{
}

bool RoundLive()
{
    return false;
}

int HearsRounds()
{
    return -1;
}

void SetLevelChangeCallback(void (*)())
{
}

bool InGame()
{
    return true;
}

bool PlayingDemo()
{
    return false;
}

int TeamOf(uint64_t)
{
    return 0;
}

} // namespace ClientWinChance

#endif
