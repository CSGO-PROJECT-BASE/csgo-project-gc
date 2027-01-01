#pragma once

#include "config.h"
#include "gc_shared.h"
#include "inventory.h"
#include "sticker_sheet.h"
#include "mint_bridge.h"

// ---------------------------------------------------------------------------
// One player-visible operation's worth of SO cache traffic, collected before
// any of it is sent.
//
// Why this exists: the CS:GO client's inventory rebuilds its grid when shared-
// object traffic arrives -- the grid renders completely EMPTY for 2-3 frames,
// plus a render hitch. A player recording of case openings showed eight of
// those events in 16.2 seconds. Sending an operation's deltas as ONE ordered
// batch instead of a scatter of messages is what this is for.
//
// WHAT CAN AND CANNOT BE BATCHED (measured against the real protocol, not
// assumed -- see protobufs/gcsdk_gcmessages.proto):
//
//     message CMsgSOMultipleObjects {
//         repeated SingleObject objects_modified = 2;
//         optional fixed64 version = 3;
//         optional CMsgSOIDOwner owner_soid = 6;
//     }
//
// There is no objects_added and no objects_removed -- not in this message, not
// anywhere in these protos. A CREATE and a DESTROY cannot be expressed inside a
// CMsgSOMultipleObjects at all, so an unbox is three messages in this protocol
// and no configuration setting can make it one. The first version of this class
// assumed otherwise (the work order proposed it, and the hardening register's
// A5 entry had flagged exactly that assumption as unverified); the compiler
// settled it.
//
// So: modifications batch. Removals and additions are individual messages, and
// the wave's job for them is ORDER -- every removal is emitted before every
// addition, so the cache never briefly holds an item alongside the thing that
// replaced it.
//
// The GAME SERVER copy is never batched at all -- see ClientGC::SendWave.
// ---------------------------------------------------------------------------
class SOWave
{
public:
    enum class Kind
    {
        Removed,          // k_ESOMsg_Destroy -- always its own message
        Added,            // k_ESOMsg_Create  -- always its own message
        Modified,         // k_ESOMsg_Update  -> folds into objects_modified
        ModifiedMultiple, // an already-built CMsgSOMultipleObjects
    };

    struct Entry
    {
        Kind kind;
        CMsgSOSingleObject single;
        CMsgSOMultipleObjects multiple;
    };

    // Each of these is a no-op when the message is empty, so callers can hand
    // over optional pieces (a scrape that removed nothing, a casket update that
    // did not happen) without an `if` at every site.
    void Remove(const CMsgSOSingleObject &single) { Push(Kind::Removed, single); }
    void Create(const CMsgSOSingleObject &single) { Push(Kind::Added, single); }
    void Update(const CMsgSOSingleObject &single) { Push(Kind::Modified, single); }

    void UpdateMultiple(const CMsgSOMultipleObjects &multiple)
    {
        if (!multiple.objects_modified_size())
        {
            return;
        }

        Entry &entry = m_entries.emplace_back();
        entry.kind = Kind::ModifiedMultiple;
        entry.multiple = multiple;
    }

    bool Empty() const { return m_entries.empty(); }
    const std::vector<Entry> &Entries() const { return m_entries; }

private:
    void Push(Kind kind, const CMsgSOSingleObject &single)
    {
        if (!single.has_type_id() || !single.has_object_data())
        {
            return;
        }

        Entry &entry = m_entries.emplace_back();
        entry.kind = kind;
        entry.single = single;
    }

    std::vector<Entry> m_entries;
};

class ClientGC final : public SharedGC
{
public:
    ClientGC(uint64_t steamId);
    ~ClientGC();

    /**
     * Tells the GC whether the game currently has a csgo_gc session with a
     * game server. Published once per frame by the client pump.
     *
     * Phase 3 of the flicker work. Every SO delta used to be posted TWICE: once
     * for the local client and once as a HostEvent::NetMessage for the game
     * server -- and in the main menu, where a player opens cases, there is no
     * server. Each of those messages was copied on the worker, dispatched on
     * the game's MAIN thread, and dropped there. (It was worse before A4/P1:
     * the drop printed a line per message, and with log_output 2 a print was a
     * synchronous file append on the render thread, three times per unbox.)
     *
     * Now the GC simply does not produce them. Nothing is lost: connecting to a
     * server sends the whole cache (HandleSOCacheRequest), so a delta skipped
     * while disconnected is superseded rather than missing.
     */
    void SetServerSessionActive(bool active) { m_serverSessionActive.store(active, std::memory_order_relaxed); }

private:
    void HandleEvent(GCEvent type, uint64_t id, const std::vector<uint8_t> &buffer) override;

