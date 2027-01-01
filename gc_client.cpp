// The player's GC: takes every message from the game (HandleMessage) and
// answers. Also welcome, equip, stickers applied, item deleted, inventory read
// again.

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

ClientGC::ClientGC(uint64_t steamId)
    : m_steamId{ steamId }
    , m_inventory{ steamId }
{
    // also called from ServerGC's constructor
    Graffiti::Initialize();

    // Whose kills and deaths the replay bar marks (client_progress.h)
    ClientProgress::SetOwnAccount(static_cast<uint32_t>(steamId & 0xffffffff));

    // Reads csgo_gc/mint_bridge.txt. A missing file is not fatal here -- it is
    // fatal per ACTION, which is the whole point: the player still gets a menu,
    // and the first thing they try to unbox says why it cannot happen.
    MintBridge::Instance().Configure();

    // XP, rank and commends from the last start, until the host answers (gc_progress.cpp)
    LoadProfileCache();

    // CS2-mesh skins' overlay models (client_stickers.cpp), from items_game
    {
        std::vector<ClientStickers::Overlay> overlays;
        for (const PaintKitOverlay &kit : m_inventory.GetItemSchema().PaintKitOverlays())
        {
            overlays.push_back(ClientStickers::Overlay{ kit.paintKit, kit.model, kit.material });
        }
        ClientStickers::SetOverlays(std::move(overlays));
    }

    // CS2-mesh skins' own composite inputs (cs2_items.cpp), from items_game
    Cs2Items::SetCompositeNames(m_inventory.GetItemSchema().PaintKitCompositeNames());
    // ... and the per-seed colour variants of CS2 kits like Heat Treated (cs2_items.cpp)
    Cs2Items::SetSeedVariants(m_inventory.GetItemSchema().PaintKitSeedVariants());

    StartThread();

    Platform::Print("ClientGC spawned for user %llu\n", steamId);

    PingLauncher();  // M24: tell the launcher a game holds this inventory now
}

void ClientGC::PingLauncher()
{
    // Fire-and-forget on the bridge's own thread; a launcher that is not
    // running simply does not answer, and the next ping re-reads the pairing
    // file if it has changed (Exchange re-reads on a refused connect).
    MintBridge::Instance().Notify("ping", std::string());
}

ClientGC::~ClientGC()
{
    StopThread();
    // After the worker has stopped, so nothing can queue a new request for
    // this GC once the bridge has forgotten it.
    MintBridge::Instance().ForgetGC(this);
    // 7 Oct 2026: the bridge's thread is stopped HERE, while the process is
    // still whole, instead of being left to the very end of the process. Left
    // that late, Windows may already have killed the thread in the middle of
    // its work, and the clean-up then waits for ever on a lock nobody will
    // release -- the game hangs on exit. Shutdown cuts short a request that
    // is on its way and keeps unsent notices for the next launcher (see
    // MintBridge::Shutdown), so this does not hold the exit up either.
    MintBridge::Instance().Shutdown();
    Platform::Print("ClientGC destroyed\n");
}

// Phase 1: one GC event in, one wave out.
//
// Every message this GC sends the game originates in one of these four
// dispatches, so wrapping them is the whole instrumentation -- no call site has
// to remember anything, and a handler added tomorrow is covered the day it is
// written. Handlers that know a better name for what they are doing call
// SetWaveTrigger; everything else is named after the message that arrived.
void ClientGC::HandleEvent(GCEvent type, uint64_t id, const std::vector<uint8_t> &buffer)
{
    switch (type)
    {
    case GCEvent::Message:
        BeginWave("client-msg");
        HandleMessage(static_cast<uint32_t>(id), buffer.data(), static_cast<uint32_t>(buffer.size()));
        break;

    case GCEvent::NetMessage:
        BeginWave("server-msg");
        HandleNetMessage(buffer.data(), static_cast<uint32_t>(buffer.size()));
        break;

    case GCEvent::SOCacheRequest:
        BeginWave("cache-subscribe");
        HandleSOCacheRequest();
        break;

    case GCEvent::InventoryRefresh:
        BeginWave("refresh");
        HandleInventoryRefresh();
        break;

    case GCEvent::MintResponse:
        BeginWave("mint-response");
        HandleMintResponse(id, buffer);
        break;

    default:
        assert(false);
        break;
    }

    EndWave();

    // whatever the event changed (an equip, a sticker applied or scraped, a
    // launcher write): the match sees the placements as they are now
    UpdateStickerSheet(false);
}

