// Part of client_cache_limits.cpp: pulled into that file by #include, in the order written there.
// Not built on its own and not in CMakeLists.txt.
//
// CACHES: MODELS THROWN OUT AT THE MAIN MENU.
// flush_models_at_menu: once a map has been played and the game has been back at the menu
// long enough (and the sticker models are settled), the model data is thrown out once.
// Never during a match. FlushReady, FlushModelsAtMenu.

// MODELS THROWN OUT ONCE AFTER EACH MAP LOADS (2 Dec 2026). Measured: on
// Inferno after Dust 2 and Mirage the game held 556 MB more than on a fresh
// Inferno. Most of it was model data: models a map load reads in (in a local
// or bot game the game's own server asks for every model the map precaches)
// and the graphics driver's mapped copies of models from the maps before,
// which it keeps mapped in 32 MB pieces. The engine's own r_flushlod (what
// changing Model Detail in the video settings runs) throws all model data out
// and lets each model load again the first time it is drawn. Run by hand on
// that Inferno it took the game from 3,529 MB to 3,099 MB, the model cache
// from 497 MB to 46 MB and the driver's mapped copies from 318 MB to 42 MB,
// for one 56 ms frame. So the GC runs it once per match: since 6 Dec 2026 at
// the main menu after a match, never during one (see WHEN, at the end of this
// note).
//
// THE CRASH THIS USED TO CAUSE (fixed the night of 2 Dec 2026). The first
// version put r_flushlod in the game's command queue. At 22:24 that day the
// game crashed 8 seconds after Mirage loaded, right as it ran: the crash file
// shows the multi-core drawing thread in studiorender.dll drawing a model
// whose LOD list had just been freed (a null pointer read at
// studiorender.dll+4B350). r_flushlod frees model data on the main thread and
// does not wait for the drawing thread, which can still be drawing the frame
// before. When Model Detail is changed in the video settings that is never a
// problem, but in the middle of a match it is. Typed in the console it only
// worked by luck.
//
// So now the GC does what the engine itself does around a map load: it calls
// the material system's AllowThreading(false). That waits for the drawing
// thread to finish everything it has, and draws single-threaded from then on.
// Then the GC runs r_flushlod's own function directly (no command queue, so no
// cheat flag to lift), and calls AllowThreading with the old value, which
// turns multi-core drawing back on from the next frame. All three happen in
// one go on the main thread, inside SteamAPI_RunCallbacks, which the game
// calls between frames.
//
// THE CRASH OF 4 DEC 2026 (fixed 5 Dec 2026). Players crashed 8 seconds after
// every map loaded, right as the flush ran. Two gc_log.txt files from the
// same player, both on de_ancient: in the first the flush line was the last
// line; in the second the log stopped at the same moment, before the line was
// written. Both times the sticker code had just asked the engine for the
// sticker models made for other players' placements, and the engine was
// still loading them over the next frames when the flush threw all model
// data out. The bot games this was tested in have no such models. So the
// flush now waits until ClientStickers::ModelsSettled says none of ours is
// still loading and none was asked for in the last 3 seconds. If that has
// not happened a minute after the usual time, nothing is thrown out on that
// map at all (the game just keeps the memory, as with the setting at 0).
//
// The engine's material system pointer and its drawing thread number are read
// from the engine's own call to AllowThreading (engine.dll+DB0E9), after
// checking every byte of that call. If anything does not match, nothing is
// thrown out at all.
//
// WHEN (6 Dec 2026): ONLY AT THE MAIN MENU, NEVER DURING A MATCH. On 5 Dec
// 2026 the flush went out to every player 8 seconds into each map (the old
// "flush_models_after_map"). Three things went wrong on Dust 2:
//  - The map's models lost their baked light and shadow until the next map.
//    r_flushlod calls Studio_ReloadModels (engine.dll+1505A0), which throws
//    away every static prop's colour data (ReleaseAllStaticPropColorData,
//    engine.dll+142EA0, sets each instance's colour handle to 0) and never
//    puts it back; only a graphics device restore rebuilds it, and the draw
//    code only rebuilds colour data whose handle is still set.
//  - Players' logs show freezes of 7 to 52 seconds with no frame drawn, 1 to
//    11 minutes after the flush, with over 1.2 GB of memory still free.
//  - The game stopped itself (abort(), tier0.dll+29314) 10 to 15 seconds
//    after the flush, twice in a row for one player.
// At the main menu there is no map, no static props and no match, and
// throwing the model data out there is what changing Model Detail in the
// video settings at the menu does anyway. So now: once a map has been played,
// the GC waits until the game has been fully disconnected (not connected, not
// loading) for "flush_models_at_menu" seconds, and only then throws the model
// data out, once. The next match starts without what earlier maps left
// behind. Joining a server first cancels the wait; it happens at the next
// visit to the menu instead. A map change on the same server (a series) has
// no menu in between, so nothing is thrown out then.
constexpr uint32_t kFindCommandBaseSlot = 14 * 4; // ICvar::FindCommandBase
constexpr int kIsInGameSlot = 26;                 // IVEngineClient::IsInGame
constexpr int kLevelNameShortSlot = 53;           // IVEngineClient::GetLevelNameShort
constexpr uint32_t kAllowThreadingOffset = 0x228; // IMaterialSystem::AllowThreading (slot 138)
constexpr uint32_t kEngineAllowCallRva = 0xDB0E9; // the engine's own AllowThreading(true, thread) call

