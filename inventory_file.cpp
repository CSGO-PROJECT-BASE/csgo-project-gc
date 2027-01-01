// Reading and writing inventory.txt and the files beside it (inventory_ack.txt, inventory_seq.txt), and
// taking in what the launcher writes to it mid-session.
// Part of the class in inventory.h; split out of inventory.cpp on 19 Dec 2026.

#include "stdafx.h"
#include "inventory.h"
#include "voucher.h"
#include "config.h"
#include "gc_const.h"
#include "keyvalue.h"
#include "random.h"
#include "sticker_placement.h"
#include "sticker_sheet.h"
#include "item_looks.h"
#include "client_stickers.h"
#include "client_inventory_order.h"
#ifdef CSGC_CS2_TEST_ITEMS
#include "case_opening.h" // the operation's test redeem rolls like an unbox
#endif

#include <algorithm>
#include <filesystem>
#include <fstream> // WriteOperationTestClaimed (the Battle Pass test drops)
#include <map>
#include "inventory_internal.h"

int64_t Inventory::FileTimestamp()
{
    std::error_code ec;
    const auto time = std::filesystem::last_write_time(InventoryFilePath, ec);
    if (ec)
    {
        return 0;
    }
    return static_cast<int64_t>(time.time_since_epoch().count());
}

void Inventory::WriteAckFile() const
{
    // 4.9: written through a temp file and renamed over, the same guarantee
    // inventory.txt already had. Truncating these in place was a real hazard:
    // a crash mid-write leaves a SHORT ack, and the launcher reads the ack to
    // decide "the game consumed this" vs "the game never saw it" — a short one
    // flips those decisions and resurrects consumed items (register C4's
    // class). A short seq file is worse still: it lets an item id be reused,
    // and the client caches item panels by id, so the new item inherits the old
    // one's picture.
    const std::string ackTempPath = std::string{ InventoryAckFilePath } + ".tmp";

    FILE *file = fopen(ackTempPath.c_str(), "w");
    if (!file)
    {
        Platform::Print("Inventory::WriteAckFile: FAILED to open %s\n", ackTempPath.c_str());
        return;
    }
    for (const uint64_t itemId : m_seenItemIds)
    {
        fprintf(file, "%u\n", HighItemId(itemId));
    }
    bool ok = (ferror(file) == 0);
    if (fclose(file) != 0)
    {
        ok = false;
    }
    if (!ok)
    {
        remove(ackTempPath.c_str());
        Platform::Print("Inventory::WriteAckFile: write to %s FAILED, previous ack left intact\n", InventoryAckFilePath);
        return;
    }
    if (!AtomicReplaceFile(ackTempPath.c_str(), InventoryAckFilePath))
    {
        Platform::Print("Inventory::WriteAckFile: replacing %s FAILED, launcher ack data may be stale\n", InventoryAckFilePath);
        return;
    }

    // Advance the never-reuse-an-id high-water mark (see InventorySeqFilePath).
    // WriteAckFile runs after every boot read, every mutation's file write and
    // every mid-session adoption, so the mark can never lag an allocation for
    // longer than the current operation.
    if (m_lastHighItemId > m_persistedHighItemId)
    {
        const std::string seqTempPath = std::string{ InventorySeqFilePath } + ".tmp";
        if (FILE *seqFile = fopen(seqTempPath.c_str(), "w"))
        {
            fprintf(seqFile, "%u\n", m_lastHighItemId);
            bool seqOk = (ferror(seqFile) == 0);
            if (fclose(seqFile) != 0)
            {
                seqOk = false;
            }
            if (!seqOk)
            {
                remove(seqTempPath.c_str());
                Platform::Print("Inventory::WriteAckFile: write to %s FAILED, previous mark left intact\n", InventorySeqFilePath);
            }
            else if (AtomicReplaceFile(seqTempPath.c_str(), InventorySeqFilePath))
            {
                m_persistedHighItemId = m_lastHighItemId;
            }
        }
    }
}

// ---------------------------------------------------------------------------
// CT rifle slot swap (SCAR-20 / M4A4), 2026-08
//
// items_game.txt moved weapon_m4a1 (M4A4, def 16) from item_sub_position
// rifle1 to rifle5: the M4A1-S is now rifle1's sole default, and rifle5 is the
// M4A4 (default) paired with the SCAR-20 (alternate). Loadout rows written before that
// change still read "def 16 in CT slot 15", and nothing in the game repairs
// them: CCSPlayerInventory::GetItemInLoadout keeps an item only if
// AreSlotsConsideredIdentical( definition slot, requested slot ) holds, and
// that helper expands to a whole family ONLY when its first argument is the
// family's slot 0 (RIFLE0) - for any other slot it is an exact comparison. So
// a stale row does not serve the gun from a neighbouring wedge; it makes the
// item vanish from the loadout entirely, silently, until the player re-equips
// it. That is a skin quietly disappearing, so the rows are rewritten to rifle5
// as they are read. Idempotent; a no-op once no pre-swap rows remain.
// ---------------------------------------------------------------------------

// loadout_positions_t (cstrike15_item_constants.h). Persisted values, never
// renumbered.
constexpr uint32_t LoadoutSlotRifle1 = 15;
constexpr uint32_t LoadoutSlotRifle5 = 19;
// equipped_state class ids are team numbers: 2 = terrorists, 3 = counter-terrorists
constexpr uint32_t LoadoutClassCounterTerrorist = 3;
// weapon_m4a1 is the M4A4; weapon_m4a1_silencer is the M4A1-S
constexpr uint32_t DefIndexM4A4 = 16;
constexpr uint32_t DefIndexM4A1Silencer = 60;

// Moves the equipped marks of old inventories to the new places for the M4A4,
// M4A1-S and similar pairs.
static void MigrateRifleSwapEquippedState(CSOEconItem &item)
{
    if (item.def_index() != DefIndexM4A4)
    {
        return;
    }

    bool inRifle5 = false;
    for (const CSOEconItemEquipped &equipped : item.equipped_state())
    {
        if (equipped.new_class() == LoadoutClassCounterTerrorist
            && equipped.new_slot() == LoadoutSlotRifle5)
        {
            inRifle5 = true;
            break;
        }
    }

    for (auto it = item.mutable_equipped_state()->begin(); it != item.mutable_equipped_state()->end();)
    {
        if (it->new_class() != LoadoutClassCounterTerrorist || it->new_slot() != LoadoutSlotRifle1)
        {
            it++;
            continue;
        }

        if (inRifle5)
        {
            // this M4A4 already sits in its new home; keeping the pre-swap row
            // would duplicate the (class, slot) pair
            Platform::Print("Inventory: dropping pre-swap CT rifle1 row for M4A4 item %llu (already in rifle5)\n",
                item.id());
            it = item.mutable_equipped_state()->erase(it);
            continue;
        }

        Platform::Print("Inventory: moving M4A4 item %llu from CT rifle1 to rifle5 (SCAR-20/M4A4 slot swap)\n",
            item.id());
        it->set_new_slot(LoadoutSlotRifle5);
        inRifle5 = true;
        it++;
    }
}

