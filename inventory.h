// The player's item list: add, equip, remove, "new" tags, StatTrak counts.
// Every item number comes from AllocateItem here. This file lists what other
// files may use from inventory.cpp.

#pragma once

#include "gc_const_csgo.h"
#include "item_schema.h"
#include "mint_bridge.h"   // HostMintedItem
#include "random.h"
#include "sticker_placement.h"
#include "client_operation.h" // ClientOperation::State (the custom operation)

namespace StickerSheet
{
struct Entry;
}

namespace ItemLooks
{
struct Look;
}

class KeyValue;

using ItemMap = std::unordered_map<uint64_t, CSOEconItem>;

class Inventory
{
public:
    Inventory(uint64_t steamId);
    ~Inventory();

    void BuildCacheSubscription(CMsgSOCacheSubscribed &message, int level, bool server);

    bool EquipItem(uint64_t itemId, uint32_t classId, uint32_t slotId, CMsgSOMultipleObjects &update);

    bool RemoveItem(uint64_t itemId, CMsgSOSingleObject &destroy);

    bool UseItem(uint64_t itemId,
        CMsgSOSingleObject &destroy,
        CMsgSOMultipleObjects &updateMultiple,
        CMsgGCItemCustomizationNotification &notification);

    // ---- minting is the HOST's ------------------------------------------
    //
    // UnlockCrate, UseGift, AddGiftedItem, TradeUp, RedTradeUp and
    // PurchaseItem are gone. Every one of them drew from m_random and created
    // an item in this process, which meant a hooked client could pick its own
    // result and a hand-edited inventory.txt could invent one outright. The
    // roll lives on the community host now (csgo_gc/mint_roll.cpp, linked into
    // the host launcher) and reaches it through MintBridge -> the player's own
    // launcher -> the existing invsvc HTTP client.
    //
    // What is left here is a local pre-check, a consume and an adopt.

    // Cheap local validation of an unbox request, so an impossible one fails
    // before a round trip. `crateFileKeyOut` is the inventory.txt key -- the
    // only id the GC has ever known -- and the launcher translates it to a
    // database id before calling the host.
    bool PrepareUnlockCrate(uint64_t crateId,
        uint64_t &resolvedCrateIdOut,
        uint32_t &crateFileKeyOut,
        std::string &reasonOut) const;

    // The same for a contract: resolves re-keyed ids, refuses duplicates and
    // unknown ids, and reports the file keys.
    //
    // M24 (Phase 3.4): with `contractInputs` the inputs are also checked for
    // what the contract library will need BEFORE anything is sent -- a paint
    // kit (a vanilla knife, a base weapon, a sticker or a coin has none) and
    // a collection the kit belongs to. The library used to refuse these with
    // "has no paint kit" after the host had been asked; the refusal now
    // names the item and happens at the picker, with nothing consumed.
    bool PrepareCraft(const std::vector<uint64_t> &inputItemIds,
        std::vector<uint64_t> &resolvedIdsOut,
        std::vector<uint32_t> &fileKeysOut,
        std::string &reasonOut,
        bool contractInputs = false) const;

    /**
     * The case key to consume alongside a crate, or 0.
     *
     * Keys are free by design -- never persisted, derived by the launcher from
     * the cases a player holds, never consumed by the host -- so destroying
     * one here is a purely COSMETIC choice, and it is the right one. The
     * client picks any compatible key, which is usually a different case's;
     * the launcher then re-adds the one we destroyed (its case is still there)
     * and stops writing the key of the case we consumed, and the refresh that
     * follows rebuilds the inventory grid a second time. Consuming THIS
     * crate's own derived key leaves our key set identical to the one the
     * launcher is about to write, so the refresh says nothing.
     *
     * Moved out of the old Inventory::UnlockCrate unchanged.
     */
    uint64_t ResolveOwnCaseKey(uint64_t crateId, uint64_t clientKeyId) const;

    // Destroys the inputs. Called ONLY after the host has answered that it
    // consumed its own copies inside the mint transaction.
    bool ConsumeItems(const std::vector<uint64_t> &itemIds,
        std::vector<CMsgSOSingleObject> &destroys);

    // Creates the result from the host's description. The item id is ours
    // (AllocateItem); every attribute is the host's.
    bool AddHostMintedItem(const HostMintedItem &minted,
        CMsgSOSingleObject &create,
        CMsgGCItemCustomizationNotification &notification);

