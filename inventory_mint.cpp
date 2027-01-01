// What an unbox or a trade-up needs checked here, and adding the item the host minted. Nothing in here rolls
// or makes up an item.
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

// ---------------------------------------------------------------------------
// Everything that used to roll an item here is gone, and gone rather than
// disabled.
//
// Inventory::UnlockCrate, ::TradeUp, ::RedTradeUp, ::UseGift, ::AddGiftedItem
// and ::PurchaseItem all created items from a local draw off m_random. Every
// one of them is now a request to the host: ClientGC builds it, MintBridge
// carries it to the player's launcher, the launcher forwards it to the
// community host over invsvc, and the host rolls it inside one database
// transaction (csgo_gc/mint_roll.cpp, linked into the host launcher).
//
// The bodies are DELETED, not #if 0'd. A local roll still present in the
// binary is a hook target, and the whole point of this work is that no code
// path in the game process can produce an item. What is left on this side is
// three things:
//
//   * PrepareUnlockCrate / PrepareCraft -- cheap LOCAL pre-checks, so an
//     obviously impossible action fails before a round trip. The client opens
//     its reveal panel optimistically on the click, so a fast refusal with the
//     existing text message is much better than a five-second stare.
//   * ConsumeItems -- destroys the inputs, and only after the host has said it
//     consumed ITS copies. Nothing is consumed on a refusal or a timeout.
//   * AddHostMintedItem -- creates the result FROM THE HOST'S DESCRIPTION. The
//     item id is still ours (AllocateItem, as always, because ids are a
//     session-local concern the launcher never sees); every attribute is
//     theirs.
// ---------------------------------------------------------------------------

// Cheap local validation of an unbox request, so an impossible one fails before
// a round trip. `crateFileKeyOut` is the inventory.txt key -- the only id the GC
// has ever known -- and the launcher translates it to a database id before
// calling the host.
bool Inventory::PrepareUnlockCrate(uint64_t crateId,
    uint64_t &resolvedCrateIdOut,
    uint32_t &crateFileKeyOut,
    std::string &reasonOut) const
{
    reasonOut.clear();

    // The id comes from a panel the client drew at some earlier moment, so it
    // goes through the re-key map before it is looked up.
    const uint64_t resolvedCrateId = ResolveItemId(crateId);
    if (resolvedCrateId != crateId)
    {
        Platform::Print("PrepareUnlockCrate: crate %llu was re-keyed to %llu by the launcher; using the new id\n",
            crateId, resolvedCrateId);
    }
    resolvedCrateIdOut = resolvedCrateId;

    auto crate = m_items.find(resolvedCrateId);
    if (crate == m_items.end())
    {
        if (WasDestroyedThisSession(resolvedCrateId))
        {
            reasonOut = "that case has already been opened";
            Platform::Print("PrepareUnlockCrate: crate %llu was already opened this session, rejecting\n",
                resolvedCrateId);
        }
        else
        {
            reasonOut = "that case is no longer in your inventory";
            Platform::Print("PrepareUnlockCrate: crate %llu is not in this inventory, rejecting "
                            "(a stale id from a panel drawn before a launcher rewrite?)\n",
                resolvedCrateId);
        }
        return false;
    }

    // D6: only items whose def_index resolves to a crate loot list can be
    // opened. The host checks this again against its own copy of the schema --
    // this one only saves a round trip.
    if (!m_itemSchema.GetCrateLootList(crate->second.def_index()))
    {
        reasonOut = "that item is not a container";
        Platform::Print("PrepareUnlockCrate: item %llu (def %u) is not a crate, rejecting\n",
            resolvedCrateId, crate->second.def_index());
        return false;
    }

    // The FILE KEY, not the database id: the GC has never known a database id
    // and must not learn one. The launcher already maintains the file key ->
    // dbItemId mapping (it matches on gcItemId on every import) and does the
    // translation before it calls the host.
    crateFileKeyOut = HighItemId(resolvedCrateId);
    return true;
}