// Reads inventory.txt. "No file" and "a file that could not be read" are treated
// differently, so a locked file never looks like an empty inventory.
void Inventory::ReadFromFile()
{
    m_fileTimestamp = FileTimestamp();

    KeyValue inventoryKey{ "inventory" };
    if (!inventoryKey.ParseFromFile(InventoryFilePath))
    {
        // 7 Oct 2026: "there is no file" and "there is a file but it could
        // not be read" used to be treated the same: an empty inventory, which
        // the next write (at the latest the one at shutdown) then saved OVER
        // the file that could not be read. A file that is there, has something
        // in it and does not read is now remembered as such: a copy is kept
        // beside it (inventory.txt.unreadable), WriteToFile leaves the file
        // alone, and RefreshFromFile keeps trying it until it reads. A new
        // player with no file, or an empty one, is not affected -- there is
        // nothing to protect, and their first file is written as before.
        std::error_code ec;
        const auto size = std::filesystem::file_size(InventoryFilePath, ec);
        if (!ec && size > 0)
        {
            m_fileUnreadable = true;
            const std::string keepPath = std::string{ InventoryFilePath } + ".unreadable";
            std::filesystem::copy_file(InventoryFilePath, keepPath,
                std::filesystem::copy_options::overwrite_existing, ec);
            Platform::Print("Inventory: %s is there (%llu bytes) but could not be read. It will NOT be "
                            "overwritten until it reads again; a copy was %s as %s\n",
                InventoryFilePath, static_cast<unsigned long long>(size),
                ec ? "NOT kept" : "kept", keepPath.c_str());
            // 14 Nov 2026: the player should know their items may be missing
            // in this game, and that nothing is lost.
            Platform::Tell("Your inventory could not be loaded into this game, so some items may be missing "
                           "until you restart through the launcher. Nothing has been lost.\n");
        }
        return;
    }

    ReadVoucher(inventoryKey);
    ReadOperation(inventoryKey); // settled by the constructor

    const KeyValue *itemsKey = inventoryKey.GetSubkey("items");
    if (itemsKey)
    {
        m_items.reserve(itemsKey->SubkeyCount());

        for (const KeyValue &itemKey : *itemsKey)
        {
            uint32_t highItemId = FromString<uint32_t>(itemKey.Name());
            if (!highItemId)
            {
                // A4: unparseable or out-of-range key (e.g. a 64-bit id written
                // by an older launcher). Adopting it under a fresh key severs
                // the identity the launcher tracks and seeds duplication -
                // leave the entry out of this session instead.
                Platform::Print("Inventory: skipping item with unusable file key '%.*s'\n",
                    static_cast<int>(itemKey.Name().size()), itemKey.Name().data());
                continue;
            }
            CSOEconItem &item = AllocateItem(highItemId);
            ReadItem(itemKey, item);
            {
                PlacementSet placements;
                ReadPlacements(itemKey, item, placements);
                AdoptPlacements(item.id(), placements);
            }
            RememberClientUid(item.id(), itemKey.GetString("cs_uid"));  // M24
            RememberAcquired(item.id(), itemKey.GetNumber<int64_t>("acquired", 0));
            // C3: everything loaded from the file is the launcher's to re-key
            // (see RefreshFromFile); items we mint in-game are not.
            m_fileSourcedItemIds.insert(item.id());

            // Normalize storage-unit references: the launcher only knows the
            // high (file key) half of item ids, so recompose the low half
            // from our account id to get the casket's full runtime id.
            if (CasketIdFromItem(item) != 0)
            {
                SetItemAttributeUint32(item, ItemSchema::AttributeCasketItemIdLow, AccountId());
            }
        }
    }

#ifdef CSGC_CS2_TEST_ITEMS
    AddCs2TestItems();
#endif

    // Diagnostic: how many items were read, and how many carry a finish.
    //
    // 7 Oct 2026: this used to also count "in a collection" and "trade-up
    // eligible", which meant walking every collection in the schema for every
    // painted item, with a list of strings built each time -- on the game's
    // main thread at start-up, to print one line. Those two counts are gone;
    // the line keeps the two that cost nothing.
    {
        int painted = 0;
        for (const auto &pair : m_items)
        {
            for (const CSOEconItemAttribute &attr : pair.second.attribute())
            {
                if (attr.def_index() == ItemSchema::AttributeTexturePrefab)
                {
                    if (m_itemSchema.AttributeUint32(&attr))
                    {
                        painted++;
                    }
                    break;
                }
            }
        }

        Platform::Print("Inventory loaded: %zu items, %d painted\n", m_items.size(), painted);
    }

    // 7 Oct 2026: the reading of default_equips moved, unchanged, into
    // ReadDefaultEquips just below, so the "file reads again" path in
    // RefreshFromFile can use it too.
    ReadDefaultEquips(inventoryKey);

    WriteAckFile();
}

// 7 Oct 2026: the default_equips part of ReadFromFile, on its own so the "file
// reads again" path in RefreshFromFile can use it too.
void Inventory::ReadDefaultEquips(const KeyValue &inventoryKey)
{
    const KeyValue *defaultEquipsKey = inventoryKey.GetSubkey("default_equips");
    if (defaultEquipsKey)
    {
        m_defaultEquips.reserve(defaultEquipsKey->SubkeyCount());

        for (const KeyValue &defaultEquipKey : *defaultEquipsKey)
        {
            // 7 Oct 2026: one stock weapon can be equipped for BOTH teams (a
            // stock CZ75, R8 or MP5-SD), and WriteToFile then writes two
            // blocks under the same item number. The parser folds blocks with
            // the same name into one, so that block came back holding two
            // class_id lines and two slot_id lines, and reading only the first
            // of each dropped the weapon from the second team on every
            // restart. When a block holds more than one pair, each pair is
            // now its own row. A block with one pair -- every other case --
            // takes the old path below, unchanged.
            std::vector<uint32_t> classIds;
            std::vector<uint32_t> slotIds;
            for (const KeyValue &field : defaultEquipKey)
            {
                if (field.Name() == "class_id")
                {
                    classIds.push_back(FromString<uint32_t>(field.String()));
                }
                else if (field.Name() == "slot_id")
                {
                    slotIds.push_back(FromString<uint32_t>(field.String()));
                }
            }

            if (classIds.size() > 1 && classIds.size() == slotIds.size())
            {
                for (size_t row = 0; row < classIds.size(); row++)
                {
                    CSOEconDefaultEquippedDefinitionInstanceClient &defaultEquip = m_defaultEquips.emplace_back();
                    defaultEquip.set_account_id(AccountId());
                    defaultEquip.set_item_definition(FromString<uint32_t>(defaultEquipKey.Name()));
                    defaultEquip.set_class_id(classIds[row]);
                    defaultEquip.set_slot_id(slotIds[row]);
                }
                continue;
            }

            CSOEconDefaultEquippedDefinitionInstanceClient &defaultEquip = m_defaultEquips.emplace_back();
            defaultEquip.set_account_id(AccountId());
            defaultEquip.set_item_definition(FromString<uint32_t>(defaultEquipKey.Name()));
            defaultEquip.set_class_id(defaultEquipKey.GetNumber<uint32_t>("class_id"));
            defaultEquip.set_slot_id(defaultEquipKey.GetNumber<uint32_t>("slot_id"));
        }

        // Same slot swap as MigrateRifleSwapEquippedState, for base items: an
        // explicit "M4A1-S equipped in CT rifle1" row is now redundant (def 60
        // is that slot's generated default, and the client's
        // CleanupDuplicateBaseItems drops the same row), while a "M4A4 in CT
        // rifle1" row has to move to rifle5.
        bool ctRifle5Taken = false;
        for (const CSOEconDefaultEquippedDefinitionInstanceClient &defaultEquip : m_defaultEquips)
        {
            if (defaultEquip.class_id() == LoadoutClassCounterTerrorist
                && defaultEquip.slot_id() == LoadoutSlotRifle5)
            {
                ctRifle5Taken = true;
                break;
            }
        }

        for (auto it = m_defaultEquips.begin(); it != m_defaultEquips.end();)
        {
            if (it->class_id() != LoadoutClassCounterTerrorist || it->slot_id() != LoadoutSlotRifle1)
            {
                it++;
                continue;
            }

            if (it->item_definition() == DefIndexM4A1Silencer)
            {
                Platform::Print("Inventory: dropping redundant M4A1-S default equip row, def 60 is the CT rifle1 default now\n");
                it = m_defaultEquips.erase(it);
                continue;
            }

            if (it->item_definition() == DefIndexM4A4)
            {
                if (ctRifle5Taken)
                {
                    // something is already equipped in the M4A4's new home;
                    // the pre-swap row would fight it for the slot
                    Platform::Print("Inventory: dropping pre-swap M4A4 default equip row, CT rifle5 is already taken\n");
                    it = m_defaultEquips.erase(it);
                    continue;
                }

                Platform::Print("Inventory: moving M4A4 default equip row from CT rifle1 to rifle5 (SCAR-20/M4A4 slot swap)\n");
                it->set_slot_id(LoadoutSlotRifle5);
                ctRifle5Taken = true;
            }

            it++;
        }
    }

    WriteAckFile();
    PublishAcquired();
}