// Every message from the game comes in here and is sent to the function that
// answers it.
void ClientGC::HandleMessage(uint32_t type, const void *data, uint32_t size)
{
    GCMessageRead messageRead{ type, data, size };
    if (!messageRead.IsValid())
    {
        assert(false);
        return;
    }

    if (messageRead.IsProtobuf())
    {
        switch (messageRead.TypeUnmasked())
        {
        case k_EMsgGCClientHello:
            OnClientHello(messageRead);
            break;

        case k_EMsgGCAdjustItemEquippedState:
            AdjustItemEquippedState(messageRead);
            break;

        // C2 (2026-09-11): the weapon shuffle's two messages. The game sends
        // AdjustEquipSlots at round start with the (class, slot, item) it
        // picked from the player's shuffle lists, and the Multi form when it
        // re-equips a whole team's loadout by item id alone.
        case k_EMsgGCAdjustEquipSlots:
            AdjustEquipSlots(messageRead);
            break;

        case k_EMsgGCAdjustItemEquippedStateMulti:
            AdjustItemEquippedStateMulti(messageRead);
            break;

        case k_EMsgGCCStrike15_v2_ClientPlayerDecalSign:
            ClientPlayerDecalSign(messageRead);
            break;

        case k_EMsgGCUseItemRequest:
            UseItemRequest(messageRead);
            break;

        case k_EMsgGCCStrike15_v2_ClientRequestJoinServerData:
            ClientRequestJoinServerData(messageRead);
            break;

        // The in-game CS:GO Project Stats screen asking for its numbers.
        // XP, ratings, reports, commends and Case Watch (gc_progress.cpp)
        case k_EMsgGCCStrike15_v2_ClientReportPlayer:
            ClientReportPlayer(messageRead);
            break;

        case k_EMsgGCCStrike15_v2_ClientCommendPlayer:
            ClientCommendPlayer(messageRead);
            break;

        case k_EMsgGCCStrike15_v2_ClientCommendPlayerQuery:
            ClientCommendPlayerQuery(messageRead);
            break;

        case k_EMsgGCCStrike15_v2_ClientRequestPlayersProfile:
            ClientRequestPlayersProfile(messageRead);
            break;

        case k_EMsgGCCStrike15_v2_PlayerOverwatchCaseUpdate:
            OverwatchCaseUpdate(messageRead);
            break;

        case k_EMsgGCCStrike15_v2_PlayerOverwatchCaseStatus:
            OverwatchCaseStatus(messageRead);
            break;

        // Looking to Play, linked to the launcher's list (gc_lfp.cpp)
        case k_EMsgGCCStrike15_v2_Party_Register:
            PartyRegister(messageRead);
            break;

        case k_EMsgGCCStrike15_v2_Party_Unregister:
            PartyUnregister(messageRead);
            break;

        case k_EMsgGCCStrike15_v2_Party_Search:
            PartySearch(messageRead);
            break;

        case k_EMsgGCCStrike15_ClientDeepStats:
            ClientDeepStats(messageRead);
            break;

        case k_EMsgGCSetItemPositions:
            SetItemPositions(messageRead);
            break;

        case k_EMsgGCCStrike15_v2_Client2GCEconPreviewDataBlockRequest:
            EconPreviewDataBlockRequest();
            break;

        case k_EMsgGCApplySticker:
            ApplySticker(messageRead);
            break;

        case k_EMsgGCStoreGetUserData:
            StoreGetUserData(messageRead);
            break;

        case k_EMsgGCStorePurchaseInit:
            StorePurchaseInit(messageRead);
            break;

        case k_EMsgGCStorePurchaseFinalize:
            StorePurchaseFinalize(messageRead);
            break;

        case k_EMsgGCCasketItemAdd:
            CasketItemAdd(messageRead);
            break;

        case k_EMsgGCCasketItemExtract:
            CasketItemExtract(messageRead);
            break;

        case k_EMsgGCCasketItemLoadContents:
            CasketItemLoadContents(messageRead);
            break;

        // The operation pages' redeem (9209: campaign_id = season, redeem_id,
        // expected_cost, the page's redeemable_balance): the Armory shop and
        // the pass page's Claim. With the host's cs_operation block (the pass
        // link, 6 Nov 2026) it goes to the host through the mint bridge
        // (mint_op_redeem / mint_pass_claim); without it only the TEST build
        // answers, by itself (Inventory::RedeemOperationTest).
        case k_EMsgGCCStrike15_v2_ClientRedeemMissionReward:
            ClientRedeemMissionReward(messageRead);
            break;

        default:
            Platform::Print("ClientGC::HandleMessage: unhandled protobuf message %s\n",
                MessageName(messageRead.TypeUnmasked()));
            break;
        }
    }
    else
    {
        switch (messageRead.TypeUnmasked())
        {
        case k_EMsgGCDelete:
            DeleteItem(messageRead);
            break;

        case k_EMsgGCUnlockCrate:
            UnlockCrate(messageRead);
            break;

        case k_EMsgGCCraft:
            Craft(messageRead);
            break;

        case k_EMsgGCNameItem:
            NameItem(messageRead);
            break;

        case k_EMsgGCNameBaseItem:
            NameBaseItem(messageRead);
            break;

        case k_EMsgGCRemoveItemName:
            RemoveItemName(messageRead);
            break;

        default:
            Platform::Print("ClientGC::HandleMessage: unhandled struct message %s\n",
                MessageName(messageRead.TypeUnmasked()));
            break;
        }
    }
}

void ClientGC::HandleNetMessage(const void *data, uint32_t size)
{
    // pass 0 as type so it gets parsed from the message
    GCMessageRead messageRead{ 0, data, size };
    if (!messageRead.IsValid())
    {
        assert(false);
        return;
    }

    if (messageRead.IsProtobuf())
    {
        switch (messageRead.TypeUnmasked())
        {
        case k_EMsgGC_IncrementKillCountAttribute:
            IncrementKillCountAttribute(messageRead);
            return;
        }
    }
    else if (messageRead.TypeUnmasked() == k_EMsgNetworkGiftRoster)
    {
        GiftRoster(messageRead);
        return;
    }
    else if (messageRead.TypeUnmasked() == k_EMsgNetworkGiftDelivery)
    {
        GiftDelivery(messageRead);
        return;
    }
    else if (messageRead.TypeUnmasked() == k_EMsgNetworkStickerSheets)
    {
        StickerSheets(messageRead);
        return;
    }
    else if (messageRead.TypeUnmasked() == k_EMsgNetworkItemLooks)
    {
        ReceiveItemLooks(messageRead);
        return;
    }
    else if (messageRead.TypeUnmasked() == k_EMsgNetworkVoucherNeeded)
    {
        // 10 Nov 2026: the game server is holding our equipped items back
        // because no voucher it has covers them. Re-send the one we have (if
        // the first copy never arrived, this alone fixes it) and ask the
        // launcher for a fresh one; when it lands in inventory.txt the
        // refresh tick sends it (HandleInventoryRefresh), and the server
        // replays the held-back items under it.
        const auto now = std::chrono::steady_clock::now();
        if (now - m_lastVoucherAsk < std::chrono::seconds{ 10 })
        {
            return;
        }
        m_lastVoucherAsk = now;
        m_republishOnNextVoucher = true;
        Platform::Print("ClientGC: the server is holding our items back for want of a voucher - "
                        "re-sending it and asking the launcher for a fresh one\n");
        SendVoucher();
        if (MintBridge::Instance().Available())
        {
            MintBridge::Instance().Notify("voucher_refresh", std::string());
        }
        return;
    }

    Platform::Print("ClientGC::HandleNetMessage: unhandled protobuf message %s\n",
        MessageName(messageRead.TypeUnmasked()));
}

