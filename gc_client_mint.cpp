// Asking the host for items and taking its answer, and the operation shop's redeem.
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

// ===========================================================================
// Host mints
//
// One request in, one response out, and between them the GC does nothing at
// all: no roll, no create, no destroy. Everything below runs on the GC worker
// thread -- BeginMint is called from a message handler and HandleMintResponse
// from GCEvent::MintResponse -- so m_pendingMints needs no lock and every
// SOWave is still built on one thread.
// ===========================================================================

std::string ClientGC::NewClientUid()
{
    // item_instances.client_uid is VARCHAR(32) with a unique index, and it is
    // the database's idempotency key: replaying a mint with the same uid
    // returns the row the first attempt created and consumes nothing. 16 bytes
    // from the OS CSPRNG, so two launches (or two players) cannot collide.
    uint8_t bytes[16];
    Random::SystemBytes(bytes, sizeof(bytes));

    static const char *hex = "0123456789abcdef";
    std::string uid;
    uid.reserve(32);
    for (uint8_t byte : bytes)
    {
        uid.push_back(hex[byte >> 4]);
        uid.push_back(hex[byte & 0xf]);
    }

    return uid;
}

// The operation pages' redeem (9209). What a page waits for
// (operation_store_inspect.js, and the pass page's reveal): the new item in
// the cache, then CMsgGCItemCustomizationNotification with request 9209,
// which client.dll hands Panorama as 'reward_redeemed' with the
// notification's first item id (0x5D66B0); four seconds after the click the
// shop opens that item. A refusal sends no item and no notification, so the
// shop says "Item Not Given", and the reason goes to the player as a text
// message.
void ClientGC::ClientRedeemMissionReward(GCMessageRead &messageRead)
{
    CMsgGCCstrike15_v2_ClientRedeemMissionReward message;
    if (!messageRead.ReadProtobuf(message))
    {
        Platform::Print("Parsing CMsgGCCstrike15_v2_ClientRedeemMissionReward failed, ignoring\n");
        return;
    }

    if (m_inventory.Operation().host)
    {
        RedeemOperationHost(message);
        return;
    }

#ifdef CSGC_CS2_TEST_ITEMS
    // TEST BUILD ONLY (build-game-cs2test.bat, 3 Nov 2026): answered here
    // without the launcher or host -- see Inventory::RedeemOperationTest.
    SetWaveTrigger("operation-redeem-test");

    CMsgSOSingleObject create;
    CMsgGCItemCustomizationNotification notification;
    std::string reason;
    if (!m_inventory.RedeemOperationTest(message, create, notification, reason))
    {
        Platform::Print("operation: TEST BUILD - redeem refused: %s\n", reason.c_str());
        TellPlayer("Operation test build: nothing redeemed - " + reason);
        return;
    }

    SOWave wave;
    wave.Create(create);
    SendWave(wave, /*sendToGameServer=*/true);
    SendOperationChange(); // the balance after the stars came off
    SendMessageToGame(false, k_EMsgGCItemCustomizationNotification, notification);
    NoteWave("redeemed=1");
#else
    Platform::Print("operation: redeem %u of season %u ignored - inventory.txt has no cs_operation block from the host\n",
        message.redeem_id(), message.campaign_id());
    TellPlayer("The Season Pass is not live for you yet - nothing was redeemed.");
#endif
}