// C3: signature of a physical item, used to recognise an item the launcher
// RE-KEYED (same item, new file key) instead of adopting it as a second copy.
// Ids are excluded by construction; so is the kill-eater VALUE, because the
// launcher's copy of the counter lags ours while the player is getting kills,
// and so are the casket-reference attributes, which are id translations.
std::string Inventory::ItemFingerprint(const CSOEconItem &item) const
{
    std::string result = std::to_string(item.def_index());
    result += '|';
    result += std::to_string(item.quality());
    result += '|';
    result += std::to_string(item.rarity());
    result += '|';
    result += item.custom_name();

    // ordered: attribute order in the message is not guaranteed to match
    std::map<uint32_t, std::string> attributes;
    for (const CSOEconItemAttribute &attribute : item.attribute())
    {
        switch (attribute.def_index())
        {
        case ItemSchema::AttributeKillEater:
            attributes[attribute.def_index()] = "*"; // presence only
            break;

        case ItemSchema::AttributeCasketItemIdLow:
        case ItemSchema::AttributeCasketItemIdHigh:
            break; // id translation, not identity

        default:
            if (attribute.def_index() >= StickerPlacement::AttributeSlot0
                && attribute.def_index() < StickerPlacement::AttributeSlot0 + StickerPlacement::Slots)
            {
                break; // a sticker's placement: ours to set, the launcher's file may lack it
            }
            attributes[attribute.def_index()] = m_itemSchema.AttributeString(&attribute);
            break;
        }
    }

    for (const auto &pair : attributes)
    {
        result += '|';
        result += std::to_string(pair.first);
        result += '=';
        result += pair.second;
    }

    return result;
}