// The same for a contract: resolves re-keyed ids, refuses duplicates and unknown
// ids, and reports the file keys.
bool Inventory::PrepareCraft(const std::vector<uint64_t> &inputItemIds,
    std::vector<uint64_t> &resolvedIdsOut,
    std::vector<uint32_t> &fileKeysOut,
    std::string &reasonOut,
    bool contractInputs) const
{
    reasonOut.clear();
    resolvedIdsOut.clear();
    fileKeysOut.clear();

    if (inputItemIds.empty())
    {
        reasonOut = "no contract inputs";
        return false;
    }

    resolvedIdsOut.reserve(inputItemIds.size());
    fileKeysOut.reserve(inputItemIds.size());

    for (uint64_t rawItemId : inputItemIds)
    {
        const uint64_t itemId = ResolveItemId(rawItemId);

        // 4.6's duplicate guard, kept: the same item listed twice would be
        // consumed twice, and the host would refuse the second consume anyway
        // -- after having taken the first.
        for (uint64_t existing : resolvedIdsOut)
        {
            if (existing == itemId)
            {
                reasonOut = "an item was listed more than once";
                Platform::Print("PrepareCraft: item %llu listed more than once\n", itemId);
                return false;
            }
        }

        const auto held = m_items.find(itemId);
        if (held == m_items.end())
        {
            reasonOut = "one of those items is no longer in your inventory";
            Platform::Print("PrepareCraft: item %llu not found\n", itemId);
            return false;
        }

        if (contractInputs)
        {
            // M24 (Phase 3.4): the guard before the library.
            const CSOEconItem &item = held->second;
            const ItemInfo *info = m_itemSchema.ItemInfoByDefIndex(item.def_index());
            const std::string itemName = info ? info->m_name : ("item def " + std::to_string(item.def_index()));
            uint32_t paintKit = 0;
            for (const CSOEconItemAttribute &attribute : item.attribute())
            {
                if (attribute.def_index() == ItemSchema::AttributeTexturePrefab)
                {
                    paintKit = m_itemSchema.AttributeUint32(&attribute);
                    break;
                }
            }
            if (paintKit == 0)
            {
                reasonOut = "'" + itemName + "' has no finish (a vanilla knife, a base weapon, a sticker "
                            "or a collectible cannot be used in a contract)";
                Platform::Print("PrepareCraft: item %llu (%s) has no paint kit\n", itemId, itemName.c_str());
                return false;
            }
            std::vector<std::string> collections;
            if (!m_itemSchema.GetCollectionsForPaintedItem(item.def_index(), paintKit, collections)
                && !m_itemSchema.GetCollectionsForPaintKit(paintKit, collections))
            {
                reasonOut = "'" + itemName + "' belongs to no collection a contract can draw from";
                Platform::Print("PrepareCraft: item %llu (%s, kit %u) has no collection\n", itemId,
                    itemName.c_str(), paintKit);
                return false;
            }
        }

        resolvedIdsOut.push_back(itemId);
        fileKeysOut.push_back(HighItemId(itemId));
    }

    return true;
}

// The case key to consume alongside a crate, or 0.
uint64_t Inventory::ResolveOwnCaseKey(uint64_t crateId, uint64_t clientKeyId) const
{
    if (!GetConfig().DestroyUsedItems())
    {
        return 0;
    }

    crateId = ResolveItemId(crateId);
    uint64_t keyId = ResolveItemId(clientKeyId);

    // Keys are otherwise unvalidated, so at least require an actual case key:
    // a crafted message must not be able to name an arbitrary item here and
    // have it destroyed (D6).
    auto key = m_items.find(keyId);
    if (key == m_items.end() || !m_itemSchema.IsCaseKey(key->second.def_index()))
    {
        return 0;
    }

    if (m_fileSourcedItemIds.find(keyId) == m_fileSourcedItemIds.end())
    {
        // Not one of the launcher's injected keys; the client's choice stands.
        return keyId;
    }

    // In 64-bit: the launcher itself falls back to a spare id when this sum
    // will not fit a 32-bit file key, and a silent wrap here would name some
    // unrelated item. Out of range simply means "no derived key".
    const uint64_t ownKeyFileKey =
        static_cast<uint64_t>(LauncherInjectedKeyBase) + HighItemId(crateId);
    if (ownKeyFileKey > 0xFFFFFFFFull)
    {
        return keyId;
    }

    auto ownKey = m_items.find(ComposeItemId(AccountId(), static_cast<uint32_t>(ownKeyFileKey)));
    if (ownKey != m_items.end()
        && m_itemSchema.IsCaseKey(ownKey->second.def_index())
        && ownKey->second.def_index() == key->second.def_index())
    {
        return ownKey->first;
    }

    return keyId;
}

// Destroys the inputs. Called ONLY after the host has answered that it consumed
// its own copies inside the mint transaction.
bool Inventory::ConsumeItems(const std::vector<uint64_t> &itemIds,
    std::vector<CMsgSOSingleObject> &destroys)
{
    destroys.reserve(destroys.size() + itemIds.size());

    for (uint64_t itemId : itemIds)
    {
        auto it = m_items.find(ResolveItemId(itemId));
        if (it == m_items.end())
        {
            // The host consumed its copy, so this must go too; not finding it
            // means the launcher already removed it underneath us, which is
            // the same end state.
            continue;
        }

        CMsgSOSingleObject &destroy = destroys.emplace_back();
        DestroyItem(it, destroy);
    }

    return true;
}

