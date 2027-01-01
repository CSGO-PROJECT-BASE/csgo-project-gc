// Reads items_game.txt and answers questions about items, skins, stickers and
// music kits. This file lists what other files may use from item_schema.cpp.

#pragma once

#include "gc_const_csgo.h"
#include "cs2_items.h" // Cs2Items::SeedVariant

class KeyValue;
class Random;

enum class AttributeType
{
    Float,
    Uint32,
    String
};

class AttributeInfo
{
public:
    explicit AttributeInfo(const KeyValue &key);

    AttributeType m_type;
};

// C2: items_game "item_sub_position" -> loadout slot id, -1 if unknown.
int LoadoutSlotFromName(std::string_view name);

class ItemInfo
{
public:
    explicit ItemInfo(uint32_t defIndex);

    uint32_t m_defIndex;
    std::string m_name;
    uint32_t m_rarity;
    uint32_t m_quality;
    uint32_t m_level;
    uint32_t m_supplyCrateSeries; // cases only
    uint32_t m_tournamentEventId; // souvenir packages only

    // kludge for coupons so we can buy stuff from the store
    bool m_isCoupon;
    // inherits the "weapon_case_key" prefab; used to make case keys free/reusable
    bool m_isCaseKey;
    std::string m_lootListName;
    bool m_willProduceStatTrak;

    // C2 (shuffle): where the item goes in a loadout and for whom, from
    // items_game "item_sub_position" / "used_by_classes" (prefab-inherited).
    // The game client works these out itself for AdjustItemEquippedState;
    // AdjustItemEquippedStateMulti names items only, so the GC has to know.
    // m_loadoutSlot is -1 when the position is unknown to LoadoutSlotFromName.
    int m_loadoutSlot = -1;
    bool m_usedByTerrorists = false;
    bool m_usedByCounterTerrorists = false;

    // 21 Oct 2026: the first-person model ("model_player") and the patch model
    // of each sticker slot ("stickers" { "<slot>" { "viewmodel_geometry" } }),
    // prefab-inherited, so the client can make another player's placed
    // sticker models before it first sees them (ClientStickers::Prewarm).
    // Empty for anything that is not a gun with sticker slots.
    std::string m_viewModel;
    std::string m_stickerGeometry[10];
};

class PaintKitInfo
{
public:
    explicit PaintKitInfo(const KeyValue &key);

    uint32_t m_defIndex;
    uint32_t m_rarity;
    float m_minFloat;
    float m_maxFloat;
    // CS2-mesh skins (26 Oct 2026): a model drawn over the gun for the parts
    // the paint compositor cannot do (holographic glitter), and its material.
    // Empty for every other kit. Read by the client only (ClientStickers).
    std::string m_overlayModel;
    std::string m_overlayMaterial;
    // CS2-mesh skins (29 Oct 2026): the name the compositor reads this kit's
    // composite inputs under (customization/<gun>/<name>_masks/_ao/...), so a
    // second CS2 kit on a gun gets its own material mask. Empty for the rest.
    std::string m_compositeName;
    // CS2 finishes whose colour CS2 rolls per seed (6 Nov 2026, Heat Treated): this kit is one
    // colour step of kit m_seedVariantOf, drawn in place of it for the seeds whose CS2 roll lands
    // in [m_seedVariantLo, m_seedVariantHi). The roll is draw m_seedVariantDraw (0-based) of the
    // seed's UniformRandomStream, RandomFloat(m_seedVariantRollMin, m_seedVariantRollMax).
    // 0 = not a variant. Items never carry a variant kit; only the client's compositor sees one
    // (Cs2Items::SetSeedVariants). From "cs2_seed_variant" "<of> <draw> <rollMin> <rollMax> <lo> <hi>".
    uint32_t m_seedVariantOf{};
    uint32_t m_seedVariantDraw{};
    float m_seedVariantRollMin{};
    float m_seedVariantRollMax{};
    float m_seedVariantLo{};
    float m_seedVariantHi{};
};

// One CS2-mesh skin's overlay, for ClientStickers::SetOverlays.
struct PaintKitOverlay
{
    uint32_t paintKit;
    std::string model;
    std::string material;
};

