// Opening a case and trade-up contracts: checked here, then asked of the host (gc_client_mint.cpp).
// Part of the class in gc_client.h; split out of gc_client.cpp on 19 Dec 2026.

#include "stdafx.h"
#include "gc_client.h"
#include "game_stats.h"
#include "graffiti.h"
#include "keyvalue.h"
#include "mint_bridge.h"
#include "networking_shared.h"
#include "random.h"
#include "client_stickers.h"
#include "client_item_prewarm.h"
#include "client_progress.h" // the after-match coach for the stats screen (2 Nov 2026)
#include "cs2_items.h"
#include "item_looks.h"
#include "charm_placement.h" // the main menu's charm (PushMenuCharms, 7 Dec 2026)

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem> // 7 Oct 2026: the price sheet's "has it changed" check

static bool GetItemPaintKitDefIndex(const CSOEconItem &item, const ItemSchema &schema, uint32_t &paintKitDefIndex)
{
    for (const CSOEconItemAttribute &attr : item.attribute())
    {
        if (attr.def_index() == ItemSchema::AttributeTexturePrefab)
        {
            paintKitDefIndex = schema.AttributeUint32(&attr);
            return true;
        }
    }

    return false;
}

static std::string GetItemCollectionId(const CSOEconItem &item, const ItemSchema &schema)
{
    uint32_t paintKitDefIndex = 0;
    if (!GetItemPaintKitDefIndex(item, schema, paintKitDefIndex))
    {
        return {};
    }

    std::vector<std::string> collections;
    if (!schema.GetCollectionsForPaintedItem(item.def_index(), paintKitDefIndex, collections))
    {
        return {};
    }

    std::sort(collections.begin(), collections.end());
    return collections.front();
}

static std::string GetCollectionName(const ItemSchema &schema, std::string_view collectionId)
{
    if (collectionId.empty())
    {
        return "Unknown";
    }

    return schema.GetCollectionDisplayName(collectionId);
}

// The player opens a case: checks the easy things here and asks the host to roll
// it.
void ClientGC::UnlockCrate(GCMessageRead &messageRead)
{
    uint64_t keyId = messageRead.ReadUint64();
    uint64_t crateId = messageRead.ReadUint64();
    if (!messageRead.IsValid())
    {
        Platform::Print("Parsing CMsgGCUnlockCrate failed, ignoring\n");
        return;
    }

    SetWaveTrigger("unlock-request");
    Platform::Print("CASE OPENING %llu with %llu (asking the host)\n", crateId, keyId);

    // Local pre-check only. It cannot decide what the player gets -- it can
    // only decide that asking is pointless, which saves the player a five
    // second stare at the reveal panel the client already opened on the click.
    uint64_t resolvedCrateId = 0;
    uint32_t crateFileKey = 0;
    std::string reason;
    if (!m_inventory.PrepareUnlockCrate(crateId, resolvedCrateId, crateFileKey, reason))
    {
        TellPlayer("That case could not be opened - " + reason
            + ". Press ESC and try again.");
        return;
    }

    PendingMint pending;
    pending.kind = PendingMint::Kind::Unbox;
    pending.trigger = "unlock";
    pending.consumeItemIds.push_back(resolvedCrateId);

    // Cosmetic, and only local: the host consumes the CRATE and nothing else.
    if (const uint64_t ownKeyId = m_inventory.ResolveOwnCaseKey(resolvedCrateId, keyId))
    {
        pending.consumeItemIds.push_back(ownKeyId);
    }

    std::string body;
    body += "crate=" + std::to_string(crateFileKey) + "\n";
    // M24: the host's identity for the crate, when we hold it, so the
    // launcher translates by uid and never by a file key that could alias.
    body += "crate_uid=" + m_inventory.ClientUidOf(resolvedCrateId) + "\n";
    body += "uid=" + NewClientUid() + "\n";

    if (!BeginMint("mint_unbox", body, std::move(pending)))
    {
        TellPlayer("That case could not be opened - the launcher is not reachable, so nothing was "
                   "consumed. Press ESC, make sure CS:GO Project is running, and try again.");
    }
}