    // Retires the unacknowledged ("new") marker from items that are ready to
    // lose it. `agedOnly` limits it to items that have carried it longer than
    // the configured grace; false clears every outstanding one. Returns true
    // when anything changed, in which case `update` must be sent.
    // See the definition for why the marker has to come off at all.
    // Diagnostics: dumps every item the client can see in its backpack, one
    // line each. Called when a storage unit is opened -- the one moment we know
    // the player is about to try to put something into one -- so a refused item
    // and an accepted one can be diffed off the log.
    void DumpPickerCandidates() const;

    bool AcknowledgeNewItems(bool agedOnly,
        CMsgSOMultipleObjects &update,
        std::vector<CMsgItemAcknowledged> &acknowledgements);

    // `changed` reports whether any item's inventory field actually MOVED --
    // slot or acknowledged bit. The client sends this message every time the
    // backpack panel opens, and most of those are the positions the items
    // already had; the caller persists only when it is a real change, or the
    // file is rewritten (and the launcher's import woken) on every glance at
    // the inventory. Returns false only on a malformed message.
    bool SetItemPositions(
        const CMsgSetItemPositions &message,
        std::vector<CMsgItemAcknowledged> &acknowledgements,
        CMsgSOMultipleObjects &update,
        bool &changed);

    bool ApplySticker(const CMsgApplySticker &message,
        CMsgSOSingleObject &update,
        CMsgSOSingleObject &destroy,
        CMsgGCItemCustomizationNotification &notification);

    bool ScrapeSticker(const CMsgApplySticker &message,
        CMsgSOSingleObject &update,
        CMsgSOSingleObject &destroy,
        CMsgGCItemCustomizationNotification &notification);

    bool IncrementKillCountAttribute(uint64_t itemId, uint32_t amount, CMsgSOSingleObject &update);

    bool NameItem(uint64_t nameTagId,
        uint64_t itemId,
        std::string_view name,
        CMsgSOSingleObject &update,
        CMsgSOSingleObject &destroy,
        CMsgGCItemCustomizationNotification &notification);

    bool NameBaseItem(uint64_t nameTagId,
        uint32_t defIndex,
        std::string_view name,
        CMsgSOSingleObject &create,
        CMsgSOSingleObject &destroy,
        CMsgGCItemCustomizationNotification &notification);

    bool RemoveItemName(uint64_t itemId,
        CMsgSOSingleObject &update,
        CMsgSOSingleObject &destroy,
        CMsgGCItemCustomizationNotification &notification);

    const CSOEconItem *GetItem(uint64_t itemId) const;

    // Every equipped item, one call each (7 Dec 2026: the main menu's charm, ClientGC::PushMenuCharms).
    template <typename Fn>
    void ForEachEquippedItem(Fn &&fn) const
    {
        for (const auto &pair : m_items)
        {
            if (pair.second.equipped_state_size() > 0)
            {
                fn(pair.second);
            }
        }
    }

    /**
     * Follows a re-key to the id the item lives under NOW.
     *
     * The launcher re-keys items: RefreshFromFile's C3 path moves one physical
     * item from an old file key to a new one and tells the client
     * Destroy(old) + Create(new). Anything the client had ALREADY drawn keeps
     * naming the old id -- and the case-select grid ("select an item to use
     * with: <key>") is exactly such a panel, sitting open while the launcher
     * writes. Clicking a case there then asked the GC to open an id that no
     * longer existed, the GC found nothing and answered nothing, and the reveal
     * screen hung on its unpopulated placeholder ("item_description") forever.
     *
     * Returns the input id when there is no re-key on record, so a genuinely
     * unknown id still fails - loudly, at the call site.
     */
    uint64_t ResolveItemId(uint64_t itemId) const;

    // True when this id was destroyed in this session (unboxed, traded up,
    // deleted). Lets a caller tell "you already opened that case" apart from
    // "no such case", which are the same lookup failure but very different
    // things to tell a player.
    bool WasDestroyedThisSession(uint64_t itemId) const
    {
        return m_destroyedItemIds.find(itemId) != m_destroyedItemIds.end();
    }
    const ItemSchema &GetItemSchema() const { return m_itemSchema; }

    // The exact placement of every placed sticker on the items this player
    // is SHOWING (the equipped ones), sorted by item and slot: what the
    // client GC sends the match so other players see each craft exactly as
    // its owner does (sticker_sheet.h, 21 Oct 2026).
    void BuildStickerSheet(std::vector<StickerSheet::Entry> &entries) const;

