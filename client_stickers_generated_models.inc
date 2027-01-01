// Part of client_stickers.cpp: Generated sticker models, remembered and registered with the engine, and the
// ones kept between sessions
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// --- generating, verifying, remembering -------------------------------------

// A model's name is a hash of the spot it is for -- and of how it was made
// (wrapped over the surface or projected), so changing that makes new ones.
constexpr int kGeneratorVersion = 44; // raised with every change to how models are made, so kept ones are remade
                                     // (16 Oct 2026: four changes to the wrap went unseen behind kept models)
                                     // (44, 21 Oct 2026: a left-handed player's game made its first-person
                                     // models on the mirrored gun; those kept are remade)
float s_genLift = 0.015f; // "genlift x": how far the patch stands off the gun's surface, in game units (0.038 is what
                          // the game's own sticker models stand off, measured on the AK, but seen
                          // edge-on in the apply view that is a visible gap; our materials carry
                          // the decal depth bias, so less is safe, 17 Oct 2026); flat on the
                          // surface, a patch loses the depth test to the gun and is not seen (16 Oct 2026).
                          // (Ours stood 0.055 off, plus 0.003 a slot, to be in front of the game's; but the
                          // sticker shader writes no depth, so which sticker is in front is the order they
                          // are drawn in, not their height, and the extra height only showed, 16 Oct 2026.)
uint64_t ModelHashFor(const AoCacheKey &key)
{
    // (the method part is "|project75", as it was when the other shapes
    // could be chosen: every model made since keeps its name)
    char what[400], method[48];
    snprintf(method, sizeof(method), "|project%.0f", static_cast<double>(kGenProjectAngle));
    snprintf(what, sizeof(what), "%s|%d|%d|%.4f|%.4f|%.3f|%.4f%s|l%.3f|g%d", key.model, key.body, key.slot,
        static_cast<double>(key.across), static_cast<double>(key.up), static_cast<double>(key.rotate),
        static_cast<double>(key.size), method, static_cast<double>(s_genLift), kGeneratorVersion);
    return Fnv64(what);
}
bool s_menuOwnMaterials = true; // "menuown 0": the apply view's decals share the game's materials (stacking then only by slot order within a material)
bool s_menuAllDecals = false;   // "menualldecals 1": every sticker in the apply view as a decal (a stock-spot one projected onto nearby
                                //  bevels shows streaks the game's patch model never had, 16 Oct 2026: so only those under the one being placed)
bool s_genModels = true; // "genmodels 0" in the file: no models, every placed sticker a decal (on by default
                         // since 21 Oct 2026: they are what makes a placed sticker cost what a stock one does,
                         // and what lets another player's craft be made ahead of time, see Prewarm)
bool s_genOff;      // something failed: no more this session
constexpr float kGenLiftPerSlot = 0.0f;
constexpr uint32_t kMdlHardwareData = 0x3C; // IMDLCache::GetHardwareData(handle): the meshes as drawn

std::vector<AoCacheKey> s_generationFailed; // spots whose model could not be built: not tried again

struct GeneratedModel
{
    AoCacheKey key;
    Placement placement; // as the item (or the file) gives it
    char path[128]; // "models/weapons/stickers/v_models/gen_....mdl"
    int verts;
    int bone;
    int modelIndex;       // the engine's (client-side, negative)
    bool notReadyLogged;
    Clock::time_point nudgedAt; // NudgeGeneratedModel
    int refs;                   // our AddRefDynamicModel calls not yet released (ReleaseGeneratedRefs)
};
std::vector<GeneratedModel> s_generated;

// The model made for a gun's slot with this placement, if any.
const GeneratedModel *GeneratedFor(const char *gunPath, int body, int slot, const Placement &placement)
{
    for (const GeneratedModel &g : s_generated)
    {
        if (g.key.body == body && g.key.slot == slot && g.placement.across == placement.across
            && g.placement.up == placement.up && g.placement.rotate == placement.rotate
            && g.placement.size == placement.size && _stricmp(g.key.model, gunPath) == 0)
        {
            return &g;
        }
    }
    return nullptr;
}