    // event handlers
    void HandleMessage(uint32_t type, const void *data, uint32_t size);
    void HandleNetMessage(const void *data, uint32_t size);
    void HandleSOCacheRequest();
    void HandleInventoryRefresh();
    void SendVoucher();

    // The custom operation's cache object (SO type 40, client_operation.h),
    // sent to the client when the state behind it changed
    // (Inventory::TakeOperationChange).
    void SendOperationChange();

    // Exact sticker placements, shared with the match (sticker_sheet.h, 21
    // Oct 2026). After every event the sheet of placed stickers on equipped
    // items is built again (it is small: placed items only); when it
    // changed, or the server asked for our cache (`resend`), it goes to the
    // server, and its crafts are made ahead of time here (Prewarm). Another
    // player's sheet, as the server passes it on, is StickerSheets.
    void UpdateStickerSheet(bool resend);
    void StickerSheets(GCMessageRead &messageRead);
    void PrewarmStickers(const std::vector<StickerSheet::Entry> &entries) const;
    // the charms on the equipped guns, for the gun the main menu's agent holds (7 Dec 2026)
    void PushMenuCharms() const;
    int m_menuCharmTicks = 0;
    std::vector<StickerSheet::Entry> m_stickerSheet; // the last one built

    // Another player's item looks, as the server passes them on
    // (item_looks.h, 24 Oct 2026): handed to ClientItemPrewarm, which makes
    // their skins and sticker materials before the game first shows them.
    void ReceiveItemLooks(GCMessageRead &messageRead);
    void PrewarmLooks(uint64_t owner, const std::vector<ItemLooks::Look> &looks) const;
    // M24: "a game is running" for the launcher. It used to know only about a
    // game it had started itself; after a launcher restart it wrote every
    // host-minted row under a local id while this process held its own copy.
    // A ping over the mint bridge at start and every ~30 s is the signal.
    void PingLauncher();
    int m_pingTicks{};
    // 10 Nov 2026: the last time the game server asked for a fresh voucher
    // (k_EMsgNetworkVoucherNeeded), so a burst of asks costs one launcher call.
    std::chrono::steady_clock::time_point m_lastVoucherAsk{};
    // Set when the server asked: the next new voucher from the launcher is
    // sent WITH the cache, so the server has a fresh copy of what we show to
    // check under it (the one it held back may be out of date by then).
    bool m_republishOnNextVoucher{};

    // ---- host mints ------------------------------------------------------
    //
    // Nothing in this process rolls an item any more. Each of the four minting
    // paths (unbox, contract, store purchase, gift) validates locally, builds
    // a request, hands it to MintBridge and RETURNS -- the GC worker is never
    // blocked on a socket. The answer arrives as GCEvent::MintResponse and is
    // matched back to this map by the request id.
    //
    // Nothing is consumed and nothing is created until that answer says the
    // host committed its transaction. A refusal or a timeout leaves the
    // inventory exactly as it was, which is why the failure text can honestly
    // tell the player to try again.
    struct PendingMint
    {
        enum class Kind
        {
            Unbox,
            TradeUp,
            RedTradeUp,
            StorePurchase,
            Gift,
            // The pass link (6 Nov 2026): the in-game Armory's redeem
            // (mint_op_redeem) and a pass tier's claim (mint_pass_claim),
            // both from ClientRedeemMissionReward (9209).
            OperationRedeem,
            PassClaim
        };

        Kind kind{ Kind::Unbox };
        const char *trigger{ "mint" };

        // Destroyed locally once the host says it consumed its own copies.
        // For an unbox this is the crate and (cosmetically) that crate's own
        // launcher-injected key; for a contract, the ingredients; for a gift,
        // the gift package.
        std::vector<uint64_t> consumeItemIds;

        // The client is blocked on a job for these two, so a failure has to
        // answer rather than simply not answer.
        uint64_t jobId{ JobIdInvalid };
        uint64_t transactionId{};

        uint32_t giftDefIndex{};
        uint32_t giftRecipientCount{};

        // Phase 0 (M24): when BeginMint queued it; HandleMintResponse logs
        // the whole GC-side latency, which is the number the player feels.
        std::chrono::steady_clock::time_point startedAt{};
    };

    void HandleMintResponse(uint64_t requestId, const std::vector<uint8_t> &buffer);

    // Queues one request. Returns false when the bridge is unavailable, in
    // which case NOTHING was queued and the caller must fail the action.
    bool BeginMint(const char *action, const std::string &body, PendingMint &&pending);

