#pragma once

// Two small changes to how the game draws the CS:GO Project Stats screen,
// made in the player's own game because both are drawn by client.dll itself
// and no style file reaches them:
//
//   * The body picture (where shots landed) is filled in blue, CS:GO
//     Project's colour, instead of green.
//   * The weapon graph is scaled to the best kills-per-death among the
//     weapons shown, so the best weapon reaches the edge and the others are
//     in proportion to it. It used to be scaled to a fixed 2.0, so every
//     weapon at 2 or better was drawn the same length.
namespace ClientStatsLook
{
// Called every frame from the client's SteamAPI_RunCallbacks hook. Installs
// itself once client.dll is loaded. Compiles to an empty function on every
// build except the 32-bit Windows game.
void Update();
} // namespace ClientStatsLook