const GeneratedModel *FindGenerated(const AoCacheKey &key)
{
    for (const GeneratedModel &g : s_generated)
    {
        if (g.key.body == key.body && g.key.slot == key.slot && g.key.across == key.across && g.key.up == key.up
            && g.key.rotate == key.rotate && g.key.size == key.size && strcmp(g.key.model, key.model) == 0)
        {
            return &g;
        }
    }
    return nullptr;
}

// --- the engine's model list ----------------------------------------------------
//
// C_BaseEntity::InitializeAsClientEntity(name) asks the engine's model info
// for the model's index and gives up on -1: a name is known only when the
// server precached it or the client registered it as a dynamic model. The
// game's own sticker models are known; ours must be registered first
// (RegisterDynamicModel(name, clientSide), which gives them a client-side
// index). Both functions are found in VModelInfoClient004's table by their
// first bytes, and GetModelIndex is tried on the gun before anything else.
void *s_modelInfo;
int s_vtModelIndex = -1;      // GetModelIndex(name)
int s_vtRegisterDynamic = -1; // RegisterDynamicModel(name, clientSide)
int s_vtGetModel = -1;        // GetModel(index) -> model_t
int s_vtAddRefDynamic = -1;   // AddRefDynamicModel(index): a dynamic model is loaded only once referenced
int s_vtReleaseDynamic = -1;  // ReleaseDynamicModel(index): found the same way (24 Oct 2026)
// A map change is under way (ReleaseGeneratedRefs, at the game's
// server_spawn) until the new map is loaded and we are in it: nothing is
// registered with or referenced by the engine meanwhile.
bool s_levelChanging;
Clock::time_point s_levelSettledAt; // when it was first seen loaded again (Update)
bool s_modelInfoOff;
// For the model flush after a map loads (client_cache_limits.cpp, 5 Dec 2026):
// every model we asked the engine for on this map, and when we last asked.
// The engine loads a model over the frames after it is asked for, and the
// flush must not come while one is still loading (ModelsSettled).
std::vector<int> s_askedThisMap;
Clock::time_point s_lastAskedAt;
void NoteAsked(int modelIndex)
{
    s_lastAskedAt = Clock::now();
    if (modelIndex != -1 && std::find(s_askedThisMap.begin(), s_askedThisMap.end(), modelIndex) == s_askedThisMap.end())
    {
        s_askedThisMap.push_back(modelIndex);
    }
}
constexpr uint32_t kModelType = 0x110; // model_t: 3 = a studio model, once loaded (0x108 load flags, 0x138 its handle)

