#pragma once

// The game's model cache and sound cache kept smaller (2 Dec 2026).
//
// The game is a 32-bit program, so it has 4 GB of room at the very most,
// and on a long session it was getting close enough to that to crash
// ("out of memory"). Two of the biggest things in that room are caches the
// engine keeps on purpose and lets grow:
//
//   The model cache (datacache.dll): every model's mesh, animation and
//   vertex colour data, kept after the model is no longer on screen,
//   including the models of maps played earlier in the same session. The
//   engine lets it grow to 1024 MB. After three maps it held about 500 MB.
//
//   The sound cache (engine.dll): every sound file loaded, kept in case it
//   plays again. The engine lets it grow to a quarter of its memory figure,
//   256 MB. After three maps it held 248 MB, 92 percent full.
//
// Both are only caches: anything thrown out is loaded again from the game
// files the next time it is needed. So the GC can lower the two limits once
// the engine has set them up: model_cache_mb and sound_cache_mb in
// csgo_gc/config.txt, 0 for the game's own limit (models default to 0, the
// game's own, and sounds to 64).
//
// THE SOUND CACHE IS 64 MB, WITH THE ENGINE'S EVICTOR FIXED. A 96 MB sound
// cache first froze the game for good the moment it filled up (2 Dec 2026):
// the engine's code for throwing an old sound out aborts that sound's file
// read and waits for it while holding the sound cache's lock, and the file
// read needs that lock to finish. At 256 MB that code almost never runs. The
// GC now changes how that code picks a sound (FixSoundEvictor in the .cpp)
// so it never picks one still loading, and only lowers the limit once that
// fix is in.
//
// THE MODEL CACHE KEEPS THE GAME'S OWN LIMIT, WITH MODELS ON DEMAND. The
// engine loads every model the game precaches (about 2,200 on Dust 2: every
// agent, knife and gun, the CS2 guns in all three of their forms) when the
// map loads, mesh and all. models_on_demand (default 1) sets three hidden
// engine switches to 0 so a model's mesh is only read when it is first
// drawn. Measured over the same 3-map bot test (Dust 2, Mirage, Inferno), at
// the busiest point of each map: 3,790 / 3,680 / 3,710 MB before, 3,397 /
// 3,483 / 3,505 MB with it.
//
// models_on_demand 2 also unlocked the models and let a 448 MB limit throw
// out the ones not in use. That used less again (3,200 / 3,350 / 3,515 MB)
// but CRASHED the game (2 Dec 2026, Inferno after Dust 2 and Mirage, with
// the cache at 444 of 448 MB): the engine keeps using a model's vertex data
// after asking the cache for it (here while putting a bullet decal on a
// player, studiorender.dll+3B69), and the cache threw that data out from
// under it. A smaller limit with the models locked does nothing useful
// either, since the cache is then always over the limit and can only throw
// out the few things the engine leaves unlocked while still using them. So
// the model limit stays the game's own (model_cache_mb 0).
//
// Once a minute gc_log.txt gets a "caches:" line with what each cache holds,
// how much of it is in use and how often the model cache had to load
// something it had already thrown out, so a limit that is too small shows.
//
// Windows 32-bit game only; empty everywhere else.
namespace ClientCacheLimits
{
// Called every frame from the client's SteamAPI_RunCallbacks hook. One clock
// read a frame; every five seconds it checks the two limits are still the
// GC's and sets them again if the engine has raised them.
void Update();
} // namespace ClientCacheLimits
