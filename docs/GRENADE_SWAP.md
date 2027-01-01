# A grenade let go is still thrown when you swap straight away (13 Dec 2026)

## What players saw

Letting go of the mouse plays the throw, but if you switched weapon a moment later the grenade was never thrown. You kept it, and nothing left your hand.

## Why

In CS:GO, letting go of the button sets the grenade to leave the hand 0.1 seconds later (CBaseCSGrenade::StartGrenadeThrow puts m_fThrowTime at the time now plus 0.1). Switching weapon inside that 0.1 seconds calls CBaseCSGrenade::Holster, which sets m_fThrowTime back to 0, so the throw never happens. This is stock CS:GO. CS2 throws it.

## The fix

grenade_swap.cpp, server side (csgo_gc.so on the servers, csgc.dll for offline games). The Holster slot of every grenade type's vtable is swapped for our own. When a grenade is put away with its throw already started (button let go, m_fThrowTime above 0, pin no longer held), and the player is alive and switching to another weapon, our hook does what the game would have done 0.1 seconds later:

1. takes one grenade off the player (the game's own RemoveAmmo), then
2. calls the grenade's own ThrowGrenade.

Then the game's Holster runs as normal. If that was the player's last grenade of that type, the game removes it from their hands, as it always does.

A grenade still held (pin pulled, button down) is put away as before. A grenade being dropped, or a dead player, never throws.

## The numbers (checked 13 Dec 2026)

| | server.dll (Windows) | server.so (servers) |
|---|---|---|
| Holster slot | 294 (0x1058EC20) | 300 (0xD329F0) |
| ThrowGrenade slot | 460 (0x1058FE20) | 466 (0xD31500) |
| RemoveAmmo | 0x101E1C70 | 0x5CFC80 |
| call to RemoveAmmo inside ItemPostFrame | 0x1058F793 | 0xD33A8B |
| m_fThrowTime / m_bPinPulled | 0xAF4 / 0xAF2 | 0xB04 / 0xB02 |
| m_iPrimaryAmmoType / m_hOwner | 0x95C / 0x930 | 0x96C / 0x940 |

Grenade vtables, in the order of kClassNames (flashbang, HE, smoke, molotov, incendiary, decoy, tactical awareness, snowball): Windows 0x1094D204, 0x1094D9AC, 0x109539F4, 0x109501C0, 0x10950938, 0x1094B924, 0x10951F98, 0x1095417C; Linux 0x12F8910, 0x12F9AB0, 0x13010B4, 0x1304C18, 0x13053C8, 0x1305BF8, 0x13064B8, 0x12F9100.

Before anything is changed, the hook checks every vtable slot, the call to RemoveAmmo and the field offsets from the send tables against these numbers. If any differ, it stays off and says so in the log.

## Switches

- "grenade_swap_throw" "0" in the server's GC config.txt turns it off.
- "grenade_swap_log" "0" stops the log line for each saved throw.

## Log lines

- grenadeswap: on, a grenade let go is thrown even if you swap straight away (8 types)
- grenadeswap: thrown on the swap (N so far)