// Finds the engine's model list, needed to use models we made ourselves.
bool ResolveModelInfo(const char *knownModel)
{
    if (s_modelInfo)
    {
        return s_vtRegisterDynamic >= 0;
    }
    if (s_modelInfoOff)
    {
        return false;
    }
    s_modelInfoOff = true; // until proven otherwise
    using CreateInterfaceFn = void *(*)(const char *, int *);
    HMODULE engine = GetModuleHandleA("engine.dll");
    auto factory = engine ? reinterpret_cast<CreateInterfaceFn>(
                                reinterpret_cast<void *>(GetProcAddress(engine, "CreateInterface")))
                          : nullptr;
    void *info = factory ? factory("VModelInfoClient004", nullptr) : nullptr;
    if (!info || !Readable(info, 4))
    {
        Platform::Print("stickers: no model info interface; generated models not drawn\n");
        return false;
    }
    void **vtable = Read<void **>(info, 0);
    if (!Readable(vtable, 80 * sizeof(void *)))
    {
        return false;
    }
    // GetModelIndex: push ebp / mov ebp,esp / push esi / push edi / mov edi,[ebp+8] / mov esi,ecx / test edi,edi / jne
    static const uint8_t kIndex[] = { 0x55, 0x8B, 0xEC, 0x56, 0x57, 0x8B, 0x7D, 0x08, 0x8B, 0xF1, 0x85, 0xFF, 0x75 };
    // RegisterDynamicModel: push ebp / mov ebp,esp / sub esp,104h / cmp byte ptr [ebp+0Ch],0
    static const uint8_t kRegister[] = { 0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x04, 0x01, 0x00, 0x00, 0x80, 0x7D, 0x0C, 0x00 };
    // GetModel(index): push ebp / mov ebp,esp / mov edx,[ebp+8] / cmp edx,-1 / jge
    static const uint8_t kGetModel[] = { 0x55, 0x8B, 0xEC, 0x8B, 0x55, 0x08, 0x83, 0xFA, 0xFF, 0x7D };
    // AddRefDynamicModel(index): push ebp / mov ebp,esp / push ebx / mov ebx,[ebp+8] / cmp ebx,-1 ... and,
    // within it, the model loader's AddRef: call [eax+8Ch] (its Release, the same shape, calls [eax+90h])
    static const uint8_t kRefHead[] = { 0x55, 0x8B, 0xEC, 0x53, 0x8B, 0x5D, 0x08, 0x83, 0xFB, 0xFF };
    static const uint8_t kRefCall[] = { 0xFF, 0x90, 0x8C, 0x00, 0x00, 0x00 };
    static const uint8_t kReleaseCall[] = { 0xFF, 0x90, 0x90, 0x00, 0x00, 0x00 };
    int release = -1, releaseHits = 0;
    int index = -1, reg = -1, getModel = -1, addRef = -1, indexHits = 0, regHits = 0, getHits = 0, refHits = 0;
    for (int i = 0; i < 80; i++)
    {
        const uint8_t *code = static_cast<const uint8_t *>(vtable[i]);
        if (!Readable(code, 96))
        {
            continue;
        }
        if (i < 8 && memcmp(code, kIndex, sizeof(kIndex)) == 0)
        {
            index = i;
            indexHits++;
        }
        if (i < 8 && memcmp(code, kGetModel, sizeof(kGetModel)) == 0)
        {
            getModel = i;
            getHits++;
        }
        if (memcmp(code, kRegister, sizeof(kRegister)) == 0)
        {
            reg = i;
            regHits++;
        }
        if (memcmp(code, kRefHead, sizeof(kRefHead)) == 0
            && FindBytes(kRefCall, sizeof(kRefCall), const_cast<uint8_t *>(code), const_cast<uint8_t *>(code) + 96))
        {
            addRef = i;
            refHits++;
        }
        if (memcmp(code, kRefHead, sizeof(kRefHead)) == 0
            && FindBytes(kReleaseCall, sizeof(kReleaseCall), const_cast<uint8_t *>(code), const_cast<uint8_t *>(code) + 96))
        {
            release = i;
            releaseHits++;
        }
    }
    if (indexHits != 1 || regHits != 1 || getHits != 1 || refHits != 1)
    {
        Platform::Print("stickers: the model info's functions were not found (%d, %d, %d, %d); generated models not drawn\n",
            indexHits, regHits, getHits, refHits);
        return false;
    }
    // (the gun is known only in a match, where the server precached it: in
    // the menus it is -1 too, so only the made-up name is a check)
    using ModelIndexFn = int(__thiscall *)(void *, const char *);
    const int known = VFunc<ModelIndexFn>(info, static_cast<uint32_t>(index * 4))(info, knownModel);
    const int unknown = VFunc<ModelIndexFn>(info, static_cast<uint32_t>(index * 4))(info, "models/weapons/stickers/v_models/gen_none.mdl");
    if (unknown != -1)
    {
        Platform::Print("stickers: the model info answers oddly (%s: %d, a made-up name: %d); generated models not drawn\n",
            knownModel, known, unknown);
        return false;
    }
    s_modelInfo = info;
    s_vtModelIndex = index;
    s_vtRegisterDynamic = reg;
    s_vtGetModel = getModel;
    s_vtAddRefDynamic = addRef;
    // (optional: without it a map change leaves kept models unloaded, as before 24 Oct 2026)
    s_vtReleaseDynamic = releaseHits == 1 ? release : -1;
    s_modelInfoOff = false;
    if (s_log)
    {
        Platform::Print("stickers: model info: GetModelIndex at %d, RegisterDynamicModel at %d, GetModel at %d, "
                        "AddRefDynamicModel at %d, ReleaseDynamicModel at %d (%s is %d)\n",
            index, reg, getModel, addRef, s_vtReleaseDynamic, knownModel, known);
    }
    return true;
}

