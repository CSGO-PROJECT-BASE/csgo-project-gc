#pragma once

// NO CAMERA FLICKER IN FILMS (30 Dec 2026).
//
// A server recording holds a new state 32 times a second, and the game glides
// between two states. It stops gliding as soon as it has heard nothing from
// the "server" for half a second of REAL time (client.dll, the function at
// 0x101E99B0, compares INetChannelInfo::GetTimeSinceLastReceived with 0.5): a
// guard for a lost connection. A film is drawn far slower than real time. At
// 400 pictures a second one state lasts 12.5 pictures; at 16 drawn a second
// that is 0.8 s. So for the last pictures of every state the gliding went off
// and the camera leapt ahead, and back with the next state: the flicker.
//
// Before each drawn picture this sets the connection's "last heard" time to
// now, so the guard stays quiet. ONLY while a recording plays AND
// host_framerate is set, which is how a film is made. Never in a match, and
// not while somebody just watches a recording.
//
// Where the two values lie is read out of the game's own function each time
// the game starts. If that function does not look as expected, nothing is
// done and films are as before. No code and no game file is changed.
//
// 32-bit Windows game only; empty elsewhere.
namespace ClientFilmSmoothing
{
// Main thread, before the game draws a picture (client_paused_frames.cpp).
void BeforePicture();
} // namespace ClientFilmSmoothing