    // (Trade-up contracts, the red 5x Covert -> gold contract and store
    // purchases used to be declared here. See the block above: they are host
    // actions now, and the ONE definition of each roll lives in
    // csgo_gc/mint_roll.cpp.)
    // Storage units (caskets). Stored items stay in m_items (and persist via
    // inventory.txt) tagged with the casket id in attributes 272/273; they are
    // excluded from the client cache subscription and streamed to the client
    // on demand via CasketLoadContents.
    bool CasketAdd(uint64_t casketId,
        uint64_t itemId,
        CMsgSOSingleObject &destroyItem,
        CMsgSOSingleObject &updateCasket,
        CMsgGCItemCustomizationNotification &notification);

    bool CasketExtract(uint64_t casketId,
        uint64_t itemId,
        CMsgSOSingleObject &updateItem,
        CMsgSOSingleObject &updateCasket,
        CMsgGCItemCustomizationNotification &notification);

    bool CasketLoadContents(uint64_t casketId,
        std::vector<CMsgSOSingleObject> &creates,
        CMsgGCItemCustomizationNotification &notification);

    // Persist the inventory to inventory.txt immediately. Normally this only
    // happens at shutdown, but storage-unit changes must reach the launcher
    // right away — otherwise a launcher-triggered reload (which re-reads the
    // file) would silently undo them mid-session.
    void WriteToFile() const;

    // Re-reads inventory.txt when the launcher rewrote it mid-session. Adopts
    // NEW items (returned as k_ESOMsg_Create payloads, casket-stored items
    // adopted silently) and retires case keys the launcher stopped writing
    // (k_ESOMsg_Destroy payloads). Returns false when the file is unchanged or
    // was last written by us. Removals/updates of NORMAL items are deliberately
    // ignored: this GC creates items the launcher hasn't persisted yet (unboxes,
    // drops), and in-game equip changes aren't in the file either, so adopting
    // them would destroy/revert live state.
    bool RefreshFromFile(std::vector<CMsgSOSingleObject> &creates,
        std::vector<CMsgSOSingleObject> &destroys);

    // The host's signed voucher for this inventory (voucher.h), exactly as the
    // launcher wrote it into inventory.txt's cs_voucher block. This GC never
    // interprets it: it is carried to the game server, which checks every
    // equipped item it is shown against it. Empty when the launcher wrote
    // none (an old launcher, or a host without a secret) -- what the server
    // makes of that is its voucher_mode.
    const std::string &Voucher() const { return m_voucher; }

    // True once after the voucher on disk changed (or was first read), so the
    // client sends the new one. entriesChangedOut says whether the ITEMS it
    // vouches for changed too (as opposed to only its dates: the launcher
    // refreshes the voucher on a timer, and a refresh alone is no reason to
    // re-publish the whole cache).
    bool TakeVoucherChanged(bool &entriesChangedOut)
    {
        const bool changed = m_voucherChanged;
        entriesChangedOut = m_voucherEntriesChanged;
        m_voucherChanged = false;
        m_voucherEntriesChanged = false;
        return changed;
    }

    // ---- the custom operation (3 Nov 2026, client_operation.h) ----------
    //
    // The state in effect: inventory.txt's cs_operation block as the launcher
    // wrote it (read at boot and by every RefreshFromFile), or, in a TEST
    // build, csgo_gc/operation_test.txt while there is one. Every change is
    // handed to ClientOperation::Publish, which sets the season client.dll
    // answers.
    const ClientOperation::State &Operation() const { return m_operation; }

    // Brings the client's CSOAccountSeasonalOperation (SO type 40) in line
    // with the state in effect, once a cache has been built for the client:
    // off -> on is a create, on -> off a destroy, a new balance / total /
    // pass an update, another season a destroy and a create. A message that
    // is not needed is left empty; returns true when any is set. They are for
    // the CLIENT only: the game server's copy of the cache never carries
    // type 40 (BuildCacheSubscription) and server.dll has no such type.
    // Called every refresh tick; in a test build it is also what notices an
    // edited operation_test.txt.
    bool TakeOperationChange(CMsgSOSingleObject &destroy, CMsgSOSingleObject &update, CMsgSOSingleObject &create);