void ClientGC::HandleSOCacheRequest()
{
    // The voucher goes first, on the same reliable channel, so the server
    // holds it before the cache it vouches for arrives (voucher.h).
    SendVoucher();

    CMsgSOCacheSubscribed message;
    m_inventory.BuildCacheSubscription(message, ProfileLevel(), true);

    PostToGameServer(k_ESOMsg_CacheSubscribed, message);

    // and, after it on the same channel, the exact placements of its stickers
    UpdateStickerSheet(true);
}

// The host's signed inventory voucher, as read from inventory.txt, to the
// game server. Not a protobuf: the text is the payload. Nothing here reads
// it -- this client is the courier, the server is the judge. Sent with no
// voucher at all when the launcher wrote none, so the server sees an
// unsigned client rather than a silent one.
void ClientGC::SendVoucher()
{
    const std::string &voucher = m_inventory.Voucher();
    GCMessageWrite write{ k_EMsgNetworkVoucher };
    write.WriteUint32(static_cast<uint32_t>(voucher.size()));
    write.WriteData(voucher.data(), static_cast<uint32_t>(voucher.size()));
    PostToHost(HostEvent::NetMessage, 0, write.Data(), write.Size());
}

// The custom operation's cache object (SO type 40, client_operation.h) when
// the state behind it changed: a launcher write of inventory.txt, an edit of
// the test file, a test redeem. A wave like every other delta, but kept to
// the CLIENT (sendToGameServer false, as the casket-contents path does): the
// game server's copy of the cache never carries type 40 and server.dll has
// no such type.
void ClientGC::SendOperationChange()
{
#ifdef CSGC_CS2_TEST_ITEMS
    SendPassDropsTest(); // first: a drop's +Stars ride in the update below
#endif
    CMsgSOSingleObject destroy;
    CMsgSOSingleObject update;
    CMsgSOSingleObject create;
    if (!m_inventory.TakeOperationChange(destroy, update, create))
    {
        return;
    }
    SOWave wave; // each piece is a no-op when empty
    wave.Remove(destroy);
    wave.Update(update);
    wave.Create(create);
    SendWave(wave, /*sendToGameServer=*/false);
    NoteWave("operation");
}

