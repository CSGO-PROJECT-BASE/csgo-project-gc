// The player's item list: add, equip, remove, "new" tags, StatTrak counts.
// Every item number comes from AllocateItem here.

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

Inventory::Inventory(uint64_t steamId)
    : m_steamId{ steamId }
{
    // Seed the id allocator so no id is EVER handed out twice, even after the
    // launcher clears the inventory (which empties the file and used to reset
    // the allocator to 1 - re-dealing the ids of items the player owned
    // before, whose cached panels the client then showed on the new items).
    //
    // Two floors, take the higher:
    // - the persisted high-water mark of everything this GC ever allocated
    // - a clock floor (seconds since 2020) covering ids allocated before the
    //   seq file existed; it stays below the launcher band until ~2035 and is
    //   ignored outright if the clock is broken enough to cross it
    if (FILE *seqFile = fopen(InventorySeqFilePath, "r"))
    {
        unsigned long persisted = 0;
        if (fscanf(seqFile, "%lu", &persisted) == 1 && persisted < GcItemIdCeiling)
        {
            m_lastHighItemId = static_cast<uint32_t>(persisted);
            m_persistedHighItemId = m_lastHighItemId;
        }
        fclose(seqFile);
    }
    // Floor: our own band, plus a slow clock component so ids still move forward
    // if the seq file is ever lost. A quarter-second per second is ~7.9M ids a
    // year - three decades of room under the ceiling.
    constexpr int64_t Epoch2020 = 1577836800; // 2020-01-01 00:00:00 UTC
    const int64_t elapsed = static_cast<int64_t>(time(nullptr)) - Epoch2020;
    int64_t floorId = static_cast<int64_t>(GcItemIdBase) + (elapsed > 0 ? elapsed / 4 : 0);
    if (floorId < static_cast<int64_t>(GcItemIdCeiling) &&
        static_cast<uint32_t>(floorId) > m_lastHighItemId)
    {
        m_lastHighItemId = static_cast<uint32_t>(floorId);
    }

    ReadFromFile();

    // The custom operation in effect from what ReadFromFile read (a file that
    // did not parse leaves it off) and, in a test build, operation_test.txt.
#ifdef CSGC_CS2_TEST_ITEMS
    if (!ReadOperationTest())
    {
        Platform::Print("operation: TEST BUILD - no usable csgo_gc/operation_test.txt; the operation follows inventory.txt\n");
    }
#endif
    SettleOperation();
}

Inventory::~Inventory()
{
    WriteToFile();
}

void Inventory::AddToMultipleObjects(CMsgSOMultipleObjects &message, SOTypeId type, const google::protobuf::MessageLite &object)
{
    if (!message.has_version())
    {
        assert(!message.has_owner_soid());
        message.set_version(InventoryVersion);
        message.mutable_owner_soid()->set_type(SoIdTypeSteamId);
        message.mutable_owner_soid()->set_id(m_steamId);
    }
    else
    {
        assert(message.has_owner_soid());
    }

    CMsgSOMultipleObjects_SingleObject *single = message.add_objects_modified();
    single->set_type_id(type);
    single->set_object_data(object.SerializeAsString());
}

void Inventory::ToSingleObject(CMsgSOSingleObject &message, SOTypeId type, const google::protobuf::MessageLite &object)
{
    assert(!message.has_owner_soid());
    assert(!message.has_version());
    assert(!message.has_type_id());
    assert(!message.has_object_data());

    message.set_version(InventoryVersion);
    message.mutable_owner_soid()->set_type(SoIdTypeSteamId);
    message.mutable_owner_soid()->set_id(m_steamId);

    message.set_type_id(type);
    message.set_object_data(object.SerializeAsString());
}

uint32_t Inventory::AccountId() const
{
    return m_steamId & 0xffffffff;
}

uint64_t Inventory::ResolveItemId(uint64_t itemId) const
{
    // A short chain is normal (an item re-keyed on two consecutive launcher
    // writes); an endless one is not, and would hang the GC worker.
    for (int hop = 0; hop < 8; hop++)
    {
        auto rekeyed = m_rekeyedItemIds.find(itemId);
        if (rekeyed == m_rekeyedItemIds.end())
        {
            return itemId;
        }

        itemId = rekeyed->second;
    }

    return itemId;
}

const CSOEconItem *Inventory::GetItem(uint64_t itemId) const
{
    auto it = m_items.find(ResolveItemId(itemId));
    if (it == m_items.end())
    {
        return nullptr;
    }

    return &it->second;
}