bool Inventory::RefreshFromFile(std::vector<CMsgSOSingleObject> &creates,
    std::vector<CMsgSOSingleObject> &destroys)
{
    const int64_t timestamp = FileTimestamp();
    // 7 Oct 2026: a file that could not be read at start (see ReadFromFile)
    // is tried again on the next 20 ticks even though it has not changed --
    // it may only have been in the middle of being written -- and after that
    // whenever it does change.
    const bool retryUnreadable = m_fileUnreadable && m_unreadableRetries < 20;
    if (timestamp == 0 || (timestamp == m_fileTimestamp && !retryUnreadable))
    {
        return false; // unchanged, or our own last write
    }
    if (retryUnreadable)
    {
        m_unreadableRetries++;
    }

    KeyValue inventoryKey{ "inventory" };
    if (!inventoryKey.ParseFromFile(InventoryFilePath))
    {
        // keep the old timestamp so a partially written file is retried
        return false;
    }

    m_fileTimestamp = timestamp;

    // 7 Oct 2026: the first good read after an unreadable start. From here
    // on the file may be written again. The items are taken in below like any
    // the launcher adds mid-session, except that they keep the slots the
    // file gives them, and the default equips are read as they would have
    // been at start.
    const bool recovering = m_fileUnreadable;
    if (recovering)
    {
        m_fileUnreadable = false;
        Platform::Print("Inventory: %s reads again, taking its items in now\n", InventoryFilePath);
        if (m_defaultEquips.empty())
        {
            ReadDefaultEquips(inventoryKey);
        }
    }

    // C9: exact self-write recognition — a copy/restore of our own file can
    // carry a fresh mtime but still is not a launcher write
    const KeyValue *metaKey = inventoryKey.GetSubkey("cs_meta");
    if (metaKey && metaKey->GetString("writer") == "gc"
        && m_lastWrittenNonce
        && metaKey->GetNumber<uint32_t>("nonce") == m_lastWrittenNonce)
    {
        return false;
    }

    // The launcher rewrites the file with a fresh voucher after every save
    // the host answers (a mint, a trade, an admin grant), and that can be the
    // only thing that changed -- so it is read before the items block, whose
    // absence returns early below.
    ReadVoucher(inventoryKey);
    // The custom operation's block likewise: the launcher rewrites it when
    // the host's star count changes, with nothing else in the file changed.
    // A change reaches the client through TakeOperationChange.
    ReadOperation(inventoryKey);
    SettleOperation();

    const KeyValue *itemsKey = inventoryKey.GetSubkey("items");
    if (!itemsKey)
    {
        return false;
    }

    // Pass 1: the full set of keys the file carries. It has to be complete
    // before any adoption decision, because "this key is gone from the file"
    // is what tells a re-key apart from a genuinely new item below.
    std::unordered_set<uint64_t> fileItemIds;
    fileItemIds.reserve(itemsKey->SubkeyCount());
    for (const KeyValue &itemKey : *itemsKey)
    {
        const uint32_t highItemId = FromString<uint32_t>(itemKey.Name());
        if (!highItemId)
        {
            continue;
        }
        const uint64_t itemId = ComposeItemId(AccountId(), highItemId);
        if ((itemId & ItemIdDefaultItemMask) == ItemIdDefaultItemMask)
        {
            continue;
        }
        fileItemIds.insert(itemId);
    }

    // C3: items we hold that the file no longer lists, indexed by signature.
    // A launcher-side re-key shows up as exactly this - an old key vanishes and
    // an unknown key with the identical item behind it appears - and adopting
    // the new key as a second item is the duplication engine. Only items that
    // CAME FROM the file are candidates: an unbox the launcher has not imported
    // yet is also "missing from the file", and stealing its identity for an
    // unrelated new entry would make the player lose it.
    std::unordered_multimap<std::string, uint64_t> orphansByFingerprint;
    // M24: the same orphans by the host's uid. Identity beats fingerprint:
    // two knives with the same finish, seed and float are still two knives,
    // and the uid says which one the launcher means.
    std::unordered_map<std::string, uint64_t> orphansByUid;
    for (const auto &pair : m_items)
    {
        if (fileItemIds.find(pair.first) != fileItemIds.end())
        {
            continue; // still listed under its own key
        }
        if (m_fileSourcedItemIds.find(pair.first) == m_fileSourcedItemIds.end()
            && m_hostMintedItemIds.find(pair.first) == m_hostMintedItemIds.end())
        {
            // Minted in-game and unknown to the launcher: not its to re-key.
            //
            // A HOST-minted item is the exception, and it is why this condition
            // grew a second half. The rule was written when an unbox happened in
            // this process and the launcher found out afterwards, by importing
            // the file -- so an item we had minted but it had not yet seen was
            // "missing from the file" for an innocent reason, and letting an
            // unrelated new entry claim its fingerprint would have lost it.
            //
            // Host minting inverts that. The launcher is told about the item by
            // the mint bridge's own answer, before this process even creates it,
            // so by the time it writes a file the item is already in its state --
            // under ITS local id, because the launcher cannot know the id we
            // allocated here. That entry is a re-key, and excluding it produced
            // the duplicate every player saw after an unbox.
            continue;
        }
        if (m_itemSchema.IsCaseKey(pair.second.def_index()))
        {
            continue; // keys have their own removal branch below
        }
        orphansByFingerprint.emplace(ItemFingerprint(pair.second), pair.first);
        const auto uid = m_clientUidByItemId.find(pair.first);
        if (uid != m_clientUidByItemId.end())
        {
            orphansByUid.emplace(uid->second, pair.first);
        }
    }

    int adopted = 0;
    int rekeyed = 0;
    for (const KeyValue &itemKey : *itemsKey)
    {
        const uint32_t highItemId = FromString<uint32_t>(itemKey.Name());
        if (!highItemId)
        {
            continue;
        }
        const uint64_t itemId = ComposeItemId(AccountId(), highItemId);
        if ((itemId & ItemIdDefaultItemMask) == ItemIdDefaultItemMask)
        {
            continue;
        }
        if (m_items.find(itemId) != m_items.end())
        {
            // Known item: launcher updates are not adopted mid-session -- except
            // an acquisition time we never had (the launcher's first write with
            // the line, 20 Oct 2026), which changes no item, only the sort.
            if (m_acquiredByItemId.find(itemId) == m_acquiredByItemId.end())
            {
                RememberAcquired(itemId, itemKey.GetNumber<int64_t>("acquired", 0));
            }
            continue;
        }
        if (m_destroyedItemIds.find(itemId) != m_destroyedItemIds.end())
        {
            // Case keys are EXEMPT from the tombstone: the client consumes any
            // compatible key when opening a case (not necessarily the one the
            // launcher paired with that case), so the launcher legitimately
            // re-lists a consumed key id while its case still exists. Honouring
            // the tombstone here starved the remaining cases of keys until the
            // next game restart. Keys are wholly launcher-managed and free, so
            // re-adopting one is always safe; the key-removal branch below
            // still deletes it the moment the launcher stops writing it.
            if (!m_itemSchema.IsCaseKey(itemKey.GetNumber<uint32_t>("def_index")))
            {
                continue; // consumed this session (trade-up, unbox); stale in the file
            }
            m_destroyedItemIds.erase(itemId);
        }

        // Read the entry into a scratch item first: until its signature is
        // known we cannot tell a new item from a re-keyed one.
        CSOEconItem parsedItem;
        parsedItem.set_id(itemId);
        parsedItem.set_account_id(AccountId());
        ReadItem(itemKey, parsedItem);
        PlacementSet parsedPlacements;
        ReadPlacements(itemKey, parsedItem, parsedPlacements);

        // same storage-unit id normalization as ReadFromFile
        if (CasketIdFromItem(parsedItem) != 0)
        {
            SetItemAttributeUint32(parsedItem, ItemSchema::AttributeCasketItemIdLow, AccountId());
        }

        // keep the id allocator ahead of adopted ids, but never let it enter
        // the launcher's reserved ranges (local-id band 5e8+, injected case
        // keys 1e9+)
        if (highItemId < GcItemIdCeiling && highItemId > m_lastHighItemId)
        {
            m_lastHighItemId = highItemId;
        }

        // C3: is this the same physical item under a new key? If so, MOVE the
        // one we already hold instead of creating a second one. The held copy
        // wins on content - it carries this session's kills and equip state,
        // which the launcher's copy cannot know.
        //
        // M24: by uid first. An entry the launcher wrote for an item we hold
        // carries the same cs_uid we were given (by the mint answer, or by an
        // earlier file), and that match is exact. The fingerprint is only
        // consulted for an entry with no uid -- a file from an older launcher.
        const std::string_view parsedUid = itemKey.GetString("cs_uid");
        uint64_t previousItemId = 0;
        bool rekeyByUid = false;
        if (parsedUid.size() == 32)
        {
            const auto byUid = orphansByUid.find(std::string{ parsedUid });
            if (byUid != orphansByUid.end())
            {
                previousItemId = byUid->second;
                orphansByUid.erase(byUid);
                rekeyByUid = true;
                // keep the fingerprint index honest for the entries after this one
                for (auto it = orphansByFingerprint.begin(); it != orphansByFingerprint.end(); ++it)
                {
                    if (it->second == previousItemId)
                    {
                        orphansByFingerprint.erase(it);
                        break;
                    }
                }
            }
        }
        if (!rekeyByUid && parsedUid.empty())
        {
            const auto orphan = orphansByFingerprint.empty()
                ? orphansByFingerprint.end()
                : orphansByFingerprint.find(ItemFingerprint(parsedItem));
            if (orphan != orphansByFingerprint.end())
            {
                previousItemId = orphan->second;
                orphansByFingerprint.erase(orphan);
                const auto uidOfOrphan = m_clientUidByItemId.find(previousItemId);
                if (uidOfOrphan != m_clientUidByItemId.end())
                {
                    orphansByUid.erase(uidOfOrphan->second);
                }
            }
        }
        if (previousItemId != 0)
        {

            auto previous = m_items.find(previousItemId);
            if (previous != m_items.end())
            {
                CSOEconItem moved = previous->second;
                const bool visible = (CasketIdFromItem(moved) == 0);
                m_items.erase(previous);
                m_fileSourcedItemIds.erase(previousItemId);
                // The re-key is the moment a host-minted item becomes an
                // ordinary launcher-keyed one: it now lives under the key the
                // launcher wrote, so it needs no special candidacy after this
                // and the set must not grow for the life of the session.
                m_hostMintedItemIds.erase(previousItemId);

                moved.set_id(itemId);
                m_items[itemId] = std::move(moved);
                m_seenItemIds.insert(itemId);
                m_fileSourcedItemIds.insert(itemId);
                // its placements go with it (the held ones: this session's)
                {
                    const auto placements = m_placements.find(previousItemId);
                    if (placements != m_placements.end())
                    {
                        const PlacementSet kept = placements->second;
                        m_placements.erase(placements);
                        m_placements[itemId] = kept;
                    }
                    ClientStickers::MovePlacements(previousItemId, itemId);
                }

                // 7 Oct 2026: when the item that moved is a STORAGE UNIT, the
                // items inside it still named the old id. Counting and
                // listing its contents then found nothing under the new id:
                // the unit looked empty, and the "still holds items" guard in
                // RemoveItem would have let it be deleted with everything in
                // it stranded. The items inside follow the unit to its new id.
                if (m_items[itemId].def_index() == CasketItemDefIndex)
                {
                    int followed = 0;
                    for (auto &storedPair : m_items)
                    {
                        if (CasketIdFromItem(storedPair.second) == previousItemId)
                        {
                            SetItemAttributeUint32(storedPair.second, ItemSchema::AttributeCasketItemIdLow,
                                static_cast<uint32_t>(itemId));
                            SetItemAttributeUint32(storedPair.second, ItemSchema::AttributeCasketItemIdHigh,
                                static_cast<uint32_t>(itemId >> 32));
                            followed++;
                        }
                    }
                    if (followed)
                    {
                        Platform::Print("Inventory refresh: storage unit %llu is now %llu, %d stored item(s) follow it\n",
                            previousItemId, itemId, followed);
                    }
                }

                if (visible)
                {
                    CMsgSOSingleObject &destroy = destroys.emplace_back();
                    CSOEconItem destroyed;
                    destroyed.set_id(previousItemId);
                    ToSingleObject(destroy, destroyed);

                    CMsgSOSingleObject &create = creates.emplace_back();
                    ToSingleObject(create, m_items[itemId]);
                }

                // Remember where it went. The client may still be holding the
                // old id on a panel it drew before this refresh landed.
                m_rekeyedItemIds[previousItemId] = itemId;
                // M24: the identity moves with the item.
                const auto movedUid = m_clientUidByItemId.find(previousItemId);
                if (movedUid != m_clientUidByItemId.end())
                {
                    // Copy, erase, then insert: the insert may rehash, and a
                    // rehash invalidates the iterator the copy would be read
                    // through.
                    const std::string uidToMove = movedUid->second;
                    m_clientUidByItemId.erase(movedUid);
                    m_clientUidByItemId[itemId] = uidToMove;
                }
                if (!parsedUid.empty())
                {
                    RememberClientUid(itemId, parsedUid);
                }
                // ... and so does its acquisition time (the entry's, else ours).
                {
                    const int64_t parsedAcquired = itemKey.GetNumber<int64_t>("acquired", 0);
                    const auto movedAcquired = m_acquiredByItemId.find(previousItemId);
                    const int64_t keptAcquired = movedAcquired != m_acquiredByItemId.end() ? movedAcquired->second : 0;
                    m_acquiredByItemId.erase(previousItemId);
                    RememberAcquired(itemId, parsedAcquired > 0 ? parsedAcquired : keptAcquired);
                }

                rekeyed++;
                continue;
            }
        }

        CSOEconItem &item = m_items[itemId];
        item = std::move(parsedItem);
        m_seenItemIds.insert(itemId);
        m_fileSourcedItemIds.insert(itemId);
        AdoptPlacements(itemId, parsedPlacements);
        RememberClientUid(itemId, parsedUid);  // M24
        RememberAcquired(itemId, itemKey.GetNumber<int64_t>("acquired", 0));

        // An item the launcher added while the game is running - an admin
        // spawn, a purchase, a trade - is a new acquisition exactly like an
        // unbox, so it takes a slot from the same reserved top block instead
        // of the one the launcher wrote. Without this the launcher's slot
        // (always the top of ITS range) pinned every spawn above everything,
        // in an order that never changed again, because a running GC does not
        // adopt slot updates for items it already holds. At the next boot the
        // launcher's own newest-first numbering takes over.
        //
        // Case keys keep the launcher's slot: they are placed next to the case
        // they open. Casket-stored items are not in the grid at all.
        if (!recovering && !m_itemSchema.IsCaseKey(item.def_index()) && CasketIdFromItem(item) == 0)
        {
            item.set_inventory(TakeTopSlot());
        }

        // casket-stored items are not part of the base inventory; the client
        // streams them on demand via CasketItemLoadContents
        if (CasketIdFromItem(item) == 0)
        {
            CMsgSOSingleObject &create = creates.emplace_back();
            ToSingleObject(create, item);
        }

        adopted++;
    }

    // Case keys are fully launcher-managed (injected per owned case type), so
    // unlike normal items they may also be REMOVED here: when the last case of
    // a type is used up the launcher stops writing its key, and it must vanish
    // from the in-game inventory too.
    int removed = 0;
    for (auto iterator = m_items.begin(); iterator != m_items.end();)
    {
        if (!m_itemSchema.IsCaseKey(iterator->second.def_index()) ||
            fileItemIds.find(iterator->first) != fileItemIds.end())
        {
            ++iterator;
            continue;
        }
        CMsgSOSingleObject &destroy = destroys.emplace_back();
        CSOEconItem destroyed;
        destroyed.set_id(iterator->first);
        ToSingleObject(destroy, destroyed);
        m_fileSourcedItemIds.erase(iterator->first);
        m_hostMintedItemIds.erase(iterator->first);
        iterator = m_items.erase(iterator);
        removed++;
    }

    if (adopted || removed || rekeyed)
    {
        Platform::Print("Inventory refresh: adopted %d new item(s), re-keyed %d, removed %d stale key(s)\n",
            adopted, rekeyed, removed);
        // publish the updated held-item set so the launcher's "game has seen
        // this item" tracking includes mid-session adoptions immediately
        WriteAckFile();
    }
    // The launcher's rewrite may carry acquisition times for items that had
    // none (an older file), so the client's sort sees the new table either way.
    PublishAcquired();

    return !creates.empty() || !destroys.empty();
}