    // The pass link (6 Nov 2026, PASS_LINK_SPEC.md section 5). The tier
    // (1-20) a ClientRedeemMissionReward redeem id claims -- the hidden
    // 0-point entries make_operation.py adds, item_name
    // cs2ports_pass_claim_<t>, whose redeem id is the CRC-32 of that name
    // (client.dll's rule for an entry without redeem_id) -- or 0 for any
    // other id (an Armory redeem).
    static uint32_t PassClaimTier(uint32_t redeemId);

    // The host's answer to mint_pass_claim / mint_op_redeem: the numbers it
    // sent (an absent line keeps what is held) go into the cs_operation state
    // as inventory.txt had it, so SO 40 and our own rewrite of the file carry
    // them until the launcher writes its own. Only while that state is the
    // host's. True when the state in effect changed (TakeOperationChange
    // then has an update for the client).
    bool ApplyHostOperationAnswer(std::optional<uint32_t> balance, std::optional<uint32_t> earned,
        std::optional<uint32_t> lap, std::optional<uint32_t> claimed);

#ifdef CSGC_CS2_TEST_ITEMS
    // TEST BUILD ONLY (build-game-cs2test.bat, 3 Nov 2026): the operation
    // shop's redeem without the launcher or host -- see the definition. On
    // success `create` is the new session-only item and `notification` the
    // ClientRedeemMissionReward notification the shop page waits for; the
    // stars come off operation_test.txt's balance in memory, and
    // TakeOperationChange then carries the new balance to the client. On a
    // refusal `reasonOut` says why and nothing has changed. Refuses while
    // inventory.txt's block is the host's (the pass link): the host answers.
    bool RedeemOperationTest(const CMsgGCCstrike15_v2_ClientRedeemMissionReward &request,
        CMsgSOSingleObject &create,
        CMsgGCItemCustomizationNotification &notification,
        std::string &reasonOut);

    // TEST BUILD ONLY (4 Nov 2026): the Battle Pass's drops without the
    // launcher or host -- see the definition. Every drop of the season's
    // track that operation_test.txt's "earned" has passed and its "claimed"
    // has not: `creates` the new session-only items, `note` a line for the
    // player. False when there is nothing to give or say, and always while
    // inventory.txt's block is the host's (the pass link).
    bool TakePassDropsTest(std::vector<CMsgSOSingleObject> &creates, std::string &note);
#endif
private:
    uint32_t AccountId() const;

    // allocates an empty item, sets id and account_id fields
    // pass zero as highItemId to generate a new one
    CSOEconItem &AllocateItem(uint32_t highItemId);

    // create a new item of a specific type
    CSOEconItem &CreateItem(const CSOEconItem &copyFrom);
    CSOEconItem &CreateItem(uint32_t defIndex, ItemOrigin origin, UnacknowledgedType unacknowledgedType);

    void ReadFromFile();
    // 7 Oct 2026: the default_equips part of ReadFromFile, on its own so the
    // "file reads again" path in RefreshFromFile can use it too.
    void ReadDefaultEquips(const KeyValue &inventoryKey);
    // 7 Oct 2026 (round 2): see NameItem
    bool IsUsableNameTag(uint64_t nameTagId) const;
    void ReadItem(const KeyValue &itemKey, CSOEconItem &item) const;
    void ReadVoucher(const KeyValue &inventoryKey);
    // the cs_operation root block (both readers), and the state in effect
    // from it and, in a test build, operation_test.txt (client_operation.h)
    void ReadOperation(const KeyValue &inventoryKey);
    void SettleOperation();

    // Free sticker placements (client_stickers.cpp), exact: four floats per
    // slot, kept with the item -- the "sticker_placements" block of its
    // inventory.txt entry, which the launcher carries to the host and back --
    // and mirrored to the client code (ClientStickers::SetPlacement). The
    // item also carries a packed copy as attribute 280 + slot, for other
    // players' clients. (20 Oct 2026)
    struct PlacementSet
    {
        bool set[StickerPlacement::Slots]{};
        StickerPlacement::Value value[StickerPlacement::Slots];
    };
    // the entry's block (or, from a file written before the block existed,
    // its packed attributes); leaves the item's packed attributes matching
    void ReadPlacements(const KeyValue &itemKey, CSOEconItem &item, PlacementSet &out);
    void AdoptPlacements(uint64_t itemId, const PlacementSet &placements);
    void WritePlacements(KeyValue &itemKey, uint64_t itemId) const;
    void ErasePlacement(uint64_t itemId, uint32_t slot);
    void SetPackedPlacement(CSOEconItem &item, uint32_t slot, const StickerPlacement::Value *value);
    std::unordered_map<uint64_t, PlacementSet> m_placements;