// Whether a map is loaded: the GAME search path then starts with its .bsp.
// The engine's dynamic model loader only works in a map; a model queued for
// it from the menus was never loaded, and nothing queued after it was either
// (16 Oct 2026). So nothing is registered with it outside a map.
bool LevelLoaded()
{
    static Clock::time_point s_checked;
    static bool s_loaded;
    const Clock::time_point now = Clock::now();
    if (now - s_checked < std::chrono::milliseconds{ 500 })
    {
        return s_loaded;
    }
    s_checked = now;
    s_loaded = false;
    if (!ResolveFileSystem() || s_fsGetSearchPath < 0)
    {
        return false;
    }
    // (64 KB, not 4 KB: every generated pack mounted after the map is put
    // ahead of its .bsp, and a few dozen of them pushed it out of a 4 KB
    // answer -- the map looked unloaded from then on. 21 Oct 2026)
    static char paths[65536];
    paths[0] = 0;
    int length = 0;
    if (CallGetSearchPath(s_fileSystem, s_fsGetSearchPath, paths, sizeof(paths), &length) && length > 0)
    {
        paths[sizeof(paths) - 1] = 0;
        for (char *c = paths; *c; c++)
        {
            *c = static_cast<char>(*c >= 'A' && *c <= 'Z' ? *c + 32 : *c);
        }
        s_loaded = strstr(paths, ".bsp") != nullptr;
    }
    return s_loaded;
}

// Makes a generated model's name known to the engine; true with its index.
// Only in a map (LevelLoaded): elsewhere false, to be tried again later.
bool RegisterGeneratedModel(const char *path, const char *gunPath, int &modelIndex, const char *&why)
{
    why = "no map is loaded";
    modelIndex = -1;
    if (!LevelLoaded() || s_levelChanging)
    {
        return false;
    }
    why = "the engine's model list is not reachable";
    if (!ResolveModelInfo(gunPath))
    {
        return false;
    }
    using RegisterFn = int(__thiscall *)(void *, const char *, bool);
    using ModelIndexFn = int(__thiscall *)(void *, const char *);
    const int registered = VFunc<RegisterFn>(s_modelInfo, static_cast<uint32_t>(s_vtRegisterDynamic * 4))(s_modelInfo,
        path, true);
    modelIndex = VFunc<ModelIndexFn>(s_modelInfo, static_cast<uint32_t>(s_vtModelIndex * 4))(s_modelInfo, path);
    static char detail[160];
    if (registered == -1 || modelIndex == -1 || modelIndex != registered)
    {
        snprintf(detail, sizeof(detail), "the engine would not register the model (%d, then %d)", registered, modelIndex);
        why = detail;
        return false;
    }
    // referenced, so that the engine loads it (over the next frames); never released
    using AddRefFn = void(__thiscall *)(void *, int);
    VFunc<AddRefFn>(s_modelInfo, static_cast<uint32_t>(s_vtAddRefDynamic * 4))(s_modelInfo, modelIndex);
    NoteAsked(modelIndex);
    return true;
}

// A model the engine has not loaded (its model_t left at type 0: a level
// change drops client-side dynamic models registered in the menus, 16 Oct
// 2026) is registered and referenced again, which puts it back on the
// loader's queue. At most every two seconds a model.
void NudgeGeneratedModel(GeneratedModel &g)
{
    const Clock::time_point now = Clock::now();
    if (now < g.nudgedAt + std::chrono::seconds{ 2 } || !LevelLoaded() || s_levelChanging)
    {
        return;
    }
    g.nudgedAt = now;
    if (g.modelIndex == -1)
    {
        const char *why = "";
        if (RegisterGeneratedModel(g.path, g.key.model, g.modelIndex, why))
        {
            g.refs++;
            if (s_log)
            {
                Platform::Print("stickers: %s registered with the engine now (index %d)\n", g.path, g.modelIndex);
            }
        }
        return;
    }
    if (!s_modelInfo || s_vtRegisterDynamic < 0 || s_vtAddRefDynamic < 0)
    {
        return;
    }
    using RegisterFn = int(__thiscall *)(void *, const char *, bool);
    using AddRefFn = void(__thiscall *)(void *, int);
    const int index = VFunc<RegisterFn>(s_modelInfo, static_cast<uint32_t>(s_vtRegisterDynamic * 4))(s_modelInfo, g.path,
        true);
    if (index != -1)
    {
        g.modelIndex = index;
        VFunc<AddRefFn>(s_modelInfo, static_cast<uint32_t>(s_vtAddRefDynamic * 4))(s_modelInfo, index);
        g.refs++;
        NoteAsked(index);
    }
    if (s_log)
    {
        Platform::Print("stickers: %s asked of the engine again (index %d)\n", g.path, index);
    }
}

