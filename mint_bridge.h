#pragma once

// ---------------------------------------------------------------------------
// The first bidirectional channel between the game GC and the launcher.
//
// Until now the two talked only through files: the GC wrote inventory.txt, the
// launcher's 1s import adopted it, the launcher rewrote the file and the GC's
// refresh adopted that back. There was no way to ASK the launcher a question
// and get an answer, which is exactly what minting needs -- the roll happens on
// the host now, and the GC has to wait for its result before it can show the
// player anything.
//
// SHAPE
//
//   game GC  --(this, loopback TCP)-->  the player's own launcher
//            <--------------------------
//                                        launcher --(existing invsvc HTTP,
//                                                    with the launcher's own
//                                                    ptoken)--> the host
//
// The GC never talks to the host and never sees the player's identity token.
// The worst a local attacker can do with this socket is send THEIR OWN mint
// requests through THEIR OWN launcher, which the host then authorises as them
// -- i.e. exactly what clicking the button already does.
//
// AUTHENTICATION is a per-launch secret the launcher writes into
// csgo_gc/mint_bridge.txt next to inventory.txt, and the listener binds
// 127.0.0.1 only. That is the same trust level as inventory.txt itself, which
// is the right level: the launcher is the trusted side of this pair.
//
// THREADING. Send() never blocks the GC worker. It hands the request to this
// object's own IO thread and returns; the answer comes back as a
// GCEvent::MintResponse posted into the GC's normal event queue, so it is
// handled on the GC worker like any other event and every SOWave stays on one
// thread. A request that gets no answer inside GCConfig::MintTimeoutMs()
// produces a synthetic failure response rather than nothing, because "nothing"
// is a player staring at an empty reveal panel forever.
// ---------------------------------------------------------------------------

class SharedGC;

class MintBridge
{
public:
    static MintBridge &Instance();

    // Reads csgo_gc/mint_bridge.txt. Called once per ClientGC; safe to call
    // again (a relaunched launcher rewrites the file with a new port/secret,
    // and every request re-reads it if the last one failed to connect).
    void Configure();

    // True when a port and secret are known. False means "the launcher is not
    // running / this game was not started by it", and every mint must then
    // fail visibly -- there is no offline path.
    bool Available();

    // Queues one request. `requestId` comes back verbatim as the GCEvent's id.
    // Returns false only when the bridge is unavailable, in which case the
    // caller must fail the action immediately (nothing is queued).
    bool Send(SharedGC *gc, uint64_t requestId, const char *action, const std::string &body);

    // A NOTICE, not a question (M21, 2026-09-06): the same wire, the same
    // retry-if-sent rule, but no GCEvent comes back and nothing in this
    // process waits. Used to tell the launcher that this GC just DESTROYED an
    // item for an in-game reason -- a sticker applied, a name tag used, an
    // item deleted -- so the launcher can tell the host, which is the only
    // party that may remove a row. Since M19 the launcher no longer infers a
    // removal from the item's absence in inventory.txt; without this notice
    // a consumed sticker came back three files later. Returns false only when
    // the bridge is unavailable (nothing queued), which the caller logs and
    // otherwise ignores: the item is gone in-game either way.
    bool Notify(const char *action, const std::string &body);

    // M34 (4.3): a notice that could not be delivered -- no launcher, or a
    // launcher that did not answer -- is written to csgo_gc/mint_outbox.txt
    // and re-sent the next time any request to the launcher succeeds (the
    // 60-tick ping is enough). A consume the launcher never heard about is
    // an item the host still holds and the launcher's next load brings back;
    // with the outbox it is only late, never lost. Replaying a delivered
    // notice is harmless: the launcher's consume is idempotent (the host
    // tolerates a delete of an already-deleted row, and a key the launcher
    // no longer holds is "nothing to tell the host").

    void Shutdown();

    // Called by a GC as it is destroyed (the game closing while an unbox is on
    // its way). Its requests still waiting are dropped -- never sent, so
    // nothing was consumed -- and an answer already on the way is thrown away
    // instead of being posted into the freed GC, which crashed the game.
    void ForgetGC(SharedGC *gc);