void *s_engine;
bool s_engineTried;
constexpr int kIsConnectedSlot = 27;        // IVEngineClient::IsConnected (signon state 2 or more, engine.dll+260F0)
constexpr int kIsLoadingSlot = 28;          // IVEngineClient::IsDrawingLoadingImage (engine.dll+B6D60)
char s_playedMap[64];                       // the last map played since the last flush ("" = none)
DWORD s_atMenuSince;                        // when the game was first seen fully disconnected (0 = not)
bool s_menuWaitSaid;                        // "waiting for the sticker models" said for this visit to the menu
constexpr int kStickerQuietMs = 10000;      // none of ours asked for in this long before a flush at the menu
unsigned s_modelsBeforeFlushMb;
DWORD s_flushedAt;

using FlushFn = void(__cdecl *)(const void *);
using AllowThreadingFn = bool(__thiscall *)(void *, bool, int);
bool s_flushReadyTried;
FlushFn s_flushFunction;
void **s_materialsGlobal;    // the engine's IMaterialSystem pointer
int *s_drawThreadGlobal;     // the engine's material system thread number
alignas(16) uint8_t s_emptyCommand[0x600]; // r_flushlod does not read its arguments

void *Engine()
{
    if (!s_engineTried)
    {
        s_engineTried = true;
        HMODULE module = GetModuleHandleA("engine.dll");
        CreateInterfaceFn create =
            module ? reinterpret_cast<CreateInterfaceFn>(reinterpret_cast<void *>(GetProcAddress(module, "CreateInterface")))
                   : nullptr;
        s_engine = create ? create("VEngineClient014", nullptr) : nullptr;
    }
    return s_engine;
}

// True unless the game is fully at the main menu: in a match, joining a
// server, or drawing a loading screen. Also true when the engine cannot be
// asked, so the sound give-back (client_cache_limits_sound.inc) then does
// nothing. The same three questions FlushModelsAtMenu asks.
bool GameIsBusy()
{
    void *engine = Engine();
    if (!engine)
    {
        return true;
    }
    using BoolFn = bool(__thiscall *)(void *);
    BoolFn *table = *reinterpret_cast<BoolFn **>(engine);
    return table[kIsInGameSlot](engine) || table[kIsConnectedSlot](engine) || table[kIsLoadingSlot](engine);
}

unsigned ModelCacheMbNow()
{
    DataCacheStatus status;
    DataCacheLimits limits;
    return (s_dataCache && !s_modelOff && ModelStatus(status, limits)) ? status.bytes / kMb : 0;
}