// A map is about to load (the game's server_spawn, through
// ClientWinChance::SetLevelChangeCallback): every reference we hold on a
// generated model is let go. (24 Oct 2026)
//
// Why: at the end of a map load the engine first flushes the client-side
// dynamic models nobody references (FlushDynamicModels), then unloads every
// model not touched by the new map (PurgeUnusedModels) -- ours included,
// referenced or not. A model we still referenced is left in the dynamic
// model table marked loaded, with nothing loaded behind it, and asking for
// it again does nothing: on every map after the first, the generated models
// never loaded and the game's own sticker models were drawn instead (the
// 24 Oct test: "is not loaded by the engine yet (type 0)" at every deploy,
// asked again every 2 s for ever). Let go first, a model is flushed with the
// rest, and registering it on the new map loads it afresh.
//
// Nothing is registered or referenced again (s_levelChanging) until the new
// map is loaded and we are in it (Update).
void CharmThirdForget();

// Lets go of the models we made.
void ReleaseGeneratedRefs()
{
    CharmThirdForget(); // the charms' third-person models let go too
    s_levelChanging = true;
    s_levelSettledAt = Clock::time_point{};
    s_askedThisMap.clear(); // the new map starts with nothing asked for
    if (!s_modelInfo || s_vtReleaseDynamic < 0)
    {
        return;
    }
    using ReleaseFn = void(__thiscall *)(void *, int);
    int released = 0;
    for (GeneratedModel &g : s_generated)
    {
        while (g.refs > 0 && g.modelIndex != -1)
        {
            VFunc<ReleaseFn>(s_modelInfo, static_cast<uint32_t>(s_vtReleaseDynamic * 4))(s_modelInfo, g.modelIndex);
            g.refs--;
            released++;
        }
        g.refs = 0;
        g.notReadyLogged = false;
        g.nudgedAt = Clock::time_point{};
    }
    Platform::Print("stickers: a map is ending or loading: %d references to generated models let go\n", released);
}

// The engine's model for a generated model's index, once loaded (a studio model).
bool GeneratedModelReady(int modelIndex, int &type)
{
    type = -1;
    if (modelIndex == -1 || !s_modelInfo || s_vtGetModel < 0)
    {
        return false;
    }
    using GetModelFn = const uint8_t *(__thiscall *)(void *, int);
    const uint8_t *model = VFunc<GetModelFn>(s_modelInfo, static_cast<uint32_t>(s_vtGetModel * 4))(s_modelInfo, modelIndex);
    if (!model || !Readable(model, kModelType + 4))
    {
        return false;
    }
    type = Read<int>(model, kModelType);
    return type == 3;
}

// --- the models kept between sessions (16 Oct 2026) ----------------------------
//
// A model's pack is named by its spot ("m_<hash>_dir.vpk"), or shared with
// the models made with it ("m_b<id>_dir.vpk", 23 Oct 2026), and each model
// is listed in stickers_generated\index.txt with what GeneratedFor needs to
// find it again, and the pack it is in (a 16th field: a line without it is
// in "m_<hash>"; the launcher reads the same lines). At start every listed
// pack still there is mounted, once, and its models registered with the
// engine, so a craft seen before is a model from its very first deploy. The
// folder is capped ("gencache <MB>", 256 by default): the oldest packs go first.
float s_genCacheMb = 256.0f;
bool s_keptMounted;

