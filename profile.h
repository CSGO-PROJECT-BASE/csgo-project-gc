#pragma once

// Profiling hooks for the hitreg/FPS sweep (20 Oct 2026).
//
// In every normal build these are empty: CSGC_TRACY is defined only when the
// tree was configured with -DCSGC_TRACY=ON (build-game-tracy.bat), and that
// build is never given to players. In it they become Tracy zones, so the
// Tracy viewer (connect to 127.0.0.1) shows what each piece of csgo_gc costs
// the game's main thread, frame by frame:
//
//   GC_ZONE("gc.x.y")        a named zone until the end of the enclosing scope
//                            (one per scope: wrap neighbours in their own { })
//   GC_FRAME()               a frame boundary (called once per engine frame)
//   GC_PLOT("name", value)   a per-frame counter (name must be a literal)
//   GC_THREAD_NAME("name")   names the calling thread in the viewer
//
// Zone names are listed in the launcher repo's docs/PERF_SWEEP.md.

#if defined(CSGC_TRACY)

#include <tracy/Tracy.hpp>

#define GC_ZONE(name) ZoneScopedN(name)
#define GC_FRAME() FrameMark
#define GC_PLOT(name, value) TracyPlot(name, static_cast<double>(value))
#define GC_THREAD_NAME(name) tracy::SetThreadName(name)

#else

#define GC_ZONE(name) ((void)0)
#define GC_FRAME() ((void)0)
#define GC_PLOT(name, value) ((void)0)
#define GC_THREAD_NAME(name) ((void)0)

#endif
