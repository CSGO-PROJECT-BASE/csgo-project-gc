#pragma once

#include <cstddef>
#include <cstdint>

// Mip chains for the game's weapon-skin composites (31 Oct 2026).
//
// The game composites a skin into an RGBA8888 scratch image and then calls
// the VTF library's GenerateMipmaps() on it: a plain 2x2 box filter, run in
// sRGB space. The gun in your hands is drawn from mips 1-3 of that chain, so
// their quality is what you see in hand, and a box filter in sRGB space is
// the softest, darkest chain the engine can make. Every texture shipped on
// disk got vtex's Kaiser ("nice") filter instead; composites miss out only
// because they are made at run time.
//
// This makes the chain vtex would have made, and a little better:
//
//   * mip 1 is filtered straight from mip 0 with a Kaiser-windowed sinc and
//     each later mip from the one before it with the same kernel (measured
//     within 44 dB of filtering every level from the source, at a seventh of
//     the cost; the box chain is 22 dB from either);
//   * colour is filtered in linear light (sRGB in, sRGB out) when the
//     composite is sRGB, so mips keep their brightness and saturation;
//   * an optional, mild unsharp mask on mips 1..sharpenMips (never on alpha,
//     which the shader reads as a mask) gives the look of a negative LOD bias
//     without the aliasing, and only on skins.
//
// Pure C++17, no engine or platform dependency: the same translation unit
// runs in the game (on the composite worker thread, through a redirected call
// in materialsystem.dll) and in tools/composite_mips_test.cpp on a PC or in
// a Linux sandbox, which is how the filter was checked and timed.
namespace CompositeMips
{

struct Options
{
    bool srgb = true;         // colour channels are sRGB-encoded (the diffuse composite); false for linear data (the exponent map)
    float sharpen = 0.3f;     // unsharp-mask amount on mips 1..sharpenMips; 0 = off. 0.3 is subtle, 0.6 is obvious, above 1 rings
    int sharpenMips = 3;      // the last mip that is sharpened (mip 1 = half size). Smaller mips are left alone
    bool sharpenAlpha = false; // never for the game's composites: alpha is a mask there
};

// Fills mips 1..mipCount-1 from mip 0.
//
//   mip0       RGBA8888, width x height, row stride width*4
//   mips       mips[i] receives mip i (width>>i x height>>i, at least 1x1),
//              RGBA8888, tightly packed; mips[0] may be null (it is not written)
//   mipCount   how many levels there are INCLUDING mip 0
//
// width and height must be powers of two (the composites always are). Safe to
// call from any thread; allocates small scratch buffers (a ring of kernel
// rows, about 192 KB for a 2048 composite, since 1 Dec 2026; one ring per
// band of rows since 5 Dec 2026) and frees them before returning.
// Returns false only on a bad argument, in which case nothing was written.
bool Generate(const uint8_t *mip0, int width, int height, uint8_t *const *mips, int mipCount, const Options &options);

// The game's own filter, for the A/B dump and the tests: 2x2 box in whatever
// space the bytes are in (sRGB for the diffuse), each mip from the previous
// one. Same arguments as Generate.
bool GenerateBox(const uint8_t *mip0, int width, int height, uint8_t *const *mips, int mipCount);

// How many levels a width x height chain has, down to 1x1 (what the VTF
// library allocates for TEXTUREFLAGS_ALL_MIPS).
int MipCountFor(int width, int height);

// Spread over cores (5 Dec 2026). Each level's rows are shared between the
// calling thread and a small pool of worker threads; the bytes are exactly
// what one thread makes.
//
// How many extra threads: 0 = the calling thread only, -1 = automatic (the
// default: half the processor's threads less one, at most 3).
void SetWorkers(int workers);

// Called once on each worker thread as it starts (the game lowers the
// thread's priority there, so the workers never slow the game down).
void SetWorkerStartHook(void (*hook)());

// Every piece of work runs through this when it is set: it calls
// fn(context, index) and answers false if that faulted. The game wraps it in
// a structured exception guard, as it does the whole of Generate, so a
// texture freed under a worker cannot take the game down (Generate then
// returns false and the game's own filter is used).
using TaskFn = void (*)(void *context, int index);
using TaskGuard = bool (*)(TaskFn fn, void *context, int index);
void SetTaskGuard(TaskGuard guard);

// Other work for the same pool (5 Dec 2026: the game's own DXT compression
// of each composite, cut into bands of rows in skin_quality.cpp). Runs
// fn(context, 0..count-1), the calling thread taking pieces too, each through
// the task guard. False if any piece faulted.
bool RunShared(int count, TaskFn fn, void *context);

// How many pieces `rows` rows are best cut into, given each piece should have
// at least `minRows` rows: 1 when the pool is off (skins_mip_threads 0).
int PiecesFor(int rows, int minRows);

} // namespace CompositeMips