    void FailMint(const PendingMint &pending, const std::string &reason, bool outcomeUnknown = false);

    // M21: an item this GC just destroyed for an IN-GAME reason (`destroy` is
    // the SOWave removal carrying it) is reported to the launcher over the
    // bridge as a "consume" notice, so the host -- the only party that may
    // remove a row -- can. Not for mint inputs: the host consumed those
    // itself. `reason` is one word: sticker, scrape, nametag, remove_name,
    // delete_ingame, spray.
    void ReportConsumed(const CMsgSOSingleObject &destroy, const char *reason);

    // The existing "press ESC" channel (k_EMsgGCCStrike15_v2_GC2ClientTextMsg).
    // The client opens its reveal panel optimistically on the click and there
    // is no message that closes it, so telling the player WHY is the only
    // thing that stops the game looking dead.
    void TellPlayer(const std::string &text);

    // 32 hex characters from the OS CSPRNG: the database idempotency key for
    // the item this request will mint. The same uid replayed returns the same
    // row and consumes nothing (item_instances.client_uid is unique).
    static std::string NewClientUid();

    // send to the local game and the game server we're connected to (if we're connected)
    void EconPreviewDataBlockRequest();

    // Sends k_EMsgGCItemAcknowledged to the client (and the game server) for
    // each acknowledged item. The client half is what lets the client drop the
    // item from its own pending list.
    void SendAcknowledgements(const std::vector<CMsgItemAcknowledged> &acknowledgements);

    void SendMessageToGame(bool sendToGameServer, uint32_t type,
        const google::protobuf::MessageLite &message, uint64_t jobId = JobIdInvalid);

    // The two halves of SendMessageToGame, for the paths that need to send
    // something different to each recipient (see SendWave).
    void PostToGameServer(uint32_t type, const google::protobuf::MessageLite &message);
    void PostToClient(uint32_t type, const google::protobuf::MessageLite &message,
        uint64_t jobId = JobIdInvalid);

    /**
     * Emits one operation's SO traffic.
     *
     * The game server always gets today's messages, unchanged: it has no UI to
     * rebuild, so batching buys nothing there and would risk the srcds-side
     * econ cache mirror on an untested message shape.
     *
     * The local client gets the same messages in the same order, except that
     * MODIFICATIONS are folded into one CMsgSOMultipleObjects when
     * GCConfig::SOWaveBatch is on (the default). Removals and additions cannot
     * be folded -- the protocol has no field for them (see the SOWave comment).
     *
     * Order, always: removals, then modifications, then additions. That is the
     * destroy-before-create rule the hardening register's A5 entry established
     * for the refresh path, applied to every operation.
     *
     * `sendToGameServer` false keeps the wave local, which is what the
     * casket-contents and gift-delivery paths already did.
     */
    void SendWave(const SOWave &wave, bool sendToGameServer);

    void OnClientHello(GCMessageRead &messageRead);
    void AdjustItemEquippedState(GCMessageRead &messageRead);
    void AdjustEquipSlots(GCMessageRead &messageRead);            // C2: shuffle
    void AdjustItemEquippedStateMulti(GCMessageRead &messageRead); // C2: shuffle
    void ClientPlayerDecalSign(GCMessageRead &messageRead);
    void UseItemRequest(GCMessageRead &messageRead);
    void GiftRoster(GCMessageRead &messageRead);
    void GiftDelivery(GCMessageRead &messageRead);
    void ClientRequestJoinServerData(GCMessageRead &messageRead);

