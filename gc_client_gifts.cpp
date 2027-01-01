// Gifts to the other players in a match.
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

// the server told us who the recipients are, roll the items and ship them
void ClientGC::GiftRoster(GCMessageRead &messageRead)
{
    uint64_t giftItemId = messageRead.ReadUint64();
    uint32_t giftDefIndex = messageRead.ReadUint32();
    uint32_t recipientCount = messageRead.ReadUint32();
    if (!messageRead.IsValid() || recipientCount > MaxGiftRecipients)
    {
        Platform::Print("GiftRoster: malformed message, ignoring\n");
        return;
    }

    std::vector<uint32_t> recipients;
    recipients.reserve(recipientCount);
    for (uint32_t i = 0; i < recipientCount; i++)
    {
        recipients.push_back(messageRead.ReadUint32());
    }

    if (!messageRead.IsValid())
    {
        Platform::Print("GiftRoster: malformed message, ignoring\n");
        return;
    }

    if (giftItemId != m_pendingGift.itemId)
    {
        Platform::Print("GiftRoster: not waiting on gift %llu, ignoring\n", giftItemId);
        return;
    }

    uint64_t jobId = m_pendingGift.jobId;
    m_pendingGift.itemId = 0;
    m_pendingGift.jobId = JobIdInvalid;

    if (recipients.empty())
    {
        // nobody to give to, keep the gift
        Platform::Print("GiftRoster: no eligible recipients, gift %llu not used\n", giftItemId);
        CMsgUseItem response;
        SendMessageToGame(false, k_EMsgGCUseItemResponse, response, jobId);
        return;
    }

    SetWaveTrigger("gift-request");

    // The gift is a crate with a loot list, so its rolls are mints like any
    // other -- and they are mints into OTHER PLAYERS' inventories. The host
    // consumes the package from this player and inserts each rolled item
    // against the recipient the roster named, inside one transaction. Nothing
    // is rolled here and no item payload crosses the game server any more.
    std::vector<uint64_t> giftIds{ giftItemId };
    std::vector<uint64_t> resolvedIds;
    std::vector<uint32_t> fileKeys;
    std::string reason;
    if (!m_inventory.PrepareCraft(giftIds, resolvedIds, fileKeys, reason))
    {
        TellPlayer("That gift could not be opened - " + reason + ".");
        CMsgUseItem response;
        SendMessageToGame(false, k_EMsgGCUseItemResponse, response, jobId);
        return;
    }

    const uint32_t itemsPerRecipient =
        (giftDefIndex == ItemSchema::ItemPalletOfPresents) ? PalletItemsPerRecipient : 1;

    std::string body;
    body += "gift=" + std::to_string(fileKeys.front()) + "\n";
    body += "gift_uid=" + (resolvedIds.empty() ? std::string() : m_inventory.ClientUidOf(resolvedIds.front())) + "\n";  // M24
    uint32_t rolls = 0;
    for (uint32_t accountId : recipients)
    {
        for (uint32_t i = 0; i < itemsPerRecipient; i++)
        {
            body += "recipient=" + std::to_string(accountId) + "\n";
            body += "uid=" + NewClientUid() + "\n";
            rolls++;
        }
    }
    body += "rolls=" + std::to_string(rolls) + "\n";

    PendingMint pending;
    pending.kind = PendingMint::Kind::Gift;
    pending.trigger = "gift-use";
    pending.consumeItemIds = resolvedIds;
    pending.jobId = jobId;
    pending.giftDefIndex = giftDefIndex;
    pending.giftRecipientCount = static_cast<uint32_t>(recipients.size());

    if (!BeginMint("mint_gift", body, std::move(pending)))
    {
        TellPlayer("That gift could not be opened - the launcher is not reachable, so it was not "
                   "used.");
        CMsgUseItem response;
        SendMessageToGame(false, k_EMsgGCUseItemResponse, response, jobId);
    }
}

// The recipient half. It no longer CREATES anything: the items were minted
// into this player's inventory on the host, and they arrive the same way an
// admin spawn does -- the launcher's poll adopts them, rewrites inventory.txt,
// and Inventory::RefreshFromFile hands them to the client. All that is left
// here is the on-screen announcement, which would otherwise wait for that
// round trip.
//
// This is the display-only rule at its plainest: an item this GC did not mint
// is an item this GC only draws.
void ClientGC::GiftDelivery(GCMessageRead &messageRead)
{
    uint32_t senderAccountId = messageRead.ReadUint32();
    uint32_t giftDefIndex = messageRead.ReadUint32();
    uint32_t totalRecipients = messageRead.ReadUint32();
    uint32_t itemCount = messageRead.ReadUint32();
    if (!messageRead.IsValid())
    {
        Platform::Print("GiftDelivery: malformed message, ignoring\n");
        return;
    }

    if (itemCount)
    {
        // A peer (or a game server) running a pre-mint build still attaches
        // serialized items. They are IGNORED, loudly: adopting them would be
        // the forge path this work closed, wearing a friend's name.
        Platform::Print("GiftDelivery: refusing %u attached item payload(s) from %u - items are "
                        "minted on the host now and never travel through the game server\n",
            itemCount, senderAccountId);
    }

    // 7 Oct 2026: the gift's item number arrives from the game server, which
    // had it from another player. Only the three real gift items are shown;
    // anything else is dropped rather than handed to the game. (The server
    // refuses these too -- this is the same check on the receiving side.)
    if (giftDefIndex != ItemSchema::ItemGiftPackage
        && giftDefIndex != ItemSchema::ItemPalletOfPresents
        && giftDefIndex != ItemSchema::ItemAudienceParticipationParcel)
    {
        Platform::Print("GiftDelivery: item %u from %u is not a gift, ignoring\n", giftDefIndex, senderAccountId);
        return;
    }

    SetWaveTrigger("gift-delivery-notify");

    CMsgGCGiftedItems giftedItems;
    giftedItems.set_accountid(senderAccountId);
    giftedItems.set_giftdefindex(giftDefIndex);
    giftedItems.set_max_gifts_possible(1);
    giftedItems.set_num_eligible_recipients(totalRecipients ? totalRecipients : 1);
    giftedItems.add_recipients_accountids(AccountId());
    SendMessageToGame(false, k_EMsgGCGiftedItems, giftedItems);
}