    // Parses a response payload delivered by GCEvent::MintResponse.
    struct Response
    {
        bool ok{};
        std::string error;
        // M40: the request reached the launcher and no answer came back, so
        // it may still go through. The player is told to try again rather
        // than that nothing happened; the launcher answers a repeat with the
        // original result (its mint journal), so trying again is safe.
        bool outcomeUnknown{};
        std::vector<std::string> lines;   // every line of the body, in order

        // Every "GCITEM\t" line, in order. The launcher answers the GAME in
        // GC terms; the launcher-form "ITEM" line the host also returns is
        // consumed by the launcher itself and never reaches here.
        std::vector<std::string> GcItemLines() const;
        std::string Value(const char *key) const;
    };

    static Response ParseResponse(const std::vector<uint8_t> &buffer);

private:
    MintBridge() = default;
    ~MintBridge();

    struct Request
    {
        SharedGC *gc{};
        uint64_t requestId{};
        std::string action;
        std::string body;
        // Phase 0 (M24): when Send/Notify queued it, and how deep the queue
        // stood at that moment (this request excluded). Logged on the way
        // out so "the unbox took 6 s" splits into "5 s behind three earlier
        // requests" or "6 s on one exchange".
        std::chrono::steady_clock::time_point queuedAt{};
        size_t queueDepthAtEnqueue{};
    };

    void ThreadMain();
    void Deliver(const Request &request, const std::string &payload);
    // M34: the outbox file. Both run on the IO thread except AppendOutbox from
    // Notify when the bridge is unavailable; the file is guarded by m_mutex.
    void AppendOutbox(const std::string &action, const std::string &body);
    void DrainOutbox();
    // One round trip to the launcher. `sentOut` is true once the whole request
    // has been written -- the line between "the host never saw this" (safe to
    // report as nothing consumed) and "the host may have acted on it and the
    // answer was lost" (which must be RETRIED with the same uid, never reported
    // as nothing consumed, because that is a lie half the time).
    bool Exchange(const Request &request, std::string &responseOut, std::string &errorOut,
        bool &sentOut);
    bool ReadConfigFile();

    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::vector<Request> m_queue;
    std::thread m_thread;
    bool m_stopping{};
    bool m_threadStarted{};

    // guarded by m_mutex
    SharedGC *m_inFlightGc{};  // the GC the IO thread is answering now, cleared by ForgetGC
    // 7 Oct 2026: the connection a request is using right now, so Shutdown
    // can cut it short instead of waiting for the launcher's answer
    uintptr_t m_activeSocket{};
    bool m_activeSocketValid{};
    uint16_t m_port{};
    std::string m_secret;
    bool m_configured{};
};

// ---------------------------------------------------------------------------
// A host-minted item, in the GC's own terms.
//
// The host rolls in GC terms (GcMint::Item) and only THEN converts to the
// launcher's InventoryItem, so the answer that comes back carries both forms:
// an `ITEM` line for the launcher's own state and a `GCITEM` line -- this --
// for the game. Nothing round-trips through the catalog name on the way to the
// client, which is what a lossy (name -> def_index) hop would have cost.
//
// Wire form, tab separated, in this order:
//   GCITEM  defIndex  paintKit  paintSeed  wear  rarity  quality  origin
//           statTrakCount  tournamentEventId  souvenir  stickerKits(csv)
//           stickerWears(csv)  musicDefIndex  sprayTintId  unacknowledgedType
//           clientUid  dbItemId
// ---------------------------------------------------------------------------
struct HostMintedItem
{
    uint32_t defIndex{};
    uint32_t paintKit{};
    uint32_t paintSeed{};
    float wear{};
    uint32_t rarity{};
    uint32_t quality{};
    uint32_t origin{};
    int32_t statTrakCount{ -1 };
    uint32_t tournamentEventId{};
    bool souvenir{};
    std::vector<uint32_t> stickerKits;
    std::vector<float> stickerWears;
    uint32_t musicDefIndex{};
    uint32_t sprayTintId{};
    uint32_t unacknowledgedType{};
    std::string clientUid;
    uint64_t dbItemId{};

    // Parses one GCITEM line. Returns false on anything malformed -- a mint
    // whose answer we cannot read is a mint that failed, never one we guess at.
    static bool Parse(const std::string &line, HostMintedItem &out);
};