    // C3: id-free signature of an item. RefreshFromFile uses it to recognise a
    // launcher-side RE-KEY (same physical item, new file key) instead of
    // adopting the new key as a second copy - that adoption, fed by a launcher
    // that renumbered its local ids, is the inventory duplication engine.
    std::string ItemFingerprint(const CSOEconItem &item) const;

    // next free slot from the reserved top block (see InventoryTopSlotReserve)
    uint32_t TakeTopSlot();

    // Gives a freshly created item its slot. Keeps the "new" tag; whether the
    // low bits carry a real slot alongside it is config (new_item_positioned).
    void PlaceNewItem(CSOEconItem &item);

    // Diagnostics: everything the client is told about an item, on one line,
    // so a working item and a refused one can be diffed off the log.
    void DumpItem(const char *what, const CSOEconItem &item) const;

    // The rarity and quality a painted item must have, whichever way it
    // arrived: read out of inventory.txt, or minted in game. See the definition
    // for what went wrong while only the first of those was healed.
    void NormalizePaintedItem(CSOEconItem &item) const;

    // rewrites csgo_gc/inventory_ack.txt = high ids of every item we hold
    void WriteAckFile() const;

    void WriteItem(KeyValue &itemKey, const CSOEconItem &item) const;

    // helper, only called via EquipItem
    bool UnequipItem(uint64_t itemId, CMsgSOMultipleObjects &update);
    void UnequipItem(uint32_t classId, uint32_t slotId, CMsgSOMultipleObjects &update);

    void DestroyItem(ItemMap::iterator iterator, CMsgSOSingleObject &message);

    // casket helpers: the 64-bit casket id a stored item carries (0 = not
    // stored), setting/clearing that tag, and refreshing a casket's metadata
    // attributes (item count + modification date)
    uint64_t CasketIdFromItem(const CSOEconItem &item) const;
    void SetItemAttributeUint32(CSOEconItem &item, uint32_t defIndex, uint32_t value);
    void SetItemAttributeFloat(CSOEconItem &item, uint32_t defIndex, float value);
    void RemoveItemAttribute(CSOEconItem &item, uint32_t defIndex);
    uint32_t CasketItemCount(uint64_t casketId) const;
    void RefreshCasketMetadata(CSOEconItem &casket);

    // move this to the item schema maybe?
    void ItemToPreviewDataBlock(const CSOEconItem &item, CEconItemPreviewDataBlock &block);

    // helpers for serializing items to CMsgSOMultipleObjects and CMsgSOSingleObject
    void AddToMultipleObjects(CMsgSOMultipleObjects &message, SOTypeId type, const google::protobuf::MessageLite &object);
    void ToSingleObject(CMsgSOSingleObject &message, SOTypeId type, const google::protobuf::MessageLite &object);

    // helpers for above..
    void AddToMultipleObjects(CMsgSOMultipleObjects &message, const CSOEconItem &object)
    {
        AddToMultipleObjects(message, SOTypeItem, object);
    }

    void ToSingleObject(CMsgSOSingleObject &message, const CSOEconItem &object)
    {
        ToSingleObject(message, SOTypeItem, object);
    }

    void AddToMultipleObjects(CMsgSOMultipleObjects &message, const CSOEconDefaultEquippedDefinitionInstanceClient &object)
    {
        AddToMultipleObjects(message, SOTypeDefaultEquippedDefinitionInstanceClient, object);
    }

    void ToSingleObject(CMsgSOSingleObject &message, const CSOEconDefaultEquippedDefinitionInstanceClient &object)
    {
        ToSingleObject(message, SOTypeDefaultEquippedDefinitionInstanceClient, object);
    }