CSOEconItem &Inventory::AllocateItem(uint32_t highItemId)
{
    // Players fuck up their inventory files constantly and end up with item id collisions...
    // This doesn't return until the item id is unique for this session, try with the provided
    // item id first, if it's invalid or already in use increment it

    if (!highItemId)
    {
        m_lastHighItemId++;
        highItemId = m_lastHighItemId;
    }

    for (;; highItemId++)
    {
        uint64_t itemId = ComposeItemId(AccountId(), highItemId);
        if ((itemId & ItemIdDefaultItemMask) == ItemIdDefaultItemMask)
        {
            // would be interpreted as a default item (it's not)
            assert(false);
            // shit error handling
            continue;
        }

        auto [it, inserted] = m_items.try_emplace(itemId);
        if (!inserted)
        {
            // item id collision
            assert(false);
            continue;
        }

        m_seenItemIds.insert(itemId);

        if (highItemId > m_lastHighItemId && highItemId < GcItemIdCeiling)
        {
            // never let the allocator enter the launcher's reserved ranges -
            // its local-id band (5e8+, which is where a launcher-written file
            // key comes from) or the injected case keys (1e9+). Collisions
            // inside our own range are handled by the loop above.
            m_lastHighItemId = highItemId;
        }

        // ok
        CSOEconItem &item = it->second;

        item.set_id(itemId);
        item.set_account_id(AccountId());

        return item;
    }
}

CSOEconItem &Inventory::CreateItem(const CSOEconItem &copyFrom)
{
    CSOEconItem &item = AllocateItem(0);

    // shitty but what can you do
    uint64_t itemId = item.id();
    uint32_t accountId = item.account_id();

    item = copyFrom;

    item.set_id(itemId);
    item.set_account_id(accountId);

    PlaceNewItem(item);

    return item;
}

CSOEconItem &Inventory::CreateItem(uint32_t defIndex, ItemOrigin origin, UnacknowledgedType unacknowledgedType)
{
    CSOEconItem &item = AllocateItem(0);
    m_itemSchema.CreateItem(defIndex, origin, unacknowledgedType, item);
    PlaceNewItem(item);
    return item;
}

