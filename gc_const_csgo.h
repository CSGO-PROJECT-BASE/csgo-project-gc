#pragma once

// csgo specific gc constants

// hardcoded gscookieid
constexpr uint64_t GameServerCookieId = 0x293A206F6C6C6548;

// if an item id has the high 4 bits set, this is actually a def index
// and paint kit index in a trenchcoat instead of a valid item id!
// lowest 16 bits = def index
// next lowest 16 bits = paint kit index
constexpr uint64_t ItemIdDefaultItemMask = 0xfull << 60;

// technically 5 but there are attributes for 6 stickers...
constexpr int MaxStickers = 6;

enum RankType : uint32_t
{
    RankTypeCompetitive = 6,
    RankTypeWingman = 7,
    RankTypeDangerZone = 10
};

enum RankId : uint32_t
{
    RankNone,
    RankSilver1,
    RankSilver2,
    RankSilver3,
    RankSilver4,
    RankSilverElite,
    RankSilverEliteMaster,
    RankGoldNova1,
    RankGoldNova2,
    RankGoldNova3,
    RankGoldNovaMaster,
    RankMasterGuardian1,
    RankMasterGuardian2,
    RankMasterGuardianElite,
    RankDistinguishedMasterGuardian,
    RankLegendaryEagle,
    RankLegendaryEagleMaster,
    RankSupremeMasterFirstClass,
    RankGlobalElite
};

enum DangerZoneRankId : uint32_t
{
    DangerZoneRankNone,
    DangerZoneRankRat1,
    DangerZoneRankRat2,
    DangerZoneRankHare1,
    DangerZoneRankHare2,
    DangerZoneRankScout1,
    DangerZoneRankScout2,
    DangerZoneRankScoutElite,
    DangerZoneRankFox1,
    DangerZoneRankFox2,
    DangerZoneRankFox3,
    DangerZoneRankFoxElite,
    DangerZoneRankTimberWolf,
    DangerZoneRankEmberWolf,
    DangerZoneRankWildfireWolf,
    DangerZoneRankHowlingAlpha
};

// shared object type (type_id field in CMsgSOCacheSubscribed_SubscribedType)
enum SOTypeId : uint32_t
{
    SOTypeItem = 1,
    SOTypePersonaDataPublic = 2,
    SOTypeEquipSlot = 3,
    SOTypeGameAccountClient = 7,
    // The game's stats screen only asks for a player's stats when this is in
    // the cache; see Inventory::BuildCacheSubscription.
    SOTypeAccountRecurringSubscription = 39,
    // The custom operation's stars, balance and pass (CSOAccountSeasonalOperation,
    // keyed by season; client only -- server.dll knows only type 41, the game
    // server's copy, which nothing here sends). See client_operation.h.
    SOTypeAccountSeasonalOperation = 40,
    SOTypeDefaultEquippedDefinitionInstanceClient = 43
};

// CSOEconItem origin
enum ItemOrigin
{
    ItemOriginPurchased = 2,
    ItemOriginCrafted = 4, // trade-up contracts; the client renders it as "Crafted"
    ItemOriginCrate = 8,
    ItemOriginBaseItem = 22
};

enum ElevatedState : uint32_t
{
    ElevatedStateNo = 0,
    ElevatedStatePrime = 5
};

// dumped from client.dll strings, most of these aren't used by us
enum UnacknowledgedType
{
    UnacknowledgedInvalid,
    UnacknowledgedDropped,
    UnacknowledgedCrafted,
    UnacknowledgedTraded,
    UnacknowledgedPurchased,
    UnacknowledgedFoundInCrate,
    UnacknowledgedGifted,
    UnacknowledgedSupport,
    UnacknowledgedPromotion,
    UnacknowledgedEarned,
    UnacknowledgedRefunded,
    UnacknowledgedGiftWwrapped,
    UnacknowledgedForeign,
    UnacknowledgedCollectionReward,
    UnacknowledgedPreviewItem,
    UnacknowledgedPreviewItemPurchased,
    UnacknowledgedPeriodicScoreReward,
    UnacknowledgedRecycling,
    UnacknowledgedTournamentDrop,
    UnacknowledgedQuestReward,
    UnacknowledgedLevelUpReward,
    UnacknowledgedAd
};

// Bit 30 of the CSOEconItem inventory field marks an item the player has not
// acknowledged yet (the "new item" panel). The rest of the field is the
// inventory SLOT, which is what the client orders the backpack grid by.
constexpr uint32_t InventoryUnacknowledgedMask = (1u << 30);

// CSOEconItem inventory field when unacknowledged
constexpr uint32_t InventoryUnacknowledged(UnacknowledgedType type)
{
    return type | InventoryUnacknowledgedMask;
}

// Slots 1..InventoryTopSlotReserve are left empty by the launcher's
// inventory.txt writer and handed out (highest first) to items created IN GAME
// - unboxes, trade-ups, gifts. The client acknowledges a new item by asking for
// the slot after the last used one, which buried every unbox at the bottom of
// the grid; SetItemPositions overrides that request with a reserved slot so new
// items land at the top instead. The launcher renumbers everything on its next
// write, which frees the block again.
// 512, not a snug fit: an admin spawning a few hundred items in one sitting
// is normal here, and once the block runs out the remaining items tie at slot
// 1 instead of stacking. Slots are only an ordering key - the client sorts by
// them rather than indexing a grid with them - so a wide block costs nothing
// but the launcher's own numbering starting higher.
// MUST match kGcTopSlotReserve in the launcher's write_gc_inventory.
constexpr uint32_t InventoryTopSlotReserve = 512;
