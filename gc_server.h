#pragma once

#include "gc_shared.h"
#include "voucher.h"
#include "sticker_sheet.h"
#include "item_looks.h"

// An item a client is showing the match, as its sticker sheet is checked
// against (ServerGC::PublishStickerSheet).
struct ServerGC_ShownItem
{
    uint32_t defIndex{};
    uint32_t stickerSlots{}; // bit per slot holding a sticker
    // its paint and sticker attributes as the game is given them, after
    // FitNetworkedAttributes (ServerGC::PublishItemLooks, item_looks.h)
    ItemLooks::Look look;
};

class ServerGC final : public SharedGC
{
public:
    ServerGC();
    ~ServerGC();

private:
    void HandleEvent(GCEvent type, uint64_t id, const std::vector<uint8_t> &buffer) override;

    // event handlers
    void HandleMessage(uint32_t type, const void *data, uint32_t size);
    void HandleNetMessage(uint64_t steamId, const void *data, uint32_t size);
    void HandleClientSOCacheUnsubscribe(uint64_t steamId);

    void SendServerWelcome();

    // Inventory vouchers (voucher.h). The client sends the host-signed
    // voucher right before its cache; every equipped item the client then
    // shows us is checked against it.
    void HandleVoucher(uint64_t steamId, GCMessageRead &messageRead);
    // Checks every equipped item in the message against the client's
    // voucher. Returns false to drop the whole message (no voucher at all in
    // mode 2+, or an unvouched item in a single-object message). For a cache
    // or a multi-object update with SOME unvouched items in mode 2+, removes
    // just those items and hands back the rest in `sanitized`, so one item
    // the host did not describe the way the game shows it costs that item,
    // not the player's whole loadout. Logs and counts each failure; in mode
    // 3 also kicks.
    // `heldBack` says whether the forwarded message is missing items the
    // client showed us -- which is what makes a cache worth replaying when a
    // better voucher turns up.
    // `allowKick` is false for a replay: re-examining a message the client
    // sent earlier must not cost them the server.
    bool VouchedFor(uint64_t steamId, uint32_t type, const void *data, uint32_t size,
        std::optional<GCMessageWrite> &sanitized, bool &heldBack, bool allowKick = true);
    void VoucherFailed(uint64_t steamId, const char *what, bool allowKick = true);
    // 10 Nov 2026: tells the player's game to re-send its voucher and get a
    // fresh one from the launcher (k_EMsgNetworkVoucherNeeded). Rate limited.
    void AskForFreshVoucher(uint64_t steamId, const char *why);
    // Re-runs the voucher check over the cache a client already sent, and
    // forwards what passes now. See m_heldCaches: this is how an item the
    // host vouched for a second too late still reaches the match.
    void ReplayHeldCache(uint64_t steamId);

    // Everything a client shows the match reaches the game through here
    // (after the voucher check): each item fitted to what the network can
    // carry (FitNetworkedAttributes), and what the client is showing noted
    // for its sticker sheet.
    void ForwardToGame(uint64_t steamId, uint32_t typeMasked, const void *data, uint32_t size);
    bool ShapeForGame(uint64_t steamId, const void *data, uint32_t size, std::optional<GCMessageWrite> &shaped);

    // Exact sticker placements (sticker_sheet.h, 21 Oct 2026). A client's
    // sheet is kept as sent; what is passed on is only its entries for items
    // that client is showing, in slots holding a sticker -- worked out again
    // whenever either changes, and sent to every other csgo_gc client when
    // it does. A client that joins is sent every sheet held.
    void HandleStickerSheet(uint64_t steamId, GCMessageRead &messageRead);
    void PublishStickerSheet(uint64_t steamId);
    void SendStickerSheetsTo(uint64_t steamId);
    void SendStickerSheet(uint64_t recipient, uint64_t owner, const std::vector<StickerSheet::Entry> &entries);

