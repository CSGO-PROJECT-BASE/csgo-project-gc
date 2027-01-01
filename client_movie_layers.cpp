#include "stdafx.h"
#include "client_movie_layers.h"
#include "platform.h"

// See client_movie_layers.h (12 Dec 2026).
//
// The interface slots used (the 2023 CS:GO build, 32-bit):
//   IMaterialSystem (materialsystem.dll, VMaterialSystem080)
//     84  FindMaterial(name, group, complain, prefix)  (client_stickers.cpp uses the same, 0x150)
//    115  GetRenderContext()                            (AddRefs what it gives back)
//   IMatRenderContext
//      1  Release
//      7  GetRenderTarget()          (null while drawing to the screen itself)
//      9  Bind(material, proxyData)
//     11  DepthRange(zNear, zFar)   (the game draws the gun in your hands between
//         DepthRange(0, 0.1) and DepthRange(0, 1): CViewRender::DrawViewModels)
//     62  GetDynamicMesh(buffered, vertexOverride, indexOverride, autoBind)
//     78  ClearColor3ub(r, g, b)   79 ClearColor4ub(r, g, b, a)  (HLAE's csgo
//         AfxInterfaces.h has ClearColor4ub at 79 for this build)
//    169  GetDynamicMeshEx(vertexFormat (64-bit), buffered, vertexOverride, indexOverride, autoBind)
//   IMaterial
//      0  GetName   1 GetTextureGroupName   12 IncrementReferenceCount   30 GetMaterialVarFlag
//   IVEngineClient (engine.dll, VEngineClient014)
//     82  IsPlayingDemo
//   ICvar (vstdlib.dll, VEngineCvar007)
//     16  FindVar; the 32-bit ConVar: name at 12, m_pParent at 28, the parent's text at 36
//
// The game's drawing must not be queued to another thread while a layer is
// on (mat_queue_mode 0, which the filming settings set): queued, the models
// are drawn by the render thread on a second render context this never sees.

#if defined(_WIN32) && !defined(_WIN64) && defined(_MSC_VER)