// The rarity and quality a painted item MUST have, whichever way it arrived.
//
// This used to run only on items read out of inventory.txt, and that asymmetry
// was a real bug with a confusing shape. A weapon skin unboxed in game came
// straight from its loot list, which for an ordinary skin leaves quality at
// Normal (0) -- the VANILLA stock quality. The client will not put a stock item
// into a storage unit and will not offer it to a trade-up contract, because a
// stock item is not a real econ item; it is the default skin on a gun.
//
// StatTrak and souvenir unboxes were unaffected (their loot lists set Strange
// and the souvenir pass sets Tournament), and so was everything older, because
// everything older had been through the launcher's file and picked up this
// fixup on the way back in. What was left looked exactly like "new items cannot
// be stored or traded up" -- the "New!" tag was a coincidence of timing, not a
// cause: an item only lost the tag once it had round-tripped through the file,
// which is the same moment its quality got healed.
void Inventory::NormalizePaintedItem(CSOEconItem &item) const
{
    bool hasPaintKit = false;
    uint32_t paintKitDefIndex = 0;
    bool hasKillEater = false;
    bool hasTournamentEventId = false;
    uint32_t stickerKitDefIndex = 0;

    for (const CSOEconItemAttribute &attribute : item.attribute())
    {
        switch (attribute.def_index())
        {
        case ItemSchema::AttributeTexturePrefab:
            hasPaintKit = true;
            paintKitDefIndex = m_itemSchema.AttributeUint32(&attribute);
            break;

        case ItemSchema::AttributeStickerId0:
            stickerKitDefIndex = m_itemSchema.AttributeUint32(&attribute);
            break;

        case ItemSchema::AttributeKillEater:
            hasKillEater = true;
            break;

        case ItemSchema::AttributeTournamentEventId:
            hasTournamentEventId = true;
            break;
        }
    }

    // A loose sticker, graffiti or patch: ONE item (def 1209 / 1348 / 4609)
    // whose identity is the kit in attribute 113, and whose rarity is the
    // KIT's -- exactly what the loot list gave it when it was rolled (see
    // ParseLootListItem). The launcher's catalog tags every sticker Consumer
    // and its database stores rarity per definition, so a sticker that had
    // round-tripped through the launcher came back written at rarity 1 and
    // lost its grade on every reload. Healed from the schema here, the same
    // way a paint kit's rarity is healed below, so the file cannot demote it.
    if (!hasPaintKit && stickerKitDefIndex != 0
        && (item.def_index() == ItemSchema::ItemSticker || item.def_index() == ItemSchema::ItemSpray
            || item.def_index() == ItemSchema::ItemPatch))
    {
        if (const StickerKitInfo *kit = m_itemSchema.StickerKitInfoByDefIndex(stickerKitDefIndex);
            kit && kit->m_rarity)
        {
            item.set_rarity(kit->m_rarity);
        }
    }

    if (hasPaintKit)
    {
        item.set_rarity(m_itemSchema.GetPaintedRarity(item.def_index(), paintKitDefIndex, item.rarity()));

        // Souvenirs must always use the tournament (gold) quality, no matter what the
        // inventory file says. The client only excludes items from trade-up contracts
        // based on quality (recipes require unique/strange), so a souvenir stored with
        // quality unique would wrongly show up as trade-up eligible.
        if (hasTournamentEventId)
        {
            item.set_quality(ItemSchema::QualityTournament);
        }
        // A painted weapon should never be quality Normal (0) - that's the vanilla
        // stock quality. Fix it so the client treats it as a real skin.
        else if (item.quality() == ItemSchema::QualityNormal)
        {
            if (hasKillEater)
            {
                item.set_quality(ItemSchema::QualityStrange);
            }
            else
            {
                item.set_quality(ItemSchema::QualityUnique);
            }
        }
    }
    // The same heal for an item WITHOUT a paint kit: a case, a key, a
    // capsule, a music kit, a coin, a storage unit. The name of this function
    // says "painted" because that is all it used to cover, and the gap was
    // exactly the one the launcher fell through -- it wrote every container at
    // quality 0, nothing here touched a paintless item, and the client saw a
    // stock item: right-clicking a case offered Unbox and Delete and never
    // "Add to Storage Unit", because the client's storage-unit picker refuses
    // by QUALITY, not by type (see the hardening register, "the half that was
    // actually blocking it"). The launcher writes 4 now; this is the belt for
    // every other way an item reaches this process -- the mint bridge, an
    // in-game drop, an older launcher's file. Real CS:GO econ items are never
    // quality Normal, so 0 is always a hole to fill and never a value to keep.
    // The rarity is left alone: there is no paint kit to derive one from.
    //
    // EXCEPT a base item (origin ItemOriginBaseItem): a stock weapon the
    // player put a sticker or a name tag on. The client creates those at
    // quality Normal on purpose -- it IS the stock gun, wearing something --
    // and a base item at Unique would stop reading as the stock weapon it
    // stands in for. Quality 0 is that item's real value, not a hole.
    else if (item.quality() == ItemSchema::QualityNormal && item.origin() != ItemOriginBaseItem)
    {
        if (hasKillEater)
        {
            item.set_quality(ItemSchema::QualityStrange); // a StatTrak music kit
        }
        else
        {
            item.set_quality(ItemSchema::QualityUnique);
        }
    }
}