// The pass link (6 Nov 2026, PASS_LINK_SPEC.md section 5): one 9209 to the
// host. A pass claim's redeem id is one of the hidden 0-point entries
// (Inventory::PassClaimTier); everything else is an Armory redeem the host
// checks against its own items_game.txt (the entry, its points == cost, the
// balance). Nothing changes here until the answer (HandleMintResponse).
void ClientGC::RedeemOperationHost(const CMsgGCCstrike15_v2_ClientRedeemMissionReward &message)
{
    const ClientOperation::State &operation = m_inventory.Operation();
    // 3 Dec 2026: every "no" also goes to the page (ClientProgress::SetOperationRefused),
    // so it stops waiting at once instead of rolling on for 25 s
    const char pageKind = Inventory::PassClaimTier(message.redeem_id()) ? 'p' : 'a';
    if (!operation.On())
    {
        Platform::Print("operation: redeem %u ignored - the host says the Season Pass is not live\n",
            message.redeem_id());
        TellPlayer("The Season Pass is not live for you yet - nothing was redeemed.");
        ClientProgress::SetOperationRefused(pageKind, "The Season Pass is not live for you yet");
        return;
    }
    if (message.campaign_id() != operation.season)
    {
        Platform::Print("operation: redeem %u asked for season %u, the operation is season %u - ignored\n",
            message.redeem_id(), message.campaign_id(), operation.season);
        TellPlayer("That page belongs to another season - nothing was redeemed.");
        ClientProgress::SetOperationRefused(pageKind, "That page belongs to another season");
        return;
    }

    PendingMint pending;
    std::string body;
    const char *action;
    if (const uint32_t tier = Inventory::PassClaimTier(message.redeem_id()))
    {
        SetWaveTrigger("pass-claim");
        pending.kind = PendingMint::Kind::PassClaim;
        pending.trigger = "pass-claim";
        action = "mint_pass_claim";
        body += "tier=" + std::to_string(tier) + "\n";
        body += "lap=" + std::to_string(operation.lap) + "\n";
        body += "key=" + NewClientUid() + "\n";
        Platform::Print("operation: pass tier %u of lap %u claimed - asking the host\n", tier, operation.lap + 1);
    }
    else
    {
        SetWaveTrigger("operation-redeem");
        pending.kind = PendingMint::Kind::OperationRedeem;
        pending.trigger = "operation-redeem";
        action = "mint_op_redeem";
        body += "season=" + std::to_string(message.campaign_id()) + "\n";
        body += "redeem=" + std::to_string(message.redeem_id()) + "\n";
        body += "cost=" + std::to_string(message.expected_cost()) + "\n";
        body += "uid=" + NewClientUid() + "\n";
        Platform::Print("operation: Armory redeem %u (cost %u, the page's balance %u) - asking the host\n",
            message.redeem_id(), message.expected_cost(), message.redeemable_balance());
    }

    const PendingMint::Kind kind = pending.kind;
    if (!BeginMint(action, body, std::move(pending)))
    {
        TellPlayer(kind == PendingMint::Kind::PassClaim
                ? "That tier could not be claimed - the launcher is not reachable, so nothing was given. "
                  "Start the game from the launcher and try again."
                : "Nothing was redeemed - the launcher is not reachable, so no Stars were spent. "
                  "Start the game from the launcher and try again.");
        ClientProgress::SetOperationRefused(pageKind,
            "The launcher is not reachable. Start the game from the launcher and try again");
    }
}

// A whole unsigned number from a mint answer's line, or nothing (the line is
// absent or not a number).
static std::optional<uint32_t> MintAnswerNumber(const MintBridge::Response &response, const char *key)
{
    const std::string text = response.Value(key);
    uint32_t value = 0;
    const std::from_chars_result parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    if (text.empty() || parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size())
    {
        return std::nullopt;
    }
    return value;
}

#ifdef CSGC_CS2_TEST_ITEMS

// TEST BUILD ONLY (4 Nov 2026): the Battle Pass's drops, given when a tier
// unlocks -- see Inventory::TakePassDropsTest. Asked every refresh tick (from
// SendOperationChange), so a raised "earned" in operation_test.txt pays out
// within half a second; the items go out like the test redeem's, and the
// player gets one line saying what came.
void ClientGC::SendPassDropsTest()
{
    std::vector<CMsgSOSingleObject> creates;
    std::string note;
    if (!m_inventory.TakePassDropsTest(creates, note))
    {
        return;
    }
    if (!creates.empty())
    {
        SOWave wave;
        for (const CMsgSOSingleObject &create : creates)
        {
            wave.Create(create);
        }
        SendWave(wave, /*sendToGameServer=*/true);
        NoteWave("pass-drops=" + std::to_string(creates.size()));
    }
    if (!note.empty())
    {
        TellPlayer(note);
    }
}
#endif

