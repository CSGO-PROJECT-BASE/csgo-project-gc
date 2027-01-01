#pragma once

// The player-ID trace, run less often (24 Oct 2026).
//
// Every frame, C_CSPlayer::ClientThink calls C_CSPlayer::UpdateIDTarget, which
// fires a TraceRay from the eye to find the player under the crosshair (the
// name that pops up when you aim at someone; it reads mp_playerid,
// mp_playerid_delay and mp_playerid_hold). In the 24 Oct timedemo profile it
// ran once per frame -- 71,654 calls for 82,813 frames, 0.27 ms each -- and
// came to about 7% of the game thread, the single most expensive call
// ClientThink makes.
//
// The answer only feeds a name label and the friendly-fire hover, so it does
// not need refreshing 300+ times a second. This lets the call through at most
// "playerid_hz" times a second (config.txt, default 60) and skips it in
// between; the label then lags the crosshair by at most one interval
// (~17 ms at 60). "playerid_hz" "0" turns the throttle off.
//
// How: the one `call` to UpdateIDTarget in ClientThink is found by the bytes
// around it and redirected into a thunk in this DLL -- the same kind of change
// client_inventory_order.cpp makes. UpdateIDTarget itself is untouched.
//
// Windows 32-bit game only; empty everywhere else.

namespace ClientPlayerId
{
// Called every frame from the client's SteamAPI_RunCallbacks hook. Installs
// itself once client.dll is loaded.
void Update();
} // namespace ClientPlayerId