#ifdef CSGC_STICKER_TEST_ITEMS
// TEST BUILD ONLY (build-game-stickertest.bat, 13 Oct 2026). Puts free sticker
// placements on items as they load, from csgo_gc/sticker_items.txt, so the
// whole item path -- attributes 280-284 on the item, read by client_stickers,
// networked to the server -- can be tried without a host or launcher that
// stores placements. NEVER in a build players get: with it anyone could place
// stickers, and placing is admin/dev only for now. build-game.bat leaves it
// out unless asked.
//
// One line per sticker:  <item id> <slot> <across> <up> <rotate> <size>
// <item id> = the item's number in inventory.txt; size 0 = 1; # = comment.
// Read once, when the game loads the inventory: restart the game after a change.
namespace
{
struct StickerTestLine
{
    std::string itemId;
    int slot = 0;
    StickerPlacement::Value value;
};

const std::vector<StickerTestLine> &StickerTestLines()
{
    static const std::vector<StickerTestLine> lines = [] {
        std::vector<StickerTestLine> result;
        FILE *file = fopen("csgo_gc/sticker_items.txt", "r");
        if (!file)
        {
            Platform::Print("stickers: TEST BUILD - no csgo_gc/sticker_items.txt, no placements put on items\n");
            return result;
        }
        char text[256];
        while (fgets(text, sizeof(text), file))
        {
            if (char *comment = strchr(text, '#'))
            {
                *comment = '\0';
            }
            char id[32];
            StickerTestLine line;
            if (sscanf(text, "%31s %d %f %f %f %f", id, &line.slot, &line.value.across, &line.value.up,
                    &line.value.rotate, &line.value.size) == 6
                && line.slot >= 0 && line.slot < StickerPlacement::Slots)
            {
                if (line.value.size <= 0.0f)
                {
                    line.value.size = 1.0f;
                }
                line.itemId = id;
                result.push_back(line);
            }
        }
        fclose(file);
        Platform::Print("stickers: TEST BUILD - %d placement(s) in csgo_gc/sticker_items.txt\n",
            static_cast<int>(result.size()));
        return result;
    }();
    return lines;
}

// Test helper: puts stickers at set places on one item, read from a small text
// file.
void ApplyStickerTestPlacements(std::string_view itemId, CSOEconItem &item)
{
    for (const StickerTestLine &line : StickerTestLines())
    {
        if (line.itemId != itemId)
        {
            continue;
        }
        const uint32_t defIndex = StickerPlacement::AttributeSlot0 + static_cast<uint32_t>(line.slot);
        const uint32_t packed = StickerPlacement::Encode(line.value);
        CSOEconItemAttribute *attribute = nullptr;
        for (int i = 0; i < item.attribute_size(); i++)
        {
            if (item.attribute(i).def_index() == defIndex)
            {
                attribute = item.mutable_attribute(i);
            }
        }
        if (!attribute)
        {
            attribute = item.add_attribute();
            attribute->set_def_index(defIndex);
        }
        attribute->set_value_bytes(&packed, sizeof(packed));
        Platform::Print("stickers: TEST BUILD - item %s slot %d placement %u put on the item\n",
            line.itemId.c_str(), line.slot, packed);
    }
}
} // namespace
#endif

