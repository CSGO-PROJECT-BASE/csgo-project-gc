#include "stdafx.h"
#include "client_cache_limits.h"
#include "client_error_note.h"
#include "client_model_error_repair.h"
#include "client_queued_buffers.h"
#include "client_sound_shed.h"
#include "client_stickers.h"
#include "config.h"
#include "platform.h"

// See client_cache_limits.h (2 Dec 2026).
//
// MODEL CACHE. datacache.dll hands out its cache as "VDataCache003" through
// CreateInterface, the same as every other engine interface. The engine
// sizes it once at start-up (Memory_Init in engine.dll) with the interface's
// SetSize, slot 9 of its table of functions. SetSize stores the new limit
// and straight away throws out the oldest unused data until the cache is
// under it. GetStatus, slot 12, says what the cache holds and the limit it
// was given. Both functions are checked byte for byte against the
// datacache.dll CS:GO Project ships before either is called; a different
// datacache.dll leaves this off.
//
// SOUND CACHE. The sound cache is not an interface. Its limit is one number
// in engine.dll's memory, written once by the cache's Init at start-up
//
//     mov ecx, 0x1400000          ; 20 MB at the least
//     cmp [ebp+8], ecx
//     cmovae ecx, [ebp+8]         ; the quarter of the memory figure if bigger
//     mov [limit], ecx
//
// and read every time a sound is loaded: when what the cache holds plus the
// new sound would be over the limit, the oldest sounds not playing are thrown
// out first. The number right before the limit is what the cache holds now.
// Those Init bytes are found in engine.dll (one match or this stays off) and
// the limit's address read from them, so it is the address Windows actually
// put engine.dll at. Writing a smaller limit there is all it takes: the next
// sound loaded makes room under it.
//
// Both limits are set once the engine has set its own (the sound limit stops
// being 0 when the sound system starts, which is after the model cache is
// sized), then checked every five seconds in case the engine sets them again.

#if defined(_WIN32) && !defined(_WIN64) && defined(_MSC_VER)

#include <cstdint>
#include <cstring>
#include <windows.h>