    // ---- the in-game CS:GO Project Stats screen (4 Oct 2026) ----------
    //
    // The game asks with k_EMsgGCCStrike15_ClientDeepStats; the numbers are
    // the host's match analysis, fetched through the launcher over the mint
    // bridge (action "game_stats"). game_stats.h explains the message and
    // the lines of text. Everything here runs on the GC worker.
    void ClientDeepStats(GCMessageRead &messageRead);
    // Asks the launcher, unless an ask is already on its way.
    void RequestGameStats();
    void HandleGameStatsResponse(const std::vector<uint8_t> &buffer);
    // Answers everything the game is waiting on from the lines held.
    void AnswerGameStats();
    // Sends the game any match it has not been sent yet (a match analysed
    // since it last asked), the way the real GC told it about a new match.
    void PushNewGameStats();
    // ---- XP, ratings, reports, commends, Case Watch (2 Nov 2026) -----
    // gc_progress.cpp. Everything through the launcher over the mint bridge;
    // everything on the GC worker.
    struct PendingProgress
    {
        std::string kind;            // report, commend, profile_of, verdict
        uint64_t jobId{ JobIdInvalid };
        uint32_t accountId{};
        uint32_t requestNumber{};
    };
    void LoadProfileCache();
    void SaveProfileCache();
    void ReadProfileLines(const std::vector<std::string> &lines);
    int ProfileLevel() const;
    void FillProfileHello(CMsgGCCStrike15_v2_MatchmakingGC2ClientHello &message) const;
    void SendProfileToGame();
    void RequestProfile(const char *why);
    void HandleProfileResponse(const std::vector<uint8_t> &buffer);
    void QueueEndOfMatchMessages(const MintBridge::Response &response);
    void ProgressTick();
    void HandleRatingsResponse(const std::vector<uint8_t> &buffer);
    void ClientReportPlayer(GCMessageRead &messageRead);
    void AnswerReport(const PendingProgress &pending, bool ok);
    void ClientCommendPlayer(GCMessageRead &messageRead);
    void ClientCommendPlayerQuery(GCMessageRead &messageRead);
    void ClientRequestPlayersProfile(GCMessageRead &messageRead);
    void AnswerPlayersProfile(const PendingProgress &pending, const MintBridge::Response *response);
    void HandleWatchResponse(const std::vector<uint8_t> &buffer);
    // Case Watch in the Watch tab (8 Dec 2026, see client_progress.h).
    void PublishWatch(const char *state, const std::string &message = std::string());
    void SendWatchVerdict(uint64_t caseId, bool postpone, bool aim, bool wall, bool other, bool grief);
    void WatchTick();
    void AnswerRecordings(const MintBridge::Response &response);
    void OverwatchCaseUpdate(GCMessageRead &messageRead);
    void OverwatchCaseStatus(GCMessageRead &messageRead);
    bool HandleProgressResponse(uint64_t requestId, const std::vector<uint8_t> &buffer);
    // ---- Looking to Play, linked to the launcher (2 Nov 2026) -------------
    // gc_lfp.cpp. Uses PendingProgress and HandleProgressResponse above.
    void PartyRegister(GCMessageRead &messageRead);
    void PartyUnregister(GCMessageRead &messageRead);
    void PartySearch(GCMessageRead &messageRead);
    void AnswerPartySearch(const PendingProgress &pending, const MintBridge::Response *response);
    void LookingToPlayTick();
    // ---- Honour duels from the scoreboard (2 Nov 2026), gc_duel.cpp ---------
    void DuelTick();
    void AnswerDuel(const PendingProgress &pending, const MintBridge::Response &response);
    std::chrono::steady_clock::time_point m_duelPollAt{};
    bool m_duelPollPending{};

    void SetItemPositions(GCMessageRead &messageRead);
    void IncrementKillCountAttribute(GCMessageRead &messageRead);
    void ApplySticker(GCMessageRead &messageRead);
    void StoreGetUserData(GCMessageRead &messageRead);
    void StorePurchaseInit(GCMessageRead &messageRead);
    void StorePurchaseFinalize(GCMessageRead &messageRead);

    void DeleteItem(GCMessageRead &messageRead);
    void UnlockCrate(GCMessageRead &messageRead);
    void Craft(GCMessageRead &messageRead);
    void NameItem(GCMessageRead &messageRead);
    void NameBaseItem(GCMessageRead &messageRead);
    void RemoveItemName(GCMessageRead &messageRead);
    void CasketItemAdd(GCMessageRead &messageRead);
    void CasketItemExtract(GCMessageRead &messageRead);
    void CasketItemLoadContents(GCMessageRead &messageRead);
    // The operation pages' redeem (9209), every build: with the host's
    // cs_operation block (the pass link, 6 Nov 2026) a pass-tier claim or an
    // Armory redeem through the host (RedeemOperationHost); otherwise, in a
    // TEST build, answered here (Inventory::RedeemOperationTest).
    void ClientRedeemMissionReward(GCMessageRead &messageRead);
    void RedeemOperationHost(const CMsgGCCstrike15_v2_ClientRedeemMissionReward &message);
#ifdef CSGC_CS2_TEST_ITEMS
    // TEST BUILD ONLY: the Battle Pass's drops (Inventory::TakePassDropsTest).
    void SendPassDropsTest();
#endif

    void BuildMatchmakingHello(CMsgGCCStrike15_v2_MatchmakingGC2ClientHello &message);
    void BuildClientWelcome(CMsgClientWelcome &message, const CMsgCStrike15Welcome &csWelcome,
        const CMsgGCCStrike15_v2_MatchmakingGC2ClientHello &matchmakingHello);
    void SendRankUpdate();