// Adopts items the launcher wrote to inventory.txt while the game is running
// (admin spawns, trades, ...) and pushes them to the client live, exactly like
// an unboxed item. Also retires case keys the launcher no longer writes (all
// cases of that type used up). See Inventory::RefreshFromFile for why other
// launcher-side removals/updates are deferred to the next session.
void ClientGC::HandleInventoryRefresh()
{
    // XP, ratings and Case Watch (gc_progress.cpp)
    ProgressTick();

    // the equipped guns' charms, for the main menu's agent (every 2 s: 4 ticks of 500 ms)
    if (++m_menuCharmTicks >= 4)
    {
        m_menuCharmTicks = 0;
        PushMenuCharms();
    }

    // M24: ~30 s at the 500 ms tick.
    if (++m_pingTicks >= 60)
    {
        m_pingTicks = 0;
        PingLauncher();
    }
    // CS:GO Project Stats: once the game has been sent its matches, look
    // every five minutes (600 ticks of 500 ms) for a match analysed since,
    // so a match just played shows without restarting the game.
    if (m_gameStatsRangeAnswered && ++m_gameStatsTicks >= 600)
    {
        m_gameStatsTicks = 0;
        RequestGameStats();
    }
    // 7 Oct 2026: a gift waiting on the server's list of players used to wait
    // for ever if the answer never came (the connection dropped, there was no
    // server at all, or the server's gift limit threw the request away), and
    // every later gift then said "another gift is already pending" until the
    // game was restarted. It is given up after ten seconds, or as soon as
    // there is no server session, and the game is answered so its own wait
    // ends too. Nothing has been used at this point: the gift is only
    // consumed after the host has rolled it.
    if (m_pendingGift.itemId
        && (!ServerSessionActive()
            || std::chrono::steady_clock::now() - m_pendingGift.startedAt > std::chrono::seconds{ 10 }))
    {
        Platform::Print("Gift %llu: the server never sent its list of players, giving up on it (not used)\n",
            m_pendingGift.itemId);
        const uint64_t jobId = m_pendingGift.jobId;
        m_pendingGift.itemId = 0;
        m_pendingGift.jobId = JobIdInvalid;

        CMsgUseItem response;
        SendMessageToGame(false, k_EMsgGCUseItemResponse, response, jobId);
    }

    // The "new" tag's grace period is swept here rather than on a timer of its
    // own: this tick already exists, already runs on the GC worker, and runs
    // often enough (500ms) that the tag retires within one tick of expiring.
    //
    // Dormant unless new_item_acknowledge_seconds is raised above its default
    // of 0. The tag was never what kept an item out of a storage unit or a
    // contract -- quality was, see Inventory::NormalizePaintedItem -- so by
    // default the badge is left to the client to clear.
    {
        CMsgSOMultipleObjects acknowledged;
        std::vector<CMsgItemAcknowledged> acknowledgements;
        if (m_inventory.AcknowledgeNewItems(/*agedOnly=*/true, acknowledged, acknowledgements))
        {
            SendAcknowledgements(acknowledgements);
            SendMessageToGame(true, k_ESOMsg_UpdateMultiple, acknowledged);
        }
    }

    std::vector<CMsgSOSingleObject> creates;
    std::vector<CMsgSOSingleObject> destroys;
    const bool refreshed = m_inventory.RefreshFromFile(creates, destroys);

    // A new voucher (the launcher rewrote the file after the host answered a
    // save: a mint, a trade, a grant) is sent on its own. When the ITEMS it
    // covers changed, the cache is published again under it too, so an item
    // the server had to hold back until the host vouched for it (a mint's
    // Create reaches the server before the save that vouches for it) shows
    // up as soon as the host has. A timed refresh with the same items sends
    // only the voucher: re-publishing the cache would have the server hand
    // the game a loadout it already has. Only with a server to send to: the
    // connect handshake sends both anyway.
    bool entriesChanged = false;
    if (m_inventory.TakeVoucherChanged(entriesChanged) && ServerSessionActive())
    {
        if (entriesChanged || m_republishOnNextVoucher)
        {
            Platform::Print(entriesChanged
                    ? "ClientGC: voucher covers different items, re-publishing the cache under it\n"
                    : "ClientGC: the fresh voucher the server asked for is here, re-publishing the cache under it\n");
            m_republishOnNextVoucher = false;
            HandleSOCacheRequest();
        }
        else
        {
            Platform::Print("ClientGC: voucher refreshed, sending it\n");
            SendVoucher();
        }
    }

    // The custom operation's stars and balance, when the launcher's write
    // (or, in a test build, an edit of operation_test.txt) changed them.
    SendOperationChange();

    if (!refreshed)
    {
        return;
    }

    // A5: DESTROYS FIRST.
    //
    // A re-key (RefreshFromFile's C3 path) emits Destroy(old) + Create(new) for
    // one physical item. Sending every create before every destroy left the SO
    // cache holding both copies for the length of the loop -- and if the item
    // was equipped, the client re-resolved the loadout against an inventory
    // that briefly contained the weapon twice, which is what re-applies a skin
    // mid-round. Removing the old identity before introducing the new one
    // leaves a momentary gap instead, which is the ordinary semantics of a
    // delete followed by a create and is what the cache is built for.
    //
    // A5's ordering rule, now enforced by the wave rather than by this loop:
    // every removal is emitted before every addition. That is what stops a
    // re-key (Destroy(old) + Create(new) for ONE physical item) leaving the
    // cache holding both copies -- with an equipped weapon that meant the
    // loadout re-resolving against an inventory that briefly contained the same
    // gun twice, which is the mid-round skin re-apply A5 was written to stop.
    //
    // A5 also declined to BATCH these into one CMsgSOMultipleObjects, on the
    // grounds that nothing here could verify the client honours
    // objects_added/objects_removed. That caution is now vindicated in the
    // strongest possible way: those fields do not exist. CMsgSOMultipleObjects
    // carries objects_modified and nothing else (gcsdk_gcmessages.proto), so
    // creates and destroys are individual messages in this protocol, full stop.
    SOWave wave;
    for (const CMsgSOSingleObject &destroy : destroys)
    {
        wave.Remove(destroy);
    }
    for (const CMsgSOSingleObject &create : creates)
    {
        wave.Create(create);
    }

    // The trigger names the CAUSE, which is what makes the log answer "why did
    // the grid flash while I was standing still?".
    if (!destroys.empty() && !creates.empty())
    {
        SetWaveTrigger("refresh-rekey");
    }
    else if (!creates.empty())
    {
        SetWaveTrigger("refresh-adopt");
    }
    else
    {
        SetWaveTrigger("refresh-remove");
    }
    NoteWave("adds=" + std::to_string(creates.size()) + " removes=" + std::to_string(destroys.size()));

    SendWave(wave, /*sendToGameServer=*/true);
}

void ClientGC::SendMessageToGame(bool sendToGameServer, uint32_t type,
    const google::protobuf::MessageLite &message, uint64_t jobId)
{
    GCMessageWrite messageWrite{ type, message, jobId };

    if (sendToGameServer && ServerSessionActive())
    {
        CountWaveMessage(true, type);
        PostToHost(HostEvent::NetMessage, 0, messageWrite.Data(), messageWrite.Size());
    }

    CountWaveMessage(false, type);
    PostToHost(HostEvent::Message, messageWrite.TypeMasked(), messageWrite.Data(), messageWrite.Size());
}

void ClientGC::PostToGameServer(uint32_t type, const google::protobuf::MessageLite &message)
{
    // Phase 3: in the menu there is nobody to send to, and producing the
    // message anyway costs a copy on this thread and a dispatch on the game's.
    // The cache subscription is the one exception -- it IS the thing that
    // establishes the session's view of us -- and it is only ever sent in
    // response to a server asking, so it can never be skipped here.
    if (type != k_ESOMsg_CacheSubscribed && !ServerSessionActive())
    {
        return;
    }

    GCMessageWrite messageWrite{ type, message, JobIdInvalid };
    CountWaveMessage(true, type);
    PostToHost(HostEvent::NetMessage, 0, messageWrite.Data(), messageWrite.Size());
}

void ClientGC::PostToClient(uint32_t type, const google::protobuf::MessageLite &message, uint64_t jobId)
{
    GCMessageWrite messageWrite{ type, message, jobId };
    CountWaveMessage(false, type);
    PostToHost(HostEvent::Message, messageWrite.TypeMasked(), messageWrite.Data(), messageWrite.Size());
}

constexpr uint32_t MakeAddress(uint32_t v1, uint32_t v2, uint32_t v3, uint32_t v4)
{
    return v4 | (v3 << 8) | (v2 << 16) | (v1 << 24);
}