    const uint64_t m_steamId;
    ItemSchema m_itemSchema;
    // Deliberately REMOVED, and the removal is the point: this member was the
    // one stream every unbox, contract and gift drew from, in a fixed order,
    // seeded from a single 32-bit random_device draw. There is no generator in
    // the player's inventory any more because there is nothing left in this
    // process to roll. (random.h itself is still hardened -- see its header --
    // for the draws that remain, all of them cosmetic.)
    uint32_t m_lastHighItemId{};
    // Highest high-item-id written to csgo_gc/inventory_seq.txt so far. Ids
    // are never reused across sessions - the client caches inventory panels by
    // item id, so a reused id shows the OLD item's picture on the new item.
    // (mutable: the mark is advanced from const WriteAckFile)
    mutable uint32_t m_persistedHighItemId{};
    // Next inventory SLOT handed to an item created in game (unbox, trade-up,
    // gift). Counts down through the reserved block so each new item sits above
    // the previous one and above everything the launcher wrote. Reset every
    // session: the launcher renumbers the whole inventory on its next write,
    // which frees the block again. See SetItemPositions.
    uint32_t m_nextTopSlot{ InventoryTopSlotReserve };
    // When each still-unacknowledged item was first seen carrying the marker.
    // Not a creation time: an item read out of inventory.txt at boot starts its
    // grace then, because the player has not seen it in this session either.
    std::unordered_map<uint64_t, std::chrono::steady_clock::time_point> m_unacknowledgedSince;
    // Last count reported by the outstanding-tag log, so it says something only
    // when the number moves rather than twice a second forever.
    int m_lastOutstandingLogged{ -1 };
    ItemMap m_items;
    std::vector<CSOEconDefaultEquippedDefinitionInstanceClient> m_defaultEquips;

    // inventory.txt timestamp after our last read/write; lets RefreshFromFile
    // tell launcher writes apart from our own (mutable: WriteToFile is const)
    static int64_t FileTimestamp();
    mutable int64_t m_fileTimestamp{};

    // 7 Oct 2026: true when inventory.txt was there at start but could not
    // be read. While it is set WriteToFile leaves the file alone (the old
    // behaviour saved an empty inventory over it) and RefreshFromFile keeps
    // trying to read it. See ReadFromFile. (mutable: WriteToFile is const)
    bool m_fileUnreadable{};
    int m_unreadableRetries{};
    mutable bool m_unreadableWriteLogged{};

    // nonce stamped into the cs_meta block of every file we write (C9): exact
    // self-write recognition, so change detection no longer rests on mtime alone
    mutable uint32_t m_lastWrittenNonce{};

    // the voucher text (decoded), see Voucher()
    std::string m_voucher;
    bool m_voucherChanged{};
    bool m_voucherEntriesChanged{};

    // The custom operation (client_operation.h). m_operationFromFile is
    // inventory.txt's block as last read (WriteToFile writes it back, like
    // the voucher, so a rewrite of ours does not switch the operation off at
    // the next cold read); m_operation is the state in effect;
    // m_operationShown is what the client's cache holds, once a cache has
    // been built for it (m_operationShownValid).
    ClientOperation::State m_operationFromFile;
    ClientOperation::State m_operation;
    ClientOperation::State m_operationShown;
    bool m_operationShownValid{};

    // ids destroyed this session; RefreshFromFile skips them (a launcher file
    // written before it adopted the destroy would otherwise resurrect them)
    std::unordered_set<uint64_t> m_destroyedItemIds;

    // C3 re-keys, old id -> new id, for the life of the session. Small: one
    // entry per item the launcher has re-keyed while the game is running.
    // Chains are followed (an item re-keyed twice), with a hop limit because a
    // cycle here would hang the GC worker.
    std::unordered_map<uint64_t, uint64_t> m_rekeyedItemIds;

    // M24 (2026-09-08): the HOST's identity for an item -- the launcher's
    // client_uid (item_instances.client_uid) -- keyed by our item id. It
    // arrives with a host mint (HostMintedItem::clientUid), or with a file
    // entry's `cs_uid` key when the launcher wrote the file, and it is
    // written back into every entry WriteToFile emits. It is what lets the
    // launcher bind the item we created to the row it already holds without
    // comparing floats and seeds, and what lets RefreshFromFile recognise a
    // re-key by identity before it falls back to a fingerprint. Never sent
    // to the game client: it is not an econ attribute.
    std::unordered_map<uint64_t, std::string> m_clientUidByItemId;
    void RememberClientUid(uint64_t itemId, std::string_view uid);

