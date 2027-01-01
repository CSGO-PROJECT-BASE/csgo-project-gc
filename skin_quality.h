#pragma once

// Skin quality (31 Oct 2026): the player's weapon-skin composites stored
// lossless and mip-mapped properly. docs/SKIN_QUALITY.md has the whole story;
// the short version:
//
//   * Every skin is composited at run time into an RGBA8888 image, then
//     stored as DXT5 by the fast runtime compressor (block seams and hue
//     shifts on fine patterns, most visible in inspect), and its mip chain --
//     what the gun in hand is drawn from -- is made with a 2x2 box filter in
//     sRGB space (soft, dark, aliased).
//   * This keeps the player's own composites (1024 and up: the local player's
//     weapons and gloves, and the inspect panel) as uncompressed BGRA8888
//     ("skins_lossless"), and makes every composite's mip chain with
//     composite_mips.cpp: a Kaiser filter in linear light plus a mild unsharp
//     mask on the diffuse ("skins_mip_filter", "skins_mip_sharpen").
//
// Four call-into-csgc.dll changes in materialsystem.dll, each found by the
// bytes around it (the three format choices of one composite, and the
// GenerateMipmaps call on the composite thread), all or nothing per feature.
// Windows 32-bit game only; empty everywhere else.
namespace SkinQuality
{
// Called every frame from the client's SteamAPI_RunCallbacks hook. Installs
// itself once materialsystem.dll is loaded, then does nothing.
void Update();
} // namespace SkinQuality