// Puts all the player's items into one message for the game, in a fixed order.
void Inventory::BuildCacheSubscription(CMsgSOCacheSubscribed &message, int level, bool server)
{
    message.set_version(InventoryVersion);
    message.mutable_owner_soid()->set_type(SoIdTypeSteamId);
    message.mutable_owner_soid()->set_id(m_steamId);

    {
        CMsgSOCacheSubscribed_SubscribedType *object = message.add_objects();
        object->set_type_id(SOTypeItem);

        // The client lays the backpack out in the order the objects arrive, so
        // publishing them in m_items (hash) order is what actually decided the
        // in-game ordering - the inventory SLOT alone never fixed it. Send them
        // in slot order, lowest first, so arrival order and slot order agree and
        // the newest items (lowest slots, see InventoryTopSlotReserve) lead.
        std::vector<const CSOEconItem *> ordered;
        ordered.reserve(m_items.size());

        for (const auto &pair : m_items)
        {
            if (server && !pair.second.equipped_state_size())
            {
                continue;
            }

            // items stored in a storage unit are not part of the base
            // inventory; the client requests them via CasketItemLoadContents
            if (!server && CasketIdFromItem(pair.second) != 0)
            {
                continue;
            }

            ordered.push_back(&pair.second);
        }

        std::sort(ordered.begin(), ordered.end(),
            [](const CSOEconItem *left, const CSOEconItem *right)
            {
                // strip the unacknowledged bit so a brand new item sorts by its
                // slot, not by the flag; ties break on id for a total order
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
            object->add_object_data(item->SerializeAsString());
        }
    }

    {
        CSOPersonaDataPublic personaData;
        personaData.set_player_level(level);
        personaData.set_elevated_state(true);

        CMsgSOCacheSubscribed_SubscribedType *object = message.add_objects();
        object->set_type_id(SOTypePersonaDataPublic);
        object->add_object_data(personaData.SerializeAsString());
    }

    if (!server)
    {
        CSOEconGameAccountClient accountClient;
        accountClient.set_additional_backpack_slots(0);
        accountClient.set_bonus_xp_timestamp_refresh(static_cast<uint32_t>(time(nullptr)));
        accountClient.set_bonus_xp_usedflags(16); // caught cheater lobbies, overwatch bonus etc
        accountClient.set_elevated_state(ElevatedStatePrime);
        accountClient.set_elevated_timestamp(ElevatedStatePrime); // is this actually 5????

        CMsgSOCacheSubscribed_SubscribedType *object = message.add_objects();
        object->set_type_id(SOTypeGameAccountClient);
        object->add_object_data(accountClient.SerializeAsString());
    }

    if (!server)
    {
        // CS:GO Project Stats (4 Oct 2026). The game's stats screen was
        // built for the CS:GO 360 Stats subscription, and client.dll looks
        // for the subscription in this cache before it asks for anything:
        // with it here the screen asks the GC for the player's matches, the
        // "all time" range starts at time_initiated, and the main menu's
        // last-match panel shows. Nobody pays for anything; this is only the
        // switch that turns the screen's own code on. The next cycle is put
        // far in the future so nothing ever says it has run out.
        CSOAccountRecurringSubscription subscription;
        subscription.set_time_initiated(1704067200); // 1 January 2024
        subscription.set_time_next_cycle(static_cast<uint32_t>(time(nullptr)) + 10u * 365u * 24u * 3600u);

        CMsgSOCacheSubscribed_SubscribedType *object = message.add_objects();
        object->set_type_id(SOTypeAccountRecurringSubscription);
        object->add_object_data(subscription.SerializeAsString());
    }

    if (!server)
    {
        // The custom operation (3 Nov 2026, client_operation.h): the
        // player's stars, balance and pass for the season the operation
        // state switches on -- what the operation pages read as "your stars"
        // (cache type 'SeasonalOperations', keyed by season). Without it a
        // page still opens, as a non-premium "Rewards Preview" with 0 stars.
        // Not in the game server's copy: server.dll has no type 40. Changes
        // after this reach the client through TakeOperationChange.
        m_operationShown = m_operation;
        m_operationShownValid = true;
        if (m_operation.On())
        {
            CSOAccountSeasonalOperation operation;
            FillOperationObject(m_operation, operation);

            CMsgSOCacheSubscribed_SubscribedType *object = message.add_objects();
            object->set_type_id(SOTypeAccountSeasonalOperation);
            object->add_object_data(operation.SerializeAsString());
        }
    }

    {
        CMsgSOCacheSubscribed_SubscribedType *object = message.add_objects();
        object->set_type_id(SOTypeDefaultEquippedDefinitionInstanceClient);

        for (const CSOEconDefaultEquippedDefinitionInstanceClient &defaultEquip : m_defaultEquips)
        {
            object->add_object_data(defaultEquip.SerializeAsString());
        }
    }
}

// mikkotodo move
constexpr uint32_t SlotUneqip = 0xffff;
constexpr uint64_t ItemIdInvalid = 0;

// yes this function is inefficent!!! but i think that makes it more clear
// also i think this is the way valve gc does it???? can't remember
bool Inventory::EquipItem(uint64_t itemId, uint32_t classId, uint32_t slotId, CMsgSOMultipleObjects &update)
{
    // 7 Oct 2026: the id comes from a panel the game drew earlier, so it goes
    // through the re-key map first, as unbox and craft already did. An id
    // that was never re-keyed comes back unchanged.
    itemId = ResolveItemId(itemId);

    if (slotId == SlotUneqip)
    {
        // unequipping a specific item from all slots
        return UnequipItem(itemId, update);
    }

    // mikkotodo cleanup, old junk
    assert(itemId);
    assert(itemId != UINT64_MAX); // probably an old csgo thing

    if (itemId == ItemIdInvalid)
    {
        // unequip from this slot, itemid not provided so nothing gets equipped
        UnequipItem(classId, slotId, update);
        return true;
    }

    uint32_t defIndex, paintKitIndex;
    if (IsDefaultItemId(itemId, defIndex, paintKitIndex))
    {
        // if an item is equipped in this slot, unequip it first
        UnequipItem(classId, slotId, update);

        Platform::Print("EquipItem def %u class %d slot %d\n", defIndex, classId, slotId);

        CSOEconDefaultEquippedDefinitionInstanceClient &defaultEquip = m_defaultEquips.emplace_back();
        defaultEquip.set_account_id(AccountId());
        defaultEquip.set_item_definition(defIndex);
        defaultEquip.set_class_id(classId);
        defaultEquip.set_slot_id(slotId);

        AddToMultipleObjects(update, defaultEquip);

        return true;
    }
    else
    {
        auto it = m_items.find(itemId);
        if (it == m_items.end())
        {
            Platform::Print("EquipItem: no such item %llu!!!!\n", itemId);
            return false; // didn't modify anything
        }

        // if an item is equipped in this slot, unequip it first
        UnequipItem(classId, slotId, update);

        Platform::Print("EquipItem %llu class %d slot %d\n", itemId, classId,
            slotId);

        CSOEconItem &item = it->second;

        CSOEconItemEquipped *equippedState = item.add_equipped_state();
        equippedState->set_new_class(classId);
        equippedState->set_new_slot(slotId);

        AddToMultipleObjects(update, item);

        return true;
    }
}

bool Inventory::RemoveItem(uint64_t itemId, CMsgSOSingleObject &response)
{
    // 7 Oct 2026: the id comes from a panel the game drew earlier, so it goes
    // through the re-key map first, as unbox and craft already did. An id
    // that was never re-keyed comes back unchanged.
    itemId = ResolveItemId(itemId);

    auto it = m_items.find(itemId);
    if (it == m_items.end())
    {
        assert(false);
        return false;
    }

    // 4.7: refuse to delete a storage unit that still holds items. Deleting it
    // destroyed only the casket; every item inside kept attributes 272/273
    // pointing at an id that no longer exists, so they stayed in the file and
    // became permanently unreachable in game — invisible, undeletable, and
    // still counted by the launcher. Extract them first and the delete works.
    if (it->second.def_index() == CasketItemDefIndex)
    {
        const uint32_t storedCount = CasketItemCount(itemId);
        if (storedCount > 0)
        {
            Platform::Print("Inventory::RemoveItem: refusing to delete storage unit %llu, "
                "it still holds %u item(s) which would be stranded\n", itemId, storedCount);
            return false;
        }
    }

    DestroyItem(it, response);
    return true;
}

bool Inventory::UseItem(uint64_t itemId,
    CMsgSOSingleObject &destroy,
    CMsgSOMultipleObjects &updateMultiple,
    CMsgGCItemCustomizationNotification &notification)
{
    // 7 Oct 2026: the id comes from a panel the game drew earlier, so it goes
    // through the re-key map first, as unbox and craft already did. An id
    // that was never re-keyed comes back unchanged.
    itemId = ResolveItemId(itemId);

    auto it = m_items.find(itemId);
    if (it == m_items.end())
    {
        assert(false);
        return false;
    }

    if (it->second.def_index() != ItemSchema::ItemSpray)
    {
        assert(false);
        return false;
    }

    // copy the sealed spray and destroy it BEFORE creating the unsealed one:
    // CreateItem can rehash m_items, which invalidates the iterator (A1)
    CSOEconItem sealed = it->second;
    DestroyItem(it, destroy);

    // create an unsealed spray based on the sealed one
    CSOEconItem &unsealed = CreateItem(sealed);
    unsealed.set_def_index(ItemSchema::ItemSprayPaint);

    // equip the new spray, this will also unequip the old one if we had one
    EquipItem(unsealed.id(), 0, ItemSchema::LoadoutSlotGraffiti, updateMultiple);

    // remove this to have unlimited sprays
    CSOEconItemAttribute *attribute = unsealed.add_attribute();
    attribute->set_def_index(ItemSchema::AttributeSpraysRemaining);
    m_itemSchema.SetAttributeUint32(attribute, 50);

    // set notification
    notification.add_item_id(unsealed.id());
    notification.set_request(k_EGCItemCustomizationNotification_GraffitiUnseal);

    return true;
}

// Collateral from the mint work, restored 2026-08-30.
//
// This is the ONLY caller's helper and it sits between two blocks that were
// deleted -- the local roll above it, the trade-up statics below -- so the cut
// that removed those took this with it. The call site in
// ItemToPreviewDataBlock stayed, which is a 32-bit build failing on C3861 and
// nothing else noticing.
// mikkotodo constant enum
static int ItemWearLevel(float wearFloat)
{
    if (wearFloat < 0.07f)
    {
        // factory new
        return 0;
    }

    if (wearFloat < 0.15f)
    {
        // minimal wear
        return 1;
    }

    if (wearFloat < 0.37f)
    {
        // field tested
        return 2;
    }

    if (wearFloat < 0.45f)
    {
        // well worn
        return 3;
    }

    // battle scarred
    return 4;
}

// move this to the item schema maybe?
void Inventory::ItemToPreviewDataBlock(const CSOEconItem &item, CEconItemPreviewDataBlock &block)
{
    block.set_accountid(item.account_id());
    block.set_itemid(item.id());
    block.set_defindex(item.def_index());
    block.set_rarity(item.rarity());
    block.set_quality(item.quality());
    block.set_customname(item.custom_name());
    block.set_inventory(item.inventory());
    block.set_origin(item.origin());

    // not stored in CSOEconItem?
    //block.set_entindex(item.entindex());
    //block.set_dropreason(item.dropreason());

    std::array<CEconItemPreviewDataBlock_Sticker, MaxStickers> stickers;

    for (const CSOEconItemAttribute &attribute : item.attribute())
    {
        uint32_t defIndex = attribute.def_index();
        switch (defIndex)
        {
        case ItemSchema::AttributeTexturePrefab:
            block.set_paintindex(m_itemSchema.AttributeUint32(&attribute));
            break;

        case ItemSchema::AttributeTextureSeed:
            block.set_paintseed(m_itemSchema.AttributeUint32(&attribute));
            break;

        case ItemSchema::AttributeTextureWear:
        {
            int wearLevel = ItemWearLevel(m_itemSchema.AttributeFloat(&attribute));
            block.set_paintwear(wearLevel);
            break;
        }

        case ItemSchema::AttributeKillEater:
            block.set_killeatervalue(m_itemSchema.AttributeUint32(&attribute));
            break;

        case ItemSchema::AttributeKillEaterScoreType:
            block.set_killeaterscoretype(m_itemSchema.AttributeUint32(&attribute));
            break;

        case ItemSchema::AttributeMusicId:
            block.set_musicindex(m_itemSchema.AttributeUint32(&attribute));
            break;

        case ItemSchema::AttributeQuestId:
            block.set_questid(m_itemSchema.AttributeUint32(&attribute));
            break;

        case ItemSchema::AttributeSprayTintId:
            stickers[0].set_tint_id(m_itemSchema.AttributeUint32(&attribute));
            break;

        case ItemSchema::AttributeStickerId0:
            stickers[0].set_sticker_id(m_itemSchema.AttributeUint32(&attribute));
            break;

        case ItemSchema::AttributeStickerWear0:
            stickers[0].set_wear(m_itemSchema.AttributeFloat(&attribute));
            break;

        case ItemSchema::AttributeStickerScale0:
            stickers[0].set_scale(m_itemSchema.AttributeFloat(&attribute));
            break;

        case ItemSchema::AttributeStickerRotation0:
            stickers[0].set_rotation(m_itemSchema.AttributeFloat(&attribute));
            break;

        case ItemSchema::AttributeStickerId1:
            stickers[1].set_sticker_id(m_itemSchema.AttributeUint32(&attribute));
            break;

        case ItemSchema::AttributeStickerWear1:
            stickers[1].set_wear(m_itemSchema.AttributeFloat(&attribute));
            break;

        case ItemSchema::AttributeStickerScale1:
            stickers[1].set_scale(m_itemSchema.AttributeFloat(&attribute));
            break;

        case ItemSchema::AttributeStickerRotation1:
            stickers[1].set_rotation(m_itemSchema.AttributeFloat(&attribute));
            break;

        case ItemSchema::AttributeStickerId2:
            stickers[2].set_sticker_id(m_itemSchema.AttributeUint32(&attribute));
            break;

        case ItemSchema::AttributeStickerWear2:
            stickers[2].set_wear(m_itemSchema.AttributeFloat(&attribute));
            break;

        case ItemSchema::AttributeStickerScale2:
            stickers[2].set_scale(m_itemSchema.AttributeFloat(&attribute));
            break;

        case ItemSchema::AttributeStickerRotation2:
            stickers[2].set_rotation(m_itemSchema.AttributeFloat(&attribute));
            break;

        case ItemSchema::AttributeStickerId3:
            stickers[3].set_sticker_id(m_itemSchema.AttributeUint32(&attribute));
            break;

        case ItemSchema::AttributeStickerWear3:
            stickers[3].set_wear(m_itemSchema.AttributeFloat(&attribute));
            break;

        case ItemSchema::AttributeStickerScale3:
            stickers[3].set_scale(m_itemSchema.AttributeFloat(&attribute));
            break;

        case ItemSchema::AttributeStickerRotation3:
            stickers[3].set_rotation(m_itemSchema.AttributeFloat(&attribute));
            break;

        case ItemSchema::AttributeStickerId4:
            stickers[4].set_sticker_id(m_itemSchema.AttributeUint32(&attribute));
            break;

        case ItemSchema::AttributeStickerWear4:
            stickers[4].set_wear(m_itemSchema.AttributeFloat(&attribute));
            break;

        case ItemSchema::AttributeStickerScale4:
            stickers[4].set_scale(m_itemSchema.AttributeFloat(&attribute));
            break;

        case ItemSchema::AttributeStickerRotation4:
            stickers[4].set_rotation(m_itemSchema.AttributeFloat(&attribute));
            break;

        case ItemSchema::AttributeStickerId5:
            stickers[5].set_sticker_id(m_itemSchema.AttributeUint32(&attribute));
            break;

        case ItemSchema::AttributeStickerWear5:
            stickers[5].set_wear(m_itemSchema.AttributeFloat(&attribute));
            break;

        case ItemSchema::AttributeStickerScale5:
            stickers[5].set_scale(m_itemSchema.AttributeFloat(&attribute));
            break;

        case ItemSchema::AttributeStickerRotation5:
            stickers[5].set_rotation(m_itemSchema.AttributeFloat(&attribute));
            break;
        }
    }

    for (size_t i = 0; i < stickers.size(); i++)
    {
        const CEconItemPreviewDataBlock_Sticker &source = stickers[i];
        if (!source.has_sticker_id())
        {
            continue;
        }

        CEconItemPreviewDataBlock_Sticker *sticker = block.add_stickers();
        *sticker = source;
        sticker->set_slot(i);
    }
}

// Hands out the next slot from the block the launcher's writer keeps free at
// the top of the grid, counting down so each new acquisition lands above the
// previous one. Shared by the two ways an item becomes "newly acquired" while
// the game is running: the client acknowledging something this GC created
// (unbox, trade-up) and the launcher handing us something mid-session (an
// admin spawn, a purchase, a trade). Both must order the same way.
// Clears the unacknowledged ("new") marker from items that are ready to lose
// it, and gives each one a real slot.
//
// The marker is bit 30 of the `inventory` field. The client reads an item that
// has it as UNPOSITIONED -- it sits in the "new items" tray rather than on a
// backpack page -- and both the storage-unit picker and the trade-up contract
// picker enumerate backpack pages. So while the marker is set the item cannot
// be put into a storage unit and cannot be chosen for a contract. That is the
// whole of both reports.
//
// Nothing in this GC ever cleared the marker on its own: it came off only when
// the CLIENT sent SetItemPositions for that item, which is the acknowledgement
// gesture. An item the player had not clicked was therefore unusable for both
// features indefinitely.
//
// The tag itself is worth keeping -- it is what makes an unbox feel like an
// unbox -- so it is not removed, it is RETIRED, on the first of two events:
//
//   * the client tells us the player is looking at their inventory
//     (`agedOnly = false`, which clears the lot). There is no drag-and-drop in
//     this game to hook; what there is, is the inventory panel sending
//     SetItemPositions when it assigns positions to what it is about to show --
//     which is why closing the inventory and reopening it clears the tag by
//     hand -- plus inspecting an item, equipping one, and opening a storage
//     unit;
//   * the grace period expires (`agedOnly = true`, swept on the inventory
//     refresh tick). This is the one that carries the common case: unboxing
//     from the inventory panel and reaching straight for a storage unit or a
//     contract without closing it first. Every gesture above needs the player
//     to leave and re-enter something, and the trade-up picker gives no signal
//     at all before it has already refused the item.
//
// Items keep the reserved top slot either way, so retiring the tag never moves
// an item out from under the player.
bool Inventory::AcknowledgeNewItems(bool agedOnly,
    CMsgSOMultipleObjects &update,
    std::vector<CMsgItemAcknowledged> &acknowledgements)
{
    const int graceSeconds = GetConfig().NewItemAcknowledgeSeconds();
    if (graceSeconds <= 0)
    {
        // Off, and off by default. The "new" tag turned out not to block
        // anything -- see NormalizePaintedItem for what actually did -- so
        // retiring it early only costs the player the badge. Kept because it
        // is the one lever available if a client build ever DOES gate on the
        // tag, and because it is cheap to leave dormant.
        return false;
    }

    const auto now = std::chrono::steady_clock::now();
    const auto grace = std::chrono::seconds{ graceSeconds };

    bool changed = false;
    int retired = 0;

    for (auto &pair : m_items)
    {
        CSOEconItem &item = pair.second;
        if (!(item.inventory() & InventoryUnacknowledgedMask))
        {
            m_unacknowledgedSince.erase(pair.first);
            continue;
        }

        // First time we have seen this one marked, its clock starts. Items read
        // out of inventory.txt at boot start it here as well, which is right:
        // the player has not seen them in THIS session either.
        auto since = m_unacknowledgedSince.try_emplace(pair.first, now).first;

        if (agedOnly && (graceSeconds <= 0 || now - since->second < grace))
        {
            continue;
        }

        // Keep the slot it already has when it has one (new_item_positioned);
        // taking a fresh one would move the item out from under the player at
        // the exact moment the tag comes off.
        const uint32_t existing = item.inventory() & ~InventoryUnacknowledgedMask;
        item.set_inventory(existing > 0 && existing <= InventoryTopSlotReserve
            ? existing
            : TakeTopSlot());
        m_unacknowledgedSince.erase(pair.first);

        // Clearing the bit on OUR side is not the half that matters. The client
        // keeps its own pending-items list and only drops an item from it when
        // the GC tells it the item was acknowledged; until then the item stays
        // out of the storage-unit and trade-up pickers no matter what its
        // inventory field says. So every retirement emits one of these, and
        // every caller sends them to the client.
        CMsgItemAcknowledged &acknowledgement = acknowledgements.emplace_back();
        ItemToPreviewDataBlock(item, *acknowledgement.mutable_iteminfo());

        AddToMultipleObjects(update, item);
        changed = true;
        retired++;
    }

    if (retired > 0)
    {
        Platform::Print("AcknowledgeNewItems: retired the new tag on %d item(s) (%s)\n",
            retired, agedOnly ? "grace expired" : "player is in their inventory");
    }

    // Says something only when the number moves, so a quiet session is quiet.
    int outstanding = 0;
    for (const auto &pair : m_items)
    {
        if (pair.second.inventory() & InventoryUnacknowledgedMask)
        {
            outstanding++;
        }
    }
    if (outstanding != m_lastOutstandingLogged)
    {
        m_lastOutstandingLogged = outstanding;
        Platform::Print("AcknowledgeNewItems: %d item(s) still carrying the new tag (grace %ds)\n",
            outstanding, graceSeconds);
    }

    return changed;
}

// Gives a freshly created item its inventory field. The "new" tag stays on --
// it is what makes an unbox feel like an unbox -- but the bits underneath it
// are a choice.
//
// Conventionally they carry the acknowledgement REASON (found in a crate,
// traded, ...) and the item has no position at all, which is what keeps it out
// of the storage-unit and trade-up pickers: both enumerate backpack pages, and
// an item with no position is on no page. Putting a real slot there instead
// costs the reason text and, IF the client masks the tag off before reading a
// position, buys an item that is both visibly new and immediately usable.
//
// Which of those the client does is not knowable from this side, so it is
// config (new_item_positioned, default on): it cannot be worse than the reason
// text, and the grace sweep frees the item either way.
// Everything the client is told about one item, on one line.
//
// The point is comparison: an item the pickers accept and an item they refuse
// differ SOMEWHERE in here, and reading the difference off two log lines beats
// guessing at which field the client cares about.
void Inventory::DumpItem(const char *what, const CSOEconItem &item) const
{
    std::string attributes;
    for (const CSOEconItemAttribute &attribute : item.attribute())
    {
        attributes += " ";
        attributes += std::to_string(attribute.def_index());
        attributes += "=";
        attributes += m_itemSchema.AttributeString(&attribute);
    }

    Platform::Print("%s: id %llu account %u def_index %u quality %u rarity %u level %u "
        "flags %u origin %u in_use %d inventory %u equipped %d attrs[%s ]\n",
        what,
        item.id(),
        item.account_id(),
        item.def_index(),
        item.quality(),
        item.rarity(),
        item.level(),
        item.flags(),
        item.origin(),
        item.in_use() ? 1 : 0,
        item.inventory(),
        item.equipped_state_size(),
        attributes.c_str());
}

void Inventory::PlaceNewItem(CSOEconItem &item)
{
    // Same healing an item gets when it is read back out of inventory.txt. An
    // item minted in game has to be indistinguishable from that one, or the
    // client treats the two differently -- which is precisely what happened.
    NormalizePaintedItem(item);

    if (!(item.inventory() & InventoryUnacknowledgedMask))
    {
        return; // not a new item; nothing more to do
    }

    DumpItem("New item", item);
}

uint32_t Inventory::TakeTopSlot()
{
    const uint32_t slot = m_nextTopSlot;
    if (m_nextTopSlot > 1)
    {
        m_nextTopSlot--;
    }
    return slot;
}

// `changed` reports whether any item's inventory field actually MOVED -- slot or
// acknowledged bit.
bool Inventory::SetItemPositions(
    const CMsgSetItemPositions &message,
    std::vector<CMsgItemAcknowledged> &acknowledgements,
    CMsgSOMultipleObjects &update,
    bool &changed)
{
    changed = false;

    for (const CMsgSetItemPositions_ItemPosition &position : message.item_positions())
    {
        auto it = m_items.find(ResolveItemId(position.item_id()));
        if (it == m_items.end())
        {
            // Same staleness as UnlockCrate: these ids come from a grid the
            // client drew earlier, so a launcher re-key or an item consumed in
            // between leaves one of them dangling. Skipping the dead one and
            // positioning the rest beats failing the WHOLE message, which is
            // what this did - one stale id and every other item in the batch
            // lost its slot and its acknowledgement too.
            Platform::Print("SetItemPositions: %llu is not in this inventory, skipping it\n",
                position.item_id());
            continue;
        }

        CSOEconItem &item = it->second;

        // The client places a newly acknowledged item in the slot AFTER the
        // last one in use, which buried every unbox and trade-up result at the
        // bottom of the grid (observed: "SetItemPositions: ... --> 60" with 59
        // slots in use). An item still carrying the unacknowledged bit is being
        // positioned for the very first time, so its request is overridden with
        // a slot from the block the launcher's writer keeps free at the top.
        // A move of an ALREADY acknowledged item is honoured exactly as sent -
        // rearranging the backpack by hand still works.
        uint32_t slot = position.position();
        const bool firstPlacement = (item.inventory() & InventoryUnacknowledgedMask) != 0;
        if (firstPlacement)
        {
            // Only override a request that would BURY the item. A client that
            // asks for a slot inside the reserved block has already put it at
            // the top, and answering that with a different number is a
            // disagreement for nothing -- the client shows the item where it
            // asked, and then has to move it when our update arrives.
            const uint32_t existing = item.inventory() & ~InventoryUnacknowledgedMask;
            if (slot > 0 && slot <= InventoryTopSlotReserve)
            {
                Platform::Print("SetItemPositions: %llu is new and the client asked for top slot %u - honoured\n",
                    position.item_id(), slot);
            }
            else if (existing > 0 && existing <= InventoryTopSlotReserve)
            {
                slot = existing;
                Platform::Print("SetItemPositions: %llu is new - keeping its top slot %u instead of %u\n",
                    position.item_id(), slot, position.position());
            }
            else
            {
                slot = TakeTopSlot();
                Platform::Print("SetItemPositions: %llu is new - placing it at top slot %u instead of %u\n",
                    position.item_id(), slot, position.position());
            }
        }
        else
        {
            Platform::Print("SetItemPositions: %llu --> %u\n", position.item_id(), position.position());
        }

        CMsgItemAcknowledged &acknowledgement = acknowledgements.emplace_back();
        ItemToPreviewDataBlock(item, *acknowledgement.mutable_iteminfo());

        // Did the client already get the answer it asked for? If the slot it
        // requested is the slot it got, the only news in the update we are
        // about to send is the cleared "new item" bit -- and every SO message
        // costs a full inventory-grid rebuild in the client (a blank grid for
        // 2-3 frames). On an unbox this is the second rebuild: the first is the
        // unlock itself, this one lands a second later when the reveal is
        // dismissed. setpos_echo 0 drops it; the acknowledgement message above
        // still goes out either way.
        const bool honoured = (slot == position.position());
        // Compared BEFORE the write, and against the whole field rather than
        // the slot alone: clearing the unacknowledged bit is a change the file
        // has to record too, or an item stays "new" across restarts.
        if (item.inventory() != slot)
        {
            changed = true;
        }
        item.set_inventory(slot);

        if (!honoured || GetConfig().SetPosEcho() != 0)
        {
            AddToMultipleObjects(update, item);
        }
    }

    return true;
}

bool Inventory::IncrementKillCountAttribute(uint64_t itemId, uint32_t amount, CMsgSOSingleObject &update)
{
    // 7 Oct 2026: the id comes from a panel the game drew earlier, so it goes
    // through the re-key map first, as unbox and craft already did. An id
    // that was never re-keyed comes back unchanged.
    itemId = ResolveItemId(itemId);

    auto it = m_items.find(itemId);
    if (it == m_items.end())
    {
        assert(false);
        return false;
    }

    CSOEconItem &item = it->second;
    bool incremented = false;

    for (int i = 0; i < item.attribute_size(); i++)
    {
        CSOEconItemAttribute *attribute = item.mutable_attribute(i);
        if (attribute->def_index() == ItemSchema::AttributeKillEater)
        {
            int value = m_itemSchema.AttributeUint32(attribute) + amount;
            m_itemSchema.SetAttributeUint32(attribute, value);
            incremented = true;
            break;
        }
    }

    if (incremented)
    {
        ToSingleObject(update, item);
        return true;
    }

    assert(false);
    return false;
}

// helper, only called via EquipItem.
bool Inventory::UnequipItem(uint64_t itemId, CMsgSOMultipleObjects &update)
{
    uint32_t defIndex, paintKitIndex;
    if (IsDefaultItemId(itemId, defIndex, paintKitIndex))
    {
        // not supported
        assert(false);
        return false;
    }

    auto it = m_items.find(itemId);
    if (it == m_items.end())
    {
        assert(false);
        return false;
    }

    CSOEconItem &item = it->second;
    item.clear_equipped_state();

    AddToMultipleObjects(update, item);

    return true;
}

// this goes through everything on purpose
void Inventory::UnequipItem(uint32_t classId, uint32_t slotId, CMsgSOMultipleObjects &update)
{
    // check non default items first
    for (auto &pair : m_items)
    {
        CSOEconItem &item = pair.second;

        bool modified = false;

        for (auto it = item.mutable_equipped_state()->begin(); it != item.mutable_equipped_state()->end();)
        {
            if (it->new_class() == classId && it->new_slot() == slotId)
            {
                Platform::Print("Unequip %llu class %d slot %d\n", pair.first, classId, slotId);

                it = item.mutable_equipped_state()->erase(it);
                modified = true;
            }
            else
            {
                it++;
            }
        }

        if (modified)
        {
            AddToMultipleObjects(update, item);
        }
    }

    // check default equips
    for (auto it = m_defaultEquips.begin(); it != m_defaultEquips.end();)
    {
        if (it->class_id() == classId && it->slot_id() == slotId)
        {
            Platform::Print("Unequip %u class %d slot %d\n", it->item_definition(), classId, slotId);

            // mikkotodo is this correct???
            // mikkotodo rpobably not correct.. i gess we don't even have to do this
            // because the new equip overrides the old one
            // but we can't just remove it either because "update" would get fucked
            it->set_item_definition(0);
            AddToMultipleObjects(update, *it);

            it = m_defaultEquips.erase(it);
        }
        else
        {
            it++;
        }
    }
}

// Removes an item and tells the game it is gone.
void Inventory::DestroyItem(ItemMap::iterator iterator, CMsgSOSingleObject &message)
{
    CSOEconItem item;
    item.set_id(iterator->second.id());

    ToSingleObject(message, item);

    // tombstone: the launcher's inventory.txt may still contain this item until
    // it adopts our next write; RefreshFromFile must not resurrect it
    m_destroyedItemIds.insert(iterator->first);
    m_unacknowledgedSince.erase(iterator->first);
    // A destroyed item is nobody's re-key candidate. Left behind, its
    // fingerprint would sit in the orphan index for the rest of the session and
    // could claim an unrelated new entry that happened to match it.
    m_hostMintedItemIds.erase(iterator->first);
    m_fileSourcedItemIds.erase(iterator->first);
    m_clientUidByItemId.erase(iterator->first);  // M24
    m_acquiredByItemId.erase(iterator->first);
    m_placements.erase(iterator->first);
    ClientStickers::ForgetPlacements(iterator->first);

    m_items.erase(iterator);
}
