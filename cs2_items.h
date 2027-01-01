#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

// CS2 ports' item schema entries from a file of their own (26 Oct 2026).
//
// The CS2-mesh weapons (9007, 9009, 9061), their paint kits and icons live in
// csgo/scripts/items/items_game_cs2.txt instead of items_game.txt, so the file
// every player has (and whose hash the host checks) is not touched while the
// ports are being tested. When they ship, the blocks are folded into
// items_game.txt (cs2_hd_models/pipeline/build_items_cs2.py) and this file
// goes away -- nothing here then has anything to do.
//
// Two halves:
//   * the game's own schema (client.dll, and server.dll on a listen server):
//     CEconItemSchema::BInit loads items_game.txt into a KeyValues tree and
//     hands it to the schema's BInitSchema (a virtual, vtable +FCh). That
//     virtual is replaced in the schema's vtables, as each module loads, by
//     one that loads items_game_cs2.txt with the game's own KeyValues and
//     moves its entries into the main tree's first block of each name (and
//     "alternate_icons2" > "weapon_icons" into the main one: the schema reads
//     only the first "alternate_icons2"). New ids only: the game refuses a
//     duplicate item, prefab, sticker kit or icon definition.
//   * csgo_gc's own schema (item_schema.cpp) splices the same blocks into its
//     parse; the schema hash still covers items_game.txt alone.
//
// The dedicated (Linux) servers are not covered: give them the blocks in
// their items_game.txt.
//
// Buying a CS2-mesh gun (1 Nov 2026): the game keeps each player's purchases
// this round / match in int[256] arrays indexed by item definition, which a
// def 9000+N overruns -- the buy was refused at random, silently (see
// PatchPurchaseCounts in cs2_items.cpp). client.dll and server.dll are fixed
// as they load, whether or not there is an items_game_cs2.txt; a Linux server
// that carries the CS2 guns needs the same fix in server.so -- done since
// 7 Nov 2026 (UpdateServer): our Linux match servers refused the buy of any
// gun a player had a CS2 port equipped on.
namespace Cs2Items
{
// The file, relative to the game directory.
constexpr const char *kExtraSchemaPath = "csgo/scripts/items/items_game_cs2.txt";
// ... and as the game's filesystem names it (path id MOD).
constexpr const char *kExtraSchemaGamePath = "scripts/items/items_game_cs2.txt";

// Watches for client.dll / server.dll and patches their schema as they load.
// Call once, early (InstallGC), before the game loads client.dll.
void Install();

// Linux dedicated server (server.so): the two buy fixes above (weapon data and
// purchase counts for defs 9000+N), made once server.so is loaded. Call it
// from the game server's frame (Hk_SteamGameServer_RunCallbacks); cheap once
// done. Nothing on Windows (done as the modules load) or elsewhere.
void UpdateServer();

// Paint kits whose items_game entry names a "cs2_composite_name" (29 Oct 2026):
// client.dll's compositor reads that kit's composite inputs from
// models/weapons/customization/<gun>/<name>_masks/_ao/_surface/_pos.vtf
// instead of the gun's own <gun>_*.vtf, so each CS2 kit has its own material
// mask and AO. From the GC's schema (ClientGC). Windows client only.
void SetCompositeNames(const std::vector<std::pair<uint32_t, std::string>> &names);

// CS2 finishes whose colour CS2 rolls per seed (6 Nov 2026). CS2's Heat Treated
// (Desert Eagle 1054, Five-SeveN 831) rolls a colour-ramp offset from each
// item's paint seed -- the 13th draw of the seed's UniformRandomStream, after
// the pattern / wear / grunge placement both games roll -- and that one value
// is what makes a seed a "blue gem", purple or gold. CS:GO's compositor can
// only move a pattern per seed, so each colour step is a paint kit of its own
// (items_game_cs2.txt, "cs2_seed_variant"), and as the compositor is set up for
// an item (the CCSWeaponVisualsDataProcessor constructor, where the paint kit
// and seed are read from the item's compare object) the kit is swapped for the
// variant the seed rolls in CS2. Items, names, icons, rarity, collections and
// trade-ups only ever see the kit the item carries. Windows client only.
struct SeedVariant
{
    uint32_t parent = 0;  // the paint kit items carry
    uint32_t variant = 0; // the paint kit the compositor gets instead
    uint32_t draw = 0;    // the draw (0-based) of the seed's stream that is CS2's rolled value
    float rollMin = 0.0f; // ... RandomFloat(rollMin, rollMax)
    float rollMax = 1.0f;
    float lo = 0.0f; // this variant is for rolled values in [lo, hi) (the top one also takes rollMax)
    float hi = 1.0f;
};
void SetSeedVariants(const std::vector<SeedVariant> &variants);
} // namespace Cs2Items