// Remembers a finished sticker model on disk, so it does not have to be made
// again.
void RememberGenerated(const GeneratedModel &made, const char *hash, const char *pack)
{
    char dir[MAX_PATH];
    if (!GeneratedDirectory(dir, sizeof(dir)))
    {
        return;
    }
    char index[MAX_PATH];
    snprintf(index, sizeof(index), "%s\\index.txt", dir);
    FILE *file = fopen(index, "a");
    if (!file)
    {
        return;
    }
    fprintf(file, "6|%s|%s|%d|%d|%.9g|%.9g|%.9g|%.9g|%.9g|%.9g|%.9g|%.9g|%d|%d|%s\n", hash, made.key.model, made.key.body,
        made.key.slot, static_cast<double>(made.key.across), static_cast<double>(made.key.up),
        static_cast<double>(made.key.rotate), static_cast<double>(made.key.size), static_cast<double>(made.placement.across),
        static_cast<double>(made.placement.up), static_cast<double>(made.placement.rotate),
        static_cast<double>(made.placement.size), made.bone, made.verts, pack);
    fclose(file);
}

// At start: trims the folder to its cap, mounts the kept packs and registers
// their models. Once.
void MountKeptModels()
{
    GC_ZONE("gc.stickers.MountKept"); // profiling build only
    if (s_keptMounted || !s_genModels || s_genOff)
    {
        return;
    }
    s_keptMounted = true;
    if (!ResolveFileSystem())
    {
        return;
    }
    char dir[MAX_PATH];
    if (!GeneratedDirectory(dir, sizeof(dir)))
    {
        return;
    }

    // the packs there, oldest first, and the cap
    struct Kept
    {
        char hash[40]; // what is between "m_" and "_dir.vpk": a model's hash, or "b<id>" for a shared pack
        uint64_t written;
        uint32_t bytes;
    };
    std::vector<Kept> packs;
    {
        char pattern[MAX_PATH];
        snprintf(pattern, sizeof(pattern), "%s\\m_*_dir.vpk", dir);
        WIN32_FIND_DATAA found;
        HANDLE search = FindFirstFileA(pattern, &found);
        if (search != INVALID_HANDLE_VALUE)
        {
            do
            {
                Kept kept = {};
                const size_t length = strlen(found.cFileName);
                if (length > 10 && length - 10 < sizeof(kept.hash)) // "m_" + hash + "_dir.vpk"
                {
                    memcpy(kept.hash, found.cFileName + 2, length - 10);
                    kept.written = (static_cast<uint64_t>(found.ftLastWriteTime.dwHighDateTime) << 32)
                        | found.ftLastWriteTime.dwLowDateTime;
                    kept.bytes = found.nFileSizeLow;
                    packs.push_back(kept);
                }
            } while (FindNextFileA(search, &found));
            FindClose(search);
        }
    }
    std::sort(packs.begin(), packs.end(), [](const Kept &a, const Kept &b) { return a.written < b.written; });
    uint64_t total = 0;
    for (const Kept &kept : packs)
    {
        total += kept.bytes;
    }
    const uint64_t cap = static_cast<uint64_t>(s_genCacheMb * 1024.0f * 1024.0f);
    // and by count: each pack is a mount, and other players' crafts are kept
    // too since they are made ahead of time (21 Oct 2026)
    constexpr size_t kKeptPacksMax = 400;
    size_t dropped = 0;
    while (dropped < packs.size() && (total > cap || packs.size() - dropped > kKeptPacksMax))
    {
        char old[MAX_PATH];
        snprintf(old, sizeof(old), "%s\\m_%s_dir.vpk", dir, packs[dropped].hash);
        DeleteFileA(old);
        total -= packs[dropped].bytes;
        dropped++;
    }

    // the index: what is still there is mounted and registered; the index is
    // written again without the rest
    char indexPath[MAX_PATH];
    snprintf(indexPath, sizeof(indexPath), "%s\\index.txt", dir);
    std::vector<std::string> keptLines;
    std::vector<std::string> listedPacks; // what is between "m_" and "_dir.vpk", for the packs a kept line is in
    int mounted = 0, registered = 0;
    FILE *file = fopen(indexPath, "r");
    if (file)
    {
        char line[600];
        while (fgets(line, sizeof(line), file))
        {
            GeneratedModel made = {};
            char hash[40] = {};
            char packBase[48] = {}; // "m_<hash>" or "m_b<id>"; left out before 23 Oct 2026 ("m_<hash>")
            int version = 0;
            const int fields = sscanf(line, "%d|%39[^|]|%127[^|]|%d|%d|%f|%f|%f|%f|%f|%f|%f|%f|%d|%d|%47[A-Za-z0-9_]",
                &version, hash, made.key.model, &made.key.body, &made.key.slot, &made.key.across, &made.key.up,
                &made.key.rotate, &made.key.size, &made.placement.across, &made.placement.up, &made.placement.rotate,
                &made.placement.size, &made.bone, &made.verts, packBase);
            if (fields < 15 || version != 6) // 1: models on one bone; 2: every surface under the sticker; 3: hidden triangles only dropped whole; 4: standing 0.055 off; 5: projected (16 Oct 2026)
            {
                continue;
            }
            if (fields < 16 || strncmp(packBase, "m_", 2) != 0 || !packBase[2])
            {
                snprintf(packBase, sizeof(packBase), "m_%s", hash);
            }
            const char *packId = packBase + 2;
            bool present = false;
            for (size_t i = dropped; i < packs.size(); i++)
            {
                if (_stricmp(packs[i].hash, packId) == 0)
                {
                    present = true;
                    break;
                }
            }
            if (!present || GeneratedFor(made.key.model, made.key.body, made.key.slot, made.placement))
            {
                continue;
            }
            // made the way models are made now (wrapped or projected), or made again
            char expected[40];
            snprintf(expected, sizeof(expected), "%016llx", static_cast<unsigned long long>(ModelHashFor(made.key)));
            if (strcmp(expected, hash) != 0)
            {
                continue;
            }
            if (!PackMounted(packBase))
            {
                if (!MountPack(dir, packBase))
                {
                    break;
                }
                NoteMounted(packBase);
                mounted++;
            }
            made.placement.set = true;
            snprintf(made.path, sizeof(made.path), "models/weapons/stickers/v_models/gen_%s.mdl", hash);
            const char *why = "";
            if (RegisterGeneratedModel(made.path, made.key.model, made.modelIndex, why))
            {
                registered++;
                made.refs = 1;
            }
            else if (LevelLoaded())
            {
                Platform::Print("stickers: kept model %s: %s\n", hash, why);
                continue;
            }
            s_generated.push_back(made);
            keptLines.push_back(line);
            listedPacks.push_back(packId);
        }
        fclose(file);
    }
    file = fopen(indexPath, "w");
    if (file)
    {
        for (const std::string &kept : keptLines)
        {
            fputs(kept.c_str(), file);
        }
        fclose(file);
    }
    // packs the index does not list any more (or never did) go
    size_t unlisted = 0;
    for (size_t i = dropped; i < packs.size(); i++)
    {
        bool listed = false;
        for (const std::string &packId : listedPacks)
        {
            if (_stricmp(packId.c_str(), packs[i].hash) == 0)
            {
                listed = true;
                break;
            }
        }
        if (!listed)
        {
            char old[MAX_PATH];
            snprintf(old, sizeof(old), "%s\\m_%s_dir.vpk", dir, packs[i].hash);
            DeleteFileA(old);
            unlisted++;
        }
    }
    dropped += unlisted;
    if (s_log || dropped)
    {
        Platform::Print("stickers: kept models: %u packs (%.1f MB), %u dropped for the cap, %d mounted, %d registered\n",
            static_cast<unsigned>(packs.size()), static_cast<double>(total) / (1024.0 * 1024.0),
            static_cast<unsigned>(dropped), mounted, registered);
    }
}

Clock::time_point s_handOffAt; // when to have the game make the sticker models again (generated ones ready)
bool s_handOffWanted;

