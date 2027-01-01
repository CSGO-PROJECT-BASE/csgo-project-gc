#pragma once

// The GC's link with the match server (networking_client.cpp), tidied
// (22 Dec 2026, switch "gc_link_tidy"). Pure C++, tested by
// tools/gc_link_rules_tests.cpp.
//
// WHAT WAS LOOSE. The player's GC talks to the match server's GC over Steam's
// own message links (ISteamNetworkingMessages), keyed by Steam ID: the GC
// keeps no pointer to a Steam connection. When the player leaves, the game
// cancels its sign-in ticket and the GC closes its channel to that server.
// Two ways a link was still left open for Steam to time out later, at the
// menu (where the crash files of 22 Dec put Steam's own networking crashes,
// 30 to 150 seconds after the match):
//   1. Any game server's link request was accepted at any time, also after
//      the player had left. The match server's GC sends a keep-alive to every
//      player still on its list and reopens a dropped link (SendKeepalives);
//      one sent in the moment between the player leaving and the server
//      noticing reopened a link nobody would ever use or close.
//   2. A link accepted from a server whose sign-in was never matched to a
//      ticket (no k_EMsgNetworkConnect, or a ticket mismatch) was never
//      closed at all.
// With the switch on: a game server's request is accepted only while the game
// holds a sign-in ticket (it is connected or connecting to a server), and is
// turned down at once otherwise; and when the last ticket is cancelled every
// link accepted since is closed by us.

namespace GcLinkRules
{

enum class Request
{
    Ignore, // not a game server: not ours to answer (as before)
    Accept,
    TurnDown, // close it now instead of leaving it waiting
};

inline Request OnRequest(bool fromGameServer, bool tidyOn, unsigned ticketsHeld)
{
    if (!fromGameServer)
    {
        return Request::Ignore;
    }
    if (!tidyOn || ticketsHeld > 0)
    {
        return Request::Accept;
    }
    return Request::TurnDown;
}

// After a ticket is cancelled: close every link accepted since the last
// time, once no ticket is left (the player is in no server).
inline bool CloseAllAfterCancel(bool tidyOn, unsigned ticketsLeft, unsigned linksAccepted)
{
    return tidyOn && ticketsLeft == 0 && linksAccepted > 0;
}

} // namespace GcLinkRules
