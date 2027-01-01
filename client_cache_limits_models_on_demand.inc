// Part of client_cache_limits.cpp: pulled into that file by #include, in the order written there.
// Not built on its own and not in CMakeLists.txt.
//
// CACHES: MODELS ON DEMAND.
// models_on_demand: the engine's hidden switches set so a model's mesh is read when it is
// first drawn (ApplyModelsOnDemand), the engine's read-everything pass at map load skipped
// (ApplyNoTouchAtLoad), and the test-only model_flush_test. Also ReadableBytes and the cvar
// interface the later parts use.

// MODELS ON DEMAND (2 Dec 2026). The memory map showed models are the biggest
// thing loaded with a map: every model the game precaches (every agent, every
// knife, every gun in all three of its forms, the CS2 guns too: about 2,200 on
// Dust 2) has its mesh read into the model cache AND copied to the graphics
// card, and the card's copy is mapped into the game's 4 GB as well. About
// 1.1 GB of the 1.4 GB a map load adds. Most of those models are never seen
// in that match. The engine has three hidden switches that force every
// model's data in at load: mod_forcedata and mod_forcetouchdata (datacache
// and engine, "Forces all model file data into cache on model load") and
// mod_touchalldata ("Touch model data during level startup"), all 1. With
// them at 0 a model's mesh is read the first time it is drawn instead.
// They are hidden from the console, so they are set here through ICvar
// (VEngineCvar007 FindVar, then ConVar::SetValue, slot 14), once each, as
// soon as each exists.
constexpr uint32_t kFindVarSlot = 16 * 4;     // ICvar::FindVar
constexpr uint32_t kSetValueSlot = 14 * 4;    // ConVar::SetValue(const char *)
// models_on_demand 2 also turns off the two that lock every loaded model in
// the cache (mod_lock_mdls_on_load, mod_lock_meshes_on_load, both 1), so the
// cache's limit (model_cache_mb) can throw out the ones not in use. DO NOT
// USE 2: it crashed the game (2 Dec 2026, Inferno after Dust 2 and Mirage,
// access violation in studiorender.dll+3B69). The engine keeps using a
// model's vertex data after asking the cache for it (here while putting a
// bullet decal on a player), and with the models unlocked the cache can throw
// that data out from under it the moment it is full. 1, the default, keeps
// the engine's own locks: models are still only read when first drawn, but
// once read they stay put for as long as the engine holds them.
const char *const kOnDemandVars[] = { "mod_forcedata", "mod_forcetouchdata", "mod_touchalldata", "mod_lock_mdls_on_load",
    "mod_lock_meshes_on_load" };
constexpr int kOnDemandCount = 5;
bool s_onDemandSet[kOnDemandCount];
void *s_cvars;

bool ReadableBytes(const void *address, size_t size)
{
    __try
    {
        volatile char sum = 0;
        for (size_t i = 0; i < size; i += 4)
        {
            sum += static_cast<const char *>(address)[i];
        }
        (void)sum;
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

// EVERY MODEL READ IN FULL AT MAP LOAD (found 6 Dec 2026). The memory map
// with its hooks in from the start showed 513 MB of the model cache asked
// for from engine.dll+14E9F4, plus about 450 MB of the graphics driver's
// copies of the same models (write-combined memory), on Dust 2 right after
// it loaded. engine.dll+14E990 is the model loader's pass over every model
// when a map loads (modelloader vtable slot 11 and two other callers): it
// unloads the models no longer referenced and, for every referenced studio
// model, calls IMDLCache::TouchAllData (MDLCache004 slot 43, datacache.dll+
// A870), which reads the model in full -- header, vertices, meshes, and the
// driver's copy. In a local or bot game that is every model the server
// precaches (about 2,200 on Dust 2: every agent, gun and knife, the CS2 guns
// in all their forms). The 2013 engine checked mod_forcetouchdata there;
// this build does not, so models_on_demand's mod_forcetouchdata 0 never
// reached it. This is what the model flush 8 seconds into each map was
// throwing away again, with the trouble that brought (5 Dec 2026).
//
// So the call is replaced with a call into the GC that does nothing (and
// counts): every model's header is still there (the precache read it), and
// its meshes are read the first time it is drawn, as after the flush, but
// nothing is thrown away and no colour data is lost. The bytes around the
// call are checked first; a different engine.dll leaves it alone.
//
//   14E9DE  8B 0D xx xx xx xx    mov ecx, [g_pMDLCache]
//   14E9E4  0F B7 86 38 01 00 00 movzx eax, word ptr [esi+138h]   ; the model's MDL handle
//   14E9EB  50                   push eax
//   14E9EC  8B 11                mov edx, [ecx]
//   14E9EE  FF 92 AC 00 00 00    call [edx+0ACh]                   ; TouchAllData(handle)
//   14E9F4  EB 1E                jmp ...
//
// The 6-byte call becomes E8 (a call to SkipTouchAllData, which takes the
// handle off the stack as TouchAllData would) and a NOP.
constexpr uint32_t kTouchCallRva = 0x14E9EE;
volatile LONG s_touchSkipped;
bool s_touchTried;
bool s_touchPatched;

__declspec(naked) void SkipTouchAllData()
{
    __asm
    {
        lock inc dword ptr [s_touchSkipped]
        ret 4
    }
}

// Stops the engine touching every model while a map loads, which only filled the
// memory.
void ApplyNoTouchAtLoad()
{
    if (s_touchTried)
    {
        return;
    }
    HMODULE engine = GetModuleHandleA("engine.dll");
    if (!engine)
    {
        return; // not loaded yet: tried again at the next look
    }
    s_touchTried = true;
    uint8_t *site = reinterpret_cast<uint8_t *>(engine) + kTouchCallRva;
    static const uint8_t kExpected[] = { 0x0F, 0xB7, 0x86, 0x38, 0x01, 0x00, 0x00, 0x50, 0x8B, 0x11, 0xFF, 0x92, 0xAC, 0x00,
        0x00, 0x00, 0xEB, 0x1E };
    uint8_t *start = site - 10;
    if (!ReadableBytes(start, sizeof(kExpected)) || memcmp(start, kExpected, sizeof(kExpected)) != 0 || start[-6] != 0x8B ||
        start[-5] != 0x0D)
    {
        Platform::Print("caches: the engine's map load model pass is not as expected; models are still all read in when a map loads\n");
        return;
    }
    DWORD old = 0;
    if (!VirtualProtect(site, 6, PAGE_EXECUTE_READWRITE, &old))
    {
        Platform::Print("caches: could not change the engine's map load model pass\n");
        return;
    }
    const int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&SkipTouchAllData) - (reinterpret_cast<uintptr_t>(site) + 5));
    uint8_t patch[6] = { 0xE8, 0, 0, 0, 0, 0x90 };
    memcpy(patch + 1, &rel, 4);
    memcpy(site, patch, sizeof(patch));
    VirtualProtect(site, 6, old, &old);
    FlushInstructionCache(GetCurrentProcess(), site, 6);
    s_touchPatched = true;
    Platform::Print("caches: models are no longer all read in when a map loads (engine + 0x%X); each is read when first drawn\n",
        kTouchCallRva);
}