class StickerKitInfo
{
public:
    explicit StickerKitInfo(const KeyValue &key);

    uint32_t m_defIndex;
    uint32_t m_rarity;
    uint32_t m_tournamentEventId; // 0 if not a tournament sticker
    uint32_t m_tournamentTeamId;  // 0 for event-logo (non-team) tournament stickers
    uint32_t m_tournamentPlayerId; // non-zero for player autograph/signature stickers
    bool m_isGold;                // true for gold-finish stickers (name contains "_gold")
    bool m_isFoil;                // true for foil-finish stickers (name contains "_foil", non-gold)
};

// A pool of tournament sticker kit def indices split by finish so gold (and then
// foil) variants can be preferred when building a souvenir loadout.
struct TournamentStickerPool
{
    std::vector<uint32_t> gold;  // gold-finish sticker kits
    std::vector<uint32_t> foil;  // foil-finish sticker kits
    std::vector<uint32_t> other; // paper/holo fallbacks
};

// All tournament stickers for a single event, grouped so a souvenir can receive
// the customary two (distinct) team stickers plus one event-logo sticker.
struct TournamentStickerSet
{
    std::unordered_map<uint32_t, TournamentStickerPool> teams; // team id -> stickers
    TournamentStickerPool logos;                               // event-logo stickers
};

class MusicDefinitionInfo
{
public:
    MusicDefinitionInfo(const KeyValue &key);

    uint32_t m_defIndex;
};

enum LootListItemType
{
    LootListItemNoAttribute,
    LootListItemPaintable,
    LootListItemSticker,
    LootListItemSpray,
    LootListItemPatch,
    LootListItemMusicKit,
};

struct LootListItem
{
    // for case opening: returns RarityUnusual for items of unusual quality
    uint32_t CaseRarity() const;

    const ItemInfo *itemInfo{};
    LootListItemType type{ LootListItemNoAttribute };

    // these could be sticked into a variant to save a grand total of few bytes
    const PaintKitInfo *paintKitInfo{};
    const StickerKitInfo *stickerKitInfo{};
    const MusicDefinitionInfo *musicDefinitionInfo{};

    // might differ from those specified in itemInfo
    // (based on paint kits, stattrak etc.)
    uint32_t rarity{};
    uint32_t quality{};
};

struct LootList
{
    // we either have items or sublists, never both
    std::vector<LootListItem> items;
    std::vector<const LootList *> subLists;
    bool willProduceStatTrak{};
    bool isUnusual{};
};

struct ItemSet
{
    std::string name;
    bool isCollection{};
    std::vector<LootListItem> items;
};

class ItemSchema
{
public:
    // The game's own paths, relative to the process working directory. This is
    // what csgc.dll has always used.
    ItemSchema();

    // Explicit paths, for the HOST. The launcher runs from its own directory
    // and ships its own copy of the two files, so it cannot rely on a CWD that
    // happens to contain csgo/. A parse failure is not an assert here: it sets
    // Loaded() false, and the host refuses to serve mint actions rather than
    // rolling against an empty schema.
    ItemSchema(const char *itemsGamePath, const char *unusualLootListsPath);

    // False when items_game.txt or unusual_loot_lists.txt did not parse.
    bool Loaded() const { return m_loaded; }
    const std::string &LoadError() const { return m_loadError; }

    // M24 (Phase 3.5): "<items_game>-<unusual_loot_lists>", 16 hex characters
    // each (FNV-1a 64 over the file's bytes; a UTF-8 BOM and carriage returns
    // are dropped so an editor's re-save of the same content agrees). The GC
    // sends it with every mint request; the host REFUSES on an items_game
    // mismatch -- the client could not draw what the host rolled -- and only
    // logs a loot-list mismatch, since the client never rolls. All zeros for
    // a file that could not be read.
    const std::string &SchemaHash() const { return m_schemaHash; }

    float AttributeFloat(const CSOEconItemAttribute *attribute) const;
    uint32_t AttributeUint32(const CSOEconItemAttribute *attribute) const;
    std::string AttributeString(const CSOEconItemAttribute *attribute) const;

    bool SetAttributeFloat(CSOEconItemAttribute *attribute, float value) const;
    bool SetAttributeUint32(CSOEconItemAttribute *attribute, uint32_t value) const;
    bool SetAttributeString(CSOEconItemAttribute *attribute, std::string_view value) const;

