# Silent reload (CS2 style)

Added 11 December 2026. Code: `silent_reload.cpp` and `silent_reload.h`, plus small hooks in `refund.cpp`, `networking_client.cpp`, `steam_hook.cpp`, `config.h` and `config.cpp`.

## How CS2 does it

Valve added silent reload on 22 September 2026 (the Rush Hour update).

- Tap R and you get the normal, fast, loud reload.
- Hold R and the reload turns silent. It takes a lot longer. Valve only says "quite a bit longer". Community tests put it at roughly twice as long. One test timed an AK at about 2.47 seconds normally and about 4.73 seconds silent, which is about 1.9 times.
- Valve fixed a few leaks afterwards. On 24 September, tapping R before holding it gave a slightly faster silent reload, and silent reloads let shotguns fire faster than normal. On 25 September, loud reload sounds could carry on during a silent reload. On 8 October, the Desert Eagle still made a sound. On 28 October, the first sound of a reload could still be heard, and Valve added a Hold or Toggle setting.
- Valve has never given a list of times per gun, or a figure for how quiet it is.

## How CS:GO Project does it

- **Hold R for 0.18 seconds** and the reload turns silent. A normal tap is shorter than that, so tapping works the same as before.
- **The reload takes 1.9 times as long**, measured from the start of the reload, the same as the CS2 tests. An AK goes from about 2.4 to about 4.6 seconds. The first-person animation is slowed to match, so the magazine goes in when the gun is ready.
- **Once it has turned silent, it stays silent** even if you let go of R. That stops anyone using it to hide the start of a fast reload. This is also the "tap before holding" leak Valve had to fix, which cannot happen here, because the longer time is always worked out from the start of the reload.
- **Other players hear it quieter and from much closer.** Only players within 500 units (about 12.5 metres, a third of the 1500 units a normal reload carries) are sent the sounds at all. Those players hear them at 33% volume (the owner's choice on 11 Dec 2026: a third of the range and a third of the volume) and at 55 dB at most instead of the normal 65 dB, so they fade out much sooner with distance.
- **The player reloading hears their own reload quietly too**, as a sign it worked.
- **The very first sound waits for the decision.** On a couple of guns (MP5-SD, Dual Berettas) the first reload sound comes before the 0.18 seconds are up. While R is still down and the decision is not made yet, that sound is held back, so it cannot give away a reload that then turns silent. This is the "first sound" leak Valve fixed on 28 October.
- **Shell-by-shell shotguns are left alone**: Nova, XM1014 and Sawed-Off. Their reload is a loop of short shell inserts, not one long reload. The MAG-7 uses a magazine, so it can be reloaded silently.
- **Bots never reload silently.** They never hold R.
- There is no Toggle setting yet. Hold is the only way, which is CS2's default.

## How the game plays reload sounds (found 11 December 2026)

This is what made the server able to decide who hears a silent reload.

- The sounds of a reload live in the first-person (view model) model files as client sound events (event 5004). For example, the AK's reload has its magazine-out sound at 0.30 seconds, magazine-in at 1.00 and bolt at 1.67. The third-person models and the player animations have no sounds in them at all.
- Other players hear your reload because **the server** plays those same events on its own copy of your view model while you reload. Each one is sent to nearby players as a "weapon sound" user message (message 69). This is server.dll's weapon handler at 0x105A1F10, which only does it while the weapon is reloading.
- So the server can simply not send those messages to players who are too far away. A player's own game cannot get them back, even if it has been tampered with.
- The old "reload effect" user message is never sent by this build of the server.

## The server half

This runs on the Linux game servers (csgo_gc.so) and in offline games (csgc.dll on a listen server).

- It rides on the refund's server interfaces, like the grenade sky feature does.
- It hooks `CBasePlayer::ProcessUsercmds` through the CCSPlayer vtable. The address is checked before anything is changed.:
  - server.dll: vtable 0x108FCC20, slot 477, function 0x1032AE50
  - server.so: vtable 0x12BE8D4, slot 478, function 0x7D3A40
- From the newest command it sees whether R is down.
- It reads the weapon's `m_bInReload`, which is not a network value. It sits 0x79 after `m_flNextPrimaryAttack` in both the Windows and Linux server libraries (0x9B1 and 0x9C1).
- The game finishes a reload once `m_bInReload` is set and the time has reached `m_flNextPrimaryAttack` (server.dll 0x101E97B8). So making a reload silent moves that time later. It also moves the secondary attack time, the weapon idle time and the player's `m_flNextAttack` if they were set to the same end time. Then it slows the view model's `m_flPlaybackRate` to match.
- Who hears it: the refund's `SendUserMessage` hook now asks `SilentReload` about every user message.
  - For a weapon sound message about a player who is silent reloading, it hands the engine a recipient list with only the players inside the radius.
  - While R is down and the reload is still undecided, it holds the sound back.
  - The player is found in the message by their entity index followed by their own position. That way the same code works with both compilers' layouts.
- Every player's game is also told, over the GC's own network channel (`k_EMsgNetworkSilentReload`), that this player's reload is silent and for how long, with the volume, sound level and radius to use. A reload cut short (weapon switch, death) sends "over".

## The client half (players' csgc.dll only)

- Hooks `IEngineSoundClient003` slot 5 in engine.dll. This is the EmitSound that takes a sound level. It was checked at a call site in client.dll (0x10363649), where the arguments after the volume are the sound level and then the seed.
- While a player's reload is silent, that player's weapon handling sounds are made quieter. It checks the sound against the player entity, or the owner of the weapon or view model it comes from. Shots and drawing a gun are never touched.
- The radius is checked again on this side too, from where the player is standing, or the player they are watching once dead.
- All the numbers come from the server. Nothing in a player's own config.txt changes how loud anyone else's silent reload is.

## Settings (server's GC config.txt, all optional)

| Key | Default | What it does |
|---|---|---|
| silent_reload | 1 | 0 turns the whole thing off |
| silent_reload_hold | 0.18 | Seconds R must be held before the reload turns silent |
| silent_reload_time | 1.9 | How many times longer a silent reload takes |
| silent_reload_volume | 0.33 | Volume of the sounds, from 0 to 1 |
| silent_reload_soundlevel | 55 | Loudest the sounds may be, in dB. The game's own are 65. Lower carries less far |
| silent_reload_radius | 500 | Players further away than this, in game units, are not sent the sounds at all |
| silent_reload_log | 1 | 0 stops the one line per silent reload in the log |

## What to look for in the logs

Server log lines:

- `silentreload: fields: ...` should show no "missing".
- `silentreload: reload sounds go only to players close by`
- `silentreload: on (hold R 0.18s, reload x1.90, ...)`
- One line per silent reload, for example: `silentreload: player 3, weapon_ak47: 2.43s reload now 4.62s (animation x0.48), silent reload 1 (sounds held 0, narrowed 1)`

Player gc_log lines:

- `silentreload: sound hook in`
- `silentreload: sound fields: ...` the first time a silent reload is heard.

## Not tested yet in a real game

Everything above was found in the game files and checked by compiling for Windows and Linux. It has not yet been played. The things to check in a real game:

1. Hold R with an AK. The reload should take about 4.6 seconds and the animation should look slowed, not jumpy.
2. A tap should still give the normal reload.
3. A second player close by should hear it quietly. One further away than about 11 metres should hear nothing.
4. The ammo count should not flicker at the normal reload time.


## Tested in the game, 11 December 2026 (local game with bots)

- Holding R made the reload quiet: only a faint magazine click is heard by the player.
- The gun cannot fire before the silent reload's end (about 4.7 s for the AK). Tried at about 3 and 4 seconds: no shot. About 5 seconds: shot.
- The magazine count goes up partway through, when the magazine visibly goes in, like a normal reload. That is the game's own behaviour.
- Found and fixed: switching away after the magazine went in and drawing the gun again let it fire about a second after the draw, so a silent reload plus a quick switch was faster than waiting. Now a gun switched away from after its magazine went in cannot fire before the silent reload would have ended (Player::lockHandle / lockUntil, set in EndReload, kept in Watch). Cut short before the magazine went in, nothing changes. Checked from the match recording: after the fix the first shot came about 4.8 s after the reload started.
- The player's m_flNextAttack is now stretched in proportion with the reload (it was only moved when it matched the weapon's end time; in the test it did match, so this makes no difference for the AK but covers guns where it does not).

## Fix 11 December 2026 evening: the animation jumped at the start

The owner's clip at 18:12 showed it with the Glock. About a quarter of a second into a silent reload, the gun lifted, snapped back to where it started, then lifted again. On a gun whose magazine comes out early, the magazine would drop out twice.

Why: the reload starts at normal speed on the player's screen, and the server only knows it is silent once R has been held long enough. When the server then sent the slower speed, the player's own game threw away the part of the animation it had already played and started it again.

What changed:

- The server still slows its own copy of the animation. That copy is what times the reload sounds other players are sent, so those are still slowed. But it no longer marks it as changed, so the new speed is never sent to anyone's game.
- The message that says a reload is silent now carries the animation speed as a seventh number. The player's own game (UpdateOwnAnimation in silent_reload.cpp) slows its own first-person animation to that speed when the message arrives. It puts the speed back to normal once the animation changes (the reload is over or was cut short) or the message runs out.
- So the first moment of the reload plays at normal speed and then it slows down, with no jump back.
- If the player's game ever cannot do this, the animation just plays at normal speed and the gun still cannot fire until the silent reload's end. There is never a jump.
- A game from before this fix only reads the first six numbers, so it keeps working, just without the slowed animation.
