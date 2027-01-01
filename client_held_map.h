#pragma once

// A map asked for in the first second after a refusal (25 Dec 2026).
//
// client_leftover_server.h stops the server a refused load leaves behind, but
// only after about 1.25 s. A "map" command before that was turned into a map
// change on the empty server (loading for ever), seen in the tests of 25 Dec
// 2026. One that comes while the server is being stopped is kept as well.
//
// So the game's own "map" command is asked first: with a left-over server
// still there, the server is stopped, the request is kept, and it is given to
// the game as soon as the server is gone. Every other "map" goes straight to
// the game. "connect" needs nothing: the engine stops the server itself there.
// Same switch: "stop_leftover_server".
namespace ClientHeldMap
{
// Once a frame, after ClientLeftoverServer::Update().
void Update();
} // namespace ClientHeldMap