static void BuildCSWelcome(CMsgCStrike15Welcome &message)
{
    // mikkotodo cleanup dox
    message.set_store_item_hash(136617352);
    message.set_timeplayedconsecutively(0);
    message.set_time_first_played(1329845773);
    message.set_last_time_played(1680260376);
    message.set_last_ip_address(MakeAddress(127, 0, 0, 1));
}

void ClientGC::BuildMatchmakingHello(CMsgGCCStrike15_v2_MatchmakingGC2ClientHello &message)
{
    message.set_account_id(AccountId());

    // this is the state of csgo matchmaking in 2024
    message.mutable_global_stats()->set_players_online(0);
    message.mutable_global_stats()->set_servers_online(0);
    message.mutable_global_stats()->set_players_searching(0);
    message.mutable_global_stats()->set_servers_available(0);
    message.mutable_global_stats()->set_ongoing_matches(0);
    message.mutable_global_stats()->set_search_time_avg(0);

    // don't write search_statistics

    message.mutable_global_stats()->set_main_post_url("");

    // bullshit
    message.mutable_global_stats()->set_required_appid_version(13881); // 1.38.8.1
    message.mutable_global_stats()->set_pricesheet_version(1680057676); // mikkotodo revisit
    message.mutable_global_stats()->set_twitch_streams_version(2);
    message.mutable_global_stats()->set_active_tournament_eventid(20);
    message.mutable_global_stats()->set_active_survey_id(0);
    message.mutable_global_stats()->set_required_appid_version2(13881); // 1.38.8.1 (csgo s2)

    message.set_vac_banned(GetConfig().VacBanned());
    message.mutable_commendation()->set_cmd_friendly(GetConfig().CommendedFriendly());
    message.mutable_commendation()->set_cmd_teaching(GetConfig().CommendedTeaching());
    message.mutable_commendation()->set_cmd_leader(GetConfig().CommendedLeader());
    message.set_player_level(GetConfig().Level());
    message.set_player_cur_xp(GetConfig().Xp());

    // The real level, XP, rating and commends once the host has answered
    // (2 Nov 2026, gc_progress.cpp). config.txt's numbers until then.
    FillProfileHello(message);
}

void ClientGC::BuildClientWelcome(CMsgClientWelcome &message, const CMsgCStrike15Welcome &csWelcome,
    const CMsgGCCStrike15_v2_MatchmakingGC2ClientHello &matchmakingHello)
{
    // mikkotodo remove dox
    message.set_version(0); // this is accurate
    message.set_game_data(csWelcome.SerializeAsString());
    m_inventory.BuildCacheSubscription(*message.add_outofdate_subscribed_caches(), ProfileLevel(), false);
    message.mutable_location()->set_latitude(65.0133006f);
    message.mutable_location()->set_longitude(25.4646212f);
    message.mutable_location()->set_country("FI"); // finland
    message.set_game_data2(matchmakingHello.SerializeAsString());
    message.set_rtime32_gc_welcome_timestamp(static_cast<uint32_t>(time(nullptr)));
    message.set_currency(2); // euros
    message.set_txn_country_code("FI"); // finland
}

// Sends the player's rating and rank to the game, or nothing while they are in
// placements.
void ClientGC::SendRankUpdate()
{
    CMsgGCCStrike15_v2_ClientGCRankUpdate message;

    PlayerRankingInfo *rank = message.add_rankings();
    rank->set_account_id(AccountId());
    // The CS:GO Project rating itself once the host has answered; 0 in
    // placements. The menus show it as "B2 · 1640" (pbin_ranks_xp.py).
    rank->set_rank_id(m_profile.known ? (m_profile.ratingShown ? m_profile.rating : 0) : GetConfig().CompetitiveRank());
    rank->set_wins(m_profile.known ? m_profile.matches : GetConfig().CompetitiveWins());
    rank->set_rank_type_id(RankTypeCompetitive);

    rank = message.add_rankings();
    rank->set_account_id(AccountId());
    rank->set_rank_id(m_profile.known ? (m_profile.ratingWingmanShown ? m_profile.ratingWingman : 0) : GetConfig().WingmanRank());
    rank->set_wins(m_profile.known ? m_profile.matchesWingman : GetConfig().WingmanWins());
    rank->set_rank_type_id(RankTypeWingman);

    rank = message.add_rankings();
    rank->set_account_id(AccountId());
    rank->set_rank_id(GetConfig().DangerZoneRank());
    rank->set_wins(GetConfig().DangerZoneWins());
    rank->set_rank_type_id(RankTypeDangerZone);

    SendMessageToGame(false, k_EMsgGCCStrike15_v2_ClientGCRankUpdate, message);
}

// The game says hello when it starts: answers with a welcome and the player's
// items.
void ClientGC::OnClientHello(GCMessageRead &messageRead)
{
    SetWaveTrigger("client-hello");

    CMsgClientHello hello;
    if (!messageRead.ReadProtobuf(hello))
    {
        Platform::Print("Parsing CMsgClientHello failed, ignoring\n");
        return;
    }

    // we don't care about anything in this message, just reply
    CMsgCStrike15Welcome csWelcome;
    BuildCSWelcome(csWelcome);

    CMsgGCCStrike15_v2_MatchmakingGC2ClientHello mmHello;
    BuildMatchmakingHello(mmHello);

    CMsgClientWelcome clientWelcome;
    BuildClientWelcome(clientWelcome, csWelcome, mmHello);

    SendMessageToGame(false, k_EMsgGCClientWelcome, clientWelcome);

    // the real gc sends this a bit later when it has more info to put on it
    // however we have everything at our fingertips so send it right away
    // mikkotodo is this even needed? k_EMsgGCClientWelcome should have it all already
    SendMessageToGame(false, k_EMsgGCCStrike15_v2_MatchmakingGC2ClientHello, mmHello);

    // send all ranks here as well, it's a bit back and forth with real gc
    SendRankUpdate();
}