#include <windows.h>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace ClientMovieLayers
{

namespace
{

using CreateInterfaceFn = void *(__cdecl *)(const char *, int *);

constexpr int kMsFindMaterial = 84;
constexpr int kMsGetRenderContext = 115;
constexpr int kCtxRelease = 1;
constexpr int kCtxGetRenderTarget = 7;
constexpr int kCtxBind = 9;
constexpr int kCtxDepthRange = 11;
constexpr int kCtxClearBuffers = 12; // ClearBuffers(colour, depth, stencil), the slot after DepthRange
constexpr int kCtxGetDynamicMesh = 62;
constexpr int kCtxGetDynamicMeshEx = 169;
constexpr int kCtxClearColor3ub = 78;
constexpr int kCtxClearColor4ub = 79;
constexpr int kMatGetName = 0;
constexpr int kMatGetGroup = 1;
constexpr int kMatAddRef = 12;
constexpr int kMatSetVarFlag = 29; // IMaterial::SetMaterialVarFlag(flag, on)
constexpr int kMatGetVarFlag = 30;
constexpr int kMaterialVarIgnoreZ = 1 << 15; // MATERIAL_VAR_IGNOREZ
constexpr int kMaterialVarModel = 1 << 11;  // MATERIAL_VAR_MODEL
constexpr int kMaterialVarDecal = 1 << 16;  // MATERIAL_VAR_DECAL
constexpr int kMaterialVarAdditive = 1 << 7;     // MATERIAL_VAR_ADDITIVE
constexpr int kMaterialVarAlphaTest = 1 << 8;    // MATERIAL_VAR_ALPHATEST
constexpr int kMaterialVarTranslucent = 1 << 21; // MATERIAL_VAR_TRANSLUCENT
constexpr int kEngineIsPlayingDemo = 82;
constexpr int kCvarFindVar = 16;
constexpr int kConVarSetValue = 14; // ConVar::SetValue(const char *)
// The depth layer's range in game units: black at kDepthNear, white at the
// far distance ("setinfo cs_movie_depth_far <units>", default kDepthFar).
// The game's DebugDepth shader reads them from mat_debugdepthval and
// mat_debugdepthvalmax, which are hidden from the console in this build.
constexpr const char *kDepthNear = "7";
constexpr const char *kDepthFar = "2000";
// THE X-RAY LAYER'S RANGE (18 Dec 2026). Players are drawn by distance, black
// at kDepthNear and white from kXrayFar on. The player you watch has a third
// person body and gun right at the camera (within about 40 units); drawn
// flat white they came through as a "player" in the bottom right. Drawn by
// distance they are near black, and the edit, which keeps only the bright
// parts, drops them. Every other player further than about 60 units away
// comes out white.
constexpr const char *kXrayFar = "160";

enum Mode : int
{
    ModeNone = 0,
    ModeGreen = 1,
    ModeDepth = 2,
    ModeGun = 3, // the gun in your hands alone on green: everything else green
    // PLAYERS THROUGH WALLS (17 Dec 2026), for the frag movie's X-ray on a
    // wallbang: the screen black, the map, sky, effects and your own hands
    // and gun left out, and every other player (and what they hold) flat
    // white. With the map left out there is nothing in front of a player to
    // hide them. Only ever on while a recording plays, like every layer here.
    ModeXray = 4,
};

enum Replacement : int
{
    RepGreen,
    RepGreenModel,
    RepDepth,
    RepDepthModel,
    RepWhite,
    RepNoDraw,
    RepXray, // players in the X-ray layer: by distance, drawn over walls (18 Dec 2026)
    RepChamsEnemy, // CHAMS (18 Dec 2026): an enemy, flat pure red, drawn over walls
    RepChamsTeam,  // CHAMS (18 Dec 2026): a team mate, flat pure green, drawn over walls
    RepCount,
};

const char *const kReplacementNames[RepCount] = {
    "csgo_project/movie_green",
    "csgo_project/movie_green_model",
    "csgo_project/movie_depth",
    "csgo_project/movie_depth_model",
    "csgo_project/movie_white",
    "csgo_project/movie_nodraw",
    "csgo_project/movie_xray",
    "csgo_project/movie_chams_enemy",
    "csgo_project/movie_chams_team",
};

enum Kind : int
{
    KindKeep,        // the game's own screen and engine materials: never touched
    KindPlayerOrGun, // players, guns, hands, gloves, skins, stickers, charms, shells
    KindWorld,       // the map, props, other models, cables
    KindSky,
    KindEffect,      // particles, sprites, effects
    KindDecal,       // marks on walls (bullet holes, blood, sprays)
};

const char *const kKindNames[] = { "kept", "player or gun", "world", "sky", "effect", "wall mark" };

// --- state -------------------------------------------------------------------

std::atomic<int> s_mode{ ModeNone };
// True while the game draws the gun in your hands (see kCtxDepthRange).
std::atomic<bool> s_inViewModel{ false };
// CHAMS (18 Dec 2026): the team of the player being filmed (2 T, 3 CT, 0 not
// known), read once a frame while the X-ray layer is on, so the other players
// can be keyed as enemy (red) or team mate (green). And the team of the last
// player material drawn, for a material of a player model that does not say
// which team it is (a model's materials are drawn one after another).
std::atomic<int> s_ownerTeam{ 0 };
int s_lastPlayerTeam = 0;
// CHAMS (18 Dec 2026): with the map left out the game does not wipe the
// picture between frames, so every player left a row of copies of
// themselves behind (seen in the first chams test on the AK wallbang).
// Wiping at the map's first material after the players wiped the players
// too (the second test came out all black: some of the map is drawn after
// them). So it is done where the game itself would with gl_clear on: when
// it clears the depth at the start of the main view, the colour is cleared
// to black with it (HookClearBuffers). The launcher turns the hands view off
// for this layer, as its own depth clear would wipe the players.
void *s_replacements[RepCount];

struct Hooked
{
    void **vtable = nullptr;
    void *bind = nullptr;
    void *depthRange = nullptr;
    void *dynamicMesh = nullptr;
    void *dynamicMeshEx = nullptr;
    void *clearColor3 = nullptr;
    void *clearColor4 = nullptr;
    void *clearBuffers = nullptr;
};
constexpr int kMostVtables = 8;
Hooked s_hooked[kMostVtables];
std::atomic<int> s_hookedCount{ 0 };

bool s_checkedEnvironment;
bool s_allowed;
bool s_gaveUp;
void *s_materials;    // VMaterialSystem080
void *s_engine;       // VEngineClient014
void *s_cvars;        // VEngineCvar007
void *s_layerParent;  // the cs_movie_layer ConVar's parent, once setinfo has made it
void *s_queueParent;  // mat_queue_mode's parent
int s_shownMode = -1;
bool s_warnedQueue;
bool s_warnedNotDemo;

// What each material the game drew with became, written to gc_log once each
// (the first 160), to check the sorting. Filled from Bind, written from Update.
std::mutex s_seenLock;
std::vector<std::string> s_seenPending;
std::vector<void *> s_seenMaterials;
constexpr size_t kMostSeen = 400;
int s_seenMode = -1; // the layer the list above is for: it starts again at every change

// --- small helpers -----------------------------------------------------------

template <typename T> T Slot(void *object, int index)
{
    return reinterpret_cast<T>((*reinterpret_cast<void ***>(object))[index]);
}

bool Begins(const char *text, const char *prefix)
{
    return _strnicmp(text, prefix, strlen(prefix)) == 0;
}

bool ReadPointer(const void *at, void *&out)
{
    __try
    {
        out = *reinterpret_cast<void *const *>(at);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

// Copies up to 31 characters of a C string, false on a bad pointer.
bool ReadShortText(const char *text, char (&out)[32])
{
    __try
    {
        size_t i = 0;
        for (; i < sizeof(out) - 1 && text[i]; i++)
        {
            out[i] = text[i];
        }
        out[i] = '\0';
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        out[0] = '\0';
        return false;
    }
}

void *Factory(const char *module, const char *name)
{
    HMODULE handle = GetModuleHandleA(module);
    auto factory = handle ? reinterpret_cast<CreateInterfaceFn>(reinterpret_cast<void *>(GetProcAddress(handle, "CreateInterface")))
                          : nullptr;
    return factory ? factory(name, nullptr) : nullptr;
}

// CHAMS (18 Dec 2026): THE TEAM OF THE PLAYER BEING FILMED. The recording is
// watched from the player's own eyes (spec_mode 4), so the local player is a
// spectator whose target is the player filmed. Network table offsets are found by name,
// VClient018 GetAllClasses slot 8, VEngineClient014 GetLocalPlayer slot 12,
// VClientEntityList003 GetClientEntity slot 3. 0 when not known.
uint32_t FindNetworkOffset(const uint8_t *table, const char *name, int depth)
{
    if (depth > 10 || !table)
    {
        return 0;
    }
    __try
    {
        const uint8_t *props = *reinterpret_cast<const uint8_t *const *>(table);
        const int count = *reinterpret_cast<const int *>(table + 4);
        if (!props || count <= 0 || count > 4096)
        {
            return 0;
        }
        for (int i = 0; i < count; i++)
        {
            const uint8_t *prop = props + i * 0x3C;
            const char *propName = *reinterpret_cast<const char *const *>(prop);
            const uint8_t *inner = *reinterpret_cast<const uint8_t *const *>(prop + 0x28);
            const uint32_t offset = *reinterpret_cast<const uint32_t *>(prop + 0x2C);
            if (propName && !strncmp(propName, name, 64))
            {
                return offset;
            }
            if (inner)
            {
                if (const uint32_t found = FindNetworkOffset(inner, name, depth + 1))
                {
                    return offset + found;
                }
            }
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    return 0;
}

// Reads which team an entity's owner is on, so films can colour the enemy and
// your own team differently.
int ReadOwnerTeam()
{
    static void *s_engineClient;
    static void *s_clientList;
    static uint32_t s_offTeam, s_offObsMode, s_offObsTarget;
    static bool s_looked;
    if (!s_looked)
    {
        s_looked = true;
        s_engineClient = Factory("engine.dll", "VEngineClient014");
        s_clientList = Factory("client.dll", "VClientEntityList003");
        void *client = Factory("client.dll", "VClient018");
        __try
        {
            const uint8_t *clientClass = client ? Slot<const uint8_t *(__thiscall *)(void *)>(client, 8)(client) : nullptr;
            for (int guard = 0; clientClass && guard < 1024; guard++)
            {
                const char *className = *reinterpret_cast<const char *const *>(clientClass + 8);
                const uint8_t *table = *reinterpret_cast<const uint8_t *const *>(clientClass + 0xC);
                if (className && !strcmp(className, "CCSPlayer"))
                {
                    s_offTeam = FindNetworkOffset(table, "m_iTeamNum", 0);
                    s_offObsMode = FindNetworkOffset(table, "m_iObserverMode", 0);
                    s_offObsTarget = FindNetworkOffset(table, "m_hObserverTarget", 0);
                    break;
                }
                clientClass = *reinterpret_cast<const uint8_t *const *>(clientClass + 0x10);
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
        Platform::Print("movie layers: chams teams %s (team +0x%x, camera +0x%x +0x%x)\n",
            s_engineClient && s_clientList && s_offTeam && s_offObsMode && s_offObsTarget ? "found" : "NOT found, every player keyed as an enemy",
            s_offTeam, s_offObsMode, s_offObsTarget);
    }
    if (!s_engineClient || !s_clientList || !s_offTeam || !s_offObsMode || !s_offObsTarget)
    {
        return 0;
    }
    __try
    {
        auto entity = [](int index) -> uint8_t * {
            return static_cast<uint8_t *>(Slot<void *(__thiscall *)(void *, int)>(s_clientList, 3)(s_clientList, index));
        };
        const int localIndex = Slot<int(__thiscall *)(void *)>(s_engineClient, 12)(s_engineClient);
        uint8_t *local = localIndex > 0 && localIndex <= 64 ? entity(localIndex) : nullptr;
        if (!local)
        {
            return 0;
        }
        uint8_t *filmed = local;
        const int obsMode = *reinterpret_cast<int *>(local + s_offObsMode);
        if (obsMode != 0)
        {
            const uint32_t handle = *reinterpret_cast<uint32_t *>(local + s_offObsTarget);
            const int target = static_cast<int>(handle & 0xFFF);
            filmed = handle != 0xFFFFFFFFu && target > 0 && target <= 64 ? entity(target) : nullptr;
        }
        if (!filmed)
        {
            return 0;
        }
        const int team = *reinterpret_cast<int *>(filmed + s_offTeam);
        return team == 2 || team == 3 ? team : 0;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return 0;
    }
}

// The parent ConVar of a cvar, checked by its name (see the slot list above).
void *FindParent(const char *name)
{
    if (!s_cvars)
    {
        return nullptr;
    }
    __try
    {
        void *var = Slot<void *(__thiscall *)(void *, const char *)>(s_cvars, kCvarFindVar)(s_cvars, name);
        if (!var)
        {
            return nullptr;
        }
        const char *found = *reinterpret_cast<const char **>(static_cast<uint8_t *>(var) + 12);
        if (!found || strcmp(found, name) != 0)
        {
            return nullptr;
        }
        return *reinterpret_cast<void **>(static_cast<uint8_t *>(var) + 28);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return nullptr;
    }
}

// Sets a cvar the console cannot reach (hidden ones included). False if it
// was not found.
bool SetCvar(const char *name, const char *value)
{
    if (!s_cvars)
    {
        return false;
    }
    __try
    {
        void *var = Slot<void *(__thiscall *)(void *, const char *)>(s_cvars, kCvarFindVar)(s_cvars, name);
        if (!var)
        {
            return false;
        }
        Slot<void(__thiscall *)(void *, const char *)>(var, kConVarSetValue)(var, value);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

bool ParentText(void *parent, char (&out)[32])
{
    void *text = nullptr;
    return parent && ReadPointer(static_cast<uint8_t *>(parent) + 36, text) && text
        && ReadShortText(static_cast<const char *>(text), out);
}

bool IsPlayingDemo()
{
    if (!s_engine)
    {
        return false;
    }
    __try
    {
        return Slot<bool(__thiscall *)(void *)>(s_engine, kEngineIsPlayingDemo)(s_engine);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

// --- which material becomes which --------------------------------------------

// Says what kind of thing a material is (player, gun, world, effect), from its
// name and texture group.
Kind Classify(const char *name, const char *group)
{
    if (!name || !group)
    {
        return KindKeep;
    }
    if (Begins(name, "csgo_project/movie_"))
    {
        return KindKeep;
    }
    // The soft shadows players, swaying trees and other moving props throw
    // on the ground and walls (render-to-texture shadows), drawn over the map
    // afterwards: they left darker patches on the green screen (12 Dec 2026).
    if (Begins(name, "decals/rendershadow") || Begins(name, "decals/rendermodelshadow")
        || Begins(name, "decals/simpleshadow") || Begins(name, "decals/shadow"))
    {
        return KindDecal;
    }
    // Our stickers and charms are drawn as decals on the gun ("stickers/...",
    // "charms/..."), the game's own sticker and skin materials are
    // "sticker_..." and "cs_custom_material_...": all part of the gun.
    if (Begins(name, "stickers/") || Begins(name, "sticker_") || Begins(name, "charms/")
        || Begins(name, "cs_custom_material_"))
    {
        return KindPlayerOrGun;
    }
    if (!strcmp(group, "World textures"))
    {
        return KindWorld;
    }
    if (!strcmp(group, "SkyBox textures"))
    {
        return KindSky;
    }
    if (!strcmp(group, "StaticProp textures"))
    {
        return Begins(name, "models/weapons/") ? KindPlayerOrGun : KindWorld;
    }
    if (!strcmp(group, "Model textures"))
    {
        if (Begins(name, "models/player/contactshadows/"))
        {
            return KindWorld;
        }
        if (Begins(name, "models/player/") || Begins(name, "models/weapons/") || Begins(name, "models/shells/"))
        {
            return KindPlayerOrGun;
        }
        return KindWorld; // props, chickens and the rest of the map's models
    }
    if (!strcmp(group, "Decal textures"))
    {
        return KindDecal;
    }
    if (!strcmp(group, "Particle textures") || !strcmp(group, "ClientEffect textures"))
    {
        return KindEffect;
    }
    if (!strcmp(group, "Other textures") || !strcmp(group, "Precached"))
    {
        if (Begins(name, "cable/"))
        {
            return KindWorld;
        }
        if (Begins(name, "effects/") || Begins(name, "particle/") || Begins(name, "sprites/"))
        {
            return KindEffect;
        }
    }
    // Everything else ("__" render targets, engine/ (the depth pre-pass
    // engine/writez included), dev/, the menus and HUD) is left alone.
    return KindKeep;
}

// Keeps a list of the materials seen in each layer, for the log.
void NoteSeen(void *material, const char *name, const char *group, Kind kind, void *chosen)
{
    std::lock_guard<std::mutex> lock(s_seenLock);
    const int mode = s_mode.load(std::memory_order_relaxed);
    if (mode != s_seenMode)
    {
        // Each layer gets its own list in gc_log, kept materials included,
        // so one filming run shows what every layer did with everything.
        s_seenMode = mode;
        s_seenMaterials.clear();
    }
    if (s_seenMaterials.size() >= kMostSeen)
    {
        return;
    }
    for (void *seen : s_seenMaterials)
    {
        if (seen == material)
        {
            return;
        }
    }
    s_seenMaterials.push_back(material);
    static const char *const kModeWords[] = { "off", "green", "depth", "gun", "xray" };
    std::string line = "movie layers [";
    line += mode >= 0 && mode <= 4 ? kModeWords[mode] : "?";
    line += "]: ";
    line += group ? group : "?";
    line += " | ";
    line += name ? name : "?";
    line += " -> ";
    line += kKindNames[kind];
    if (chosen == material)
    {
        line += " (drawn as normal)";
    }
    else if (chosen == s_replacements[RepNoDraw])
    {
        line += " (left out)";
    }
    else
    {
        line += " (replaced)";
    }
    s_seenPending.push_back(line);
}

// PLANTS (17 Dec 2026). Leaves, branches, bushes and the like are cut-out
// pictures on flat cards. In both layers they were drawn as whole cards: on
// Cache's A main, under the big tree, the depth layer came out as big black
// shapes over the first 4 s of the owner's AK wallbang (black is "right in
// front of the camera"), and the green screen layer had dark spiky cards at
// the top (lit green, so not plain green, so taken for a player). Trunks and
// bark are solid, so they are kept. Matched by name, as the game's cut-out
// flag was not set on all of them.
//
// WHOLE WORDS (25 Dec 2026). "fern" is inside "inferno", so most of Inferno's
// walls, floors and roofs were left out as plants; "tree" is inside "street",
// "plant" inside "cementplant" and "vine" inside "vineyard". Those short words
// now have to be a whole word: the letters between two slashes, underscores,
// numbers or other signs. The joined words that really are plants on our maps
// are written out (from the names in all 51 maps and the game's own files).
// The longer words are not inside any other word there, so they still count
// anywhere in the name ("largebushd", "awningfoliage").
bool PlantWholeWord(const std::string &lower)
{
    static const char *const kWhole[] = { "tree", "trees", "fern", "ferns", "vine", "vines", "plant", "plants", "ivy",
                                          "lily", "lilypads", "bigtree", "darktree", "miltree", "mosstree",
                                          "mosstreetiling", "treecard", "treeline", "inftreelinea", "treeroots",
                                          "treestump", "plainivy", "vineflat", "grapevines", "plantairport" };
    size_t at = 0;
    while (at < lower.size())
    {
        if (lower[at] < 'a' || lower[at] > 'z')
        {
            at++;
            continue;
        }
        size_t end = at;
        while (end < lower.size() && lower[end] >= 'a' && lower[end] <= 'z')
        {
            end++;
        }
        for (const char *word : kWhole)
        {
            if (lower.compare(at, end - at, word) == 0)
            {
                return true;
            }
        }
        at = end;
    }
    // the small ground plants of the Vineyard map, named after the map only
    return lower == "detail/detailsprites_vineyard";
}

// True for trees, grass and other plants, which films treat on their own.
bool Plant(const char *name)
{
    if (!name)
    {
        return false;
    }
    std::string lower(name);
    for (char &c : lower)
    {
        c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    }
    if (lower.find("bark") != std::string::npos || lower.find("trunk") != std::string::npos)
    {
        return false;
    }
    static const char *const kWords[] = { "foliage", "leaves", "leafs", "leaf", "branch", "bush", "weed", "grass",
                                          "flower", "hedge", "shrub", "cypress" };
    for (const char *word : kWords)
    {
        if (lower.find(word) != std::string::npos)
        {
            return true;
        }
    }
    return PlantWholeWord(lower);
}

// CHAMS (18 Dec 2026): which team a player model's material belongs to, by
// its folder: every CT model (the agents too) is a ctm_ one and every T
// model a tm_ one. 3 CT, 2 T, 0 when the name does not say.
int PlayerMaterialTeam(const char *name)
{
    std::string lower(name);
    for (char &c : lower)
    {
        c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    }
    if (lower.find("ctm_") != std::string::npos)
    {
        return 3;
    }
    if (lower.find("/tm_") != std::string::npos || lower.find("_tm_") != std::string::npos)
    {
        return 2;
    }
    return 0;
}

// Chooses which plain material a thing is drawn with in the layer being filmed.
void *Pick(void *material)
{
    const int mode = s_mode.load(std::memory_order_relaxed);
    if (mode == ModeNone || !material)
    {
        return material;
    }
    const char *name = Slot<const char *(__thiscall *)(void *)>(material, kMatGetName)(material);
    const char *group = Slot<const char *(__thiscall *)(void *)>(material, kMatGetGroup)(material);
    const Kind kind = Classify(name, group);
    if (kind == KindKeep)
    {
        // THE GAME'S GLOW AND BLUR PASSES (18 Dec 2026). The launcher turns
        // them off for every layer (mat_postprocess_enable 0), but the game
        // still drew them: in the owner's Cache film the X-ray layer came out
        // as a big soft white shape that grew over the clip, and the green
        // screen had a white glow over the sky. A layer is a mask, so these
        // are left out of every layer. Not dev/engine_post: that is also
        // the pass that puts the finished picture on the screen, and without
        // it the loading picture stayed behind (tried the same day). The
        // launcher turns the glow off for layers too (mat_disable_bloom 1).
        if (name
            && (Begins(name, "dev/blurfilter")
                || Begins(name, "dev/downsample") || !strcmp(name, "dev/lumcompare")
                || Begins(name, "dev/bloom")))
        {
            void *chosen = s_replacements[RepNoDraw] ? s_replacements[RepNoDraw] : material;
            NoteSeen(material, name, group, kind, chosen);
            return chosen;
        }
        NoteSeen(material, name, group, kind, material);
        return material;
    }
    auto flag = Slot<bool(__thiscall *)(void *, int)>(material, kMatGetVarFlag);
    // A model's material (a prop, a player). The flag alone missed some
    // props: the hanging cloths on Mirage came out black in the green screen
    // layer (12 Dec 2026), drawn with the plain (not model) green. Anything
    // the game files under model or prop textures is a model's.
    const bool model = flag(material, kMaterialVarModel) || !strcmp(group, "Model textures")
        || !strcmp(group, "StaticProp textures");
    void *chosen = material;
    if (mode == ModeGun)
    {
        if (s_inViewModel.load(std::memory_order_relaxed))
        {
            // the gun in your hands, the hands, gloves, skins and stickers
            chosen = kind == KindEffect ? s_replacements[RepNoDraw] : material;
            NoteSeen(material, name, group, kind, chosen ? chosen : material);
            return chosen ? chosen : material;
        }
        // everything else, the other players and their guns too
        chosen = kind == KindEffect || kind == KindDecal ? s_replacements[RepNoDraw]
                                                         : s_replacements[model ? RepGreenModel : RepGreen];
    }
    else if (mode == ModeXray)
    {
        // other players and what they hold flat white; everything else,
        // your own hands and gun included, left out
        //
        // 18 Dec 2026: your own gun in your hands is drawn black, not left
        // out. The player you watch has a third person body and gun too, and
        // its arms and gun sit right where the gun in your hands is: with the
        // hands left out they came through as a white "player" in the bottom
        // right of the owner's AK wallbang. Black (the depth layer's near
        // colour) covers them and is read as nothing.
        if (s_inViewModel.load(std::memory_order_relaxed))
        {
            // Your own gun is not part of this layer (the gun layer has it).
            chosen = s_replacements[RepNoDraw];
        }
        else
        {
            // 18 Dec 2026 (the owner's call): the players as they really are,
            // their own models, skins and colours, on black, for a wallhack
            // look. Nothing hides them: the map is left out with $no_draw,
            // which writes no depth, and the launcher has the game draw every
            // player wherever they are (r_portalsopenall 1, r_novis 1,
            // r_occlusion 0).
            //
            // CHAMS (18 Dec 2026, the owner's call, after the real-colour
            // players above were too hard to see and the enemy behind the wall
            // on the AK wallbang did not show at all). What cheats call chams:
            // every player model drawn in one flat colour that ignores walls.
            // The game throws $ignorez out of a model's own material, so the
            // player's material is swapped for ours, which has it (set again
            // in code as it loads). Enemies pure red, team mates pure green:
            // keys the launcher turns into the colours the player picked.
            // Only player models: guns, shells (the stripes across the bottom
            // right of the AK wallbang), the map and everything else left out.
            chosen = s_replacements[RepNoDraw];
            if (name && Begins(name, "models/player/"))
            {
                int team = PlayerMaterialTeam(name);
                if (team == 0)
                {
                    team = s_lastPlayerTeam;
                }
                else
                {
                    s_lastPlayerTeam = team;
                }
                const int owner = s_ownerTeam.load(std::memory_order_relaxed);
                const bool mate = owner != 0 && team == owner;
                chosen = s_replacements[mate ? RepChamsTeam : RepChamsEnemy];
            }
        }
    }
    else if (mode == ModeGreen)
    {
        switch (kind)
        {
        case KindWorld:
            // plants are left out: the green the screen is cleared to shows
            chosen = Plant(name) ? s_replacements[RepNoDraw] : s_replacements[model ? RepGreenModel : RepGreen];
            break;
        case KindSky:
            chosen = s_replacements[model ? RepGreenModel : RepGreen];
            break;
        case KindEffect:
        case KindDecal:
            chosen = s_replacements[RepNoDraw];
            break;
        default:
            break; // players and guns as normal, stickers included
        }
    }
    else if (mode == ModeDepth)
    {
        // SEE-THROUGH PARTS OF THE MAP (17 Dec 2026). The game's distance
        // shader ignores a material's cut-out and its blending, and on tree
        // leaves, cables, wire fences and glass it came out solid black (as
        // if right in front of the camera) over the sky on Cache: the movie
        // then blurred the sky as near and kept the far walls sharp. They are
        // left out of the depth layer, so whatever is behind them shows.
        const bool seeThrough = kind == KindWorld
            && (flag(material, kMaterialVarAlphaTest) || flag(material, kMaterialVarTranslucent)
                || flag(material, kMaterialVarAdditive) || Begins(name, "cable/") || Begins(name, "detail/")
                || strstr(name, "foliage") || strstr(name, "leaves") || strstr(name, "glass") || Plant(name));
        switch (kind)
        {
        case KindSky:
            chosen = s_replacements[RepWhite];
            break;
        case KindWorld:
            chosen = seeThrough || flag(material, kMaterialVarDecal) ? s_replacements[RepNoDraw]
                                                                     : s_replacements[model ? RepDepthModel : RepDepth];
            break;
        case KindEffect:
        case KindDecal:
            chosen = s_replacements[RepNoDraw];
            break;
        default:
            // a sticker sits on the gun's own surface: the gun already gives
            // that depth, so the sticker itself is left out
            chosen = flag(material, kMaterialVarDecal) ? s_replacements[RepNoDraw]
                                                       : s_replacements[model ? RepDepthModel : RepDepth];
            break;
        }
    }
    if (!chosen)
    {
        chosen = material;
    }
    NoteSeen(material, name, group, kind, chosen);
    return chosen;
}

// --- the render context hooks ------------------------------------------------

const Hooked *FindHooked(void *context)
{
    void **vtable = *reinterpret_cast<void ***>(context);
    const int count = s_hookedCount.load(std::memory_order_acquire);
    for (int i = 0; i < count; i++)
    {
        if (s_hooked[i].vtable == vtable)
        {
            return &s_hooked[i];
        }
    }
    return nullptr;
}

void __fastcall HookBind(void *context, void *, void *material, void *proxyData)
{
    const Hooked *hooked = FindHooked(context);
    reinterpret_cast<void(__thiscall *)(void *, void *, void *)>(hooked->bind)(context, Pick(material), proxyData);
}

void __fastcall HookDepthRange(void *context, void *, float zNear, float zFar)
{
    const Hooked *hooked = FindHooked(context);
    s_inViewModel.store(zFar < 0.5f, std::memory_order_relaxed);
    reinterpret_cast<void(__thiscall *)(void *, float, float)>(hooked->depthRange)(context, zNear, zFar);
}

void *__fastcall HookGetDynamicMesh(void *context, void *, bool buffered, void *vertexOverride, void *indexOverride,
    void *autoBind)
{
    const Hooked *hooked = FindHooked(context);
    return reinterpret_cast<void *(__thiscall *)(void *, bool, void *, void *, void *)>(hooked->dynamicMesh)(context,
        buffered, vertexOverride, indexOverride, Pick(autoBind));
}

void *__fastcall HookGetDynamicMeshEx(void *context, void *, uint64_t vertexFormat, bool buffered, void *vertexOverride,
    void *indexOverride, void *autoBind)
{
    const Hooked *hooked = FindHooked(context);
    return reinterpret_cast<void *(__thiscall *)(void *, uint64_t, bool, void *, void *, void *)>(hooked->dynamicMeshEx)(
        context, vertexFormat, buffered, vertexOverride, indexOverride, Pick(autoBind));
}

// THE BACKGROUND (12 Dec 2026). Where nothing at all is drawn (the sky:
// the game draws it with a shader that pushes it out to the far end of the
// view, and our plain materials do not, so it is clipped away), the screen
// keeps the colour it was cleared to before the frame: the fog's colour on
// Mirage (white) for the green screen and gun layers, black for the depth
// layer. While a layer is on, the screen is cleared to the layer's own
// background instead: green, or white (far away) for depth. Only clears of
// the screen itself are changed, never of a texture the game draws into.
bool ClearsTheScreen(void *context)
{
    __try
    {
        return Slot<void *(__thiscall *)(void *)>(context, kCtxGetRenderTarget)(context) == nullptr;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

// Clears the screen to the layer's background colour instead of the game's.
bool LayerBackground(void *context, unsigned char &r, unsigned char &g, unsigned char &b)
{
    const int mode = s_mode.load(std::memory_order_relaxed);
    if (mode == ModeNone || !ClearsTheScreen(context))
    {
        return false;
    }
    if (mode == ModeDepth)
    {
        r = g = b = 255;
    }
    else if (mode == ModeXray)
    {
        r = g = b = 0;
    }
    else
    {
        r = 0; // the same green as movie_green.vtf
        g = 255;
        b = 0;
    }
    static std::atomic<int> s_toldMode{ -1 };
    if (s_toldMode.exchange(mode) != mode)
    {
        std::lock_guard<std::mutex> lock(s_seenLock);
        s_seenPending.push_back(mode == ModeDepth  ? "movie layers: the screen is cleared to white (far) for the depth layer"
                                : mode == ModeXray ? "movie layers: the screen is cleared to black for the X-ray layer"
                                                   : "movie layers: the screen is cleared to green for the layer");
    }
    return true;
}

// See s_ownerTeam's notes (the chams wipe).
void __fastcall HookClearBuffers(void *context, void *, bool colour, bool depth, bool stencil)
{
    const Hooked *hooked = FindHooked(context);
    // Only the clear that starts the main view: depth alone, on the screen
    // itself (no render target). A trace of the third test showed the game
    // also clears depth and stencil on the screen after the finished picture
    // is made (after its final pass and the glow), and wiping the colour
    // there left the whole layer black. The shadow maps clear their own
    // targets.
    if (depth && !colour && !stencil && s_mode.load(std::memory_order_relaxed) == ModeXray
        && !Slot<void *(__thiscall *)(void *)>(context, kCtxGetRenderTarget)(context))
    {
        reinterpret_cast<void(__thiscall *)(void *, unsigned char, unsigned char, unsigned char, unsigned char)>(
            hooked->clearColor4)(context, 0, 0, 0, 255);
        colour = true;
    }
    reinterpret_cast<void(__thiscall *)(void *, bool, bool, bool)>(hooked->clearBuffers)(context, colour, depth, stencil);
}

void __fastcall HookClearColor3ub(void *context, void *, unsigned char r, unsigned char g, unsigned char b)
{
    const Hooked *hooked = FindHooked(context);
    LayerBackground(context, r, g, b);
    reinterpret_cast<void(__thiscall *)(void *, unsigned char, unsigned char, unsigned char)>(hooked->clearColor3)(
        context, r, g, b);
}

void __fastcall HookClearColor4ub(void *context, void *, unsigned char r, unsigned char g, unsigned char b,
    unsigned char a)
{
    const Hooked *hooked = FindHooked(context);
    if (LayerBackground(context, r, g, b))
    {
        a = 255;
    }
    reinterpret_cast<void(__thiscall *)(void *, unsigned char, unsigned char, unsigned char, unsigned char)>(
        hooked->clearColor4)(context, r, g, b, a);
}

bool WriteSlot(void **slot, void *value)
{
    DWORD old = 0;
    if (!VirtualProtect(slot, sizeof(void *), PAGE_READWRITE, &old))
    {
        return false;
    }
    *slot = value;
    VirtualProtect(slot, sizeof(void *), old, &old);
    return true;
}

// Hooks the class of the render context the game is drawing with now, once.
bool HookCurrentContext()
{
    void *context = nullptr;
    __try
    {
        context = Slot<void *(__thiscall *)(void *)>(s_materials, kMsGetRenderContext)(s_materials);
        if (context)
        {
            Slot<int(__thiscall *)(void *)>(context, kCtxRelease)(context);
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
    if (!context)
    {
        return false;
    }
    if (FindHooked(context))
    {
        return true;
    }
    const int count = s_hookedCount.load(std::memory_order_acquire);
    if (count >= kMostVtables)
    {
        return false;
    }
    void **vtable = *reinterpret_cast<void ***>(context);
    Hooked &entry = s_hooked[count];
    entry.vtable = vtable;
    entry.bind = vtable[kCtxBind];
    entry.depthRange = vtable[kCtxDepthRange];
    entry.dynamicMesh = vtable[kCtxGetDynamicMesh];
    entry.dynamicMeshEx = vtable[kCtxGetDynamicMeshEx];
    entry.clearColor3 = vtable[kCtxClearColor3ub];
    entry.clearColor4 = vtable[kCtxClearColor4ub];
    entry.clearBuffers = vtable[kCtxClearBuffers];
    // the entry is complete before any slot points at the hooks that read it
    s_hookedCount.store(count + 1, std::memory_order_release);
    const bool ok = WriteSlot(&vtable[kCtxBind], reinterpret_cast<void *>(&HookBind))
        && WriteSlot(&vtable[kCtxDepthRange], reinterpret_cast<void *>(&HookDepthRange))
        && WriteSlot(&vtable[kCtxGetDynamicMesh], reinterpret_cast<void *>(&HookGetDynamicMesh))
        && WriteSlot(&vtable[kCtxGetDynamicMeshEx], reinterpret_cast<void *>(&HookGetDynamicMeshEx))
        && WriteSlot(&vtable[kCtxClearColor3ub], reinterpret_cast<void *>(&HookClearColor3ub))
        && WriteSlot(&vtable[kCtxClearColor4ub], reinterpret_cast<void *>(&HookClearColor4ub))
        && WriteSlot(&vtable[kCtxClearBuffers], reinterpret_cast<void *>(&HookClearBuffers));
    Platform::Print("movie layers: render context %p (vtable %p) %s\n", context, static_cast<void *>(vtable),
        ok ? "hooked" : "could NOT be hooked");
    return ok;
}

// Loads the plain materials the layers are drawn with.
bool FindReplacements()
{
    for (int i = 0; i < RepCount; i++)
    {
        if (s_replacements[i])
        {
            continue;
        }
        void *material = nullptr;
        __try
        {
            material = Slot<void *(__thiscall *)(void *, const char *, const char *, bool, const char *)>(s_materials,
                kMsFindMaterial)(s_materials, kReplacementNames[i], "Other textures", false, nullptr);
            if (material && Slot<bool(__thiscall *)(void *)>(material, 42)(material)) // IsErrorMaterial
            {
                material = nullptr;
            }
            if (material)
            {
                Slot<void(__thiscall *)(void *)>(material, kMatAddRef)(material); // kept for good
                if (i == RepChamsEnemy || i == RepChamsTeam)
                {
                    // drawn over walls, whatever the game made of the file
                    Slot<void(__thiscall *)(void *, int, bool)>(material, kMatSetVarFlag)(material, kMaterialVarIgnoreZ, true);
                }
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            material = nullptr;
        }
        if (!material)
        {
            Platform::Print("movie layers: the game file materials/%s.vmt is missing, layers stay off\n",
                kReplacementNames[i]);
            return false;
        }
        s_replacements[i] = material;
    }
    return true;
}

// Turns the layer's name from the launcher into the matching mode.
int ModeFromText(const char *text)
{
    if (!_stricmp(text, "green"))
    {
        return ModeGreen;
    }
    if (!_stricmp(text, "depth"))
    {
        return ModeDepth;
    }
    if (!_stricmp(text, "gun"))
    {
        return ModeGun;
    }
    if (!_stricmp(text, "xray"))
    {
        return ModeXray;
    }
    return ModeNone;
}

void FlushSeen()
{
    std::vector<std::string> lines;
    {
        std::lock_guard<std::mutex> lock(s_seenLock);
        lines.swap(s_seenPending);
    }
    for (const std::string &line : lines)
    {
        Platform::Print("%s\n", line.c_str());
    }
}

// What the layer setting asks for now, checked and acted on. Main thread only.
void Poll()
{
    if (!s_layerParent)
    {
        s_layerParent = FindParent("cs_movie_layer");
    }
    if (!s_queueParent)
    {
        s_queueParent = FindParent("mat_queue_mode");
    }

    // THE VIEW STAYS WHERE THE FILMING PUT IT (12 Dec 2026). With
    // tv_transmitall 0 the game takes a server recording for one that only
    // holds what the server's own camera saw, and follows that camera's
    // fixed shots even with spec_autodirector 0 (C_HLTVCamera::IsPVSLocked):
    // filming through a player's eyes kept jumping to a doorway on Mirage.
    // Our servers record everything (tv_transmitall 1), so it is set to 1
    // here for the filming game, every time it is found otherwise.
    if (IsPlayingDemo())
    {
        static void *s_transmitParent;
        static bool s_toldTransmit;
        if (!s_transmitParent)
        {
            s_transmitParent = FindParent("tv_transmitall");
        }
        char transmit[32] = {};
        if (s_transmitParent && ParentText(s_transmitParent, transmit) && strcmp(transmit, "1") != 0)
        {
            const bool set = SetCvar("tv_transmitall", "1");
            if (!s_toldTransmit)
            {
                s_toldTransmit = true;
                Platform::Print("movie layers: tv_transmitall was %s, %s\n", transmit,
                    set ? "set to 1 so the view stays on the player being filmed" : "and could NOT be set to 1");
            }
        }
    }

    int wanted = ModeNone;
    char text[32] = {};
    if (s_layerParent && ParentText(s_layerParent, text))
    {
        wanted = ModeFromText(text);
    }
    if (wanted != ModeNone && !IsPlayingDemo())
    {
        if (!s_warnedNotDemo)
        {
            s_warnedNotDemo = true;
            Platform::Print("movie layers: asked for \"%s\" but no recording is playing, so it stays off\n", text);
        }
        wanted = ModeNone;
    }
    if (wanted != ModeNone)
    {
        if (!FindReplacements())
        {
            s_gaveUp = true;
            s_mode.store(ModeNone);
            return;
        }
        char queue[32] = {};
        if (!s_warnedQueue && s_queueParent && ParentText(s_queueParent, queue) && strcmp(queue, "0") != 0)
        {
            s_warnedQueue = true;
            Platform::Print("movie layers: mat_queue_mode is %s, not 0: models drawn on the render thread will "
                            "not be changed\n", queue);
        }
        if (!HookCurrentContext())
        {
            wanted = ModeNone;
        }
    }
    if (wanted == ModeDepth && s_shownMode != ModeDepth)
    {
        // The depth range, set as the depth layer comes on.
        static void *s_farParent;
        if (!s_farParent)
        {
            s_farParent = FindParent("cs_movie_depth_far");
        }
        char farText[32] = {};
        const bool farGiven = s_farParent && ParentText(s_farParent, farText) && atoi(farText) > 50;
        const bool nearSet = SetCvar("mat_debugdepthval", kDepthNear);
        const bool farSet = SetCvar("mat_debugdepthvalmax", farGiven ? farText : kDepthFar);
        Platform::Print("movie layers: depth runs from %s (black) to %s (white) game units%s\n", kDepthNear,
            farGiven ? farText : kDepthFar, nearSet && farSet ? "" : " -- could NOT be set, the shades will be wrong");
    }
    if (wanted == ModeXray && s_shownMode != ModeXray)
    {
        // The X-ray layer's range (see kXrayFar), set as the layer comes on.
        // The depth layer sets its own again whenever it comes on.
        const bool nearSet = SetCvar("mat_debugdepthval", kDepthNear);
        const bool farSet = SetCvar("mat_debugdepthvalmax", kXrayFar);
        Platform::Print("movie layers: X-ray players run from %s (black) to %s (white) game units%s\n", kDepthNear,
            kXrayFar, nearSet && farSet ? "" : " -- could NOT be set, your own body may show");
    }
    if (wanted == ModeXray)
    {
        const int team = ReadOwnerTeam();
        if (team != s_ownerTeam.load(std::memory_order_relaxed))
        {
            Platform::Print("movie layers: chams: the player filmed is on %s, the other team keyed red\n",
                team == 3 ? "CT" : team == 2 ? "T" : "no team known");
        }
        s_ownerTeam.store(team, std::memory_order_relaxed);
    }
    s_mode.store(wanted, std::memory_order_relaxed);
    if (wanted != s_shownMode)
    {
        s_shownMode = wanted;
        static const char *const kNames[] = { "off", "green screen", "depth", "the gun alone on green",
                                              "players through walls (X-ray)" };
        Platform::Print("movie layers: %s\n", kNames[wanted]);
    }
    FlushSeen();
}

// THE CLOCK WHILE A RECORDING PLAYS. Update (steam_hook.cpp's
// SteamAPI_RunCallbacks hook) is not called while the game plays a
// recording (seen in the real game, 12 Dec 2026), so the layer setting is
// also looked at from IMaterialSystem::GetRenderContext, which the game calls
// many times every frame: on the main thread, at most every 50 ms.
void *s_getRenderContext; // the game's own
DWORD s_mainThread;
bool s_insidePoll;        // main thread only
DWORD s_lastPoll;

void *__fastcall HookGetRenderContext(void *materials, void *)
{
    void *context = reinterpret_cast<void *(__thiscall *)(void *)>(s_getRenderContext)(materials);
    if (!s_insidePoll && context && GetCurrentThreadId() == s_mainThread && !s_gaveUp)
    {
        s_insidePoll = true;
        const DWORD now = GetTickCount();
        if (now - s_lastPoll >= 50)
        {
            s_lastPoll = now;
            Poll();
        }
        s_insidePoll = false;
    }
    return context;
}

} // namespace

// Called every tick: turns the layers on only while the Montage Maker is filming
// a recording.
void Update()
{
    if (!s_checkedEnvironment)
    {
        s_checkedEnvironment = true;
        char value[8] = {};
        const DWORD length = GetEnvironmentVariableA("CS_MOVIE_FILMING", value, sizeof(value));
        s_allowed = length == 1 && value[0] == '1';
        if (s_allowed)
        {
            Platform::Print("movie layers: this game was started for filming; layers can be switched on while a "
                            "recording plays\n");
        }
    }
    if (!s_allowed || s_gaveUp)
    {
        return;
    }
    if (!s_materials || !s_engine || !s_cvars)
    {
        s_materials = s_materials ? s_materials : Factory("materialsystem.dll", "VMaterialSystem080");
        s_engine = s_engine ? s_engine : Factory("engine.dll", "VEngineClient014");
        s_cvars = s_cvars ? s_cvars : Factory("vstdlib.dll", "VEngineCvar007");
        if (!s_materials || !s_engine || !s_cvars)
        {
            return;
        }
    }
    if (!s_getRenderContext)
    {
        s_mainThread = GetCurrentThreadId();
        void **vtable = *reinterpret_cast<void ***>(s_materials);
        s_getRenderContext = vtable[kMsGetRenderContext];
        if (!WriteSlot(&vtable[kMsGetRenderContext], reinterpret_cast<void *>(&HookGetRenderContext)))
        {
            Platform::Print("movie layers: the material system could not be hooked, layers stay off\n");
            s_gaveUp = true;
            return;
        }
    }
    if (GetCurrentThreadId() != s_mainThread || s_insidePoll)
    {
        return;
    }
    s_insidePoll = true;
    s_lastPoll = GetTickCount();
    Poll();
    s_insidePoll = false;
}

} // namespace ClientMovieLayers

#else

namespace ClientMovieLayers
{
void Update()
{
}
} // namespace ClientMovieLayers

#endif
