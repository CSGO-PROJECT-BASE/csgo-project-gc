#pragma once

// Faster sines and cosines in the game's two busiest maths functions
// (3 Dec 2026).
//
// client.dll's AngleQuaternion and AngleMatrix turn angles into the rotations
// the game draws every player, weapon and bone with. They are the two
// heaviest functions in client.dll in the FPS benchmark, and nearly all of
// their time is the x87 "fsincos" instruction, which is very slow on modern
// processors. This swaps both, and four more of the same family
// (AngleQuaternion for degrees, AngleIMatrix and both AngleVectors), for
// copies that give the same results with a faster way of working out the
// sines and cosines. Each call takes about a quarter of the time.
// Measured on 3 Dec 2026: about 2.3% more FPS in the benchmark.
//
// It checks the copies against the game's own functions first, and changes
// nothing if they ever differ by more than one step of a float. gc_log.txt
// says what it did and how much quicker each call is.
// "fast_sincos" "0" in csgo_gc/config.txt turns it off.
//
// Windows 32-bit game only; empty everywhere else.
namespace ClientFastSinCos
{
// Called every frame from the client's SteamAPI_RunCallbacks hook. Does its
// work once, as soon as client.dll is loaded.
void Update();
} // namespace ClientFastSinCos