// Loads models when they are first needed instead of all at once. The level is
// models_on_demand in config.txt.
void ApplyModelsOnDemand(int level)
{
    if (!s_cvars)
    {
        HMODULE vstdlib = GetModuleHandleA("vstdlib.dll");
        CreateInterfaceFn factory =
            vstdlib ? reinterpret_cast<CreateInterfaceFn>(reinterpret_cast<void *>(GetProcAddress(vstdlib, "CreateInterface")))
                    : nullptr;
        s_cvars = factory ? factory("VEngineCvar007", nullptr) : nullptr;
        if (!s_cvars)
        {
            return;
        }
    }
    using FindVarFn = void *(__thiscall *)(void *, const char *);
    using SetValueFn = void(__thiscall *)(void *, const char *);
    FindVarFn findVar = *reinterpret_cast<FindVarFn *>(*reinterpret_cast<uint8_t **>(s_cvars) + kFindVarSlot);
    const int count = level >= 2 ? kOnDemandCount : 3;
    for (int i = 0; i < count; ++i)
    {
        if (s_onDemandSet[i])
        {
            continue;
        }
        void *var = findVar(s_cvars, kOnDemandVars[i]);
        if (!var || !ReadableBytes(var, 0x30))
        {
            continue; // not registered yet (its dll is not loaded)
        }
        const char *name = *reinterpret_cast<const char **>(static_cast<uint8_t *>(var) + 12);
        if (!name || !ReadableBytes(name, 8) || strcmp(name, kOnDemandVars[i]) != 0)
        {
            continue;
        }
        SetValueFn setValue = *reinterpret_cast<SetValueFn *>(*reinterpret_cast<uint8_t **>(var) + kSetValueSlot);
        setValue(var, "0");
        s_onDemandSet[i] = true;
        Platform::Print("caches: %s set to 0 (models_on_demand %d)\n", kOnDemandVars[i], level);
    }
}

// Test only: "model_flush_test" "1" sets the engine's hidden mem_force_flush
// to 1, which makes the model cache throw out everything not locked every
// time anything is added. That is the worst case for models_on_demand: if
// the engine is using anything the cache does not have locked, the game
// crashes within seconds instead of once in a long session.
bool s_flushTestSet;
// Test switch: sets the engine's hidden "always flush" setting so a full cache
// can be tried out.
void ApplyFlushTest()
{
    if (s_flushTestSet || !s_cvars)
    {
        return;
    }
    using FindVarFn = void *(__thiscall *)(void *, const char *);
    using SetValueFn = void(__thiscall *)(void *, const char *);
    FindVarFn findVar = *reinterpret_cast<FindVarFn *>(*reinterpret_cast<uint8_t **>(s_cvars) + kFindVarSlot);
    void *var = findVar(s_cvars, "mem_force_flush");
    if (!var || !ReadableBytes(var, 0x30))
    {
        return;
    }
    const char *name = *reinterpret_cast<const char **>(static_cast<uint8_t *>(var) + 12);
    if (!name || !ReadableBytes(name, 8) || strcmp(name, "mem_force_flush") != 0)
    {
        return;
    }
    SetValueFn setValue = *reinterpret_cast<SetValueFn *>(*reinterpret_cast<uint8_t **>(var) + kSetValueSlot);
    setValue(var, "1");
    s_flushTestSet = true;
    Platform::Print("caches: TEST mem_force_flush set to 1 (model_flush_test)\n");
}