// The game says an item was put on or taken off.
void ClientGC::AdjustItemEquippedState(GCMessageRead &messageRead)
{
    SetWaveTrigger("equip");

    CMsgAdjustItemEquippedState message;
    if (!messageRead.ReadProtobuf(message))
    {
        Platform::Print("Parsing CMsgAdjustItemEquippedState failed, ignoring\n");
        return;
    }

    CMsgSOMultipleObjects update;
    if (!m_inventory.EquipItem(message.item_id(), message.new_class(), message.new_slot(), update))
    {
        // no change
        assert(false);
        return;
    }

    // Equipping is another "the player is in their loadout" signal, alongside
    // the inventory panel positioning items, inspecting one, and opening a
    // storage unit. Retire outstanding "new" tags in the same update if the
    // grace period is enabled. No-op at the default of 0.
    {
        std::vector<CMsgItemAcknowledged> acknowledgements;
        m_inventory.AcknowledgeNewItems(/*agedOnly=*/false, update, acknowledgements);
        SendAcknowledgements(acknowledgements);
    }

    // let the gameserver know, too
    SendMessageToGame(true, k_ESOMsg_UpdateMultiple, update);
}

// The game moves an item to a slot, or empties the slot.
void ClientGC::AdjustEquipSlots(GCMessageRead &messageRead)
{
    SetWaveTrigger("equip");

    CMsgAdjustEquipSlots message;
    if (!messageRead.ReadProtobuf(message))
    {
        Platform::Print("Parsing CMsgAdjustEquipSlots failed, ignoring\n");
        return;
    }

    CMsgSOMultipleObjects update;
    int applied = 0;
    for (const CMsgAdjustEquipSlot &slot : message.slots())
    {
        // item_id 0 means "this slot is now empty", which is what EquipItem
        // does with an id of 0 (unequip whatever is there).
        if (m_inventory.EquipItem(slot.item_id(), slot.class_id(), slot.slot_id(), update))
        {
            applied++;
        }
    }
    Platform::Print("AdjustEquipSlots: %d of %d slot(s) applied (shuffle)\n", applied, message.slots_size());
    if (applied == 0)
    {
        return;
    }

    {
        std::vector<CMsgItemAcknowledged> acknowledgements;
        m_inventory.AcknowledgeNewItems(/*agedOnly=*/false, update, acknowledgements);
        SendAcknowledgements(acknowledgements);
    }

    SendMessageToGame(true, k_ESOMsg_UpdateMultiple, update);
}

// The same for several items at once.
void ClientGC::AdjustItemEquippedStateMulti(GCMessageRead &messageRead)
{
    SetWaveTrigger("equip");

    CMsgAdjustItemEquippedStateMulti message;
    if (!messageRead.ReadProtobuf(message))
    {
        Platform::Print("Parsing CMsgAdjustItemEquippedStateMulti failed, ignoring\n");
        return;
    }

    // Items only, no slots: the slot comes from the schema's
    // item_sub_position for the item's definition (C2, ItemInfo::m_loadoutSlot).
    CMsgSOMultipleObjects update;
    int applied = 0, unknown = 0;
    const auto equipList = [&](const auto &itemIds, uint32_t classId) {
        for (const uint64_t itemId : itemIds)
        {
            const CSOEconItem *item = m_inventory.GetItem(itemId);
            const ItemInfo *info = item ? m_inventory.GetItemSchema().ItemInfoByDefIndex(item->def_index()) : nullptr;
            if (!info || info->m_loadoutSlot < 0)
            {
                unknown++;
                continue;
            }
            if (m_inventory.EquipItem(itemId, classId, static_cast<uint32_t>(info->m_loadoutSlot), update))
            {
                applied++;
            }
        }
    };
    equipList(message.t_equips(), 2);
    equipList(message.ct_equips(), 3);
    equipList(message.noteam_equips(), 0);
    Platform::Print("AdjustItemEquippedStateMulti: %d applied, %d with no known slot\n", applied, unknown);
    if (applied == 0)
    {
        return;
    }

    {
        std::vector<CMsgItemAcknowledged> acknowledgements;
        m_inventory.AcknowledgeNewItems(/*agedOnly=*/false, update, acknowledgements);
        SendAcknowledgements(acknowledgements);
    }

    SendMessageToGame(true, k_ESOMsg_UpdateMultiple, update);
}

void ClientGC::ClientPlayerDecalSign(GCMessageRead &messageRead)
{
    CMsgGCCStrike15_v2_ClientPlayerDecalSign message;
    if (!messageRead.ReadProtobuf(message))
    {
        Platform::Print("Parsing CMsgGCCStrike15_v2_ClientPlayerDecalSign failed, ignoring\n");
        return;
    }

    if (!Graffiti::SignMessage(*message.mutable_data()))
    {
        Platform::Print("Could not sign graffiti! it won't appear\n");
        return;
    }

    SendMessageToGame(false, k_EMsgGCCStrike15_v2_ClientPlayerDecalSign, message);
}