bool Inventory::AddHostMintedItem(const HostMintedItem &minted,
    CMsgSOSingleObject &create,
    CMsgGCItemCustomizationNotification &notification)
{
    // Built in a temp and only inserted at the end: AllocateItem can rehash
    // m_items and invalidate any iterator a caller is holding (A1).
    // CS2 ports (6 Nov 2026): the host sends the stock def N with the CS2 kit,
    // as it stores it; the game gets the CS2-mesh item (ReadItem's rule).
    const uint32_t defIndex = m_itemSchema.Cs2MeshDefIndex(minted.defIndex, minted.paintKit);
    CSOEconItem temp;
    if (!m_itemSchema.CreateItem(defIndex,
            static_cast<ItemOrigin>(minted.origin),
            static_cast<UnacknowledgedType>(minted.unacknowledgedType),
            temp))
    {
        Platform::Print("AddHostMintedItem: def %u is not in this client's item schema - the host "
                        "and the game disagree about items_game.txt\n",
            defIndex);
        return false;
    }

    // The host's answer wins over every schema default. RarityUnusual (99) is
    // a case-odds sentinel and is never a real rarity, so it is refused here
    // rather than written into an SO item.
    if (minted.rarity == ItemSchema::RarityUnusual)
    {
        Platform::Print("AddHostMintedItem: refusing rarity 99 (the gold sentinel is not a rarity)\n");
        return false;
    }
    temp.set_rarity(minted.rarity);
    temp.set_quality(minted.quality);

    if (minted.paintKit)
    {
        SetItemAttributeUint32(temp, ItemSchema::AttributeTexturePrefab, minted.paintKit);
        SetItemAttributeUint32(temp, ItemSchema::AttributeTextureSeed, minted.paintSeed);
        SetItemAttributeFloat(temp, ItemSchema::AttributeTextureWear, minted.wear);
    }

    if (minted.statTrakCount >= 0)
    {
        SetItemAttributeUint32(temp, ItemSchema::AttributeKillEater,
            static_cast<uint32_t>(minted.statTrakCount));
        SetItemAttributeUint32(temp, ItemSchema::AttributeKillEaterScoreType,
            minted.musicDefIndex ? 1u : 0u);
    }

    if (minted.tournamentEventId)
    {
        SetItemAttributeUint32(temp, ItemSchema::AttributeTournamentEventId, minted.tournamentEventId);
    }

    if (minted.musicDefIndex)
    {
        SetItemAttributeUint32(temp, ItemSchema::AttributeMusicId, minted.musicDefIndex);
    }

    if (minted.sprayTintId)
    {
        SetItemAttributeUint32(temp, ItemSchema::AttributeSprayTintId, minted.sprayTintId);
    }

    for (size_t slot = 0; slot < minted.stickerKits.size() && slot < 5; slot++)
    {
        if (!minted.stickerKits[slot])
        {
            continue;
        }

        // D5: the slot is bounded above, so the attribute arithmetic cannot
        // walk into an unrelated attribute (273 is the casket reference).
        SetItemAttributeUint32(temp, StickerPlacement::StickerAttribute(static_cast<uint32_t>(slot)),
            minted.stickerKits[slot]);
        SetItemAttributeFloat(temp, StickerPlacement::StickerAttribute(static_cast<uint32_t>(slot), StickerPlacement::StickerAttributeIsWear),
            slot < minted.stickerWears.size() ? minted.stickerWears[slot] : 0.0f);
    }

    CSOEconItem &item = CreateItem(temp);
    NormalizePaintedItem(item);

    // The launcher already holds this item -- the mint bridge's answer put it
    // there before we were called -- but under ITS local id, because the id
    // below is allocated here and it has no way to know it. So its next full
    // rewrite of inventory.txt lists this same physical item under a key we
    // have never seen, and RefreshFromFile has to recognise that as a RE-KEY
    // rather than as a second acquisition. Recording the id is what makes it a
    // candidate; without it every unbox showed up twice in game (and only in
    // game -- the launcher and the database always had one) until a relaunch
    // read the file clean.
    m_hostMintedItemIds.insert(item.id());
    // M24: the host's identity, written into inventory.txt with the item so
    // the launcher binds its row to THIS key by uid instead of by guessing
    // from name, seed and float -- the guess that failed for every knife.
    RememberClientUid(item.id(), minted.clientUid);
    // Got just now: what the client's "Newest" sort ranks by, and what the
    // launcher reads back for an item it has not seen (20 Oct 2026).
    RememberAcquired(item.id(), static_cast<int64_t>(time(nullptr)));

    ToSingleObject(create, item);

    notification.add_item_id(item.id());
    notification.set_request(k_EGCItemCustomizationNotification_UnlockCrate);

    DumpItem("host-minted", item);
    return true;
}
