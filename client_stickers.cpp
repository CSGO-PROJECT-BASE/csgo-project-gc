#include "stdafx.h"
#include "client_stickers.h"
#include "platform.h"
#include "sticker_placement.h"
#include "charm_placement.h" // charms and sticker slabs hung on the gun (6 Dec 2026)
#include "charm_patterns.h" // a CS2 charm's pattern changes its colours, as in CS2 (8 Dec 2026)
#include "config.h" // stickers_enabled (perf sweep, 20 Oct 2026)
#include "client_freeze_watch.h" // WatchDrawnFrames: gpGlobals for the freeze watch (21 Dec 2026)
#include "client_texture_reload_room.h" // a reload of every texture must not fill the 4 GB (22 Dec 2026)
#include "client_winchance.h" // RoundLive: models made ahead of time wait for a quiet moment (24 Oct 2026)

// PROTOTYPE: free sticker placement -- third person, first person, the inventory /
// inspect view (described above ResolveMenu), and placing a sticker while it is
// being applied (described at "placing a sticker as it is applied" near the
// end). 13-14 Oct 2026.
//
// HOW THE GAME DRAWS A THIRD-PERSON STICKER (client.dll, 2023 build)
//
// C_BaseCombatWeapon::ApplyThirdPersonStickers (found through its "sticker_a"
// string) walks the item's sticker materials and, for each slot that has one:
//
//   * takes the "sticker_<slot>" bone of the world model (or the schema's
//     worldmodel_decal_pos/_end/_bone when the model has no such bone),
//   * builds a 3-unit ray from it, pointing into the gun,
//   * calls AddStudioMaterialDecal(ray, material, up), which ends in
//     IVModelRender::AddDecal(instance, ray, -up, -1, body, false, all LODs,
//     material, 1.2, 1.2, null, 0). The 1.2 is the sticker's half-size, fixed
//     in that function.
//
// The engine then projects the decal onto every triangle around where the ray
// lands, which is why a third-person sticker wraps over curved parts by itself.
// Nothing about the sticker's position is stored anywhere except that ray.
//
// WHAT THIS CHANGES
//
//   * The one call to AddStudioMaterialDecal inside ApplyThirdPersonStickers is
//     redirected to DecalThunk. At that point the game keeps the item (the
//     CEconItemView) in edi; the thunk writes it down and goes on to
//     PlaceDecal, which works out which slot the material belongs to.
//   * A slot with a placement gets its ray moved across/up the surface, its
//     "up" turned, and its size scaled, and is handed to IVModelRender::AddDecal
//     directly (so the size is no longer fixed). A slot without one goes to the
//     game's own function, unchanged.
//   * Every call to ApplyThirdPersonStickers (four in this build, all in the
//     world model's code: a held gun's world model, a dropped gun, and the
//     world model's material refresh) is redirected to ApplyThunk, which
//     writes down which gun put stickers on which model. When the file
//     changes, each of those models has its decals cleared and the game's own
//     ApplyThirdPersonStickers is called on it again, straight away, so the
//     new placement shows without waiting for the server to send anything.
//     (A held gun's world model only applies its stickers once, behind a
//     flag; that flag is cleared too, so a gun that was not being drawn just
//     then gets them the next time the game looks.)
//
//   Seeing it: thirdperson (sv_cheats 1), a bot's gun, or just drop the gun
//   ("drop" in the console) and look at it on the floor.
//
// WHERE A PLACEMENT COMES FROM (step 2, 13 Oct 2026)
//
// Each slot's placement is stored on the item: attribute "sticker slot N
// placement" (280 + N), packed as sticker_placement.h describes, carried by
// the GC like any other attribute and networked by the server with the weapon,
// so every player sees it. A line for the slot in the test file below wins
// over the item (to preview a change); no line and no attribute = the game's
// own spot, through the game's own code. The hook is installed for every
// player; with no placements anywhere nothing changes.
//
// THE FILE (optional, for testing): csgo_gc\sticker_place.txt, read again
// whenever it changes
//
//     # slot   across   up   rotate   size
//     0        1.5      0    0        1
//     all      0        0    45       1.3
//     log      1
//
//   slot    0-5, or "all" for every slot without its own line
//   across  units to slide towards the sticker's right (as you look at it)
//   up      units to slide towards the sticker's top
//   rotate  degrees to turn the sticker, clockwise as you look at it
//   (the same in first and third person)
//   size    1 = the game's size (2.4 units across); 2 = twice as wide;
//           0 or left out = 1. A placed sticker is kept between half its
//           slot's size and 110% of the gun's largest sticker (PlacedHalf)
//   spray 1 2.2   EXPERIMENTAL. Limits the decal's depth (the engine's
//           player-spray rule) so it cannot also print onto a part further
//           in. The engine measures that depth from the ray's START, which
//           sits a couple of units off the gun, so the second number moves
//           the start that far along the ray first; too little and the
//           sticker disappears. Default off ("spray 0", the game's behaviour).
//   log 1   prints every sticker placed (slot, where) to the GC log.
//   firstperson 0   leaves first person to the game (default 1: placed too).
//   fpmaterial 3    first person uses the third-person sticker material
//                   instead of its own (no wear, scratches or inspect shine).
//
//
// SAFETY. Every address and offset is read out of client.dll's own code at
// start-up and checked against the shape this was written for; anything
// unexpected leaves the feature off and says so in the log. Entities are only
// touched again after the entity list confirms they still exist.