bool InModule(HMODULE module, const void *address)
{
    if (!module)
    {
        return false;
    }
    const uint8_t *base = reinterpret_cast<const uint8_t *>(module);
    const IMAGE_DOS_HEADER *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    const IMAGE_NT_HEADERS32 *nt = reinterpret_cast<const IMAGE_NT_HEADERS32 *>(base + dos->e_lfanew);
    const uint8_t *at = static_cast<const uint8_t *>(address);
    return at >= base && at < base + nt->OptionalHeader.SizeOfImage;
}

// Finds r_flushlod's function and the engine's material system pointer and
// drawing thread number. Returns false (and says why once) if any check fails.
bool FlushReady()
{
    if (s_flushReadyTried)
    {
        return s_flushFunction && s_materialsGlobal && s_drawThreadGlobal;
    }
    s_flushReadyTried = true;
    HMODULE engineModule = GetModuleHandleA("engine.dll");
    if (!engineModule || !s_cvars)
    {
        Platform::Print("caches: engine not found; models are not thrown out after map loads\n");
        return false;
    }

    // r_flushlod's own function. Its ConCommand keeps the name at +0x0C and
    // the function at +0x18; the function starts with a call and then
    // cmp byte ptr [address], 0.
    using FindFn = void *(__thiscall *)(void *, const char *);
    FindFn find = *reinterpret_cast<FindFn *>(*reinterpret_cast<uint8_t **>(s_cvars) + kFindCommandBaseSlot);
    uint8_t *command = static_cast<uint8_t *>(find(s_cvars, "r_flushlod"));
    const char *name = command && ReadableBytes(command, 0x20) ? *reinterpret_cast<const char **>(command + 0x0C) : nullptr;
    uint8_t *function = command && ReadableBytes(command, 0x20) ? *reinterpret_cast<uint8_t **>(command + 0x18) : nullptr;
    if (!name || !ReadableBytes(name, 11) || strcmp(name, "r_flushlod") != 0 || !InModule(engineModule, function) ||
        !ReadableBytes(function, 16) || function[0] != 0xE8 || function[5] != 0x80 || function[6] != 0x3D)
    {
        Platform::Print("caches: r_flushlod not as expected; models are not thrown out after map loads\n");
        return false;
    }

    // The engine's own call: mov ecx, [materials]; push [thread];
    // mov byte ptr [x], 1; push 1; mov eax, [ecx]; call [eax+228h].
    const uint8_t *call = reinterpret_cast<const uint8_t *>(engineModule) + kEngineAllowCallRva;
    if (!ReadableBytes(call, 29) || call[0] != 0x8B || call[1] != 0x0D || call[6] != 0xFF || call[7] != 0x35 ||
        call[12] != 0xC6 || call[13] != 0x05 || call[18] != 0x01 || call[19] != 0x6A || call[20] != 0x01 ||
        call[21] != 0x8B || call[22] != 0x01 || call[23] != 0xFF || call[24] != 0x90 ||
        *reinterpret_cast<const uint32_t *>(call + 25) != kAllowThreadingOffset)
    {
        Platform::Print("caches: the engine's AllowThreading call is not as expected; models are not thrown out after map loads\n");
        return false;
    }
    void **materials = *reinterpret_cast<void **const *>(call + 2);
    int *thread = *reinterpret_cast<int *const *>(call + 8);
    if (!InModule(engineModule, materials) || !InModule(engineModule, thread))
    {
        Platform::Print("caches: the engine's material system pointer is not as expected; models are not thrown out after map loads\n");
        return false;
    }
    s_flushFunction = reinterpret_cast<FlushFn>(function);
    s_materialsGlobal = materials;
    s_drawThreadGlobal = thread;
    return true;
}