void Inventory::ReadItem(const KeyValue &itemKey, CSOEconItem &item) const
{
    // id and account_id were set by CreateItem
    item.set_inventory(itemKey.GetNumber<uint32_t>("inventory"));
    item.set_def_index(itemKey.GetNumber<uint32_t>("def_index"));
    //item.set_quantity(itemKey.GetNumber<uint32_t>("quantity"));
    item.set_quantity(1);
    item.set_level(itemKey.GetNumber<uint32_t>("level"));
    item.set_quality(itemKey.GetNumber<uint32_t>("quality"));
    item.set_flags(itemKey.GetNumber<uint32_t>("flags"));
    item.set_origin(itemKey.GetNumber<uint32_t>("origin"));

    std::string_view name = itemKey.GetString("custom_name");
    if (name.size())
    {
        item.set_custom_name(std::string{ name });
    }

    //std::string_view desc = itemKey.GetString("custom_desc");
    //if (desc.size())
    //{
    //    item.set_custom_desc(std::string{ desc });
    //}

    item.set_in_use(itemKey.GetNumber<int>("in_use"));
    //item.set_style(itemKey.GetNumber<uint32_t>("style"));
    //item.set_original_id(itemKey.GetNumber<uint64_t>("original_id"));
    item.set_rarity(itemKey.GetNumber<uint32_t>("rarity"));

    const KeyValue *attributesKey = itemKey.GetSubkey("attributes");
    if (attributesKey)
    {
        for (const KeyValue &attributeKey : *attributesKey)
        {
            CSOEconItemAttribute *attribute = item.add_attribute();

            uint32_t defIndex = FromString<uint32_t>(attributeKey.Name());
            attribute->set_def_index(defIndex);
            m_itemSchema.SetAttributeString(attribute, attributeKey.String());
        }
    }

#ifdef CSGC_STICKER_TEST_ITEMS
    ApplyStickerTestPlacements(itemKey.Name(), item);
#endif

    // CS2 ports as ordinary items (6 Nov 2026, PASS_LINK_SPEC.md section 5):
    // a port is stored as the stock gun + its CS2 kit (def 7 + 1449, AK-47 |
    // AUTOEXEC), but its finish only fits CS2's mesh, item 9000 + N. The game
    // is handed that item; only the def changes -- paint, wear, seed, StatTrak
    // and every sticker attribute and placement stay as stored -- and
    // WriteItem gives the file the stock def back. Without this a launcher
    // grant or a host mint drew on the stock AK, black or scrambled.
    {
        uint32_t paintKit = 0;
        for (const CSOEconItemAttribute &attribute : item.attribute())
        {
            if (attribute.def_index() == ItemSchema::AttributeTexturePrefab)
            {
                paintKit = m_itemSchema.AttributeUint32(&attribute);
                break;
            }
        }
        const uint32_t presented = m_itemSchema.Cs2MeshDefIndex(item.def_index(), paintKit);
        if (presented != item.def_index())
        {
            item.set_def_index(presented);
        }
    }

    // The stored rarity/quality can be wrong (bulk-generated inventories often hardcode
    // a single rarity and quality 0 for every item). For painted items the paint kit
    // determines the authoritative rarity, and weapon skins must use a proper quality
    // (Unique, or Strange/Tournament for StatTrak/Souvenir). The client uses both to
    // decide trade-up eligibility, so wrong values hide the "Add to Trade Up Contract"
    // option entirely.
    NormalizePaintedItem(item);

    const KeyValue *equippedStateKey = itemKey.GetSubkey("equipped_state");
    if (equippedStateKey)
    {
        for (const KeyValue &equippedKey : *equippedStateKey)
        {
            CSOEconItemEquipped *equipped = item.add_equipped_state();
            equipped->set_new_class(FromString<uint32_t>(equippedKey.Name()));
            equipped->set_new_slot(FromString<uint32_t>(equippedKey.String()));
        }
    }

    // Both file readers (ReadFromFile at boot and RefreshFromFile when the
    // launcher rewrites inventory.txt) come through here, so the pre-swap
    // rifle1 row cannot creep back in later in the session.
    MigrateRifleSwapEquippedState(item);
}

// The cs_voucher root block: { "v" "<base64 of the voucher text>" }. Base64
// because neither KeyValues writer escapes anything and the voucher text has
// tabs and newlines in it. A block that cannot be decoded counts as no
// voucher -- the server's voucher_mode decides what that means, not this side.
void Inventory::ReadVoucher(const KeyValue &inventoryKey)
{
    std::string text;
    if (const KeyValue *voucherKey = inventoryKey.GetSubkey("cs_voucher"))
    {
        const std::string encoded{ voucherKey->GetString("v") };
        if (!encoded.empty() && !Voucher::Base64Decode(encoded, text))
        {
            Platform::Print("Inventory: cs_voucher block could not be decoded, ignoring it\n");
            text.clear();
        }
    }
    if (text != m_voucher)
    {
        // The entry block: everything after the header's "count" line and
        // before the signature. Same block, different dates = a refresh.
        auto entriesOf = [](const std::string &voucher) -> std::string {
            const size_t count = voucher.find("\ncount\t");
            const size_t sig = voucher.rfind("\nsig\t");
            if (count == std::string::npos || sig == std::string::npos || sig < count)
            {
                return voucher;
            }
            const size_t entries = voucher.find('\n', count + 1);
            return entries == std::string::npos ? voucher : voucher.substr(entries, sig - entries);
        };
        m_voucherEntriesChanged = m_voucherEntriesChanged || entriesOf(text) != entriesOf(m_voucher);
        Platform::Print("Inventory: %s voucher (%zu bytes) from inventory.txt%s\n",
            m_voucher.empty() ? "read" : "read a changed", text.size(),
            m_voucherEntriesChanged ? "" : " (refresh only, same items)");
        m_voucher = std::move(text);
        m_voucherChanged = true;
    }
}