#if defined(_MSC_VER) && defined(_M_IX86)

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstdarg>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
#include <windows.h>
#include <wincrypt.h>

namespace
{

using Clock = std::chrono::steady_clock;

// milliseconds since a Clock reading, for the log's timings
double MsSince(Clock::time_point since)
{
    return std::chrono::duration<double, std::milli>(Clock::now() - since).count();
}

constexpr const char *kPlacementFile = "csgo_gc/sticker_place.txt";
constexpr int kSlots = 10;              // six in the schema's own tables, four added (StickerHandles)
constexpr int kBoneSlots = 5;           // slots the game's own bone tables cover (see BoneThunk)
// the inspect view's bone names, ten slots long, in place of the game's five
// (rewritten for a moment by ApplyCopyDecals, so it must be writable)
const char *s_boneNames[10] = { "sticker_a", "sticker_b", "sticker_c", "sticker_d", "sticker_e", "sticker_f",
    "sticker_g", "sticker_h", "sticker_i", "sticker_j" };
constexpr float kGameHalfSize = 1.2f;   // what AddStudioMaterialDecal passes
constexpr int kDecalFlagPlayerSpray = 1; // EDF_PLAYERSPRAY (studiorender: "and al, 1")
constexpr size_t kRaySize = 80;          // Ray_t: start, delta, offset, extents, axis*, 2 bools

#include "client_stickers_memory.inc" // Safe memory reads and writes, finding code in client.dll and redirecting its calls. Shared by every part below
#include "client_stickers_placements.inc" // Where each sticker is placed. What was found in client.dll, the items that have stickers, the placement stored on the item and the exact ones from the GC
#include "client_stickers_third_person.inc" // Third person. The decal call inside ApplyThirdPersonStickers, moved to the chosen spot
#include "client_stickers_first_person_state.inc" // First person, how the game draws it. What was found for it, its settings and its running totals
#include "client_stickers_decal_rules.inc" // Which faces take a sticker, how far it stands off the gun, and the guard against decal batches too big to draw
#include "client_stickers_texture_edges.inc" // Giving a sticker texture a transparent edge, so it does not smear past its square
#include "client_stickers_stock_sticker_models.inc" // The sticker models the game makes itself. Hiding them, and working out where each one sat
#include "client_stickers_gun_surface.inc" // The gun's triangles, and the surface found under a moved sticker
#include "client_stickers_gun_normals.inc" // The gun's normals smoothed under a sticker, and put back after
#include "client_stickers_wrap_worker.inc" // The slow part of wrapping a sticker, done off the game's thread, and WrapFor
#include "client_stickers_pack_files.inc" // Generated files handed to the game through a pack of our own (stickers_generated), and the pure-server check that goes with it
#include "client_stickers_spot_materials.inc" // A material of its own for each sticker spot
#include "client_stickers_patch_mesh.inc" // Generated sticker models, the shape. The gun's triangles under the sticker, cut to its square
#include "client_stickers_model_files.inc" // Generated sticker models, the files. Writing the .mdl, .vvd and .vtx
#include "client_stickers_model_shading.inc" // Generated sticker models, the shading baked in and the textures written
#include "client_stickers_generated_models.inc" // Generated sticker models, remembered and registered with the engine, and the ones kept between sessions
#include "client_stickers_model_maker.inc" // Making the generated models off the game's thread
#include "client_stickers_cs2_overlays.inc" // CS2 skins' overlay model over the first-person gun (glitter, holo, chrome), and the hooks that swap the game's sticker models for ours
#include "client_stickers_first_person.inc" // First person. Placed stickers put on the gun in hand, and handed over to their generated models
#include "client_stickers_prewarm.inc" // Placed stickers' models made ahead of time, before anyone sees the gun
#include "client_stickers_charm_meshes.inc" // Charms and sticker slabs, the shapes. The ones made here and the CS2 models read in
#include "client_stickers_charm_materials.inc" // Charms and sticker slabs, their materials
#include "client_stickers_charm_patterns.inc" // A CS2 charm's pattern changes its colours, as in CS2
#include "client_stickers_charm_on_item.inc" // Which charm an item has, from its attributes or the test file
#include "client_stickers_charm_models.inc" // Making a charm's models on the gun, and the extra model slots they use
#include "client_stickers_charm_swing.inc" // Charms swing, in first person
#include "client_stickers_charm_rigid_models.inc" // Charms in third person, the inspect view and the main menu, the models they use
#include "client_stickers_charm_swing_limits.inc" // How far a charm can swing each way without going into the gun
#include "client_stickers_charm_hands.inc" // Keeping a charm out of the hands
#include "client_stickers_charm_pendulum.inc" // The swing itself, moved on once a frame
#include "client_stickers_charm_first_person.inc" // The charm added to the gun in hand, and the AddViewmodelStickers thunk that starts it all
#include "client_stickers_test_file.inc" // The optional test file, csgo_gc/sticker_place.txt, and putting the stickers on again when it changes
#include "client_stickers_install_first_person.inc" // Finding first person's and the attributes' code in client.dll
#include "client_stickers_inspect_stickers.inc" // The inventory and inspect view. Placed stickers on an invisible copy of the gun
#include "client_stickers_apply_grid.inc" // The grid shown in the apply view
#include "client_stickers_shading_bake.inc" // Baking a placed sticker's shading for the spot it is on
#include "client_stickers_texture_reload_watch.inc" // Noticing the game reloading all its textures (alt-tab, video settings)
#include "client_stickers_shading_textures.inc" // Each placed sticker's own shading texture, made and set on its material
#include "client_stickers_inspect_live.inc" // The inspect view, live. The sticker being applied and the copy drawn last
#include "client_stickers_inspect_zoom_and_turn.inc" // Zooming and turning the gun in the inspect view, about the item's centre
#include "client_stickers_charm_drawing.inc" // Drawing charms in third person, the inspect view and the main menu
#include "client_stickers_inspect_prepare.inc" // Getting the inspect view ready each time, CS2 overlays in it, and finding its code
#include "client_stickers_install.inc" // Ten sticker slots, and finding and redirecting third person's code in client.dll
#include "client_stickers_apply_editor.inc" // Placing a sticker as it is applied. The mouse and the keys
} // namespace