// ERROR BOXES AFTER THE CLEAR (20 Dec 2026). r_flushlod reads the header of
// every model of the last map in again, and at the menu the map's own file
// is closed, so a model kept only inside the map file was marked as broken
// and stayed an ERROR box if the same map came next. The why and the repair
// are in client_model_error_repair.h; this is the part that finds the
// engine's model loader and model cache, after checking every byte of the
// code the repair relies on. If anything is not as expected the clear is
// not run at all: a clear that cannot be repaired is the bug.
bool s_repairTried;
void *s_modelLoader;
void **s_modelCacheGlobal;

// Checks that the engine is the one this was written for before the menu clean-
// up may run.
bool RepairReady()
{
    if (s_repairTried)
    {
        return s_modelLoader && s_modelCacheGlobal;
    }
    s_repairTried = true;
    HMODULE engineModule = GetModuleHandleA("engine.dll");
    HMODULE cacheModule = GetModuleHandleA("datacache.dll");
    const uint8_t *command = reinterpret_cast<const uint8_t *>(s_flushFunction);
    if (!engineModule || !cacheModule || !command || !ReadableBytes(command, sizeof(ModelErrorRepair::kFlushCommand) / sizeof(int)) ||
        !ModelErrorRepair::Matches(command, ModelErrorRepair::kFlushCommand))
    {
        Platform::Print("caches: r_flushlod is not the code expected; models are not thrown out at the menu\n");
        return false;
    }
    void *loader = *reinterpret_cast<void *const *>(command + ModelErrorRepair::kLoaderInCommandAt);
    if (loader != *reinterpret_cast<void *const *>(command + ModelErrorRepair::kLoaderInCommandAgainAt) ||
        !InModule(engineModule, loader) || !ReadableBytes(loader, 0x20))
    {
        Platform::Print("caches: the engine's model loader is not where expected; models are not thrown out at the menu\n");
        return false;
    }
    const uint8_t *loaderTable = *reinterpret_cast<const uint8_t *const *>(loader);
    if (!InModule(engineModule, loaderTable) || !ReadableBytes(loaderTable, ModelErrorRepair::kIsLoadedSlot + 4))
    {
        Platform::Print("caches: the engine's model loader is not as expected; models are not thrown out at the menu\n");
        return false;
    }
    const uint8_t *reload = *reinterpret_cast<const uint8_t *const *>(loaderTable + ModelErrorRepair::kReloadSlot);
    const uint8_t *isLoaded = *reinterpret_cast<const uint8_t *const *>(loaderTable + ModelErrorRepair::kIsLoadedSlot);
    if (!InModule(engineModule, reload) || !InModule(engineModule, isLoaded) || !ReadableBytes(reload, 0x100) ||
        !ModelErrorRepair::Matches(reload + ModelErrorRepair::kClearInReloadAt, ModelErrorRepair::kClearInReload) ||
        !ModelErrorRepair::Matches(reload + ModelErrorRepair::kLoopInReloadAt, ModelErrorRepair::kLoopInReload))
    {
        Platform::Print("caches: the engine's model reload is not the code expected; models are not thrown out at the menu\n");
        return false;
    }
    void **cacheGlobal = *reinterpret_cast<void **const *>(
        reload + ModelErrorRepair::kClearInReloadAt + ModelErrorRepair::kCacheInClearAt);
    void *cache = InModule(engineModule, cacheGlobal) ? *cacheGlobal : nullptr;
    const uint8_t *cacheTable = cache && ReadableBytes(cache, 0x30) ? *reinterpret_cast<const uint8_t *const *>(cache) : nullptr;
    if (!cacheTable || !InModule(cacheModule, cacheTable) || !ReadableBytes(cacheTable, ModelErrorRepair::kUnmarkSlot + 4))
    {
        Platform::Print("caches: the model cache is not where expected; models are not thrown out at the menu\n");
        return false;
    }
    const uint8_t *throwOutOne = *reinterpret_cast<const uint8_t *const *>(cacheTable + ModelErrorRepair::kThrowOutOneSlot);
    const uint8_t *unmark = *reinterpret_cast<const uint8_t *const *>(cacheTable + ModelErrorRepair::kUnmarkSlot);
    if (!InModule(cacheModule, throwOutOne) || !InModule(cacheModule, unmark) ||
        !ReadableBytes(unmark, sizeof(ModelErrorRepair::kUnmark) / sizeof(int)) ||
        !ModelErrorRepair::Matches(unmark, ModelErrorRepair::kUnmark))
    {
        Platform::Print("caches: the model cache is not the code expected; models are not thrown out at the menu\n");
        return false;
    }
    s_modelLoader = loader;
    s_modelCacheGlobal = cacheGlobal;
    return true;
}