    // --- Phase 1: wave instrumentation ------------------------------------
    //
    // Every batch of messages this GC hands the game gets one log line naming
    // what triggered it, how many messages it was and what they were. One line
    // per WAVE, not per message, and nothing at all when a wave is empty --
    // so an idle launcher round-trip that correctly produces no traffic is
    // visibly silent, which is the thing the flicker report needed proving.
    //
    // Lives on the GC worker thread only; no locking.
    void BeginWave(const char *trigger);
    void SetWaveTrigger(const char *trigger) { m_waveTrigger = trigger; }
    void NoteWave(const std::string &note);
    void EndWave();
    void CountWaveMessage(bool toGameServer, uint32_t type);

    bool ServerSessionActive() const { return m_serverSessionActive.load(std::memory_order_relaxed); }

    std::atomic<bool> m_serverSessionActive{ false };

    const char *m_waveTrigger{};
    int m_waveClientMessages{};
    int m_waveServerMessages{};
    std::string m_waveTypes;
    std::string m_waveNote;

    uint32_t AccountId() const { return m_steamId & 0xffffffff; }

    const uint64_t m_steamId;

    Inventory m_inventory;

    // gift waiting for the server to tell us who the recipients are
    struct
    {
        uint64_t itemId{};
        uint64_t jobId{ JobIdInvalid };
        // 7 Oct 2026: when the request went out, so it can be given up on
        std::chrono::steady_clock::time_point startedAt{};
    } m_pendingGift;

    // 7 Oct 2026: the packed price sheet, kept between requests (see
    // StoreGetUserData), and the file date it was built from
    std::string m_priceSheetBinary;
    int64_t m_priceSheetStamp{};

    // microtransactions, we only have one going at a time
    uint64_t m_transactionId{};
    std::vector<uint64_t> m_transactionItemIds;

    // In-flight mint requests, keyed by the id sent over the bridge. Touched
    // only on the GC worker thread (BeginMint runs there, and the response is
    // delivered as an ordinary GC event), so no locking.
    std::unordered_map<uint64_t, PendingMint> m_pendingMints;
    uint64_t m_nextMintRequestId{ 1 };

    // CS:GO Project Stats. One thing the game asked and is waiting on.
    struct GameStatsAsk
    {
        bool spread{};      // the community's spread, not a range of matches
        uint32_t begin{};
        uint32_t end{};     // 0: up to now
    };
    std::vector<GameStatsAsk> m_gameStatsWaiting;
    uint64_t m_gameStatsRequestId{};            // the bridge request on its way, or 0
    std::vector<std::string> m_gameStatsLines;  // the host's last answer
    bool m_gameStatsLoaded{};                   // an answer (good or bad) has come back
    std::chrono::steady_clock::time_point m_gameStatsLoadedAt{};
    std::unordered_set<uint64_t> m_gameStatsSent;  // matches the game already has
    bool m_gameStatsRangeAnswered{};            // the game has been sent a range of matches
    uint32_t m_gameStatsBegin{};                // the earliest time it has asked about
    uint32_t m_gameStatsEnd{};                  // where the last range sent ended
    int m_gameStatsTicks{};

    // XP, ratings, reports, commends, Case Watch (gc_progress.cpp).
    struct
    {
        bool known{};
        int level{ 1 };
        int levelXp{};
        int prestige{};
        int rating{};
        bool ratingShown{};
        int placements{};
        int ratingWingman{};
        bool ratingWingmanShown{};
        int placementsWingman{};
        int matches{};
        int matchesWingman{};
        int commends{};
        bool watchEligible{};
    } m_profile;
    std::unordered_map<uint64_t, PendingProgress> m_progressRequests;
    uint64_t m_profileRequestId{};
    uint64_t m_ratingsRequestId{};
    uint64_t m_watchRequestId{};
    std::vector<uint64_t> m_ratingsWanted;
    int m_progressTicks{};
    bool m_matchEndPending{};
    int m_matchEndTries{};
    int m_matchEndNextAsk{};
    uint64_t m_matchEndedAtUnix{};
    uint64_t m_lastShownGrantId{};
    uint64_t m_watchCase{};
    uint32_t m_watchSuspect{};
    int m_watchRounds{ 1 };
    bool m_watchSent{};       // "ready" is in cs_watch_in for m_watchCase
    std::string m_watchFile;  // what follows playdemo: cs_watch/case_<id>
    uint32_t m_watchCount{};  // goes up with every cs_watch_in, so the page sees each one
    uint32_t m_watchNoteCount{};
    int m_watchPercent{};
    bool m_recListPending{};
    bool m_watchPreparing{};
    bool m_watchVerdictPending{};
    int m_watchNextAsk{};
};
