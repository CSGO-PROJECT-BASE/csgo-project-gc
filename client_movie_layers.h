#pragma once

// CS:GO Project's own movie layers (12 Dec 2026), for the launcher's
// Montage Maker. Our own version of what HLAE's mirv_streams does, so players
// never need HLAE.
//
//   green  - a clean green screen: the map, sky, props and marks on walls are
//            drawn solid green; players, guns, hands, gloves, skins, STICKERS
//            and charms are drawn as normal (HLAE's green screen paints our
//            stickers green, because they are decals); smoke, sparks and other
//            effects are not drawn.
//   depth  - a depth picture: everything is drawn with the game's own DebugDepth
//            shader (the way HLAE's depth stream does it), black right in
//            front of the camera and white at 2000 game units (or
//            "setinfo cs_movie_depth_far <units>"); the sky is white.
//   gun    - the gun in your hands (hands, gloves, skin, stickers) and nothing
//            else: the rest, other players included, solid green. The gun in
//            your hands is told apart by the game's DepthRange(0, 0.1) around it.
//   (none) - the game as normal.
//
// HOW. Every material the game is about to draw with goes through
// IMatRenderContext::Bind (and the auto-bind of GetDynamicMesh / Ex). While a
// layer is on, those three are given our own plain materials instead
// (csgo/materials/csgo_project/movie_*.vmt), chosen by the material's
// texture group and name -- the method HLAE's streams use, written here.
//
// WHEN. Only ever on in a game the launcher started for filming
// (CS_MOVIE_FILMING=1 in the game's environment, set only for that one start)
// AND while that game is playing a recording (IVEngineClient::IsPlayingDemo).
// In any other game, or at any other moment, nothing is hooked or changed.
// The layer is picked with "setinfo cs_movie_layer green|depth|gun|none", which
// the filming settings do.
//
// Windows 32-bit game only; empty everywhere else.
namespace ClientMovieLayers
{
// Every frame, on the game's main thread (steam_hook.cpp).
void Update();
} // namespace ClientMovieLayers
