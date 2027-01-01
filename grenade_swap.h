#pragma once

// A grenade let go and then swapped away from is still thrown (13 Dec 2026).
//
// In CS:GO, letting go of the mouse button starts the throw animation and
// sets the grenade to leave the hand 0.1 seconds later
// (CBaseCSGrenade::StartGrenadeThrow, m_fThrowTime = curtime + 0.1). Switching
// weapon inside that 0.1 seconds calls CBaseCSGrenade::Holster, which clears
// m_fThrowTime, so the grenade never leaves: the player sees the throw
// animation, keeps the grenade and has thrown nothing. CS2 throws it.
//
// Server only (the Linux game servers' csgo_gc.so, and csgc.dll when the game
// is a listen server for offline games). Rides on the refund's server
// interfaces. Swaps the Holster slot in the vtable of every grenade class
// (flashbang, HE, smoke, molotov, incendiary, decoy, tactical awareness,
// snowball). When a grenade is put away with its throw already started (the
// button let go, m_fThrowTime set, the pin no longer held), the hook does
// what the grenade would have done 0.1 seconds later -- takes one grenade
// off the player (RemoveAmmo) and calls the grenade's own ThrowGrenade --
// and then lets the game's Holster run as normal. That Holster then removes
// the grenade from the player's hands if it was their last one, exactly as
// the game always does.
//
// A grenade still held (pin pulled, button down) is put away as before, with
// no throw. A dead player, or a grenade being dropped rather than switched
// from, never throws.
//
// Off switch: "grenade_swap_throw" "0" in the server's GC config.txt.
// Notes: docs/GRENADE_SWAP.md.
namespace GrenadeSwap
{
// Called every frame from Refund::Update once the refund's server
// interfaces are up; puts the hook in the first time a real player is on
// the server.
void ServerUpdate();
} // namespace GrenadeSwap