void ClientGC::TellPlayer(const std::string &text)
{
    CMsgGCCStrike15_v2_GC2ClientTextMsg textMsg;
    textMsg.set_id(0);
    textMsg.set_type(0);
    textMsg.set_payload(text);

    SendMessageToGame(false, k_EMsgGCCStrike15_v2_GC2ClientTextMsg, textMsg);
}

// Queues one request. Returns false when the bridge is unavailable, in which
// case NOTHING was queued and the caller must fail the action.
bool ClientGC::BeginMint(const char *action, const std::string &body, PendingMint &&pending)
{
    const uint64_t requestId = m_nextMintRequestId++;
    pending.startedAt = std::chrono::steady_clock::now();  // Phase 0 (M24)

    // Queued BEFORE the send, because MintBridge's IO thread can answer before
    // Send() returns and the response handler must find the entry.
    auto [it, inserted] = m_pendingMints.emplace(requestId, std::move(pending));
    if (!inserted)
    {
        assert(false);
        return false;
    }

    // M24 (Phase 3.5): every mint names the schema this GC rolled the
    // request against, so the host can refuse a request from game files it
    // does not share instead of consuming inputs against them.
    const std::string bodyWithSchema = "schema=" + m_inventory.GetItemSchema().SchemaHash() + "\n" + body;
    if (!MintBridge::Instance().Send(this, requestId, action, bodyWithSchema))
    {
        // Nothing was queued and nothing was consumed. The caller says so to
        // the player; there is no offline path and no local fallback.
        m_pendingMints.erase(it);
        Platform::Print("BeginMint: %s could not be sent - the mint bridge is unavailable\n", action);
        return false;
    }

    Platform::Print("BeginMint: %s request %llu sent to the launcher\n", action, requestId);
    return true;
}

void ClientGC::ReportConsumed(const CMsgSOSingleObject &destroy, const char *reason)
{
    // An SOWave removal carries the whole item, serialised; the id is all the
    // launcher needs, as the inventory.txt FILE KEY (the high 32 bits --
    // PrepareUnlockCrate sends a crate the same way). The GC never learns a
    // database id, and does not here either.
    if (!destroy.has_object_data())
    {
        return;
    }
    CSOEconItem item;
    if (!item.ParseFromString(destroy.object_data()) || item.id() == 0)
    {
        return;
    }
    const uint32_t fileKey = static_cast<uint32_t>(item.id() >> 32);

    std::string body;
    body += "reason=";
    body += reason;
    body += "\nitem=";
    body += std::to_string(fileKey);
    body += '\n';

    if (!MintBridge::Instance().Notify("consume", body))
    {
        // No launcher: the item is gone in-game regardless, and the launcher
        // will find it missing (and, host-backed, keep it) until it is told.
        Platform::Print("ReportConsumed: %s of item %llu (file key %u) could not be reported - "
                        "the mint bridge is unavailable\n",
            reason, static_cast<unsigned long long>(item.id()), fileKey);
        return;
    }
    Platform::Print("ReportConsumed: %s of item %llu (file key %u) reported to the launcher\n",
        reason, static_cast<unsigned long long>(item.id()), fileKey);
}