    // for case opening
    const LootList *GetCrateLootList(uint32_t crateDefIndex) const;

    // for case opening FIXME: do we want to keep this here???
    bool CreateItemFromLootListItem(Random &random,
        const LootListItem &lootListItem,
        bool statTrak,
        ItemOrigin origin,
        UnacknowledgedType unacknowledgedType,
        CSOEconItem &item) const;

    // item creation: id and account id not set, needs to be done by the caller
    bool CreateItem(uint32_t defIndex, ItemOrigin origin, UnacknowledgedType unacknowledgedType, CSOEconItem &econItem) const;

    // trade-up helpers
    const ItemInfo *ItemInfoByDefIndex(uint32_t defIndex) const;
    const PaintKitInfo *PaintKitInfoByDefIndex(uint32_t defIndex) const;
    // every paint kit with a "cs2_overlay_model" (and material)
    std::vector<PaintKitOverlay> PaintKitOverlays() const;
    // every paint kit with a "cs2_composite_name" (Cs2Items::SetCompositeNames)
    std::vector<std::pair<uint32_t, std::string>> PaintKitCompositeNames() const;
    // every paint kit with a "cs2_seed_variant" (Cs2Items::SetSeedVariants)
    std::vector<Cs2Items::SeedVariant> PaintKitSeedVariants() const;
    // the kit behind a loose sticker / graffiti / patch (attribute 113), or null
    const StickerKitInfo *StickerKitInfoByDefIndex(uint32_t defIndex) const;
    bool IsCaseKey(uint32_t defIndex) const;
    bool GetCollectionsForPaintedItem(uint32_t defIndex, uint32_t paintKitDefIndex,
        std::vector<std::string> &outCollections) const;
    bool GetCollectionsForPaintKit(uint32_t paintKitDefIndex,
        std::vector<std::string> &outCollections) const;
    std::string GetCollectionDisplayName(std::string_view collectionName) const;
    bool GetTradeUpCandidates(std::string_view collectionName, uint32_t outputRarity,
        std::vector<const LootListItem *> &outCandidates) const;
    // the rare special ("gold") pool of the crate this collection ships in
    bool GetRareSpecialCandidates(std::string_view collectionName,
        std::vector<const LootListItem *> &outCandidates) const;
    bool CollectionHasRareSpecials(std::string_view collectionName) const;
    uint32_t GetPaintedRarity(uint32_t defIndex, uint32_t paintKitDefIndex, uint32_t fallbackRarity) const;

    // if crateDefIndex refers to a souvenir package, attaches its tournament event id
    // to the unboxed item and applies matching tournament stickers
    void ApplySouvenirData(Random &random, uint32_t crateDefIndex, CSOEconItem &item) const;

    // true if crateDefIndex refers to a souvenir package (carries a tournament event id)
    bool IsSouvenirCrate(uint32_t crateDefIndex) const;

    // An item or a loot list by its items_game name, or null. Test-build
    // only until 6 Nov 2026 (Inventory::RedeemOperationTest); every build
    // now, because the host's mint library rolls the Armory and the
    // Season Pass from loot lists by name (PASS_LINK_SPEC.md).
    const ItemInfo *FindItemInfoByName(std::string_view name) const;
    const LootList *FindLootList(std::string_view name) const;

    // CS2 ports as ordinary items (6 Nov 2026, PASS_LINK_SPEC.md section 5).
    // A port is STORED as the stock gun N plus its CS2 paint kit (inventory.txt,
    // the launcher, the host), but its finish is painted on CS2's mesh, which
    // the schema carries as item 9000 + N (weapon_ak47_cs2). Which kits those
    // are comes from the inventory icons: a port's icon is keyed on the stock
    // gun (alternate_icons2 > weapon_icons, N << 16 | kit << 2 | wear) and
    // named after the CS2 item it is rendered from
    // (econ/default_generated/weapon_ak47_cs2_ak47_autoexec_camo_light) --
    // the same rule as the launcher's 3D preview (ItemPreviewService::model_def).
    // Cs2MeshDefIndex: the def the GAME is handed for (defIndex, paintKit) --
    // 9000 + N for such a kit, else defIndex. StockDefIndex: the def written
    // back to inventory.txt -- N for a 9000 + N item that is one of those
    // CS2-mesh items (never for the operation's 99xx items, whose 9xx also
    // exist), else defIndex.
    uint32_t Cs2MeshDefIndex(uint32_t defIndex, uint32_t paintKit) const;
    uint32_t StockDefIndex(uint32_t defIndex) const;