namespace ClientCacheLimits
{

namespace
{

#include "client_cache_limits_find_and_model_limit.inc" // shared state, finding the model cache and the sound cache, the model limit

#include "client_cache_limits_sound.inc" // the sound cache: the engine's evictor fixed, then the smaller limit

#include "client_cache_limits_models_on_demand.inc" // models read when first drawn instead of all at map load

#include "client_cache_limits_menu_flush.inc" // model data thrown out at the main menu after a match, never during one

#include "client_cache_limits_no_restore_at_load.inc" // models no longer all read in again when a local map starts

#include "client_cache_limits_fatal_error_guard.inc" // a fatal error off the main thread closes the game instead of freezing it

// Writes the size and use of the engine's memory caches to gc_log.txt.
void LogCaches()
{
    long noteModelMb = -1, noteModelItems = -1, noteSoundMb = -1, noteSoundLimitMb = -1; // for the memory breakdown
    char model[160] = "model cache not found";
    if (s_dataCache && !s_modelOff)
    {
        DataCacheStatus status;
        DataCacheLimits limits;
        if (ModelStatus(status, limits))
        {
            // Only the first two numbers of the status are kept up to date by
            // this datacache.dll (the "locked" and lookup counts read as
            // nonsense), so only those go in the line.
            _snprintf_s(model, sizeof(model), _TRUNCATE, "models %u MB of %u MB (%u items)", status.bytes / kMb,
                limits.maxBytes / kMb, status.items);
            noteModelMb = static_cast<long>(status.bytes / kMb);
            noteModelItems = static_cast<long>(status.items);
        }
    }
    char sound[96] = "sound cache left alone";
    if (s_soundLimit && !s_soundOff && *s_soundLimit && *s_soundLimit != 0xFFFFFFFFu)
    {
        _snprintf_s(sound, sizeof(sound), _TRUNCATE, "sounds %u MB of %u MB", *s_soundHeld / kMb, *s_soundLimit / kMb);
        noteSoundMb = static_cast<long>(*s_soundHeld / kMb);
        noteSoundLimitMb = static_cast<long>(*s_soundLimit / kMb);
    }
    ClientErrorNote::NoteCaches(noteModelMb, noteModelItems, noteSoundMb, noteSoundLimitMb);
    LogRestoreSkippedInMatch();
    if (s_touchPatched)
    {
        Platform::Print("caches: %s; %s; %ld models not read in at map loads so far, %ld not read in again at local map starts\n",
            model, sound, static_cast<long>(s_touchSkipped), static_cast<long>(s_restoreSkipped));
        return;
    }
    Platform::Print("caches: %s; %s\n", model, sound);
}

} // namespace

void Update()
{
    const DWORD now = GetTickCount();
    // 20 Dec 2026: when the game's memory runs short the sound cache gives
    // some back (client_sound_shed.h). Its own quarter-second clock; with
    // room it is one question to Windows and nothing else.
    ShedSoundsWhenShort(now);
    // 22 Dec 2026: after a match, back at the main menu, the sound cache is
    // brought down to sound_cache_menu_mb. Does nothing unless the menu clear
    // below started it.
    GiveSoundsBackAtMenu(now);
    if (s_started && now - s_checkedAt < kCheckMs)
    {
        return;
    }
    s_started = true;
    s_checkedAt = now;

    ClientQueuedBuffers::Report(); // 20 Dec 2026: says once what happened to the drawing buffers
    ApplyFatalErrorGuard(); // 6 Dec 2026: a fatal error off the main thread closes the game instead of freezing it
    const GCConfig &config = GetConfig();
    const int modelMb = config.ModelCacheMb();
    const int soundMb = config.SoundCacheMb();

    if (config.ModelsOnDemand() > 0)
    {
        ApplyModelsOnDemand(config.ModelsOnDemand());
        if (!config.TouchModelsAtLoad())
        {
            ApplyNoTouchAtLoad(); // 6 Dec 2026: the engine's own read-everything pass at map load
            ApplyNoRestoreAtLoad(); // 6 Dec 2026: the read-everything-again when a local map starts
        }
    }
    if (config.ModelFlushTest())
    {
        if (!s_cvars)
        {
            ApplyModelsOnDemand(0); // finds the cvar interface, sets nothing
        }
        ApplyFlushTest();
    }

    // Model data thrown out at the main menu after a match, never during one
    // (6 Dec 2026; the old flush_models_after_map is no longer read).
    if (config.FlushModelsAtMenu() > 0)
    {
        if (!s_cvars)
        {
            ApplyModelsOnDemand(0); // finds the cvar interface, sets nothing
        }
        FlushModelsAtMenu(now, config.FlushModelsAtMenu());
    }

    // A map load that was refused or broken off leaves picture loading paused
    // at the menu, and gloves show as bare metal (24 Dec 2026).
    if (config.EndPicturePauseAtMenu())
    {
        if (!s_cvars)
        {
            ApplyModelsOnDemand(0); // finds the cvar interface, sets nothing
        }
        EndPicturePauseAtMenu();
    }

    if (!s_soundOff && FindSoundCache())
    {
        // The sound limit stops being 0 when the sound system starts, which
        // is after the engine has sized the model cache: from then on both
        // limits are the engine's and can be lowered.
        const unsigned limit = *s_soundLimit;
        if (limit == 0)
        {
            return;
        }
        if (soundMb > 0 && !s_soundShort) // while memory is short the limit is ShedSoundsWhenShort's
        {
            SetSoundLimit(static_cast<unsigned>(soundMb));
        }
    }
    const bool haveModelCache = !s_modelOff && FindModelCache(); // looked for either way, for the minute line
    if (haveModelCache && modelMb > 0)
    {
        SetModelLimit(static_cast<unsigned>(modelMb));
    }
    if (now - s_loggedAt >= kLogMs || !s_loggedAt)
    {
        s_loggedAt = now ? now : 1;
        LogCaches();
    }
}

} // namespace ClientCacheLimits

#else

namespace ClientCacheLimits
{
void Update()
{
}
} // namespace ClientCacheLimits

#endif