void Inventory::WriteToFile() const
{
    // 7 Oct 2026: never save over a file that was there but could not be
    // read (see ReadFromFile). What this process holds is not that file's
    // inventory, and writing it would make the loss permanent.
    if (m_fileUnreadable)
    {
        if (!m_unreadableWriteLogged)
        {
            m_unreadableWriteLogged = true;
            Platform::Print("Inventory::WriteToFile: NOT writing %s - it could not be read at start and "
                            "has not read since\n", InventoryFilePath);
        }
        return;
    }

    KeyValue inventoryKey{ "inventory" };

    {
        KeyValue &itemsKey = inventoryKey.AddSubkey("items");

        // Written in slot order for the same reason the cache subscription is:
        // whoever reads this file back (us at boot, the launcher on import)
        // inherits the order, and the client lays the grid out in arrival order.
        std::vector<const CSOEconItem *> ordered;
        ordered.reserve(m_items.size());
        for (const auto &pair : m_items)
        {
            ordered.push_back(&pair.second);
        }
        std::sort(ordered.begin(), ordered.end(),
            [](const CSOEconItem *left, const CSOEconItem *right)
            {
                const uint32_t leftSlot = left->inventory() & ~InventoryUnacknowledgedMask;
                const uint32_t rightSlot = right->inventory() & ~InventoryUnacknowledgedMask;
                if (leftSlot != rightSlot)
                {
                    return leftSlot < rightSlot;
                }
                return left->id() < right->id();
            });

        for (const CSOEconItem *item : ordered)
        {
#ifdef CSGC_CS2_TEST_ITEMS
            if (m_cs2TestItems.count(item->id()))
            {
                continue; // a session-only CS2 port test item: not the launcher's
            }
#endif
            KeyValue &itemKey = itemsKey.AddSubkey(std::to_string(HighItemId(item->id())));
            WriteItem(itemKey, *item);
        }
    }

    {
        KeyValue &defaultEquipsKey = inventoryKey.AddSubkey("default_equips");

        for (const CSOEconDefaultEquippedDefinitionInstanceClient &defaultEquip : m_defaultEquips)
        {
            KeyValue &defaultEquipKey = defaultEquipsKey.AddSubkey(std::to_string(defaultEquip.item_definition()));
            defaultEquipKey.AddNumber("class_id", defaultEquip.class_id());
            defaultEquipKey.AddNumber("slot_id", defaultEquip.slot_id());
        }
    }

    // C9: writer stamp — both writers tag their files so each side recognises
    // its own writes exactly instead of guessing from mtimes. Old readers
    // ignore the unknown root block.
    {
        if (!m_lastWrittenNonce)
        {
            m_lastWrittenNonce = std::random_device{}() | 1;
        }
        else
        {
            m_lastWrittenNonce++;
        }
        KeyValue &metaKey = inventoryKey.AddSubkey("cs_meta");
        metaKey.AddString("writer", "gc");
        metaKey.AddNumber("nonce", m_lastWrittenNonce);
        // M19: how many entries the items block carries. The launcher refuses
        // a file whose entries do not add up to this -- an incomplete read is
        // then a retry, not a smaller inventory it deletes the rest of.
        size_t itemCount = m_items.size();
#ifdef CSGC_CS2_TEST_ITEMS
        // TEST BUILD: the session-only test items (cs2_test_items.txt, the
        // operation's test redeems) are left out of the items block above,
        // so out of its count too, or the launcher refuses every write.
        for (const uint64_t testItemId : m_cs2TestItems)
        {
            if (m_items.count(testItemId))
            {
                itemCount--;
            }
        }
#endif
        metaKey.AddNumber("item_count", static_cast<uint32_t>(itemCount));
        // 21 Oct 2026: what this GC keeps that an older one drops. The
        // launcher trusts a write's sticker placements and added-slot
        // stickers (the sixth slot and up) only from a GC that says so here:
        // one from before them reads the file without either and writes it
        // back without them, and that write used to wipe crafts.
        metaKey.AddString("features", "placements slots10");
    }

    // The voucher travels with the file: a rewrite of ours must not strip the
    // launcher's signature, or the next cold read would start unsigned.
    if (!m_voucher.empty())
    {
        KeyValue &voucherKey = inventoryKey.AddSubkey("cs_voucher");
        voucherKey.AddString("v", Voucher::Base64Encode(m_voucher));
    }

    // So does the launcher's operation block (as inventory.txt had it, never
    // the test file's), so a rewrite of ours does not switch the operation
    // off at the next cold read. The launcher must not take it back from a
    // write of ours -- the host holds the stars -- it writes its own.
    // The pass link (6 Nov 2026): the host's block keeps its lap, claimed
    // tiers, case defs and "host" too, or our rewrite would hand the next
    // read a block that lets operation_test.txt and the old packing back in.
    if (m_operationFromFile.On() || m_operationFromFile.host)
    {
        KeyValue &operationKey = inventoryKey.AddSubkey("cs_operation");
        operationKey.AddNumber("season", m_operationFromFile.season);
        operationKey.AddNumber("balance", m_operationFromFile.balance);
        operationKey.AddNumber("earned", m_operationFromFile.earned);
        operationKey.AddNumber("premium", m_operationFromFile.premium ? 1u : 0u);
        if (m_operationFromFile.host)
        {
            operationKey.AddNumber("lap", m_operationFromFile.lap);
            operationKey.AddNumber("claimed", m_operationFromFile.claimed);
            std::string cases;
            for (int i = 0; i < 6; i++)
            {
                if (i)
                {
                    cases += ' ';
                }
                cases += std::to_string(m_operationFromFile.cases[i]);
            }
            operationKey.AddString("cases", cases);
            operationKey.AddNumber("host", 1u);
        }
    }

    if (!inventoryKey.WriteToFile(InventoryFilePath))
    {
        // failed write: keep the old timestamp so RefreshFromFile and the
        // launcher's mtime tracking stay honest, and retry on the next mutation (B4)
        Platform::Print("Inventory::WriteToFile: FAILED to write %s, keeping old timestamp\n", InventoryFilePath);
        return;
    }

    // our own write must not look like a launcher write to RefreshFromFile
    m_fileTimestamp = FileTimestamp();

    WriteAckFile();
    // Every mutation ends here, so this is where the client's sort learns
    // the table (an item made in game was stamped a moment ago).
    PublishAcquired();
}

void Inventory::RememberAcquired(uint64_t itemId, int64_t when)
{
    // A time before the project existed or after 2100 is a corrupt value,
    // not a date; it is left unknown rather than carried.
    if (when <= 1500000000LL || when >= 4102444800LL)
    {
        return;
    }
    m_acquiredByItemId[itemId] = when;
}

// Hands the client's sort hook the current table (every path that changes the
// items ends in WriteToFile, which calls this).
void Inventory::PublishAcquired() const
{
    std::unordered_map<uint64_t, int64_t> table;
    table.reserve(m_items.size());
    for (const auto &pair : m_items)
    {
        const auto acquired = m_acquiredByItemId.find(pair.first);
        if (acquired != m_acquiredByItemId.end())
        {
            table.emplace(pair.first, acquired->second);
        }
    }
    ClientInventoryOrder::Publish(table);
}

void Inventory::RememberClientUid(uint64_t itemId, std::string_view uid)
{
    // 32 hex characters or nothing: the launcher generates them, the database
    // indexes them, and anything else here is a corrupt file entry we would
    // rather not carry than write back.
    if (uid.size() != 32)
    {
        return;
    }
    for (char c : uid)
    {
        const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        if (!hex)
        {
            return;
        }
    }
    m_clientUidByItemId[itemId] = std::string{ uid };
}

void Inventory::WriteItem(KeyValue &itemKey, const CSOEconItem &item) const
{
    // M24: the host's identity for this item, first, so a reader that only
    // wants the binding can stop early. Absent for an item nobody has bound
    // yet (a stock-weapon clone the game created itself).
    const auto uid = m_clientUidByItemId.find(item.id());
    if (uid != m_clientUidByItemId.end())
    {
        itemKey.AddString("cs_uid", uid->second);
    }
    // When the player got it (20 Oct 2026); carried for the launcher and for
    // the client's sort, see m_acquiredByItemId.
    const auto acquired = m_acquiredByItemId.find(item.id());
    if (acquired != m_acquiredByItemId.end() && acquired->second > 0)
    {
        itemKey.AddNumber("acquired", acquired->second);
    }
    itemKey.AddNumber("inventory", item.inventory());
    // CS2 ports (6 Nov 2026): the stock def, as the launcher and the host
    // store it; ReadItem hands the game the CS2-mesh item again.
    itemKey.AddNumber("def_index", m_itemSchema.StockDefIndex(item.def_index()));
    //itemKey.AddNumber("quantity", item.quantity());
    itemKey.AddNumber("level", item.level());
    itemKey.AddNumber("quality", item.quality());
    itemKey.AddNumber("flags", item.flags());
    itemKey.AddNumber("origin", item.origin());

    itemKey.AddString("custom_name", item.custom_name());
    //itemKey.AddString("custom_desc", item.custom_desc());

    itemKey.AddNumber("in_use", item.in_use());
    //itemKey.AddNumber("style", item.style());
    //itemKey.AddNumber("original_id", item.original_id());
    itemKey.AddNumber("rarity", item.rarity());

    KeyValue &attributesKey = itemKey.AddSubkey("attributes");
    for (const CSOEconItemAttribute &attribute : item.attribute())
    {
        std::string name = std::to_string(attribute.def_index());
        std::string value = m_itemSchema.AttributeString(&attribute);
        attributesKey.AddString(name, value);
    }

    KeyValue &equippedStateKey = itemKey.AddSubkey("equipped_state");
    for (const CSOEconItemEquipped &equip : item.equipped_state())
    {
        equippedStateKey.AddNumber(std::to_string(equip.new_class()), equip.new_slot());
    }

    WritePlacements(itemKey, item.id());
}
