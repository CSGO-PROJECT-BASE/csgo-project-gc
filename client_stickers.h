#pragma once

#include "sticker_placement.h"

#include <cstdint>
#include <string>
#include <vector>

// PROTOTYPE (13 Oct 2026): free sticker placement, third and first person.
//
// Lets a sticker be slid, turned and resized on the gun instead of sitting
// on its fixed slot. The game already draws third-person stickers by firing
// a short ray at the gun from the slot's "sticker_a".."sticker_e" bone and
// letting the engine wrap a decal onto whatever the ray hits; this moves the
// ray (and turns and sizes the decal) before the engine sees it.
//
// First person: the game's own sticker patch for the slot is hidden and the
// sticker is wrapped onto the viewmodel the same way, starting from where
// that patch sat.
//
// The inventory / inspect view gets the same placement (its sticker patches are
// replaced by stickers wrapped onto an invisible copy of the gun).
//
// A sticker is placed while it is being applied: in the game's apply-sticker
// view, drag it with the right mouse button (keys: see client_stickers.cpp),
// and the placement goes onto the item with the sticker. After that it is
// fixed.
//
// The placement is kept by the GC as four floats per slot, saved with the
// item (Inventory::ReadPlacements / WritePlacements: the "sticker_placements"
// block of its inventory.txt entry, which the launcher carries to the host
// and back), and handed here with SetPlacement. A packed copy goes on the
// item as attribute 280 + slot (sticker_placement.h) for other players'
// clients. csgo_gc\sticker_place.txt is an optional test file that previews
// placements over the item's own. With no placement anywhere, every sticker
// goes through the game's own code.
namespace ClientStickers
{
// Called every frame from the client's SteamAPI_RunCallbacks hook. Installs
// itself once client.dll is loaded. Compiles to an empty function on every
// build except the 32-bit Windows game.
void Update();

// For Inventory::ApplySticker: the placement the player chose for the sticker
// being applied to `slot` in the game's apply-sticker view. False when they
// left it where the game puts it, or nothing was being placed. Taken once:
// the slot is locked afterwards.
bool TakeApplyPlacement(uint32_t slot, StickerPlacement::Value &value);

// The GC's exact placements, by its 64-bit item id: set (or cleared, with
// nullptr) as items are loaded, placed and scraped; forgotten with a
// destroyed item; moved with a re-keyed one. These are what the player's own
// client draws; the packed attribute is only the fallback.
void SetPlacement(uint64_t itemId, uint32_t slot, const StickerPlacement::Value *value);
void ForgetPlacements(uint64_t itemId);
void MovePlacements(uint64_t fromItemId, uint64_t toItemId);

// Other players' exact placements, from the match (sticker_sheet.h): every
// placed sticker `ownerSteamId` is showing, by item id, replacing what that
// owner had; an empty list forgets them. Drawn exactly as the player's own
// are (the packed attribute only for an item no sheet covers). Called from
// the GC's thread. (21 Oct 2026)
struct OtherPlacement
{
    uint64_t itemId = 0;
    uint32_t slot = 0;
    StickerPlacement::Value value;
};
void SetOthersPlacements(uint64_t ownerSteamId, const std::vector<OtherPlacement> &placements);

// Has first person's sticker models for these placements made ahead of time,
// one every few frames once a map is loaded -- the GC calls it as players
// connect (warmup) with every craft the match will show, the player's own
// included -- so the first look at a craft (a first deploy, or spectating its
// owner) costs nothing. gunModel is the gun's first-person model and
// geometry each slot's patch model, from items_game (ItemInfo). Called from
// the GC's thread. (21 Oct 2026)
struct PrewarmJob
{
    std::string gunModel;
    std::string geometry[StickerPlacement::Slots];
    uint32_t slot = 0;
    StickerPlacement::Value value;
};
void Prewarm(std::vector<PrewarmJob> jobs);

// For Inventory::ScrapeSticker: the sticker in `slot` of item `itemId` (the
// GC's 64-bit id) has just been scraped off, so that slot may be placed again
// (the editor keeps a slot locked once applied until then).
void StickerScraped(uint64_t itemId, uint32_t slot);

// CS2-mesh skins (26 Oct 2026): paint kits whose items_game entry names an
// overlay model ("cs2_overlay_model") and its material
// ("cs2_overlay_material"). The model -- a thin shell over the parts CS:GO's
// paint compositor cannot draw, such as holographic glitter -- is drawn over
// the gun in first person, made and kept by the game like a sticker patch.
// Set once, by the GC, from the schema.
struct Overlay
{
    uint32_t paintKit = 0;
    std::string model;    // "models/weapons/v_rif_ak47_cs2_glitter.mdl"
    std::string material; // "models/weapons/v_models/rif_ak47_cs2/rif_ak47_cs2_glitter"
};
void SetOverlays(std::vector<Overlay> overlays);

// The engine's gpGlobals (CGlobalVarsBase: realtime at 0, framecount at 4,
// absoluteframetime at 8), found by the first-person sticker set-up; nullptr
// until then or if it was not found. For the FPS benchmark
// (client_frame_bench.cpp, 2 Dec 2026).
// The charms on the player's equipped guns, by each gun's first-person model, from the GC every
// few seconds (7 Dec 2026): the main menu's agent's gun is matched to these by its model.
struct MenuCharm
{
    std::string viewModel; // "models/weapons/v_pist_elite.mdl"
    uint32_t teams = 0;    // bit 2 terrorists, bit 3 counter-terrorists
    uint32_t charmId = 0;
    uint32_t sticker = 0;
    uint32_t placement = 0; // as attribute 322 packs it
};
void SetMenuCharms(std::vector<MenuCharm> charms);

const void *GlobalVars();

// True when no sticker model of ours is on its way into the engine: the map
// change is over, every model asked for on this map is loaded, and none was
// asked for in the last quietMs. The model flush after a map loads waits for
// it (client_cache_limits.cpp, 5 Dec 2026). why says what is still going.
bool ModelsSettled(int quietMs, const char *&why);

// True when no sticker model of ours was asked for in the last quietMs. For
// the model flush at the main menu (client_cache_limits.cpp, 6 Dec 2026),
// where ModelsSettled cannot be used: the map change flag and the list of
// models asked for on the last map stay as they are until the next map is in.
bool NothingAskedFor(int quietMs, const char *&why);

// How many times the game has reloaded every texture since it started
// (alt-tab out of full screen, a video setting, mat_reloadtextures), seen
// through a tiny texture of our own (16 Dec 2026). Skin reuse
// (composite_fix.cpp) lets go of its kept skins and the model flush at the
// menu (client_cache_limits.cpp) waits again whenever this changes. Always 0
// off the 32-bit Windows game.
long GraphicsReloads();

} // namespace ClientStickers