void ClientGC::FailMint(const PendingMint &pending, const std::string &reason, bool outcomeUnknown)
{
    Platform::Print("Mint %s: %s\n", outcomeUnknown ? "unanswered" : "refused", reason.c_str());

    // M40: "nothing was consumed" is only true when the launcher said no. When
    // it simply did not answer in time the request may still go through, and
    // trying again is what collects the result: the launcher answers a repeat
    // with the original outcome, so nothing is ever used twice.
    if (outcomeUnknown)
    {
        switch (pending.kind)
        {
        case PendingMint::Kind::Unbox:
            TellPlayer("That case is taking longer than usual to open (" + reason
                + "). Press ESC and open it again in a few seconds - if it already went through you "
                  "will get that item, and nothing is used twice.");
            return;

        case PendingMint::Kind::TradeUp:
        case PendingMint::Kind::RedTradeUp:
            TellPlayer("That contract is taking longer than usual (" + reason
                + "). Press ESC and try the same contract again in a few seconds - if it already went "
                  "through you will get that item, and nothing is used twice.");
            return;

        case PendingMint::Kind::PassClaim:
            TellPlayer("That claim is taking longer than usual (" + reason
                + "). Press ESC and claim the tier again in a few seconds - a tier is only ever given once; "
                  "if it already went through, its items arrive with the launcher's next update.");
            return;

        case PendingMint::Kind::OperationRedeem:
            TellPlayer("That Armory redeem is taking longer than usual (" + reason
                + "). Check your inventory and Stars before redeeming again - if it went through, the item "
                  "arrives with the launcher's next update.");
            return;

        default:
            break;  // purchases and gifts: the ordinary answers below, worded for this case
        }
    }

    switch (pending.kind)
    {
    case PendingMint::Kind::Unbox:
        TellPlayer("That case could not be opened - " + reason
            + ". Nothing was consumed. Press ESC and try again.");
        break;

    case PendingMint::Kind::TradeUp:
    case PendingMint::Kind::RedTradeUp:
        TellPlayer("That contract could not be fulfilled - " + reason
            + ". Nothing was consumed. Press ESC and try again.");
        break;

    case PendingMint::Kind::StorePurchase:
    {
        // The client is blocked on this job. Answering failure is what closes
        // the store panel; not answering leaves it spinning forever.
        CMsgGCStorePurchaseInitResponse response;
        response.set_result(0);
        SendMessageToGame(false, k_EMsgGCStorePurchaseInitResponse, response, pending.jobId);
        TellPlayer(outcomeUnknown
            ? "The purchase did not finish in time - " + reason
                + ". Check your launcher inventory before buying again."
            : "The purchase failed - " + reason + ". Nothing was charged.");
        break;
    }

    case PendingMint::Kind::Gift:
    {
        CMsgUseItem response;
        SendMessageToGame(false, k_EMsgGCUseItemResponse, response, pending.jobId);
        TellPlayer(outcomeUnknown
            ? "That gift did not finish in time - " + reason + ". Check your launcher before trying again."
            : "That gift could not be opened - " + reason + ". It was not used.");
        break;
    }

    case PendingMint::Kind::PassClaim:
        TellPlayer("That tier could not be claimed - " + reason + ". Nothing was given.");
        ClientProgress::SetOperationRefused('p', reason);
        break;

    case PendingMint::Kind::OperationRedeem:
        TellPlayer("Nothing was redeemed - " + reason + ". No Stars were spent.");
        ClientProgress::SetOperationRefused('a', reason);
        break;
    }
}