    // 20 Dec 2026: the CS2 look of a rare special knife's finish, or null. Only
    // the Doppler family has one: the paint kit called "<its name>_cs2" (kits
    // 3000 to 3018). Case opening tosses a coin between the two.
    const PaintKitInfo *Cs2LookOf(const LootListItem &item) const;

public:
    // these could be parsed from the item schema but reduce code complexity by hardcoding them
    enum Rarity
    {
        RarityDefault = 0,
        RarityCommon = 1,
        RarityUncommon = 2,
        RarityRare = 3,
        RarityMythical = 4,
        RarityLegendary = 5,
        RarityAncient = 6,
        RarityImmortal = 7,

        RarityUnusual = 99
    };

    enum Quality
    {
        QualityNormal = 0,
        QualityGenuine = 1,
        QualityVintage = 2,
        QualityUnusual = 3,
        QualityUnique = 4,
        QualityCommunity = 5,
        QualityDeveloper = 6,
        QualitySelfmade = 7,
        QualityCustomized = 8,
        QualityStrange = 9,
        QualityCompleted = 10,
        QualityHaunted = 11,
        QualityTournament = 12
    };

    enum GraffitiTint
    {
        GraffitiTintMin = 1,
        GraffitiTintMax = 19
    };

    enum LoadoutSlot
    {
        LoadoutSlotGraffiti = 56
    };

    enum Item
    {
        ItemNameTag = 1200, // 7 Oct 2026 (round 2): the tool a rename uses up
        ItemSticker = 1209, // a loose sticker; the kit is attribute 113
        ItemGiftPackage = 1210,
        ItemPalletOfPresents = 1211,
        ItemAudienceParticipationParcel = 1215,
        ItemSpray = 1348,
        ItemSprayPaint = 1349,
        ItemPatch = 4609
    };

    enum Attribute
    {
        AttributeTexturePrefab = 6,
        AttributeTextureSeed = 7,
        AttributeTextureWear = 8,
        AttributeKillEater = 80,
        AttributeKillEaterScoreType = 81,

        AttributeCustomName = 111,

        // ugh
        AttributeStickerId0 = 113,
        AttributeStickerWear0 = 114,
        AttributeStickerScale0 = 115,
        AttributeStickerRotation0 = 116,
        AttributeStickerId1 = 117,
        AttributeStickerWear1 = 118,
        AttributeStickerScale1 = 119,
        AttributeStickerRotation1 = 120,
        AttributeStickerId2 = 121,
        AttributeStickerWear2 = 122,
        AttributeStickerScale2 = 123,
        AttributeStickerRotation2 = 124,
        AttributeStickerId3 = 125,
        AttributeStickerWear3 = 126,
        AttributeStickerScale3 = 127,
        AttributeStickerRotation3 = 128,
        AttributeStickerId4 = 129,
        AttributeStickerWear4 = 130,
        AttributeStickerScale4 = 131,
        AttributeStickerRotation4 = 132,
        AttributeStickerId5 = 133,
        AttributeStickerWear5 = 134,
        AttributeStickerScale5 = 135,
        AttributeStickerRotation5 = 136,

        AttributeTournamentEventId = 137,

        AttributeMusicId = 166,
        AttributeQuestId = 168,

        AttributeSpraysRemaining = 232,
        AttributeSprayTintId = 233,

        // storage units (caskets)
        AttributeItemsCount = 270,
        AttributeModificationDate = 271,
        AttributeCasketItemIdLow = 272,
        AttributeCasketItemIdHigh = 273,
    };

private:
    void ParseSchema(const char *itemsGamePath, const char *unusualLootListsPath);