// The player uses an item, such as a gift: first asks the match server who is
// there.
void ClientGC::UseItemRequest(GCMessageRead &messageRead)
{
    SetWaveTrigger("use-item");

    CMsgUseItem message;
    if (!messageRead.ReadProtobuf(message))
    {
        Platform::Print("Parsing CMsgUseItem failed, ignoring\n");
        return;
    }

    const CSOEconItem *item = m_inventory.GetItem(message.item_id());
    if (!item)
    {
        Platform::Print("UseItemRequest: item %llu does not exist\n", message.item_id());
        return;
    }

    bool isGift = item->def_index() == ItemSchema::ItemGiftPackage
        || item->def_index() == ItemSchema::ItemPalletOfPresents
        || item->def_index() == ItemSchema::ItemAudienceParticipationParcel;
    if (isGift)
    {
        if (m_pendingGift.itemId)
        {
            Platform::Print("UseItemRequest: another gift is already pending, ignoring\n");
            return;
        }

        // don't roll anything yet: ask the game server for the recipient roster
        // so we roll exactly as many items as get delivered (GiftRoster finishes
        // the job when the server responds)
        m_pendingGift.itemId = message.item_id();
        m_pendingGift.jobId = messageRead.JobId();
        m_pendingGift.startedAt = std::chrono::steady_clock::now(); // 7 Oct 2026: see HandleInventoryRefresh

        GCMessageWrite requestWrite{ k_EMsgNetworkGiftRequest };
        requestWrite.WriteUint64(message.item_id());
        requestWrite.WriteUint32(item->def_index());
        CountWaveMessage(true, k_EMsgNetworkGiftRequest);
        PostToHost(HostEvent::NetMessage, 0, requestWrite.Data(), requestWrite.Size());

        Platform::Print("UseItemRequest: requested gift roster for item %llu\n", message.item_id());
        return;
    }

    CMsgSOSingleObject destroy;
    CMsgSOMultipleObjects updateMultiple;
    CMsgGCItemCustomizationNotification notification;

    if (m_inventory.UseItem(message.item_id(), destroy, updateMultiple, notification))
    {
        SOWave wave;
        wave.Remove(destroy);
        wave.UpdateMultiple(updateMultiple);
        SendWave(wave, /*sendToGameServer=*/true);

        SendMessageToGame(false, k_EMsgGCItemCustomizationNotification, notification);
        // 7 Oct 2026: this was the one change to the inventory that did not
        // write the file. The sealed spray was reported to the launcher as
        // used, but the opened one only reached the file at shutdown, so a
        // crash before then lost it.
        m_inventory.WriteToFile();
        ReportConsumed(destroy, "spray");  // M21: the sealed spray is gone
    }
}

static void AddressString(uint32_t ip, uint32_t port, char *buffer, size_t bufferSize)
{
    snprintf(buffer, bufferSize,
        "%u.%u.%u.%u:%u\n",
        (ip >> 24) & 0xff,
        (ip >> 16) & 0xff,
        (ip >> 8) & 0xff,
        ip & 0xff,
        port);
}

// The game asks which server it should join.
void ClientGC::ClientRequestJoinServerData(GCMessageRead &messageRead)
{
    CMsgGCCStrike15_v2_ClientRequestJoinServerData request;
    if (!messageRead.ReadProtobuf(request))
    {
        Platform::Print("Parsing CMsgGCCStrike15_v2_ClientRequestJoinServerData failed, ignoring\n");
        return;
    }

    CMsgGCCStrike15_v2_ClientRequestJoinServerData response = request;
    response.mutable_res()->set_serverid(request.version());
    response.mutable_res()->set_direct_udp_ip(request.server_ip());
    response.mutable_res()->set_direct_udp_port(request.server_port());
    response.mutable_res()->set_reservationid(GameServerCookieId);

    char addressString[32];
    AddressString(request.server_ip(), request.server_port(), addressString, sizeof(addressString));
    response.mutable_res()->set_server_address(addressString);

    SendMessageToGame(false, k_EMsgGCCStrike15_v2_ClientRequestJoinServerData, response);
}

// Inspecting an item. Deliberately not parsed and not answered -- this GC has
// never served preview data blocks and still does not; the request is only used
// as a signal.
//
// It is a good one. A player inspecting something is a player looking at their
// inventory with intent, and it is one of the few moments the client tells the
// GC anything at all about what is being looked at, so outstanding "new" tags
// are retired here when the grace period is enabled (no-op at the default of
// 0). This does not affect picker eligibility -- see
// Inventory::NormalizePaintedItem for what did.
void ClientGC::EconPreviewDataBlockRequest()
{
    CMsgSOMultipleObjects update;
    std::vector<CMsgItemAcknowledged> acknowledgements;
    if (m_inventory.AcknowledgeNewItems(/*agedOnly=*/false, update, acknowledgements))
    {
        SendAcknowledgements(acknowledgements);
        SendMessageToGame(true, k_ESOMsg_UpdateMultiple, update);
    }
}

// k_EMsgGCItemAcknowledged goes to the CLIENT as well as the game server, and
// the client half is the one that was missing.
//
// The client keeps its own list of items it considers new and pending, and it
// drops an item from that list when the GC acknowledges it -- not when the SO
// cache's inventory field changes. This code sent the message to the game
// server only ("send these to the server only"), so the client never learned
// anything had been acknowledged: it went on drawing the tag, and went on
// leaving the item out of the storage-unit and trade-up pickers, no matter what
// the GC had done to bit 30 on its side. That is why clearing the tag here made
// no difference in game.
void ClientGC::SendAcknowledgements(const std::vector<CMsgItemAcknowledged> &acknowledgements)
{
    for (const CMsgItemAcknowledged &acknowledgement : acknowledgements)
    {
        SendMessageToGame(true, k_EMsgGCItemAcknowledged, acknowledgement);
    }
}