    // What each client's shown items look like (item_looks.h, 24 Oct 2026):
    // worked out from m_shownItems whenever what a client shows changes, and
    // sent to every other csgo_gc client when it does, so they can make the
    // skins and sticker materials before they first see them. A client that
    // joins is sent every set held; a client that leaves, an empty one.
    void PublishItemLooks(uint64_t steamId);
    void SendItemLooksTo(uint64_t steamId);
    void SendItemLooks(uint64_t recipient, uint64_t owner, const std::vector<ItemLooks::Look> &looks);
    std::unordered_map<uint64_t, std::vector<ItemLooks::Look>> m_looksRelayed; // as passed on (GC worker thread only)
    // what each client is showing the match, by item id (GC worker thread only)
    std::unordered_map<uint64_t, std::unordered_map<uint64_t, ServerGC_ShownItem>> m_shownItems;
    std::unordered_map<uint64_t, std::vector<StickerSheet::Entry>> m_sheetsSent;    // as the client sent it
    std::unordered_map<uint64_t, std::vector<StickerSheet::Entry>> m_sheetsRelayed; // as passed on
    // Which client showed an item id first: only that client's sheet may
    // place stickers on it (item ids are the clients' own, so another client
    // could show one to move someone else's stickers). Released when it stops
    // showing it or leaves.
    std::unordered_map<uint64_t, uint64_t> m_itemShownBy;
    // A sheet goes to every other player, so a client may send only so many:
    // kSheetsPerMinute, the rest dropped (the gift budget's reasoning).
    struct SheetWindow
    {
        std::chrono::steady_clock::time_point start;
        int count{};
    };
    std::unordered_map<uint64_t, SheetWindow> m_sheetWindows;

    void IncrementKillCountAttribute(GCMessageRead &messageRead);
    void GiftRequest(uint64_t steamId, GCMessageRead &messageRead);
    void RelayGiftDelivery(uint64_t steamId, GCMessageRead &messageRead);

    // steam ids of clients that have sent us their so cache, aka csgo_gc users
    std::vector<uint64_t> m_gcClients;

    // S4: validation rejects per steam id. One client producing malformed rows
    // (an old build, a corrupted inventory.txt) looks exactly like abuse in a
    // total, and exactly like nothing at all when it is not counted -- so it is
    // counted per sender. Touched only on the GC worker thread, so no lock.
    std::unordered_map<uint64_t, uint32_t> m_rejectCounts;

    // the latest VALID voucher per client, and how many checks each client
    // has failed (GC worker thread only)
    std::unordered_map<uint64_t, Voucher::Parsed> m_vouchers;
    std::unordered_map<uint64_t, uint32_t> m_voucherFailures;

    // 7 Oct 2026: each client's voucher sorted for matching, built the first
    // time a message needs it and thrown away whenever their voucher changes
    // (see Voucher::MatchIndex). Same thread as m_vouchers.
    std::unordered_map<uint64_t, Voucher::MatchIndex> m_voucherIndexes;

    // 7 Oct 2026: the ids of the items each client has told this server
    // about, so a client cannot add items without end one message at a time
    // (see NoteClientItems). GC worker thread only.
    std::unordered_map<uint64_t, std::unordered_set<uint64_t>> m_knownItemIds;
    bool NoteClientItems(uint64_t steamId, uint32_t type, const void *data, uint32_t size);

    // V2: the cache a client sent that the voucher check did NOT pass in
    // full, kept so a later voucher can repair it.
    //
    // Without this, losing the race was permanent. The client sends its
    // voucher and then its cache; if the voucher was missing, stale or a
    // second behind (a mint, a rename, a sticker), mode 2 held items back --
    // and the client only ever re-publishes its cache when its ITEMS change,
    // so a player whose inventory then sat still kept the stripped loadout
    // for the rest of the match. That is the "joined with no skins" report.
    // The fix is on this side, because this side knows what it held back.
    //
    // `stale` marks a cache the client has moved past (it has sent a delta
    // since). Replaying such a cache would undo that delta -- resurrecting an
    // item that was destroyed or traded away -- so it is dropped instead.
    struct HeldCache
    {
        std::vector<uint8_t> message;  // the whole validated CacheSubscribed
        bool heldBack{};               // items were stripped, or all of it was
        bool stale{};                  // a later delta makes a replay unsafe
    };
    std::unordered_map<uint64_t, HeldCache> m_heldCaches;

    // When each client's CURRENT run of voucher failures started, for the
    // mode-3 kick grace. Cleared the moment a check passes in full, so the
    // grace covers every transient mismatch -- a voucher that is a second
    // behind what the player just did -- and nothing else.
    std::unordered_map<uint64_t, int64_t> m_voucherFailingSince;
    std::unordered_map<uint64_t, int64_t> m_voucherLastFailure;
    // 10 Nov 2026: when this server last asked each player for a fresh
    // voucher, how many times, and when it first asked (for the log line that
    // says how long the skins were held back).
    struct VoucherAsk
    {
        int64_t firstAt{};
        int64_t lastAt{};
        int count{};
    };
    std::unordered_map<uint64_t, VoucherAsk> m_voucherAsks;

    // Said once per server run: the host's voucher lifetime is shorter than
    // the configured expiry grace, so the host is what bounds it.
    bool m_expiryGraceClampLogged{};

    bool m_sentWelcome{};
};