    // When the player got each item (20 Oct 2026), unix seconds, keyed by our
    // item id. It arrives with a file entry's `acquired` key (the launcher
    // writes it for every item it holds), is stamped here for an item minted
    // in game, moves with a re-key, and is written back into every entry
    // WriteToFile emits -- like cs_uid, a line the game carries for the
    // launcher. It is also what the client's inventory sort is made to rank
    // by (client_inventory_order.cpp), so the game and the launcher list
    // items in the same order. 0 / absent = unknown (an older writer).
    std::unordered_map<uint64_t, int64_t> m_acquiredByItemId;
    void RememberAcquired(uint64_t itemId, int64_t when);
    // Hands the client's sort hook the current table (every path that
    // changes the items ends in WriteToFile, which calls this).
    void PublishAcquired() const;

#ifdef CSGC_CS2_TEST_ITEMS
    // TEST BUILD (cs2_test_items.txt): one extra item per rule, a copy of an
    // owned item turned into the CS2 port. Session only: never written to
    // inventory.txt (WriteToFile skips them), made again at every start.
    void AddCs2TestItems();
    std::unordered_set<uint64_t> m_cs2TestItems;

    // TEST BUILD (operation_test.txt, 3 Nov 2026): the override of the
    // cs_operation block, read again whenever the file's time changes
    // (ReadOperationTest returns true when the override changed). Its balance
    // is what RedeemOperationTest spends, in memory only.
    bool ReadOperationTest();
    bool m_operationTestPresent{};
    ClientOperation::State m_operationTest;
    int64_t m_operationTestStamp{};

    // TEST BUILD (4 Nov 2026): the Battle Pass. m_operationTestClaimed is
    // operation_test.txt's "claimed": the Stars of the track whose drops have
    // been given (a count like "earned"); TakePassDropsTest raises it to
    // "earned" and writes it back. MintOperationTestRoll is one roll of a
    // selfopeningitem's loot list exactly as the test redeem rolls one, made a
    // session-only item (the pass's random collection drop).
    uint32_t m_operationTestClaimed{};
    CSOEconItem *MintOperationTestRoll(const std::string &boxName, std::string &reasonOut);
#endif

public:
    // The host's uid for one of our items, or empty when nobody has bound it
    // yet. Sent with every mint request so the launcher translates by
    // identity rather than by file key (M24).
    std::string ClientUidOf(uint64_t itemId) const
    {
        const auto it = m_clientUidByItemId.find(itemId);
        return it == m_clientUidByItemId.end() ? std::string() : it->second;
    }

    // M40: our id for the item the host knows by `uid`, or 0 when this
    // inventory holds no such item. A mint answer the launcher sends a second
    // time (the first one never arrived) names an item the launcher may have
    // already written into inventory.txt, which RefreshFromFile then brought
    // in; creating it again would show the player two copies.
    uint64_t ItemIdWithClientUid(const std::string &uid) const
    {
        if (uid.empty())
        {
            return 0;
        }
        for (const auto &[itemId, knownUid] : m_clientUidByItemId)
        {
            if (knownUid == uid && GetItem(itemId) != nullptr)
            {
                return itemId;
            }
        }
        return 0;
    }

private:

    // every id that entered m_items this session (never pruned): the ack file
    // publishes it so the launcher knows which items the game has SEEN, even
    // after they were consumed in-game (trade-up ingredients, opened cases)
    std::unordered_set<uint64_t> m_seenItemIds;

    // ids we adopted FROM inventory.txt (as opposed to minted in-game). Only
    // these may be re-keyed by RefreshFromFile: an unbox the launcher has not
    // imported yet is also absent from the file, and letting an unrelated new
    // entry claim its identity would lose the item.
    //
    // Also means "one of the launcher's injected case keys" at the key-derivation
    // site (DerivedCaseKeyFor), which is why host-minted ids get their own set
    // below rather than being folded into this one.
    std::unordered_set<uint64_t> m_fileSourcedItemIds;

    // Ids the HOST minted and we created locally from its description
    // (AddHostMintedItem). Re-keyable by RefreshFromFile exactly like a
    // file-sourced id, and for a reason that only became true when minting
    // moved to the host: the launcher learns about one of these from the mint
    // bridge's answer, BEFORE the game writes its file, so the entry it then
    // writes under its own local id is this same physical item wearing a
    // different key -- the re-key case -- and not a second acquisition.
    //
    // Without this the launcher's next full rewrite introduced that key as a
    // brand new item and the player saw every freshly unboxed skin twice, in
    // game only, until a relaunch read the file clean.
    std::unordered_set<uint64_t> m_hostMintedItemIds;
};
