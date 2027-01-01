#pragma once

#include <cstdint>
#include <string>
#include <vector>

// Engine perf (24 Oct 2026): other players' skins and sticker materials made
// before anyone sees them.
//
// The first time the game sees another player's gun it makes that gun's
// skin and sticker materials in the same frame (CEconEntity::
// InitializeAttributes): the 58 ms item/sticker material hitch in
// ENGINE_PERFORMANCE.md, and twice the sticker materials with ten slots.
// The server's GC passes every player's equipped looks to the others
// (item_looks.h); this makes each one once, in a quiet moment (not while a
// round is live: ClientWinChance::RoundLive), the way the game makes an
// entity's: a C_EconItemView of the game's own given the item's
// definition and attributes, then UpdateGeneratedMaterial,
// InsertMaterialGenerationJob and GenerateStickerMaterials -- the very
// calls InitializeAttributes makes. The game's materials are found by
// name and by what they are made from, so the gun, when it is seen, gets
// the ones already made. Each made view is kept until the map ends (it
// holds the materials); then they are all destroyed.
//
// PER SIDE (5 Dec 2026). Turned back on with three limits, after it ran the
// game out of memory in November by making every look of every player (up
// to 192 skins a map) and keeping them all to the end of the map:
//
//   - Only each player's items for the side they are on now (T or CT, from
//     ClientWinChance::TeamOf; items either side can use count for both).
//     Players whose side is not known yet wait until it is.
//   - At halftime, when the sides swap, every made item is let go and the
//     new side's items are made instead. At the end of the map they are all
//     let go, as before. The player's own items are never in here (the game
//     makes those itself), so they are never touched.
//   - Nothing more is made while the game has under 700 MB of its memory
//     free, and a line in gc_log.txt says how much free memory the items
//     made for a side took.
//
// Still only in quiet moments: warmup, freeze time and between rounds.
//
// "item_prewarm" "0" in config.txt turns it off. Windows 32-bit game only;
// empty everywhere else.
namespace ClientItemPrewarm
{
struct Look
{
    uint32_t defIndex = 0;
    // the attributes to set, by the name the game knows them by, with the
    // four value bytes the game is given
    std::vector<std::pair<std::string, uint32_t>> attributes;
    bool painted = false; // has a paint kit (the skin is made, not only stickers)
    // which side can use it (items_game "used_by_classes"); both for a knife,
    // gloves, the AWP and the like, and when the schema does not say
    bool forT = true;
    bool forCT = true;
};

// Another player's looks, from the match (the GC's thread). An empty list
// forgets that owner (made materials stay until the map ends).
void SetLooks(uint64_t ownerSteamId, std::vector<Look> looks);

// Called every frame from the client's SteamAPI_RunCallbacks hook.
void Update();
} // namespace ClientItemPrewarm
