#pragma once

#include "leftover_server_rules.h"

// The rules for a map asked for while a left-over server is still running
// (client_held_map.h, 25 Dec 2026). Pure, so tools/held_map_rules_tests.cpp
// can test them on any computer.
namespace HeldMap
{

constexpr int kHostStopping = 5;    // engine host state: the server is being stopped
constexpr unsigned kGiveUpMs = 5000;

// Whether this "map" command must wait for the server to stop first.
// stopAsked: our own fix has told the server to stop and it has not yet.
// The loading screen is not asked about: right after a refusal it can still be
// up. A map that is loading normally has a signon state above 0, a running
// match is "in game", so neither is ever held.
inline bool MustWait(const LeftoverServer::Facts &f, bool stopAsked)
{
    if (!f.readable || f.inGame || f.playingDemo || f.signonState != LeftoverServer::kNotConnecting)
    {
        return false;
    }
    if (f.hostState == LeftoverServer::kHostRun && f.hostNextState == LeftoverServer::kHostRun)
    {
        return f.serverState >= LeftoverServer::kServerRunning;
    }
    // being stopped: only when it was us, a player's own "disconnect" is left alone
    return stopAsked && (f.hostState == kHostStopping || f.hostNextState == kHostStopping)
        && (f.hostState == LeftoverServer::kHostRun || f.hostState == kHostStopping)
        && (f.hostNextState == LeftoverServer::kHostRun || f.hostNextState == kHostStopping);
}

enum class Next
{
    Wait,
    Start,     // the server is gone: hand the map to the game now
    StartLate, // it did not stop in time: hand it over all the same, as if never held
    Drop       // the player is already on the way into something else
};

inline Next WhatNow(const LeftoverServer::Facts &f, unsigned heldForMs)
{
    if (f.readable && (f.signonState != LeftoverServer::kNotConnecting || f.inGame || f.playingDemo))
    {
        return Next::Drop;
    }
    if (f.readable && f.serverState < LeftoverServer::kServerRunning && f.hostState == LeftoverServer::kHostRun
        && f.hostNextState == LeftoverServer::kHostRun)
    {
        return Next::Start;
    }
    return heldForMs >= kGiveUpMs ? Next::StartLate : Next::Wait;
}

} // namespace HeldMap