void ClientGC::Craft(GCMessageRead &messageRead)
{
    // Trade-up contract message format:
    // int16_t recipe (-2 for trade-up)
    // int16_t itemCount (should be 10)
    // uint64_t itemIds[itemCount]

    int16_t recipe = static_cast<int16_t>(messageRead.ReadUint16());
    int16_t itemCount = static_cast<int16_t>(messageRead.ReadUint16());

    if (!messageRead.IsValid())
    {
        Platform::Print("Parsing CMsgGCCraft header failed, ignoring\n");
        return;
    }

    Platform::Print("TRADE-UP CONTRACT: recipe=%d, itemCount=%d (asking the host)\n", recipe, itemCount);

    // The craft "recipe" id varies between client builds and appears to track the
    // input rarity (-2, 3, 4, 12 have all been observed), so it's not a reliable
    // discriminator. Gate on the input count instead and let the HOST fully
    // validate: 10 is the stock contract, 5 is the custom Covert -> gold one.
    const bool isRedTradeUp = (itemCount == 5);
    SetWaveTrigger(isRedTradeUp ? "tradeup-red-request" : "tradeup-request");

    if (itemCount != 10 && !isRedTradeUp)
    {
        Platform::Print("Craft recipe %d with %d items is not a trade-up, ignoring\n", recipe, itemCount);
        return;
    }

    std::vector<uint64_t> inputItemIds;
    inputItemIds.reserve(itemCount);

    for (int i = 0; i < itemCount; i++)
    {
        uint64_t itemId = messageRead.ReadUint64();
        if (!messageRead.IsValid())
        {
            Platform::Print("Parsing CMsgGCCraft item %d failed, ignoring\n", i);
            return;
        }
        inputItemIds.push_back(itemId);
    }

    std::vector<uint64_t> resolvedIds;
    std::vector<uint32_t> fileKeys;
    std::string reason;
    if (!m_inventory.PrepareCraft(inputItemIds, resolvedIds, fileKeys, reason, /*contractInputs=*/true))
    {
        TellPlayer("That contract could not be fulfilled - " + reason
            + ". Press ESC and try again.");
        return;
    }

    Platform::Print("Input items:\n");
    for (uint64_t itemId : resolvedIds)
    {
        const CSOEconItem *item = m_inventory.GetItem(itemId);
        if (item)
        {
            std::string collectionId = GetItemCollectionId(*item, m_inventory.GetItemSchema());
            Platform::Print("  Item %llu: def_index %u, rarity %u, quality %u, collection %s (%s)\n",
                itemId, item->def_index(), item->rarity(), item->quality(), collectionId.c_str(),
                GetCollectionName(m_inventory.GetItemSchema(), collectionId).c_str());
        }
    }

    PendingMint pending;
    pending.kind = isRedTradeUp ? PendingMint::Kind::RedTradeUp : PendingMint::Kind::TradeUp;
    pending.trigger = isRedTradeUp ? "tradeup-red" : "tradeup";
    pending.consumeItemIds = resolvedIds;

    std::string body;
    for (size_t i = 0; i < fileKeys.size(); i++)
    {
        body += "input=" + std::to_string(fileKeys[i]) + "\n";
        // M24: one uid line per input, in the same order, empty when unknown.
        body += "input_uid=" + (i < resolvedIds.size() ? m_inventory.ClientUidOf(resolvedIds[i]) : std::string()) + "\n";
    }
    body += "uid=" + NewClientUid() + "\n";

    if (!BeginMint("mint_tradeup", body, std::move(pending)))
    {
        TellPlayer("That contract could not be fulfilled - the launcher is not reachable, so nothing "
                   "was consumed. Press ESC, make sure CS:GO Project is running, and try again.");
    }
}