void ClientGC::HandleMintResponse(uint64_t requestId, const std::vector<uint8_t> &buffer)
{
    // XP, ratings, reports, commends and Case Watch (gc_progress.cpp):
    // not mints either.
    if (HandleProgressResponse(requestId, buffer))
    {
        return;
    }

    // The stats screen's numbers travel over the same bridge but are not a
    // mint: nothing is pending, nothing is consumed.
    if (requestId != 0 && requestId == m_gameStatsRequestId)
    {
        m_gameStatsRequestId = 0;
        SetWaveTrigger("game-stats");
        HandleGameStatsResponse(buffer);
        return;
    }

    auto it = m_pendingMints.find(requestId);
    if (it == m_pendingMints.end())
    {
        // A late answer to a request we already gave up on, or a duplicate.
        // Dropping it is right: the pending entry is the only thing that
        // authorises a consume, so nothing can be consumed twice.
        Platform::Print("HandleMintResponse: no pending mint %llu (a late or duplicate answer)\n",
            requestId);
        return;
    }

    const PendingMint pending = std::move(it->second);
    m_pendingMints.erase(it);

    SetWaveTrigger(pending.trigger);

    const MintBridge::Response response = MintBridge::ParseResponse(buffer);
    // Phase 0 (M24): BeginMint -> here is the latency the player sits
    // through; the bridge's own line splits it into queue and exchange.
    Platform::Print("HandleMintResponse: request %llu answered after %lldms (%s, %u pending)\n",
        static_cast<unsigned long long>(requestId),
        static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - pending.startedAt).count()),
        response.ok ? "ok" : "refused", static_cast<unsigned>(m_pendingMints.size()));
    if (!response.ok)
    {
        FailMint(pending, response.error, response.outcomeUnknown);
        return;
    }

    const std::vector<std::string> gcItemLines = response.GcItemLines();

    std::vector<HostMintedItem> minted;
    minted.reserve(gcItemLines.size());
    for (const std::string &line : gcItemLines)
    {
        HostMintedItem item;
        if (!HostMintedItem::Parse(line, item))
        {
            // An answer we cannot read is a mint that failed. Consuming the
            // inputs against an unreadable result would lose them.
            FailMint(pending, "the launcher's answer could not be read");
            return;
        }
        minted.push_back(std::move(item));
    }

    // A gift mints into OTHER players, so an empty item list is its success
    // shape; so is a pass claim's +5 Stars tier, or a tier already claimed
    // (already=1). Everything else must have produced something.
    const bool expectsItems =
        (pending.kind != PendingMint::Kind::Gift && pending.kind != PendingMint::Kind::PassClaim);
    if (expectsItems && minted.empty())
    {
        FailMint(pending, "the host committed nothing");
        return;
    }

    // The host has committed. Consume the local copies of the inputs FIRST --
    // the wave emits every removal before every addition (A5), so the case is
    // gone before its result appears and the grid never holds both.
    SOWave wave;
    std::vector<CMsgSOSingleObject> destroys;
    m_inventory.ConsumeItems(pending.consumeItemIds, destroys);
    for (const CMsgSOSingleObject &destroy : destroys)
    {
        wave.Remove(destroy);
    }

    CMsgGCItemCustomizationNotification notification;
    std::vector<uint64_t> createdIds;
    createdIds.reserve(minted.size());

    for (const HostMintedItem &item : minted)
    {
        // M40: a replayed answer (the launcher sending again a result this
        // process never received) can name an item the launcher has since
        // written into inventory.txt and RefreshFromFile has brought in.
        // Creating it again would show it twice; it is already here.
        if (const uint64_t heldId = m_inventory.ItemIdWithClientUid(item.clientUid))
        {
            Platform::Print("HandleMintResponse: def %u (uid %s) is already in the inventory as %llu; "
                            "not creating it again\n",
                item.defIndex, item.clientUid.c_str(), static_cast<unsigned long long>(heldId));
            // Still the item this click produced, so the reveal shows it.
            notification.add_item_id(heldId);
            notification.set_request(k_EGCItemCustomizationNotification_UnlockCrate);
            createdIds.push_back(heldId);
            continue;
        }

        CMsgSOSingleObject create;
        if (!m_inventory.AddHostMintedItem(item, create, notification))
        {
            // The item EXISTS -- the host committed it -- this client just
            // cannot draw it. Say so rather than pretending nothing happened;
            // the launcher's next write brings it in properly.
            Platform::Print("HandleMintResponse: could not build host-minted def %u locally\n",
                item.defIndex);
            continue;
        }

        wave.Create(create);
        if (notification.item_id_size())
        {
            createdIds.push_back(notification.item_id(notification.item_id_size() - 1));
        }
    }

    SendWave(wave, /*sendToGameServer=*/true);

    // The pass link (6 Nov 2026): the host's balance / earned / lap / claimed
    // after the claim or redeem go into SO 40 BEFORE the notification, so the
    // page that reacts to it already reads the new numbers; and the reveal
    // the operation pages wait for is the 9209 notification.
    const bool operationMint =
        (pending.kind == PendingMint::Kind::OperationRedeem || pending.kind == PendingMint::Kind::PassClaim);
    if (operationMint)
    {
        if (m_inventory.ApplyHostOperationAnswer(MintAnswerNumber(response, "balance"),
                MintAnswerNumber(response, "earned"), MintAnswerNumber(response, "lap"),
                MintAnswerNumber(response, "claimed")))
        {
            SendOperationChange();
        }
        notification.set_request(k_EGCItemCustomizationNotification_ClientRedeemMissionReward);
    }

    if (notification.item_id_size())
    {
        SendMessageToGame(false, k_EMsgGCItemCustomizationNotification, notification);
    }

    NoteWave("minted=" + std::to_string(createdIds.size())
        + " consumed=" + std::to_string(destroys.size()));

    switch (pending.kind)
    {
    case PendingMint::Kind::TradeUp:
    case PendingMint::Kind::RedTradeUp:
        if (!createdIds.empty())
        {
            const CSOEconItem *crafted = m_inventory.GetItem(createdIds.front());
            const ItemInfo *itemInfo = crafted
                ? m_inventory.GetItemSchema().ItemInfoByDefIndex(crafted->def_index())
                : nullptr;

            std::string chatMessage = "Player " + std::to_string(AccountId());
            chatMessage += " has fulfilled a contract and received: ";
            chatMessage += itemInfo ? itemInfo->m_name : "Unknown Item";
            TellPlayer(chatMessage);
        }
        break;

    case PendingMint::Kind::StorePurchase:
    {
        m_transactionId = pending.transactionId;
        m_transactionItemIds = createdIds;

        char url[128]; // url doesn't matter, but it needs to be set
        snprintf(url, sizeof(url),
            "https://checkout.steampowered.com/checkout/approvetxn/%llu/?returnurl=steam",
            static_cast<unsigned long long>(m_transactionId));

        // NOT `response`: that name belongs to the mint bridge's answer in the
        // enclosing scope (MSVC C4456). Harmless today -- the bridge response is
        // finished with by the time this runs -- but this case is exactly where a
        // future change would reach for it (balanceCents lives there), and getting
        // the protobuf instead compiles cleanly.
        CMsgGCStorePurchaseInitResponse purchaseResponse;
        purchaseResponse.set_result(1); // success
        purchaseResponse.set_txn_id(m_transactionId);
        purchaseResponse.set_url(url);
        purchaseResponse.mutable_item_ids()->Assign(
            m_transactionItemIds.begin(), m_transactionItemIds.end());
        SendMessageToGame(false, k_EMsgGCStorePurchaseInitResponse, purchaseResponse,
            pending.jobId);

        // this will run the steam callback
        PostToHost(HostEvent::MicroTransactionResponse, 0, nullptr, 0);
        break;
    }

    case PendingMint::Kind::Gift:
    {
        // The rolls went straight into the recipients' inventories on the
        // host. All that crosses the game server now is the announcement, so
        // the delivery message carries a count of zero and no payload.
        GCMessageWrite deliveryWrite{ k_EMsgNetworkGiftDelivery };
        deliveryWrite.WriteUint32(pending.giftDefIndex);
        deliveryWrite.WriteUint32(0);
        CountWaveMessage(true, k_EMsgNetworkGiftDelivery);
        PostToHost(HostEvent::NetMessage, 0, deliveryWrite.Data(), deliveryWrite.Size());

        CMsgGCGiftedItems giftedItems;
        giftedItems.set_accountid(AccountId());
        giftedItems.set_giftdefindex(pending.giftDefIndex);
        giftedItems.set_max_gifts_possible(pending.giftRecipientCount);
        giftedItems.set_num_eligible_recipients(pending.giftRecipientCount);
        for (uint32_t i = 0; i < pending.giftRecipientCount; i++)
        {
            // The roster is the host's business now; the client only needs a
            // count for its chat line.
            giftedItems.add_recipients_accountids(0);
        }
        SendMessageToGame(false, k_EMsgGCGiftedItems, giftedItems);

        CMsgUseItem useItemResponse;  // not `response` -- see the purchase case above
        SendMessageToGame(false, k_EMsgGCUseItemResponse, useItemResponse, pending.jobId);
        break;
    }

    case PendingMint::Kind::Unbox:
        break;

    case PendingMint::Kind::PassClaim:
    {
        // "You claimed ..." from the host; the Stars tier and an already
        // claimed tier have no reveal, so this line is what the player sees.
        const std::string message = response.Value("message");
        if (!message.empty())
        {
            TellPlayer(message);
        }
        else if (response.Value("already") == "1")
        {
            TellPlayer("That tier was already claimed.");
        }
        break;
    }

    case PendingMint::Kind::OperationRedeem:
        break;
    }

    // Persist right away (like storage-unit ops) so the launcher learns what
    // the game now holds. The launcher already knows -- it is the party that
    // called the host -- so this write is recognised by client_uid rather than
    // adopted as a new file-sourced item, and produces no import->push echo.
    m_inventory.WriteToFile();
}
