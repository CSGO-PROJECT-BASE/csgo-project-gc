#pragma once

// Sound that follows the Windows playback device (22 Dec 2026).
//
// WHY. The game picks its playback device when its sound starts and never
// looks again. engine.dll does ask Windows to tell it about device changes,
// but every one of its answers is empty (its CMMNotificationClient: four
// functions of "return 0"), and the check it has for "the default device is
// another one now" compares against a number that never changes. Measured on
// the live files, 22 Dec 2026, in a bot match:
//
//   the Windows default moved to another device   the game kept playing on
//                                                 the old one for good
//   the device in use switched off (a headset     XAudio2 reported the error,
//   unplugged, Bluetooth dropped)                 the engine restarted its
//                                                 sound by itself and was on
//                                                 the new default within 3 s
//
// The crash analyst's research of the same day counted 3 game closes inside
// XAudio2_7.dll in 28 days at one address; that address is XAudio's own stop
// after "SimpList: non-growable list ran out of room for new elements".
// Nothing here is shown to fix those three: none was reproduced, and an
// unplugged device still goes the engine's own way.
//
// WHAT. The engine already has a complete sound restart of its own for when
// XAudio2 reports an error: the error callbacks write 1 to one number in the
// engine's data, and its sound update on the main thread sees it and runs
// the same restart as the snd_restart console command (which players cannot
// use: it needs sv_cheats). This file listens to Windows the way the engine
// meant to, and writes that same 1 when the engine is not on the device it
// should be on. No hook, no game code changed, no call into the engine: one
// number of the engine's own, written from the game's main thread. Which
// device the engine is on is read from the engine's own device list.
//
// WHEN (client_sound_device_rules.h). After Windows has been quiet for a
// second and a half the engine is asked which device it plays on. If that is
// already the right one (it restarted by itself, or the default went back)
// nothing is done. If the default moved and the old device still works: at
// the next moment no round is being played (freeze time, round end, warm-up,
// the menu, a recording), at the latest four minutes on, which is longer
// than any round. Never in a game the Montage Maker started for filming
// (CS_MOVIE_FILMING is 1): that game is left exactly as stock. Never
// while a map is loading. A player who picked a device in the game's own
// sound settings keeps it: the default moving does nothing then.
//
// NEVER for a lost device. That is the engine's own job and it does it. In
// the tests of 22 Dec 2026 (ten unplug and replug rounds in one game) the
// first version of this file asked for a restart when the engine had not
// moved off a lost device after 1.5 s, and on the fifth round that froze the
// game: XAudio2 2.7 had locked itself up over the loss and the restart's
// voice Stop waited on it for good (freeze file kept with the test results).
// So nothing is asked for from the moment the engine's device is lost until
// the engine is seen on another device, nor while the engine's device is not
// a working one. A sound format change on the engine's device, and device
// notes that came too fast to keep, count as a loss too. A device that
// dropped and came back with the engine still on it counts as lost until
// the game's own sound is heard on it again (Windows' level meter), which
// a locked-up XAudio2 cannot do. Every restart this file asks for is on a
// healthy device.
//
// GOING BACK IS LIMITED (23 Dec 2026). A plain default change, where the old
// device still works, is always followed. Going back to a device the game
// LOST earlier is done only when that device has been steady for 20 seconds,
// and at most twice a game; after that the sound stays where it is, as the
// stock game does. Reason: each time the game sits on a flaky device again
// its next drop is one more real loss, and about 1 loss in 18 locks XAudio2
// 2.7 up for good (silent until the game is restarted, and a hang when the
// match is left). The stock game meets one loss a game at most. In the ten
// unplug test of 23 Dec the lock-up came at unplug 6; the freeze file shows
// Windows' own device notice thread stuck inside XAudio2, so after a lock-up
// this file hears nothing more and does nothing more.
//
// "sound_device_follow" in csgo_gc/config.txt: 1 (default) on, 0 off (the
// stock behaviour: sound stays on the device the game started on).
//
// Windows 32-bit game only; empty everywhere else.
namespace ClientSoundDevice
{
// Called every frame from the client's SteamAPI_RunCallbacks hook, on the
// game's main thread. Starts listening once, a few seconds in; after that it
// is one number read a frame unless Windows has just reported a change.
void Update();
} // namespace ClientSoundDevice