    void ParseItems(const KeyValue *itemsKey, const KeyValue *prefabsKey);
    void ParseItemRecursive(ItemInfo &info, const KeyValue &itemKey, const KeyValue *prefabsKey);
    void ParseAttributes(const KeyValue *attributesKey);
    void ParseStickerKits(const KeyValue *stickerKitsKey);
    void ParsePaintKits(const KeyValue *paintKitsKey);
    void ParsePaintKitRarities(const KeyValue *raritiesKey);
    void ParseMusicDefinitions(const KeyValue *musicDefinitionsKey);
    void ParseItemSets(const KeyValue *itemSetsKey);
    void ParseLootLists(const KeyValue *lootListsKey, bool unusual);
    void EnsureCollectionLootList(std::string_view lootListName,
        const std::vector<std::string_view> &collectionNames);
    void ParseRevolvingLootLists(const KeyValue *revolvingLootListsKey);
    void BuildCollectionRareSpecials();
    // alternate_icons2 > weapon_icons -> m_cs2MeshDefs (Cs2MeshDefIndex)
    void ParseCs2MeshIcons(const KeyValue *alternateIconsKey);
    // paint kit "<name>" -> "<name>_cs2", where both exist (Cs2LookOf)
    void IndexCs2Looks();

    bool ParseLootListItem(LootListItem &item, std::string_view name);

    // internal slop
    ItemInfo *ItemInfoByName(std::string_view name);
    // P-GC1: built once each, right after the map they index is complete.
    void IndexItemNames();
    void IndexPaintKitDefIndices();
    StickerKitInfo *StickerKitInfoByName(std::string_view name);
    PaintKitInfo *PaintKitInfoByName(std::string_view name);
    MusicDefinitionInfo *MusicDefinitionInfoByName(std::string_view name);

    std::unordered_map<uint32_t, ItemInfo> m_itemInfo;
    std::unordered_map<uint32_t, AttributeInfo> m_attributeInfo;

    std::unordered_map<std::string, StickerKitInfo> m_stickerKitInfo;
    std::unordered_map<uint32_t, const StickerKitInfo *> m_stickerKitInfoByDefIndex;
    std::unordered_map<std::string, PaintKitInfo> m_paintKitInfo;

    // P-GC1: lookups that used to walk a whole map, one entry at a time.
    //
    // ItemInfoByName was a scan of every item in items_game.txt, called once
    // per loot list and collection entry -- about 60,000 scans of ~1,700
    // items while the game sat at its loading screen, over half of the whole
    // schema load. PaintKitInfoByDefIndex scanned ~1,800 paint kits, once per
    // painted item on every inventory read and once per contract input on
    // the host. Both indexes are filled by walking the original map in its
    // own iteration order and keeping the FIRST entry per key, which is
    // exactly the entry the scans returned, so every answer is unchanged.
    // Nothing inserts into either original map after its index is built.
    std::unordered_map<std::string, ItemInfo *> m_itemInfoByName;
    std::unordered_map<uint32_t, const PaintKitInfo *> m_paintKitInfoByDefIndex;
    std::unordered_map<std::string, MusicDefinitionInfo> m_musicDefinitionInfo;
    std::unordered_map<std::string, LootList> m_lootLists;

    std::unordered_map<std::string, ItemSet> m_itemSets;

    // collection -> the unusual loot lists of the crate it ships in. Souvenir/map
    // collections have no entry at all, which is what makes them ineligible.
    std::unordered_map<std::string, std::vector<const LootList *>> m_collectionRareSpecials;

    // tournament event id -> its team/logo sticker kits, used to build souvenirs
    std::unordered_map<uint32_t, TournamentStickerSet> m_tournamentStickerKits;

    std::unordered_map<uint32_t, const LootList &> m_revolvingLootLists;

    // (stock def << 32 | paint kit) -> 9000 + stock def (Cs2MeshDefIndex)
    std::unordered_map<uint64_t, uint32_t> m_cs2MeshDefs;
    std::unordered_map<uint32_t, const PaintKitInfo *> m_cs2Looks;
    // every 9000 + N those pairs are drawn on (StockDefIndex)
    std::unordered_set<uint32_t> m_cs2MeshItems;

    bool m_loaded{};
    std::string m_loadError;
    std::string m_schemaHash;  // M24 (Phase 3.5)
};