// The repair itself, with anything unexpected caught: false if it faulted.
bool RepairErrorMarks(ModelErrorRepair::Counts &counts)
{
    __try
    {
        void *cache = *s_modelCacheGlobal;
        if (cache)
        {
            counts = ModelErrorRepair::Run(s_modelLoader, cache);
        }
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

// Seconds the game must sit at the main menu, with a match played since the last
// time, before the GC throws all model data out once (the engine's r_flushlod),
// so the next match starts without what earlier maps left behind.
void FlushModelsAtMenu(DWORD now, int delaySeconds)
{
    if (s_flushedAt && now - s_flushedAt >= 30000)
    {
        Platform::Print("caches: 30 s after the models were thrown out the model cache holds %u MB (it held %u MB)\n",
            ModelCacheMbNow(), s_modelsBeforeFlushMb);
        s_flushedAt = 0;
    }
    void *engine = Engine();
    if (!engine || !s_cvars)
    {
        return;
    }
    using BoolFn = bool(__thiscall *)(void *);
    using NameFn = const char *(__thiscall *)(void *);
    BoolFn *table = *reinterpret_cast<BoolFn **>(engine);

    // The game just reloaded every texture (alt-tab out of full screen, a
    // video setting): the wait at the menu starts again, so the flush never
    // runs while the textures are being put back (16 Dec 2026).
    static long s_reloadsSeen;
    const long reloads = ClientStickers::GraphicsReloads();
    if (reloads != s_reloadsSeen)
    {
        s_reloadsSeen = reloads;
        s_atMenuSince = 0;
        return;
    }

    // In a match: note the map, and never throw anything out.
    if (table[kIsInGameSlot](engine))
    {
        const char *map = (*reinterpret_cast<NameFn **>(engine))[kLevelNameShortSlot](engine);
        if (map && ReadableBytes(map, 1) && map[0])
        {
            strncpy_s(s_playedMap, map, _TRUNCATE);
            ClientErrorNote::NoteMap(s_playedMap); // for the memory breakdown
        }
        s_atMenuSince = 0;
        s_menuWaitSaid = false;
        StopSoundGiveBack("a match started"); // 22 Dec 2026: never during a match
        return;
    }
    // Joining a server or loading a map: not the menu.
    if (table[kIsConnectedSlot](engine) || table[kIsLoadingSlot](engine))
    {
        ClientErrorNote::NoteMap("loading"); // for the memory breakdown
        s_atMenuSince = 0;
        StopSoundGiveBack("a map is loading"); // 22 Dec 2026
        return;
    }
    ClientErrorNote::NoteMap(""); // fully at the main menu: no map, for the memory breakdown
    if (!s_playedMap[0])
    {
        return; // no match since the last flush (or since the game started)
    }
    if (!s_atMenuSince)
    {
        s_atMenuSince = now ? now : 1;
        return;
    }
    if (now - s_atMenuSince < static_cast<DWORD>(delaySeconds) * 1000u)
    {
        return;
    }

    // never while the inspect view may still be loading a sticker model of
    // ours (the crash of 4 Dec 2026 was a flush during one of those loads)
    const char *busy = "";
    if (!ClientStickers::NothingAskedFor(kStickerQuietMs, busy))
    {
        if (!s_menuWaitSaid)
        {
            s_menuWaitSaid = true;
            Platform::Print("caches: at the main menu: waiting before model data is thrown out (%s)\n", busy);
        }
        return;
    }

    char played[64];
    strncpy_s(played, s_playedMap, _TRUNCATE);
    s_playedMap[0] = 0; // once per visit to the menu, whatever happens below
    StartSoundGiveBack(played); // 22 Dec 2026: sounds of the match just played are given back too (client_sound_shed.h)

    if (!FlushReady() || !RepairReady())
    {
        return;
    }
    using MainThreadFn = bool(__cdecl *)();
    static MainThreadFn inMainThread = reinterpret_cast<MainThreadFn>(
        reinterpret_cast<void *>(GetProcAddress(GetModuleHandleA("tier0.dll"), "ThreadInMainThread")));
    if (!inMainThread || !inMainThread())
    {
        Platform::Print("caches: not on the game's main thread; models are not thrown out at the menu\n");
        return;
    }
    void *materials = *s_materialsGlobal;
    if (!materials || !ReadableBytes(materials, 4))
    {
        return;
    }
    AllowThreadingFn allowThreading =
        *reinterpret_cast<AllowThreadingFn *>(*reinterpret_cast<uint8_t **>(materials) + kAllowThreadingOffset);

    s_modelsBeforeFlushMb = ModelCacheMbNow();
    LARGE_INTEGER frequency, start, end;
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&start);
    const int drawThread = *s_drawThreadGlobal;
    const bool wasThreaded = allowThreading(materials, false, drawThread); // waits for the drawing thread
    s_flushFunction(s_emptyCommand);
    // 20 Dec 2026: models the clear just marked as broken (their map's file
    // is closed at the menu) are unmarked before anything can use them
    ModelErrorRepair::Counts repair;
    const bool repairRan = RepairErrorMarks(repair);
    allowThreading(materials, wasThreaded, drawThread);
    QueryPerformanceCounter(&end);
    s_flushedAt = now ? now : 1;
    Platform::Print("caches: at the main menu after %s: model data thrown out so the next match starts fresh (model cache %u MB; "
                    "drawing thread %s, took %.0f ms)\n",
        played, s_modelsBeforeFlushMb, wasThreaded ? "stopped first" : "was already off",
        static_cast<double>(end.QuadPart - start.QuadPart) * 1000.0 / static_cast<double>(frequency.QuadPart));
    if (!repairRan)
    {
        Platform::Print("caches: the check for models marked as broken by the clear failed part way (%u of %u seen)\n",
            repair.repaired, repair.marked);
    }
    else if (repair.marked)
    {
        Platform::Print("caches: %u of %s's %u models could not be read back at the menu (they live in the map's own file) and "
                        "were marked as broken; %u put right, so they load normally next time\n",
            repair.marked, played, repair.studio, repair.repaired);
    }
    else
    {
        Platform::Print("caches: none of the %u models was marked as broken by the clear\n", repair.studio);
    }
}

// METAL GLOVES AT THE MAIN MENU (24 Dec 2026). When a map is started on this
// PC (offline, practice, bots) the engine tells the material system a level
// is loading (OnLevelShutdown, called at engine.dll+22E1E3 and +22E666). From
// then on pictures asked for in the background are not finished. The only
// place that says the load is over (OnLevelLoadingComplete) is
// engine.dll+DB0AB, when the player is fully in the map. A load that is
// refused or broken off never gets there, so the pause stays on at the menu:
// gloves painted after that wait for their pictures for good and show their
// bare base material, black with a mirror shine. It ended only when another
// map loaded all the way.
//
// So when the game has been fully at the menu for three looks in a row (10
// seconds or more) and the pause is still on, the GC says the load is over
// with the engine's own function. Both functions are checked byte for byte
// first; a different materialsystem.dll is left alone.
//
// What obeys the pause: materialsystem.dll+1BA60, run at the end of each
// frame, finishes the pictures loaded in the background. It asks +288 through
// the table (at +1BA8C, then call eax) and does nothing while that says yes.
//
// The first look at the menu only counts. FlushReady checks once and keeps
// its answer, and the model clear above uses it too, so it is not asked in
// the very first look after the game starts.
constexpr uint32_t kLevelLoadingCompleteOffset = 0xEC; // materialsystem.dll+18D50 through its table
constexpr uint32_t kLevelLoadingOffset = 0x288;        // materialsystem.dll+164B0 through its table
constexpr int kPausedLooksBeforePauseEnds = 2; // after the first look, which only counts
const unsigned char kLevelLoadingCompleteBytes[] = { 0x66, 0xC7, 0x81, 0x1F, 0x2C, 0x00, 0x00, 0x01, 0x00, 0xC3 };
const unsigned char kLevelLoadingBytes[] = { 0x8A, 0x81, 0x20, 0x2C, 0x00, 0x00, 0xC3 };
bool s_menuLookedOnce; // the first look of this visit to the menu is done
int s_pausedMenuLooks;
bool s_picturePauseOff; // a check failed: left alone from then on

// Picture loading turned on again at the main menu when a map load that did not
// finish left it paused (metal gloves, 24 Dec 2026).
// client_cache_limits_menu_flush.inc. 0 turns it off.
void EndPicturePauseAtMenu()
{
    if (s_picturePauseOff || !s_cvars)
    {
        return;
    }
    using BoolFn = bool(__thiscall *)(void *);
    if (GameIsBusy()) // in a match, joining, or drawing a loading screen
    {
        s_menuLookedOnce = false;
        s_pausedMenuLooks = 0;
        return;
    }
    if (!s_menuLookedOnce)
    {
        s_menuLookedOnce = true;
        return;
    }
    if (!FlushReady()) // finds the engine's material system pointer, and says so itself if it cannot
    {
        s_picturePauseOff = true;
        return;
    }
    void *materials = *s_materialsGlobal;
    if (!materials || !ReadableBytes(materials, 4))
    {
        return;
    }
    HMODULE module = GetModuleHandleA("materialsystem.dll");
    const uint8_t *functions = *reinterpret_cast<const uint8_t *const *>(materials);
    if (!InModule(module, functions) || !ReadableBytes(functions + kLevelLoadingOffset, 4))
    {
        s_picturePauseOff = true;
        Platform::Print("caches: the material system is not as expected; its loading pause is left alone\n");
        return;
    }
    void *complete = *reinterpret_cast<void *const *>(functions + kLevelLoadingCompleteOffset);
    void *loading = *reinterpret_cast<void *const *>(functions + kLevelLoadingOffset);
    if (!InModule(module, complete) || !InModule(module, loading) ||
        !ReadableBytes(complete, sizeof(kLevelLoadingCompleteBytes)) || !ReadableBytes(loading, sizeof(kLevelLoadingBytes)) ||
        memcmp(complete, kLevelLoadingCompleteBytes, sizeof(kLevelLoadingCompleteBytes)) != 0 ||
        memcmp(loading, kLevelLoadingBytes, sizeof(kLevelLoadingBytes)) != 0)
    {
        s_picturePauseOff = true;
        Platform::Print("caches: the material system's loading pause is not as expected; it is left alone\n");
        return;
    }
    if (!reinterpret_cast<BoolFn>(loading)(materials))
    {
        s_pausedMenuLooks = 0; // the normal case
        return;
    }
    if (++s_pausedMenuLooks < kPausedLooksBeforePauseEnds)
    {
        return;
    }
    s_pausedMenuLooks = 0;
    using MainThreadFn = bool(__cdecl *)();
    static MainThreadFn inMainThread = reinterpret_cast<MainThreadFn>(
        reinterpret_cast<void *>(GetProcAddress(GetModuleHandleA("tier0.dll"), "ThreadInMainThread")));
    if (!inMainThread || !inMainThread())
    {
        return;
    }
    using VoidFn = void(__thiscall *)(void *);
    reinterpret_cast<VoidFn>(complete)(materials);
    Platform::Print("caches: at the main menu with picture loading still paused by a map load that did not finish; "
                    "turned on again, so gloves and skins get painted\n");
}
