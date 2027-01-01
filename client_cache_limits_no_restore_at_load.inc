// Part of client_cache_limits.cpp: pulled into that file by #include, in the order written there.
// Not built on its own and not in CMakeLists.txt.
//
// CACHES: NO READ-EVERYTHING-AGAIN WHEN A LOCAL MAP STARTS.
// ApplyNoRestoreAtLoad: the change in datacache.dll that stops every model being read in
// again when a local (listen server) map starts.

// EVERY MODEL READ IN AGAIN WHEN A LOCAL MAP STARTS (found 6 Dec 2026).
// After the model data is thrown out at the main menu, the next map the game
// runs on its own server (bots, warm-ups, practice) still went up by about
// 290 MB before it had drawn anything. The memory map put it on engine.dll+
// 1B471C, inside the server's map start (SV_SpawnServer, next to the
// "-allowstalezip" check): once the map's own file is added to the search
// path, the engine calls IMaterialSystem::ReloadMaterials with no name
// (materials vtable slot 82, materialsystem.dll+1BEB0). That releases and
// restores everything the graphics card holds, and the model cache's restore
// (datacache.dll+A670, CMDLCache::RestoreMaterialSystemObjects) reads in the
// meshes again for every model whose header is in memory -- every model of
// every map played since the game started, not just this one. Online matches
// on a real server never reach this.
//
// The restore's call for each model is replaced with a call into the GC. In
// a match (IsInGame) it does exactly what the game did. Anywhere else (the
// main menu, a loading screen) it does nothing and counts: the model's mesh
// is read the first time it is drawn, as with the change above. A restore in
// a match (alt-tab out of full screen) is left as it was.
//
//   A7D4  84 C0                test al, al            ; header in memory?
//   A7D6  74 0E                je A7E6
//   A7D8  A1 xx xx xx xx       mov eax, [g_MDLCache]
//   A7DD  B9 xx xx xx xx       mov ecx, offset g_MDLCache
//   A7E2  57                   push edi               ; the model's handle
//   A7E3  FF 50 3C             call [eax+3Ch]         ; GetHardwareData(handle)
//
// The 14 bytes from A7D8 become a call to RestoreOneModel and 9 NOPs.
constexpr uint32_t kRestoreCallRva = 0xA7D8;
volatile LONG s_restoreSkipped;
// 22 Dec 2026 (texture reload room): a restore IN a match is no longer left
// as it was. Changing screen size or window mode in a match makes the game
// let go of everything on the graphics card and restore it, and this restore
// then read in the mesh of every model whose header is in memory, drawn or
// not: 264 MB of model files in new blocks 7 s after the change on Dust 2
// with ten bots (measured), the whole saving of models on demand gone until
// the next menu. With "model_restore_in_match" "0" (the default) those are
// skipped in a match as well, and each model's mesh is read the first time
// it is drawn again, exactly as when it was first seen. 1 puts the game's
// own restore in a match back.
volatile LONG s_restoreSkippedInMatch;
volatile LONG s_restoreSkippedInMatchLogged;
bool s_restoreTried;
bool s_restorePatched;
void *s_mdlCacheObject;

// Kept out of RestoreModelNow: a function with __try cannot hold a static made at first use.
bool RestoreInMatchSetting()
{
    static const bool s_restoreInMatch = GetConfig().ModelRestoreInMatch();
    return s_restoreInMatch;
}

// Runs the engine's own "bring the model back to the graphics card" step now,
// outside a map load.
bool __cdecl RestoreModelNow()
{
    void *engine = Engine();
    if (!engine)
    {
        return true;
    }
    using BoolFn = bool(__thiscall *)(void *);
    BoolFn *table = *reinterpret_cast<BoolFn **>(engine);
    bool inGame = true;
    __try
    {
        inGame = table[kIsInGameSlot](engine);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return true;
    }
    if (inGame)
    {
        if (RestoreInMatchSetting())
        {
            return true;
        }
        InterlockedIncrement(&s_restoreSkippedInMatch);
    }
    return false;
}

// Once a minute with the caches line: says when restores in a match were skipped.
void LogRestoreSkippedInMatch()
{
    const LONG now = s_restoreSkippedInMatch;
    if (now != s_restoreSkippedInMatchLogged)
    {
        Platform::Print("caches: a graphics restore in a match left %ld models to be read when next drawn "
                        "(model_restore_in_match 0)\n", static_cast<long>(now - s_restoreSkippedInMatchLogged));
        s_restoreSkippedInMatchLogged = now;
    }
}

__declspec(naked) void RestoreOneModel()
{
    __asm
    {
        call RestoreModelNow
        test al, al
        jz skip
        mov ecx, dword ptr [s_mdlCacheObject]
        push edi
        mov eax, dword ptr [ecx]
        call dword ptr [eax + 0x3C]
        ret
    skip:
        lock inc dword ptr [s_restoreSkipped]
        ret
    }
}

// Skips that step while a map loads, so loading does not send every model to the
// card twice.
void ApplyNoRestoreAtLoad()
{
    if (s_restoreTried)
    {
        return;
    }
    HMODULE datacache = GetModuleHandleA("datacache.dll");
    if (!datacache || !Engine())
    {
        return; // not loaded yet: tried again at the next look
    }
    s_restoreTried = true;
    uint8_t *site = reinterpret_cast<uint8_t *>(datacache) + kRestoreCallRva;
    uint8_t *start = site - 4;
    static const uint8_t kHead[] = { 0x84, 0xC0, 0x74, 0x0E, 0xA1 };
    static const uint8_t kTail[] = { 0x57, 0xFF, 0x50, 0x3C };
    if (!ReadableBytes(start, 18) || memcmp(start, kHead, sizeof(kHead)) != 0 || start[9] != 0xB9 ||
        memcmp(start + 14, kTail, sizeof(kTail)) != 0 || memcmp(start + 5, start + 10, 4) != 0)
    {
        Platform::Print("caches: the model cache's restore is not as expected; a local map start still reads every model in again\n");
        return;
    }
    memcpy(&s_mdlCacheObject, start + 10, 4);
    DWORD old = 0;
    if (!VirtualProtect(site, 14, PAGE_EXECUTE_READWRITE, &old))
    {
        Platform::Print("caches: could not change the model cache's restore\n");
        return;
    }
    const int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&RestoreOneModel) - (reinterpret_cast<uintptr_t>(site) + 5));
    uint8_t patch[14] = { 0xE8, 0, 0, 0, 0, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90 };
    memcpy(patch + 1, &rel, 4);
    memcpy(site, patch, sizeof(patch));
    VirtualProtect(site, 14, old, &old);
    FlushInstructionCache(GetCurrentProcess(), site, 14);
    s_restorePatched = true;
    Platform::Print("caches: models are no longer all read in again when the game starts its own map (datacache + 0x%X); "
                    "each is read when first drawn\n",
        kRestoreCallRva);
}