void ClientGC::SetItemPositions(GCMessageRead &messageRead)
{
    // The second wave of every unbox: the client sends this when the player
    // dismisses the reveal, and it is what acknowledges the new item.
    SetWaveTrigger("setpos");

    CMsgSetItemPositions message;
    if (!messageRead.ReadProtobuf(message))
    {
        Platform::Print("Parsing CMsgSetItemPositions failed, ignoring\n");
        return;
    }

    std::vector<CMsgItemAcknowledged> acknowledgements;
    acknowledgements.reserve(message.item_positions_size());

    CMsgSOMultipleObjects update;
    bool moved = false;
    if (m_inventory.SetItemPositions(message, acknowledgements, update, moved))
    {
        // This message IS the client acknowledging items: it is what the
        // inventory panel sends when it assigns positions to what it is about
        // to show, which is why closing the inventory and opening it again
        // clears the tag by hand. If the grace period is enabled, retire every
        // outstanding tag in the same update rather than only the ones named
        // here. No-op at the default of 0.
        const bool retired =
            m_inventory.AcknowledgeNewItems(/*agedOnly=*/false, update, acknowledgements);

        // PERSIST THE ARRANGEMENT.
        //
        // This was the one mutation in the file that never reached disk, and
        // the rule ("persist after any mutation") is not a
        // style note -- it is what makes a change survive. Dragging an item to
        // a new slot changed only this process's memory, so it was gone at
        // exit; and the launcher, which rebuilds inventory.txt from its OWN
        // ordering, then wrote the item straight back where it started. That
        // is the whole of "I move it and it jumps back".
        //
        // Guarded on something actually having moved. The client sends this
        // every time the backpack panel opens -- usually restating the
        // positions the items already have -- and writing the file for those
        // would wake the launcher's import on every glance at the inventory.
        if (moved || retired)
        {
            m_inventory.WriteToFile();  // launcher adopts the new order live
        }

        SendAcknowledgements(acknowledgements);

        // Through a wave, which drops an EMPTY update on the floor -- that is
        // what makes setpos_echo 0 produce no message at all rather than an
        // empty one, and an empty one still rebuilds the client's grid.
        SOWave wave;
        wave.UpdateMultiple(update);
        SendWave(wave, /*sendToGameServer=*/true);
    }
    else
    {
        assert(false);
    }
}

// Adds a kill to a StatTrak counter.
void ClientGC::IncrementKillCountAttribute(GCMessageRead &messageRead)
{
    CMsgIncrementKillCountAttribute message;
    if (!messageRead.ReadProtobuf(message))
    {
        Platform::Print("Parsing CMsgIncrementKillCountAttribute failed, ignoring\n");
        return;
    }

    assert(message.event_type() == 0);

    CMsgSOSingleObject update;
    if (m_inventory.IncrementKillCountAttribute(message.item_id(), message.amount(), update))
    {
        SOWave wave;
        wave.Update(update);
        SendWave(wave, /*sendToGameServer=*/true);
    }
    else
    {
        assert(false);
    }
}

// Puts a sticker or patch on an item, or scrapes one off.
void ClientGC::ApplySticker(GCMessageRead &messageRead)
{
    CMsgApplySticker message;
    if (!messageRead.ReadProtobuf(message))
    {
        Platform::Print("Parsing CMsgApplySticker failed, ignoring\n");
        return;
    }

    assert(!message.item_item_id() != !message.baseitem_defidx());

    SetWaveTrigger(message.sticker_item_id() ? "sticker-apply" : "sticker-scrape");

    CMsgSOSingleObject update, destroy;
    CMsgGCItemCustomizationNotification notification;

    if (!message.sticker_item_id())
    {
        // scrape
        if (m_inventory.ScrapeSticker(message, update, destroy, notification))
        {
            // destroying a default item, and/or updating the weapon: one wave
            // either way, and SOWave ignores whichever half is empty
            SOWave wave;
            wave.Remove(destroy);
            wave.Update(update);
            SendWave(wave, /*sendToGameServer=*/true);

            if (notification.has_request())
            {
                // might get a k_EGCItemCustomizationNotification_RemoveSticker
                SendMessageToGame(false, k_EMsgGCItemCustomizationNotification, notification);
            }

            m_inventory.WriteToFile();  // launcher adopts the scrape live
            // The last sticker off a stock-weapon clone destroys the clone
            // (see Inventory::ScrapeSticker); the launcher holds a row for it.
            ReportConsumed(destroy, "scrape");
        }
        else
        {
            assert(false);
        }
    }
    else if (m_inventory.ApplySticker(message, update, destroy, notification))
    {
        // the consumed sticker leaves and the weapon changes in one wave
        SOWave wave;
        wave.Remove(destroy);
        wave.Update(update);
        SendWave(wave, /*sendToGameServer=*/true);

        SendMessageToGame(false, k_EMsgGCItemCustomizationNotification, notification);

        // persist like unbox/trade-up: the launcher picks up the weapon's new
        // sticker from the file without a game restart. The consumed sticker
        // ITEM is reported outright (M21): since M19 the launcher no longer
        // reads an item's absence from the file as a removal, so without this
        // the sticker came back three files later.
        m_inventory.WriteToFile();
        ReportConsumed(destroy, "sticker");
    }
    else
    {
        assert(false);
    }
}

void ClientGC::DeleteItem(GCMessageRead &messageRead)
{
    SetWaveTrigger("delete-item");

    // there is data after this, but i don't know what it is
    uint64_t itemId = messageRead.ReadUint64();
    if (!messageRead.IsValid())
    {
        Platform::Print("Parsing CMsgGCDelete failed, ignoring\n");
        return;
    }

    CMsgSOSingleObject destroyed;
    if (m_inventory.RemoveItem(itemId, destroyed))
    {
        // mikkotodo what does the server want to know
        SOWave wave;
        wave.Remove(destroyed);
        SendWave(wave, /*sendToGameServer=*/true);
        m_inventory.WriteToFile();
        // M21: the launcher no longer drops a host-backed item because the
        // file stopped listing it; it is told, and it tells the host.
        ReportConsumed(destroyed, "delete_ingame");
    }
    else
    {
        // Not necessarily a bug any more: RemoveItem legitimately refuses to
        // delete a storage unit that still holds items (4.7), and it says which
        // it was. An assert here would fire on that refusal in debug builds.
        Platform::Print("ClientGC::DeleteItem: item %llu was not deleted\n", itemId);
    }
}