namespace ClientStickers
{

void SetMenuCharms(std::vector<MenuCharm> charms)
{
    std::lock_guard<std::mutex> lock(s_menuCharmsLock);
    s_menuCharms.swap(charms);
}

const void *GlobalVars()
{
    return s_globalsPointer && Readable(s_globalsPointer, 4) ? *s_globalsPointer : nullptr;
}

// For Inventory::ApplySticker: the placement the player chose for the sticker
// being applied to `slot` in the game's apply-sticker view. False when they left
// it where the game puts it, or nothing was being placed.
bool TakeApplyPlacement(uint32_t slot, StickerPlacement::Value &value)
{
    std::lock_guard<std::mutex> lock(s_applyLock);
    if (s_apply.slot < 0 || static_cast<uint32_t>(s_apply.slot) != slot)
    {
        return false;
    }
    // applied: from now on this slot is not the editor's
    s_lockedItemId = s_apply.itemId;
    s_lockedSlot = s_apply.slot;
    const bool moved = s_apply.moved;
    value.across = s_apply.value.across;
    value.up = s_apply.value.up;
    value.rotate = s_apply.value.rotate;
    value.size = s_apply.value.size;
    s_apply = ApplyEdit{};
    s_inspectDirty = true;
    if (!moved)
    {
        return false; // left where the game puts it
    }
    Say("sticker placed in slot %u", slot + 1);
    return true;
}

// The GC's exact placements (see ItemPlacements). Called from the GC's
// thread as items are loaded, placed, scraped, destroyed and re-keyed.
void SetPlacement(uint64_t itemId, uint32_t slot, const StickerPlacement::Value *value)
{
    if (!itemId || slot >= static_cast<uint32_t>(StickerPlacement::Slots))
    {
        return;
    }
    std::lock_guard<std::mutex> lock(s_placementLock);
    if (!value)
    {
        const auto found = s_exactPlacements.find(itemId);
        if (found != s_exactPlacements.end())
        {
            found->second[slot] = Placement{};
            bool any = false;
            for (const Placement &p : found->second)
            {
                any = any || p.set;
            }
            if (!any)
            {
                s_exactPlacements.erase(found);
            }
        }
        return;
    }
    Placement &p = s_exactPlacements[itemId][slot];
    p.set = true;
    p.across = value->across;
    p.up = value->up;
    p.rotate = value->rotate;
    p.size = value->size;
    s_inspectDirty = true;
}

void ForgetPlacements(uint64_t itemId)
{
    std::lock_guard<std::mutex> lock(s_placementLock);
    s_exactPlacements.erase(itemId);
}

// Another player's sheet, as the server passed it on (sticker_sheet.h).
// Called from the GC's thread.
void SetOthersPlacements(uint64_t ownerSteamId, const std::vector<OtherPlacement> &placements)
{
    std::lock_guard<std::mutex> lock(s_placementLock);
    std::unordered_map<uint64_t, OthersPlacements> before;
    for (auto it = s_othersPlacements.begin(); it != s_othersPlacements.end();)
    {
        if (it->second.owner == ownerSteamId)
        {
            before.emplace(it->first, it->second);
            it = s_othersPlacements.erase(it);
        }
        else
        {
            ++it;
        }
    }
    // a long session on many servers: what is not on this one goes
    if (s_othersPlacements.size() + placements.size() > 16384)
    {
        s_othersPlacements.clear();
    }
    for (const OtherPlacement &placed : placements)
    {
        if (!placed.itemId || placed.slot >= static_cast<uint32_t>(StickerPlacement::Slots))
        {
            continue;
        }
        OthersPlacements &set = s_othersPlacements[placed.itemId];
        set.owner = ownerSteamId;
        Placement &p = set.placements[placed.slot];
        p.set = true;
        p.across = placed.value.across;
        p.up = placed.value.up;
        p.rotate = placed.value.rotate;
        p.size = placed.value.size;
    }
    // drawn again where anything moved: a gun already drawn (with the packed
    // copy, or the owner's earlier sheet) is put right; the same sheet again
    // (the server re-sends it to every player who joins) changes nothing
    auto differs = [](const OthersPlacements *x, const OthersPlacements *y) {
        for (int slot = 0; slot < StickerPlacement::Slots; slot++)
        {
            const Placement a = x ? x->placements[static_cast<size_t>(slot)] : Placement{};
            const Placement b = y ? y->placements[static_cast<size_t>(slot)] : Placement{};
            if (a.set != b.set || (a.set && (a.across != b.across || a.up != b.up || a.rotate != b.rotate || a.size != b.size)))
            {
                return true;
            }
        }
        return false;
    };
    for (const auto &entry : s_othersPlacements)
    {
        if (entry.second.owner != ownerSteamId)
        {
            continue;
        }
        const auto old = before.find(entry.first);
        if (differs(old != before.end() ? &old->second : nullptr, &entry.second) && s_othersMoved.size() < 4096)
        {
            s_othersMoved.push_back(entry.first);
        }
    }
    for (const auto &old : before)
    {
        const auto now = s_othersPlacements.find(old.first);
        if ((now == s_othersPlacements.end() || now->second.owner != ownerSteamId) && s_othersMoved.size() < 4096)
        {
            s_othersMoved.push_back(old.first); // its placements are gone: back to the packed copy (or the stock spot)
        }
    }
}

void SetOverlays(std::vector<Overlay> overlays)
{
    std::vector<OverlayDef> defs;
    for (Overlay &o : overlays)
    {
        OverlayDef def;
        def.paintKit = o.paintKit;
        def.model = std::move(o.model);
        def.material = std::move(o.material);
        defs.push_back(std::move(def));
    }
    std::lock_guard<std::mutex> lock(s_overlayLock);
    s_overlayIncoming = std::move(defs);
    s_overlayIncomingSet = true;
}

// For the model flush after a map loads (client_cache_limits.cpp, 5 Dec 2026).
//
// The flush throws every model's data out at once. On 4 Dec 2026 players
// crashed right as it ran, on every map: it came while the sticker models
// made for other players' placements were still being loaded by the engine
// (asked for one second before, or in that very second). A bot game has no
// such models, which is why testing never saw it.
//
// So the flush now waits until nothing of ours is on its way into the
// engine: the map change is over, every model we asked for on this map is
// loaded, and nothing has been asked for in the last quietMs. why says what
// is still going.
// NOT CONNECTED: nothing in this release calls this. It is here if you need it.
bool ModelsSettled(int quietMs, const char *&why)
{
    why = "";
    if (!s_enabled)
    {
        return true; // the sticker code is off: nothing of ours is ever loading
    }
    if (s_levelChanging)
    {
        why = "the map change is not over for the sticker models";
        return false;
    }
    if (s_lastAskedAt != Clock::time_point{} && Clock::now() - s_lastAskedAt < std::chrono::milliseconds{ quietMs })
    {
        why = "a sticker model was asked for in the last few seconds";
        return false;
    }
    for (const int index : s_askedThisMap)
    {
        int type = -1;
        if (!GeneratedModelReady(index, type))
        {
            why = "a sticker model is still loading";
            return false;
        }
    }
    return true;
}

// For the model flush at the main menu (client_cache_limits.cpp, 6 Dec 2026).
long GraphicsReloads()
{
    return s_graphicsReloads;
}

// At the menu s_levelChanging stays set and s_askedThisMap keeps the last
// map's models until the next map is in, so ModelsSettled would never say
// yes there. What matters at the menu is that the inspect view has not just
// asked the engine for a sticker model that may still be loading.
bool NothingAskedFor(int quietMs, const char *&why)
{
    why = "";
    if (!s_enabled)
    {
        return true;
    }
    if (s_lastAskedAt != Clock::time_point{} && Clock::now() - s_lastAskedAt < std::chrono::milliseconds{ quietMs })
    {
        why = "a sticker model was asked for in the last few seconds";
        return false;
    }
    return true;
}

// Prepares sticker models before they are seen, one gun after another.
void Prewarm(std::vector<PrewarmJob> jobs)
{
    if (jobs.empty())
    {
        return;
    }
    // a gun's jobs one after another, so its mesh is read once
    std::stable_sort(jobs.begin(), jobs.end(),
        [](const PrewarmJob &a, const PrewarmJob &b) { return _stricmp(a.gunModel.c_str(), b.gunModel.c_str()) < 0; });
    std::vector<std::string> keys;
    keys.reserve(jobs.size());
    for (const PrewarmJob &job : jobs)
    {
        keys.push_back(PrewarmKey(job)); // (outside the lock: the game's thread takes it every frame)
    }
    std::lock_guard<std::mutex> lock(s_prewarmLock);
    for (size_t i = 0; i < jobs.size(); i++)
    {
        if (s_prewarmSeen.size() < kPrewarmSeenMost || s_prewarmSeen.count(keys[i]))
        {
            s_prewarmSeen[keys[i]] = jobs[i];
        }
        if (s_prewarm.size() >= 2048 || !s_prewarmQueued.insert(keys[i]).second)
        {
            continue; // already waiting (the same sheet comes again for every player who joins)
        }
        PrewarmItem item;
        item.job = std::move(jobs[i]);
        s_prewarm.push_back(std::move(item));
    }
}

// A map has loaded: every job seen this session queued again (those not
// waiting already), so the models a map change dropped are asked for ahead of
// time again -- the player's own crafts above all, whose sheet the GC hands
// over only when it changes. Cheap for a model already made: it is only
// asked of the engine again (PrewarmStep). (24 Oct 2026)
void RequeuePrewarm()
{
    std::lock_guard<std::mutex> lock(s_prewarmLock);
    size_t queued = 0;
    for (const auto &seen : s_prewarmSeen)
    {
        if (s_prewarm.size() >= 2048)
        {
            break;
        }
        if (s_prewarmQueued.insert(seen.first).second)
        {
            PrewarmItem item;
            item.job = seen.second;
            s_prewarm.push_back(std::move(item));
            queued++;
        }
    }
    if (s_log && queued)
    {
        Platform::Print("stickers: a map loaded: %u placed stickers queued to be made or loaded ahead of time again\n",
            static_cast<unsigned>(queued));
    }
}

void MovePlacements(uint64_t fromItemId, uint64_t toItemId)
{
    if (!fromItemId || !toItemId || fromItemId == toItemId)
    {
        return;
    }
    std::lock_guard<std::mutex> lock(s_placementLock);
    const auto found = s_exactPlacements.find(fromItemId);
    if (found != s_exactPlacements.end())
    {
        s_exactPlacements[toItemId] = found->second;
        s_exactPlacements.erase(fromItemId);
    }
}

void StickerScraped(uint64_t itemId, uint32_t slot)
{
    std::lock_guard<std::mutex> lock(s_applyLock);
    if (itemId == s_lockedItemId && static_cast<int>(slot) == s_lockedSlot)
    {
        s_lockedSlot = -1;
        s_lockedItemId = 0;
    }
}

// Called every tick: the main step of the sticker drawing. Collects finished
// work and starts new work.
void Update()
{
    static bool s_done;
    if (s_done)
    {
        if (s_enabled)
        {
            const Clock::time_point frameBegan = Clock::now();
            PollFile();
            MakeReloadWatch();
            ReloadRoomStep();
            static LONG s_reloadsSeen;
            const LONG reloads = s_graphicsReloads;
            if (reloads != s_reloadsSeen)
            {
                s_reloadsSeen = reloads;
                s_texturesRegenerated = true;
                Platform::Print("graphics: the game reloaded its textures (alt-tab out of full screen, a video setting "
                                "or mat_reloadtextures): kept skins let go, sticker textures found afresh, and the model "
                                "flush at the menu waits\n");
            }
            if (s_texturesRegenerated)
            {
                // a device reset or mat_reloadtextures: the sticker textures
                // are new records, found again on the next deploy, and every
                // one of them gets its clear edge again (16 Dec 2026: the
                // records cleared before the reload were kept, so a new
                // record at an old address was skipped)
                s_texturesRegenerated = false;
                s_stickerTextures.clear();
                s_clearedRecords.clear();
            }
            // A map loaded or unloaded: the material system uncaches materials
            // then, and their textures are made anew when next used, so what
            // was known of the sticker materials' textures by address -- which
            // texture a material had, which of its records were given a clear
            // edge -- is dropped, to be found again. (Kept, an entry's texture
            // could be another's by then: its edge upload put one sticker's
            // picture on another, 20 Oct 2026. See HoldTexture for our own.)
            static bool s_wasInLevel;
            ClientWinChance::SetLevelChangeCallback(&ReleaseGeneratedRefs);
            if (s_levelChanging)
            {
                // the new map in and we in it, for a second: from now on
                // models are registered again, and the map counts as just
                // loaded (the old one's state forgotten, every prewarm job
                // queued again)
                const Clock::time_point settledNow = Clock::now();
                if (ClientWinChance::InGame() && LevelLoaded())
                {
                    if (s_levelSettledAt == Clock::time_point{})
                    {
                        s_levelSettledAt = settledNow;
                    }
                    else if (settledNow - s_levelSettledAt >= std::chrono::seconds{ 1 })
                    {
                        s_levelChanging = false;
                        s_wasInLevel = false;
                    }
                }
                else
                {
                    s_levelSettledAt = Clock::time_point{};
                }
            }
            const bool inLevel = LevelLoaded() && !s_levelChanging;
            if (inLevel != s_wasInLevel)
            {
                s_wasInLevel = inLevel;
                s_stickerTextures.clear();
                s_clearedRecords.clear();
                s_aoSaid.clear(); // the models' shading is read back and said again
                if (s_log)
                {
                    Platform::Print("stickers: a map %s: the sticker textures will be found afresh\n",
                        inLevel ? "loaded" : "unloaded");
                }
                if (inLevel)
                {
                    RequeuePrewarm();
                }
            }
            if (CollectBakes())
            {
                s_inspectDirty = true; // the held inspect view, drawn again from the spot
                ReplaceFirstPerson();
            }
            CollectGenerated(); // models made off the game's thread, into the engine
            HandOffToGenerated();
            MountKeptModels();
            // another player's sheet moved stickers already on a gun in third
            // person: those guns' stickers drawn again from it
            {
                std::vector<uint64_t> moved;
                {
                    std::lock_guard<std::mutex> lock(s_placementLock);
                    moved.swap(s_othersMoved);
                }
                ReapplyItems(moved);
                // ... and first person, when it is showing one of them (a
                // player being spectated): made again, so the models for the
                // new placements are the ones taken
                if (s_fpEnabled && s_fpItemId && std::find(moved.begin(), moved.end(), s_fpItemId) != moved.end())
                {
                    RedoFirstPerson();
                }
            }
            PrewarmStep();
            if (s_menuEnabled)
            {
                RefreshInspect();
            }
            CharmThirdUpdate(); // charms in third person, the inspect view and the main menu
            Editor();
            const double ms = MsSince(frameBegan);
            s_frameCost.update += ms;
            s_frameCost.updateMax = ms > s_frameCost.updateMax ? ms : s_frameCost.updateMax;
            s_frameCost.frames++;
            ReportFrameCost();
#if defined(CSGC_TRACY)
            GC_PLOT("gc.stickers.drawsPerFrame", s_tracyDraws.exchange(0, std::memory_order_relaxed));
            GC_PLOT("gc.stickers.readablePerFrame", s_tracyReadable.exchange(0, std::memory_order_relaxed));
#endif
        }
        return;
    }

    // not every frame: GetModuleHandle takes the loader lock
    static Clock::time_point nextAttempt;
    const auto now = Clock::now();
    if (now < nextAttempt)
    {
        return;
    }
    nextAttempt = now + std::chrono::milliseconds{ 500 };

    HMODULE client = GetModuleHandleA("client.dll");
    if (!client || !GetModuleHandleA("engine.dll"))
    {
        return; // a dedicated server never loads client.dll
    }

    s_done = true;

    if (HMODULE tier0 = GetModuleHandleA("tier0.dll"))
    {
        s_consoleMsg = reinterpret_cast<MsgFn>(reinterpret_cast<void *>(GetProcAddress(tier0, "Msg")));
    }

    // Perf sweep (20 Oct 2026): "stickers_enabled" "0" in config.txt leaves
    // every hook below out, exactly as when Resolve fails: the game draws all
    // stickers its own way. For benchmarking placed stickers on the player
    // path; on by default.
    if (!GetConfig().StickersEnabled())
    {
        Platform::Print("stickers: off (stickers_enabled 0 in config.txt)\n");
        return;
    }

    // Installed for everyone since placements are stored on items (step 2):
    // with no placement anywhere every sticker goes through the game's own
    // code unchanged. The test file is optional and only previews.
    const bool haveFile = FileStamp(s_fileTime, s_fileSize);

    if (!ResolveImage(client))
    {
        Platform::Print("stickers: client.dll could not be read, staying off\n");
        return;
    }

    if (haveFile)
    {
        ReadPlacementFile(false);
    }
    s_enabled = Resolve(client);

}

} // namespace ClientStickers

#else // not the 32-bit Windows game

namespace ClientStickers
{

void Update()
{
}

bool TakeApplyPlacement(uint32_t, StickerPlacement::Value &)
{
    return false;
}

void StickerScraped(uint64_t, uint32_t)
{
}

void SetPlacement(uint64_t, uint32_t, const StickerPlacement::Value *)
{
}

void ForgetPlacements(uint64_t)
{
}

void SetOthersPlacements(uint64_t, const std::vector<OtherPlacement> &)
{
}

void Prewarm(std::vector<PrewarmJob>)
{
}

void SetOverlays(std::vector<Overlay>)
{
}

void MovePlacements(uint64_t, uint64_t)
{
}

void SetMenuCharms(std::vector<MenuCharm>)
{
}

const void *GlobalVars()
{
    return nullptr;
}

long GraphicsReloads()
{
    return 0;
}

} // namespace ClientStickers

#endif
