#include "stdafx.h"
#include "gc_server.h"
#include "gc_const.h"
#include "gc_const_csgo.h"
#include "config.h"
#include "graffiti.h"
#include "item_schema.h"
#include "networking_shared.h"
#include "refund.h"
#include "server_stats.h"
#include "sticker_placement.h"
#include "sticker_sheet.h"
#include "voucher.h"

#include <algorithm>

// yuck!! needed for CSteamID (construct full id from account id)
#include "steam/steamclientpublic.h"

ServerGC::ServerGC()
{
    // also called from ClientGC's constructor
    Graffiti::Initialize();

    StartThread();

    Platform::Print("ServerGC spawned\n");
}

ServerGC::~ServerGC()
{
    StopThread();
    Platform::Print("ServerGC destroyed\n");
}

// Every event for the server's GC comes in here, on its own thread.
void ServerGC::HandleEvent(GCEvent type, uint64_t id, const std::vector<uint8_t> &buffer)
{
    switch (type)
    {
    case GCEvent::Message:
        HandleMessage(static_cast<uint32_t>(id), buffer.data(), static_cast<uint32_t>(buffer.size()));
        break;

    case GCEvent::NetMessage:
        HandleNetMessage(id, buffer.data(), static_cast<uint32_t>(buffer.size()));
        break;

    case GCEvent::ClientSOCacheUnsubscribe:
        HandleClientSOCacheUnsubscribe(id);
        break;

    default:
        assert(false);
        break;
    }
}

// Every message from the match server comes in here and is sent to the function
// that answers it.
void ServerGC::HandleMessage(uint32_t type, const void *data, uint32_t size)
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
        case k_EMsgGCServerHello:
            SendServerWelcome();
            break;

        case k_EMsgGCCStrike15_v2_Server2GCClientValidate:
            // server doesn't want a response so ignore
            break;

        case k_EMsgGC_IncrementKillCountAttribute:
            IncrementKillCountAttribute(messageRead);
            break;

        default:
            Platform::Print("ServerGC::HandleMessage: unhandled protobuf message %s)\n",
                MessageName(messageRead.TypeUnmasked()));
            break;
        }
    }
}

// A player left the server: forgets their items.
void ServerGC::HandleClientSOCacheUnsubscribe(uint64_t steamId)
{
    Platform::Print("HandleClientSOCacheUnsubscribe: %llu\n", steamId);

    m_gcClients.erase(std::remove(m_gcClients.begin(), m_gcClients.end(), steamId), m_gcClients.end());
    m_rejectCounts.erase(steamId);
    m_vouchers.erase(steamId);
    m_voucherIndexes.erase(steamId); // 7 Oct 2026
    m_knownItemIds.erase(steamId);   // 7 Oct 2026
    m_voucherFailures.erase(steamId);
    m_heldCaches.erase(steamId);
    m_voucherFailingSince.erase(steamId);
    m_voucherLastFailure.erase(steamId);
    m_voucherAsks.erase(steamId); // 10 Nov 2026
    g_serverStats.gcClients.store(static_cast<uint32_t>(m_gcClients.size()), std::memory_order_relaxed);

    // their crafts leave with them
    const auto relayed = m_sheetsRelayed.find(steamId);
    if (relayed != m_sheetsRelayed.end() && !relayed->second.empty())
    {
        for (uint64_t recipient : m_gcClients)
        {
            SendStickerSheet(recipient, steamId, {});
        }
    }
    m_sheetsRelayed.erase(steamId);
    m_sheetsSent.erase(steamId);
    m_shownItems.erase(steamId);
    // and their looks (item_looks.h)
    const auto looks = m_looksRelayed.find(steamId);
    if (looks != m_looksRelayed.end() && !looks->second.empty())
    {
        for (uint64_t recipient : m_gcClients)
        {
            SendItemLooks(recipient, steamId, {});
        }
    }
    m_looksRelayed.erase(steamId);
    m_sheetWindows.erase(steamId);
    for (auto it = m_itemShownBy.begin(); it != m_itemShownBy.end();)
    {
        it = it->second == steamId ? m_itemShownBy.erase(it) : std::next(it);
    }

    CMsgSOCacheUnsubscribed message;
    message.mutable_owner_soid()->set_type(SoIdTypeSteamId);
    message.mutable_owner_soid()->set_id(steamId);

    GCMessageWrite write{ k_ESOMsg_CacheUnsubscribed, message };
    PostToHost(HostEvent::Message, write.TypeMasked(), write.Data(), write.Size());
}

template<typename T>
static bool ValidateMessageOwnerSOID(GCMessageRead &messageRead, uint64_t steamId, std::optional<GCMessageWrite> &)
{
    T message;
    if (!messageRead.ReadProtobuf(message))
    {
        Platform::Print("ValidateMessageOwnerSOID %llu: parsing failed\n", steamId);
        return false;
    }

    if (message.owner_soid().type() != SoIdTypeSteamId
        || message.owner_soid().id() != steamId)
    {
        Platform::Print("ValidateMessageOwnerSOID %llu: steam id mismatch (message has %llu)\n",
            steamId, message.owner_soid().id());
        return false;
    }

    return true;
}

// E3: was 64 ("FIXME: made up") and overflow used to discard the whole cache,
// which also skipped m_gcClients registration. 256 equipped items fit well
// under the 512 KB GNS reliable-message limit (no chunking exists here).
constexpr int MaxServerSOCacheItems = 256;

// Keeps only the items a player really has equipped, so the server does not hold
// whole inventories.
static bool RemoveUnequippedItems(CMsgSOCacheSubscribed &message, int &itemCount)
{
    bool modified = false;

    for (auto it = message.mutable_objects()->begin(); it != message.mutable_objects()->end(); it++)
    {
        if (it->type_id() != SOTypeItem)
        {
            continue;
        }

        for (auto obj = it->mutable_object_data()->begin(); obj != it->mutable_object_data()->end(); )
        {
            CSOEconItem item;
            if (!item.ParseFromString(*obj) || !item.equipped_state_size())
            {
                obj = it->mutable_object_data()->erase(obj);
                modified = true;
            }
            else if (itemCount >= MaxServerSOCacheItems)
            {
                // over the cap: keep the first MaxServerSOCacheItems equipped
                // items instead of rejecting the whole cache (partial skins
                // beat none, and the client must still get registered)
                obj = it->mutable_object_data()->erase(obj);
                modified = true;
            }
            else
            {
                obj++;
                itemCount++;
            }
        }
    }

    return modified;
}

// Checks that a message about an item comes from the player who owns it.
template<>
bool ValidateMessageOwnerSOID<CMsgSOCacheSubscribed>(GCMessageRead &messageRead, uint64_t steamId, std::optional<GCMessageWrite> &sanitized)
{
    CMsgSOCacheSubscribed message;
    if (!messageRead.ReadProtobuf(message))
    {
        Platform::Print("ValidateMessageOwnerSOID %llu: parsing failed\n", steamId);
        return false;
    }

    if (message.owner_soid().type() != SoIdTypeSteamId
        || message.owner_soid().id() != steamId)
    {
        Platform::Print("ValidateMessageOwnerSOID %llu: steam id mismatch (message has %llu)\n",
            steamId, message.owner_soid().id());
        return false;
    }

    size_t oldSize = message.ByteSizeLong();

    int itemCount = 0;
    bool modified = RemoveUnequippedItems(message, itemCount);

    if (itemCount >= MaxServerSOCacheItems)
    {
        // S4: counted, not just logged. "SOME of my skins show" (Appendix A
        // bucket 4a) is this line and nothing else, and one log entry per
        // player per connect is invisible in a weekend of server logs.
        g_serverStats.cachesTruncated.fetch_add(1, std::memory_order_relaxed);
        Platform::Print("Client %llu socache hit the %d equipped-item cap, extra items truncated\n",
            steamId, MaxServerSOCacheItems);
    }

    if (modified)
    {
        Platform::Print("SOCache from %llu had to be cleaned up (%zu -> %zu bytes)\n", steamId, oldSize, message.ByteSizeLong());
        sanitized.emplace(k_ESOMsg_CacheSubscribed, message);
    }

    return true;
}

void ServerGC::HandleNetMessage(uint64_t steamId, const void *data, uint32_t size)
{
    // S-H5: was unconditional. On a full server this printed thousands of
    // lines an hour and drowned every line worth reading. Behind a config key
    // now (server_log_every_message), off by default.
    if (GetConfig().ServerLogEveryMessage())
    {
        Platform::Print("HandleNetMessage: %llu, %u bytes\n", steamId, size);
    }

    GCMessageRead validate{ 0, data, size };
    if (!validate.IsValid())
    {
        assert(false);
        return;
    }


    if (!validate.IsProtobuf())
    {
        if (validate.TypeUnmasked() == k_EMsgNetworkVoucher)
        {
            HandleVoucher(steamId, validate);
            return;
        }

        if (validate.TypeUnmasked() == k_EMsgNetworkStickerSheet)
        {
            HandleStickerSheet(steamId, validate);
            return;
        }

        if (validate.TypeUnmasked() == k_EMsgNetworkGiftRequest)
        {
            GiftRequest(steamId, validate);
            return;
        }

        if (validate.TypeUnmasked() == k_EMsgNetworkGiftDelivery)
        {
            // relayed to the recipient clients, not forwarded to the game server
            RelayGiftDelivery(steamId, validate);
            return;
        }

        // all the other allowed messages are protobuf based
        Platform::Print("ServerGC: ignoring non protobuf message %u from %llu\n",
            validate.TypeUnmasked(), steamId);
        return;
    }

    // validate the type and contents
    bool isValid = false;
    bool ackCache = false;
    std::vector<uint8_t> cacheCopy;
    std::optional<GCMessageWrite> sanitized;

    switch (validate.TypeUnmasked())
    {
    case k_ESOMsg_Create:
    case k_ESOMsg_Update:
    case k_ESOMsg_Destroy:
        isValid = ValidateMessageOwnerSOID<CMsgSOSingleObject>(validate, steamId, sanitized);
        break;

    case k_ESOMsg_CacheSubscribed:
        isValid = ValidateMessageOwnerSOID<CMsgSOCacheSubscribed>(validate, steamId, sanitized);
        if (isValid)
        {
            if (std::find(m_gcClients.begin(), m_gcClients.end(), steamId) == m_gcClients.end())
            {
                Platform::Print("ServerGC: tracking gc client %llu for gift deliveries\n", steamId);
                m_gcClients.push_back(steamId);
                g_serverStats.gcClients.store(static_cast<uint32_t>(m_gcClients.size()),
                    std::memory_order_relaxed);
            }

            // everyone else's crafts, exactly (sticker_sheet.h): with every
            // cache, so a client whose GC started again while still tracked
            // here has them too (the same sheet again changes nothing there)
            SendStickerSheetsTo(steamId);
            // and what everyone else's items look like (item_looks.h)
            SendItemLooksTo(steamId);

            // E1: acknowledge the (validated) cache so the client stops re-sending
            // it; NetworkingServer sees this go out and stops the connect retries.
            // Re-sends before the ack lands simply replace the cache - idempotent.
            // Sent below, once the voucher check has had its say -- see there
            // for why it goes out either way.
            ackCache = true;
        }
        break;

    case k_ESOMsg_UpdateMultiple:
        isValid = ValidateMessageOwnerSOID<CMsgSOMultipleObjects>(validate, steamId, sanitized);
        break;

    case k_EMsgGCItemAcknowledged:
    {
        // 7 Oct 2026: this was passed to the server's game with no check at
        // all. It names an item, so it gets the same question every other
        // message gets: is it about the sender's own account?
        CMsgItemAcknowledged acknowledged;
        isValid = validate.ReadProtobuf(acknowledged)
            && acknowledged.iteminfo().accountid() == static_cast<uint32_t>(steamId & 0xffffffff);
        if (!isValid)
        {
            Platform::Print("ServerGC: item acknowledgement from %llu is not about their own account\n", steamId);
        }
        break;
    }
    }

    // 7 Oct 2026: count the items this client has told us about, and refuse a
    // message that would take them past the limit (see NoteClientItems).
    if (isValid)
    {
        const void *countData = sanitized.has_value() ? sanitized->Data() : data;
        const uint32_t countSize = sanitized.has_value() ? sanitized->Size() : size;
        if (!NoteClientItems(steamId, validate.TypeUnmasked(), countData, countSize))
        {
            isValid = false;
        }
    }

    // V2: what the client is showing, kept so a voucher that arrives a moment
    // later can repair the message instead of the player losing their skins
    // for the match. Taken BEFORE the voucher check, so a replay starts from
    // what the client actually sent rather than from what survived the check.
    if (isValid)
    {
        switch (validate.TypeUnmasked())
        {
        case k_ESOMsg_Create:
        case k_ESOMsg_Update:
        case k_ESOMsg_Destroy:
        case k_ESOMsg_UpdateMultiple:
        {
            // The client has moved past the cache it sent us. Replaying that
            // cache now would undo this delta -- putting back an item the
            // player destroyed, traded or re-keyed -- so it stops being
            // replayable. A voucher can still repair the NEXT cache.
            auto held = m_heldCaches.find(steamId);
            if (held != m_heldCaches.end())
            {
                held->second.stale = true;
            }
            break;
        }

        case k_ESOMsg_CacheSubscribed:
        {
            // Taken now, kept only if the check below cannot pass it all (see
            // the end of this function) -- so the map holds the caches that
            // are actually waiting on a voucher, and nothing else.
            constexpr size_t MaxHeldCacheBytes = 512 * 1024;
            const void *cacheData = sanitized.has_value() ? sanitized->Data() : data;
            const uint32_t cacheSize = sanitized.has_value() ? sanitized->Size() : size;
            if (cacheSize <= MaxHeldCacheBytes)
            {
                cacheCopy.assign(static_cast<const uint8_t *>(cacheData),
                    static_cast<const uint8_t *>(cacheData) + cacheSize);
            }
            m_heldCaches.erase(steamId);
            break;
        }

        default:
            break;
        }
    }

    // The voucher check, after the message is known to be well formed and
    // the client's own. Runs on the SANITIZED cache (unequipped items already
    // gone), so a player's whole backpack is never held against them -- only
    // what they are showing other players.
    bool heldBack = false;
    if (isValid)
    {
        switch (validate.TypeUnmasked())
        {
        case k_ESOMsg_Create:
        case k_ESOMsg_Update:
        case k_ESOMsg_UpdateMultiple:
        case k_ESOMsg_CacheSubscribed:
            if (sanitized.has_value())
            {
                // the already-sanitized bytes are the input; VouchedFor may
                // replace them with a further-trimmed message, so it works
                // from a copy of the bytes
                const std::vector<uint8_t> previous(
                    static_cast<const uint8_t *>(sanitized->Data()),
                    static_cast<const uint8_t *>(sanitized->Data()) + sanitized->Size());
                isValid = VouchedFor(steamId, validate.TypeUnmasked(), previous.data(),
                    static_cast<uint32_t>(previous.size()), sanitized, heldBack);
            }
            else
            {
                isValid = VouchedFor(steamId, validate.TypeUnmasked(), data, size, sanitized, heldBack);
            }
            break;

        default:
            break;
        }
    }

    // Worth replaying later exactly when the check could not pass all of it.
    if (validate.TypeUnmasked() == k_ESOMsg_CacheSubscribed
        && !cacheCopy.empty() && (heldBack || !isValid))
    {
        HeldCache &held = m_heldCaches[steamId];
        held.message = std::move(cacheCopy);
        held.heldBack = true;
        held.stale = false;
    }

    if (ackCache)
    {
        // E1's ack, for any cache that VALIDATED -- including one the voucher
        // check then held back.
        //
        // Withholding it looked like a free second line of recovery and was
        // not: the ack is also what stops NetworkingServer's connect retries,
        // and a client with no voucher at all (an old launcher -- a case this
        // is meant to tolerate) never gets one. It would re-upload its whole
        // cache every few seconds for the length of the match, and every copy
        // would be parsed, matched and stored here. Recovery belongs to
        // ReplayHeldCache, which costs nothing while it waits.
        GCMessageWrite ack{ k_EMsgNetworkCacheAck };
        PostToHost(HostEvent::NetMessage, steamId, ack.Data(), ack.Size());
    }

    if (!isValid)
    {
        // S4: per-sender, because the number only means something per sender.
        // Rejects concentrated on one steam id is a client to go and look at
        // (old build, malformed inventory.txt); rejects spread across many is
        // abuse, and the S2 budgets are what answer that.
        const uint32_t rejects = ++m_rejectCounts[steamId];
        g_serverStats.validationRejects.fetch_add(1, std::memory_order_relaxed);
        Platform::Print("ServerGC: ignoring net message %u from %llu (%u reject(s) from them so far)\n",
            validate.TypeUnmasked(), steamId, rejects);
        return;
    }

    if (!m_sentWelcome)
    {
        // FIXME: ideally we'd sent this on steam logon, instead of on demand...
        Platform::Print("Sending server welcome due to net message\n");
        SendServerWelcome();
    }

    if (sanitized.has_value())
    {
        // pass the sanitized message
        ForwardToGame(steamId, sanitized->TypeMasked(), sanitized->Data(), sanitized->Size());
    }
    else
    {
        // otherwise the old message was fine
        ForwardToGame(steamId, validate.TypeMasked(), data, size);
    }
}

// ---------------------------------------------------------------------------
// Inventory vouchers (voucher.h)
// ---------------------------------------------------------------------------

// Inventory vouchers (voucher.h). The client sends the host-signed voucher right
// before its cache; every equipped item the client then shows us is checked
// against it.
void ServerGC::HandleVoucher(uint64_t steamId, GCMessageRead &messageRead)
{
    const uint32_t textSize = messageRead.ReadUint32();
    const void *text = textSize ? messageRead.ReadData(textSize) : nullptr;
    if (!messageRead.IsValid() || textSize > 1024 * 1024)
    {
        Platform::Print("ServerGC: malformed voucher message from %llu, ignoring\n", steamId);
        return;
    }

    const GCConfig &config = GetConfig();
    if (config.VoucherMode() == 0)
    {
        return; // nothing to check it with, or told not to
    }

    if (textSize == 0)
    {
        // an updated client whose launcher wrote no voucher: the host has no
        // secret configured, or the launcher is older than the host
        Platform::Print("ServerGC: %llu presented an EMPTY voucher (launcher wrote none)\n", steamId);
        m_vouchers.erase(steamId);
        m_voucherIndexes.erase(steamId); // 7 Oct 2026: the index goes with the voucher
        return;
    }

    const int64_t now = static_cast<int64_t>(time(nullptr));
    Voucher::Parsed parsed;
    Voucher::Result result = Voucher::Verify(std::string{ static_cast<const char *>(text), textSize },
        config.VoucherSecret(), steamId, static_cast<uint64_t>(now), parsed);
    const auto held = m_vouchers.find(steamId);

    // V2: a short grace past the stamped expiry.
    //
    // The expiry is there so a voucher cannot be kept and replayed after the
    // items in it are gone; a few minutes either way does not change that,
    // and the alternative turned out to be worse than the risk. A host that
    // is unreachable for the voucher's whole lifetime -- a restart, a network
    // blip, a launcher that could not refresh -- left every player on the
    // server holding a just-expired voucher, and in mode 2 that stripped all
    // of them at once. The signature is still required, the steam id is still
    // required, and anything past the grace is still refused.
    if (result == Voucher::Result::Expired)
    {
        const int64_t over = now - static_cast<int64_t>(parsed.expires);
        // Never longer than the voucher's own lifetime: a host that issues
        // short-lived vouchers has chosen a short window on purpose, and the
        // grace must not quietly multiply it.
        const int64_t lifetime = static_cast<int64_t>(parsed.expires) - static_cast<int64_t>(parsed.issued);
        const int64_t grace = std::min<int64_t>(config.VoucherExpiryGrace(), std::max<int64_t>(lifetime, 0));
        if (grace < config.VoucherExpiryGrace() && !m_expiryGraceClampLogged)
        {
            // Said once, because it is the operator's decision to know about:
            // the host's own lifetime is shorter than the grace configured
            // here, so the host is what sets it.
            m_expiryGraceClampLogged = true;
            Platform::Print("ServerGC: the host signs %llds vouchers, so voucher_expiry_grace is capped at "
                            "that (%ds configured)\n",
                static_cast<long long>(lifetime), config.VoucherExpiryGrace());
        }
        if (over <= grace)
        {
            Platform::Print("ServerGC: voucher from %llu expired %lld s ago, inside the %lld s grace: accepted "
                            "(their launcher has not been able to refresh it -- check the host)\n",
                steamId, static_cast<long long>(over), static_cast<long long>(grace));
            result = Voucher::Result::Ok;
        }
    }

    if (result != Voucher::Result::Ok)
    {
        Platform::Print("ServerGC: voucher from %llu REJECTED (%s)\n", steamId, Voucher::ResultName(result));
        m_vouchers.erase(steamId);
        m_voucherIndexes.erase(steamId); // 7 Oct 2026: the index goes with the voucher
        VoucherFailed(steamId, Voucher::ResultName(result));
        return;
    }

    // V2: ONLY FORWARDS. Once this session has accepted a voucher, the only
    // one that replaces it is one that is strictly newer.
    //
    // Two things fall out of that. A client picks which of its vouchers to
    // present, and an older one describes an inventory it may no longer have
    // -- the knife it traded away is still in last hour's voucher, and that
    // voucher stays validly signed until it expires. And a client that
    // presents the same voucher over and over (which every client does: one
    // goes out with each cache request and each refresh) gets no work out of
    // this side beyond the signature check.
    //
    // "Newer" is a step in EITHER field, because the two move independently:
    // `issued` is the host's clock at signing time and `inventoryVersion` is
    // the per-player counter it bumps on every write (players.inventory_version
    // = inventory_version + 1), so a clock that steps backwards cannot freeze
    // a player out, and two vouchers signed within the same second are still
    // ordered by the counter.
    if (held != m_vouchers.end())
    {
        const bool newer = parsed.issued > held->second.issued
            || parsed.inventoryVersion > held->second.inventoryVersion;
        if (!newer)
        {
            // The same voucher again is the ordinary case and says nothing;
            // an older one is worth a line.
            if (parsed.issued < held->second.issued
                || parsed.inventoryVersion < held->second.inventoryVersion)
            {
                Platform::Print("ServerGC: voucher from %llu is OLDER than the one they already "
                                "presented (issued %llu vs %llu, version %llu vs %llu): ignored\n",
                    steamId, static_cast<unsigned long long>(parsed.issued),
                    static_cast<unsigned long long>(held->second.issued),
                    static_cast<unsigned long long>(parsed.inventoryVersion),
                    static_cast<unsigned long long>(held->second.inventoryVersion));
            }
            return;
        }
    }

    Platform::Print("ServerGC: voucher from %llu ok: %zu item(s), inventory version %llu, expires in %lld s\n",
        steamId, parsed.entries.size(), static_cast<unsigned long long>(parsed.inventoryVersion),
        static_cast<long long>(parsed.expires) - static_cast<long long>(now));
    // 10 Nov 2026: if this came because we asked for it, say how long the
    // player's items were held back -- the number that tells whether the
    // fresh-voucher request is doing its job.
    const auto asked = m_voucherAsks.find(steamId);
    if (asked != m_voucherAsks.end())
    {
        Platform::Print("ServerGC: %llu's new voucher came %lld s after we first asked for it (%d ask(s))\n",
            steamId, static_cast<long long>(now - asked->second.firstAt), asked->second.count);
        m_voucherAsks.erase(asked);
    }
    m_vouchers[steamId] = std::move(parsed);
    m_voucherIndexes.erase(steamId); // 7 Oct 2026: rebuilt from the new voucher when next needed
    ReplayHeldCache(steamId);
}

// V2: a cache the voucher check could not pass in full, re-checked against
// the voucher we now hold and forwarded if it does better this time.
//
// This is the repair path for every "my skins are gone" report that was not
// a real mismatch: the voucher that was missing, stale by one save, or one
// second behind the cache. The client is not asked to do anything -- it has
// already told us what it holds, and this side is the one that decided not
// to pass it on.
void ServerGC::ReplayHeldCache(uint64_t steamId)
{
    auto held = m_heldCaches.find(steamId);
    if (held == m_heldCaches.end() || !held->second.heldBack || held->second.message.empty())
    {
        return;
    }
    if (held->second.stale)
    {
        // The client has sent deltas since; re-sending this cache would undo
        // them. Its next cache gets the benefit instead, and this one is of
        // no further use to anyone.
        m_heldCaches.erase(held);
        return;
    }

    GCMessageRead read{ 0, held->second.message.data(),
        static_cast<uint32_t>(held->second.message.size()) };
    if (!read.IsValid())
    {
        m_heldCaches.erase(held);
        return;
    }

    std::optional<GCMessageWrite> sanitized;
    bool heldBack = false;
    // allowKick false: this is the server re-examining a decision it has
    // already made, not the client doing anything new. Kicking here would
    // mean a voucher that repaired nine items out of ten kicked the player
    // for the tenth, at a moment they did nothing at all.
    const bool pass = VouchedFor(steamId, read.TypeUnmasked(), held->second.message.data(),
        static_cast<uint32_t>(held->second.message.size()), sanitized, heldBack, /*allowKick=*/false);
    if (!pass)
    {
        Platform::Print("ServerGC: replayed %llu's cache under their new voucher, still not passing\n", steamId);
        return;
    }

    Platform::Print("ServerGC: replaying %llu's cache under their new voucher%s\n",
        steamId, heldBack ? " (some items still held back)" : " (all items covered now)");

    if (sanitized.has_value())
    {
        ForwardToGame(steamId, sanitized->TypeMasked(), sanitized->Data(), sanitized->Size());
    }
    else
    {
        ForwardToGame(steamId, read.TypeMasked(), held->second.message.data(),
            static_cast<uint32_t>(held->second.message.size()));
    }

    // Harmless if the client already had one (it sets a bool): what matters
    // is that a cache which reaches the game late is still acknowledged.
    GCMessageWrite ack{ k_EMsgNetworkCacheAck };
    PostToHost(HostEvent::NetMessage, steamId, ack.Data(), ack.Size());

    if (heldBack)
    {
        held->second.heldBack = true;
    }
    else
    {
        // Everything is through; there is nothing left to hold.
        m_heldCaches.erase(held);
    }
}

// The voucher entries that share an item's definition, for the log: when an
// item is not covered, the difference is in one of the other fields, and
// this puts the candidates next to it so the field can be read off.
static std::string SimilarVoucherEntries(const std::vector<VoucherEntry> &entries, uint32_t defIndex)
{
    std::string out;
    int shown = 0;
    for (const VoucherEntry &entry : entries)
    {
        if (entry.defIndex != defIndex)
        {
            continue;
        }
        if (shown == 3)
        {
            out += " | ...";
            break;
        }
        out += shown ? " | " : "";
        out += entry.Canonical();
        shown++;
    }
    return shown ? out : std::string("(no entry with this def_index at all)");
}

// 7 Oct 2026: a limit on how many different items one client can put into
// this server's memory.
//
// The full cache a client sends on connecting is cut down to its equipped
// items and capped at MaxServerSOCacheItems. The single-item messages that
// follow (Create, Update, UpdateMultiple) had no limit at all, so a client
// could keep adding made-up items for as long as it stayed connected. They
// cannot simply be held to the same 256: an honest client sends one of these
// for every item it unboxes or moves in its backpack, equipped or not. So the
// ids are counted per client, a Destroy takes one off again, a new full cache
// starts the count afresh, and a message that would take the count past
// MaxServerKnownItems is refused. That is far more than an honest player's
// game sends in one stay on a server, and it still bounds what one client
// can cost this server to a few megabytes.
//
// Returns false when the message must be refused.
constexpr size_t MaxServerKnownItems = 16384;

// Checks the items a player sends before the server uses them.
bool ServerGC::NoteClientItems(uint64_t steamId, uint32_t type, const void *data, uint32_t size)
{
    GCMessageRead read{ 0, data, size };
    if (!read.IsValid() || !read.IsProtobuf())
    {
        return true;
    }

    const auto itemIdOf = [](const std::string &bytes, uint64_t &idOut) {
        CSOEconItem item;
        if (!item.ParseFromString(bytes) || !item.id())
        {
            return false;
        }
        idOut = item.id();
        return true;
    };

    switch (type)
    {
    case k_ESOMsg_CacheSubscribed:
    {
        CMsgSOCacheSubscribed cache;
        if (!read.ReadProtobuf(cache))
        {
            return true;
        }
        std::unordered_set<uint64_t> &known = m_knownItemIds[steamId];
        known.clear();
        for (const auto &objects : cache.objects())
        {
            if (objects.type_id() != SOTypeItem)
            {
                continue;
            }
            for (const std::string &bytes : objects.object_data())
            {
                uint64_t id = 0;
                if (itemIdOf(bytes, id))
                {
                    known.insert(id);
                }
            }
        }
        return true;
    }

    case k_ESOMsg_Create:
    case k_ESOMsg_Update:
    case k_ESOMsg_Destroy:
    {
        CMsgSOSingleObject single;
        uint64_t id = 0;
        if (!read.ReadProtobuf(single) || single.type_id() != SOTypeItem || !itemIdOf(single.object_data(), id))
        {
            return true;
        }
        std::unordered_set<uint64_t> &known = m_knownItemIds[steamId];
        if (type == k_ESOMsg_Destroy)
        {
            known.erase(id);
            return true;
        }
        if (known.count(id))
        {
            return true;
        }
        if (known.size() >= MaxServerKnownItems)
        {
            Platform::Print("ServerGC: %llu has told this server about %zu items, the limit; refusing more\n",
                steamId, known.size());
            return false;
        }
        known.insert(id);
        return true;
    }

    case k_ESOMsg_UpdateMultiple:
    {
        CMsgSOMultipleObjects multiple;
        if (!read.ReadProtobuf(multiple))
        {
            return true;
        }
        std::unordered_set<uint64_t> &known = m_knownItemIds[steamId];
        std::unordered_set<uint64_t> added;
        for (const auto &object : multiple.objects_modified())
        {
            uint64_t id = 0;
            if (object.type_id() == SOTypeItem && itemIdOf(object.object_data(), id) && !known.count(id))
            {
                added.insert(id);
            }
        }
        if (known.size() + added.size() > MaxServerKnownItems)
        {
            Platform::Print("ServerGC: %llu has told this server about %zu items and this message adds %zu, "
                            "past the limit; refusing it\n",
                steamId, known.size(), added.size());
            return false;
        }
        known.insert(added.begin(), added.end());
        return true;
    }

    default:
        return true;
    }
}

// Checks every equipped item in the message against the client's voucher.
// Returns false to drop the whole message (no voucher at all in mode 2+, or an
// unvouched item in a single-object message).
bool ServerGC::VouchedFor(uint64_t steamId, uint32_t type, const void *data, uint32_t size,
    std::optional<GCMessageWrite> &sanitized, bool &heldBack, bool allowKick)
{
    heldBack = false;
    const int mode = GetConfig().VoucherMode();
    if (mode == 0)
    {
        return true;
    }

    GCMessageRead read{ 0, data, size };
    if (!read.IsValid() || !read.IsProtobuf())
    {
        return true;
    }

    // Every equipped item in the message, with a way to drop it again.
    // Unequipped items are never checked: they are not shown to anyone.
    struct Slot
    {
        CSOEconItem item;
        std::string *bytes;   // where it lives in the parsed message
    };
    std::vector<Slot> slots;

    CMsgSOSingleObject single;
    CMsgSOMultipleObjects multiple;
    CMsgSOCacheSubscribed cache;

    auto consider = [&slots](std::string *bytes) {
        CSOEconItem item;
        if (item.ParseFromString(*bytes) && item.equipped_state_size())
        {
            slots.push_back({ std::move(item), bytes });
        }
    };

    switch (type)
    {
    case k_ESOMsg_Create:
    case k_ESOMsg_Update:
        if (read.ReadProtobuf(single) && single.type_id() == SOTypeItem)
        {
            consider(single.mutable_object_data());
        }
        break;

    case k_ESOMsg_UpdateMultiple:
        if (read.ReadProtobuf(multiple))
        {
            for (auto &object : *multiple.mutable_objects_modified())
            {
                if (object.type_id() == SOTypeItem)
                {
                    consider(object.mutable_object_data());
                }
            }
        }
        break;

    case k_ESOMsg_CacheSubscribed:
        if (read.ReadProtobuf(cache))
        {
            for (auto &objects : *cache.mutable_objects())
            {
                if (objects.type_id() != SOTypeItem)
                {
                    continue;
                }
                for (std::string &bytes : *objects.mutable_object_data())
                {
                    consider(&bytes);
                }
            }
        }
        break;

    default:
        return true;
    }

    if (slots.empty())
    {
        return true; // nothing shown to anyone, nothing to vouch for
    }

    auto voucher = m_vouchers.find(steamId);
    if (voucher == m_vouchers.end())
    {
        // an old client (never sends one), or one whose voucher was rejected
        Platform::Print("ServerGC: %llu shows %zu equipped item(s) with NO valid voucher\n", steamId, slots.size());
        VoucherFailed(steamId, "no voucher", allowKick);
        heldBack = mode >= 2;
        return mode < 2;
    }

    // a copy per message: a re-sent cache must not consume the entries the
    // previous copy of it consumed
    // 7 Oct 2026: the voucher is sorted for matching once and kept (see
    // Voucher::MatchIndex); this used to be redone from scratch for every
    // message. The answers are the same.
    auto index = m_voucherIndexes.find(steamId);
    if (index == m_voucherIndexes.end())
    {
        index = m_voucherIndexes.emplace(steamId, Voucher::MatchIndex{ voucher->second.entries }).first;
    }
    Voucher::Matcher matcher{ index->second };
    std::vector<std::string *> unvouched;
    for (Slot &slot : slots)
    {
        const VoucherEntry entry = Voucher::EntryFromItem(slot.item);
        if (matcher.Take(entry))
        {
            continue;
        }
        if (unvouched.size() < 8)
        {
            Platform::Print("ServerGC: %llu item %llu NOT in voucher: %s\n",
                steamId, static_cast<unsigned long long>(slot.item.id()), entry.Canonical().c_str());
            Platform::Print("ServerGC:   voucher has for def %u: %s\n",
                entry.defIndex, SimilarVoucherEntries(voucher->second.entries, entry.defIndex).c_str());
        }
        unvouched.push_back(slot.bytes);
    }

    if (unvouched.empty())
    {
        // A CACHE that passes in full ends the failing spell: the cache is
        // the client's complete equipped set, so passing it is evidence the
        // client has stopped showing whatever it was showing. A passing
        // DELTA is not -- it says one item is fine and nothing about the
        // rest, and treating it as the all-clear let a client alternate one
        // good item with its bad ones and never accumulate a spell at all,
        // which quietly turned mode 3 back into mode 2.
        if (type == k_ESOMsg_CacheSubscribed)
        {
            m_voucherFailingSince.erase(steamId);
            m_voucherLastFailure.erase(steamId);
            m_voucherFailures.erase(steamId);
        }
        return true;
    }

    Platform::Print("ServerGC: %llu: %zu of %zu equipped item(s) not covered by their voucher (message %u)\n",
        steamId, unvouched.size(), slots.size(), type);
    VoucherFailed(steamId, "items not in voucher", allowKick);
    if (mode < 2)
    {
        return true;
    }

    heldBack = true;

    // Mode 2+: a single-object message is all one item, so it goes. A cache
    // or a batch keeps everything that WAS vouched for; only the offending
    // items are taken out, marked by emptying their bytes and then erased.
    if (type == k_ESOMsg_Create || type == k_ESOMsg_Update)
    {
        return false;
    }

    for (std::string *bytes : unvouched)
    {
        bytes->clear();
    }
    auto eraseEmpty = [](google::protobuf::RepeatedPtrField<std::string> &field) {
        for (int i = field.size() - 1; i >= 0; i--)
        {
            if (field.Get(i).empty())
            {
                field.DeleteSubrange(i, 1);
            }
        }
    };
    if (type == k_ESOMsg_UpdateMultiple)
    {
        for (int i = multiple.objects_modified_size() - 1; i >= 0; i--)
        {
            if (multiple.objects_modified(i).type_id() == SOTypeItem && multiple.objects_modified(i).object_data().empty())
            {
                multiple.mutable_objects_modified()->DeleteSubrange(i, 1);
            }
        }
        if (multiple.objects_modified_size() == 0)
        {
            return false;
        }
        sanitized.emplace(type, multiple);
    }
    else
    {
        for (auto &objects : *cache.mutable_objects())
        {
            if (objects.type_id() == SOTypeItem)
            {
                eraseEmpty(*objects.mutable_object_data());
            }
        }
        sanitized.emplace(type, cache);
    }
    Platform::Print("ServerGC: %llu: forwarded the message without those %zu item(s)\n", steamId, unvouched.size());
    return true;
}

// A player's proof of their items was not right: warns, waits or kicks, as
// config.txt says.
void ServerGC::VoucherFailed(uint64_t steamId, const char *what, bool allowKick)
{
    const uint32_t failures = ++m_voucherFailures[steamId];
    g_serverStats.voucherFailures.fetch_add(1, std::memory_order_relaxed);

    const int mode = GetConfig().VoucherMode();
    const int64_t now = static_cast<int64_t>(time(nullptr));

    // V2: a kick grace, for mode 3 only, measured from the start of the
    // CURRENT failing spell -- not from the connect, and not per failure.
    //
    // Both of the other readings are wrong in a way that costs an honest
    // player their game. Per failure kicks on the first one, and the first
    // one is routinely innocent: a client sends its cache and its voucher as
    // two messages, and anything it does in game -- a sticker, a name tag, an
    // unbox -- changes what it is showing seconds before the host has signed
    // the change. From the connect is no better: it protects the first minute
    // and nothing after it, so the same sticker at minute twenty is a kick.
    //
    // A spell ends the moment a check passes in full (VouchedFor), which is
    // what happens a second or two later when the new voucher lands. What is
    // left past the grace is a client that has been showing something nobody
    // will vouch for, continuously, for a minute -- which is the thing mode 3
    // is for.
    const int grace = GetConfig().VoucherKickGrace();
    // A spell that has had no failure in a whole grace window is over, even
    // without a clean cache to close it: what follows is a new problem and
    // is judged from its own beginning, not from an old one's.
    auto since = m_voucherFailingSince.find(steamId);
    if (since == m_voucherFailingSince.end()
        || now - m_voucherLastFailure[steamId] > static_cast<int64_t>(grace))
    {
        m_voucherFailingSince[steamId] = now;
        since = m_voucherFailingSince.find(steamId);
    }
    m_voucherLastFailure[steamId] = now;
    const int64_t failingFor = now - since->second;
    const bool kicking = allowKick && mode >= 3 && failingFor >= static_cast<int64_t>(grace);

    const char *action = kicking ? "kicking"
        : mode >= 3 ? "holding their items back (inside the kick grace)"
        : mode == 2 ? "holding their items back"
                    : "logged only";
    Platform::Print("ServerGC: voucher failure #%u for %llu (%s, failing for %llds): %s\n",
        failures, steamId, what, static_cast<long long>(failingFor), action);

    if (kicking)
    {
#if !defined(__APPLE__)
        if (!Refund_KickPlayer(steamId, "Your inventory could not be verified by the server. Restart the launcher and reconnect."))
        {
            Platform::Print("ServerGC: could not kick %llu (no server interfaces), their items are held back instead\n", steamId);
        }
#endif
        return;
    }

    // 10 Nov 2026: the items are being held back. Until now the only way out
    // was the player's next voucher, and that only came when their inventory
    // changed or their launcher's half-hourly refresh came round -- so a
    // player could play most of a half on default skins and then watch them
    // pop in. Ask for one now instead.
    AskForFreshVoucher(steamId, what);
}

void ServerGC::AskForFreshVoucher(uint64_t steamId, const char *why)
{
    // Only when something is actually held back (strip and kick modes). In
    // log-only mode the items already went through.
    if (GetConfig().VoucherMode() < 2)
    {
        return;
    }

    // Every 15 seconds at most, 8 times at most (two minutes): enough to get
    // through a launcher that was busy, never a stream of requests from a
    // client whose items really are not covered.
    constexpr int64_t AskEverySeconds = 15;
    constexpr int MaxAsks = 8;
    const int64_t now = static_cast<int64_t>(time(nullptr));
    VoucherAsk &ask = m_voucherAsks[steamId];
    if (ask.count >= MaxAsks || (ask.count > 0 && now - ask.lastAt < AskEverySeconds))
    {
        return;
    }
    if (ask.count == 0)
    {
        ask.firstAt = now;
    }
    ask.count++;
    ask.lastAt = now;

    Platform::Print("ServerGC: asking %llu's game for a fresh voucher (%s, ask %d of %d)\n",
        steamId, why, ask.count, MaxAsks);
    GCMessageWrite write{ k_EMsgNetworkVoucherNeeded };
    PostToHost(HostEvent::NetMessage, steamId, write.Data(), write.Size());
}

void ServerGC::SendServerWelcome()
{
    // we don't care about anything in this message, just reply

    CMsgCStrike15Welcome csWelcome;
    csWelcome.set_gscookieid(GameServerCookieId);

    CMsgClientWelcome welcome;
    welcome.set_version(0);
    welcome.set_game_data(csWelcome.SerializeAsString());
    welcome.set_rtime32_gc_welcome_timestamp(static_cast<uint32_t>(time(nullptr)));

    GCMessageWrite write{ k_EMsgGCServerWelcome, welcome };
    PostToHost(HostEvent::Message, write.TypeMasked(), write.Data(), write.Size());

    m_sentWelcome = true;
}

// ---------------------------------------------------------------------------
// What reaches the game (21 Oct 2026)
//
// An item carries at most 32 attributes over the network
// (MAX_ATTRIBUTES_PER_ITEM, fixed in the server and client binaries alike:
// econ_item_view.cpp's DT_AttributeList). A skin uses three, StatTrak two
// more, and every sticker an id and a wear -- so a StatTrak gun with ten
// placed stickers, each with its packed placement (280 + slot), is 35, and
// the last ones never reached anyone: stickers missing or unplaced for other
// players. The packed placements are only a fallback now (the exact ones
// travel in the owner's sticker sheet, sticker_sheet.h), so they go first,
// and then any sticker wear of exactly nothing (an unscraped sticker reads as
// fresh without one). What a sticker IS -- its id, a real wear -- always
// stays, and so does everything the voucher looks at.
constexpr int NetworkedAttributeLimit = 32;

static bool IsPackedPlacement(const CSOEconItemAttribute &attribute)
{
    return attribute.def_index() >= StickerPlacement::AttributeSlot0
        && attribute.def_index() < StickerPlacement::AttributeSlot0 + StickerPlacement::Slots;
}

static bool IsZeroStickerWear(const CSOEconItemAttribute &attribute)
{
    for (uint32_t slot = 0; slot < static_cast<uint32_t>(StickerPlacement::Slots); slot++)
    {
        if (attribute.def_index() == StickerPlacement::StickerAttribute(slot, StickerPlacement::StickerAttributeIsWear))
        {
            float wear = 1.0f;
            if (attribute.value_bytes().size() == sizeof(float))
            {
                memcpy(&wear, attribute.value_bytes().data(), sizeof(float));
            }
            return wear == 0.0f;
        }
    }
    return false;
}

// Returns how many attributes it took off.
static int FitNetworkedAttributes(CSOEconItem &item)
{
    const int before = item.attribute_size();
    if (before <= NetworkedAttributeLimit)
    {
        return 0;
    }
    auto shed = [&item](bool (*drop)(const CSOEconItemAttribute &)) {
        auto *attributes = item.mutable_attribute();
        for (int i = attributes->size() - 1; i >= 0 && attributes->size() > NetworkedAttributeLimit; i--)
        {
            if (drop(attributes->Get(i)))
            {
                attributes->DeleteSubrange(i, 1);
            }
        }
    };
    shed(&IsPackedPlacement);
    shed(&IsZeroStickerWear);
    return before - item.attribute_size();
}

// The slots of `item` holding a sticker.
static uint32_t StickerSlotsOf(const CSOEconItem &item)
{
    uint32_t slots = 0;
    for (const CSOEconItemAttribute &attribute : item.attribute())
    {
        const int slot = StickerPlacement::StickerSlotOfAttribute(attribute.def_index());
        uint32_t kit = 0;
        if (slot >= 0 && attribute.value_bytes().size() == sizeof(uint32_t))
        {
            memcpy(&kit, attribute.value_bytes().data(), sizeof(kit));
        }
        if (slot >= 0 && kit != 0)
        {
            slots |= 1u << slot;
        }
    }
    return slots;
}

// The paint and sticker attributes of an item as it goes to the game
// (item_looks.h): what the receiving clients make its materials from.
static ItemLooks::Look LookOf(const CSOEconItem &item)
{
    return ItemLooks::LookOfItem(item);
}

// One item of a message on its way to the game: noted (shown or not), and
// fitted. True when the item's bytes were changed.
static bool ShapeItem(std::unordered_map<uint64_t, ServerGC_ShownItem> &shown, std::string &bytes, bool destroy,
    bool &shownChanged, int &shed)
{
    CSOEconItem item;
    if (!item.ParseFromString(bytes))
    {
        return false;
    }
    if (destroy || !item.equipped_state_size())
    {
        shownChanged = shown.erase(item.id()) > 0 || shownChanged;
        return false;
    }
    ServerGC_ShownItem now;
    now.defIndex = item.def_index();
    now.stickerSlots = StickerSlotsOf(item);
    const int dropped = FitNetworkedAttributes(item);
    now.look = LookOf(item); // as the game is given it: after the fitting
    const auto was = shown.find(item.id());
    if (was == shown.end() || was->second.defIndex != now.defIndex || was->second.stickerSlots != now.stickerSlots
        || !ItemLooks::SameLook(was->second.look, now.look))
    {
        shown[item.id()] = now;
        shownChanged = true;
    }
    if (!dropped)
    {
        return false;
    }
    shed += dropped;
    bytes = item.SerializeAsString();
    return true;
}

// Changes an item list into the form the game understands, with every extra
// taken out.
bool ServerGC::ShapeForGame(uint64_t steamId, const void *data, uint32_t size, std::optional<GCMessageWrite> &shaped)
{
    GCMessageRead read{ 0, data, size };
    if (!read.IsValid() || !read.IsProtobuf())
    {
        return false;
    }
    auto &shown = m_shownItems[steamId];
    std::vector<uint64_t> before;
    before.reserve(shown.size());
    for (const auto &item : shown)
    {
        before.push_back(item.first);
    }
    bool shownChanged = false;
    int shed = 0;
    switch (read.TypeUnmasked())
    {
    case k_ESOMsg_Create:
    case k_ESOMsg_Update:
    case k_ESOMsg_Destroy:
    {
        CMsgSOSingleObject single;
        if (!read.ReadProtobuf(single) || single.type_id() != SOTypeItem)
        {
            break;
        }
        if (ShapeItem(shown, *single.mutable_object_data(), read.TypeUnmasked() == k_ESOMsg_Destroy, shownChanged, shed))
        {
            shaped.emplace(read.TypeUnmasked(), single);
        }
        break;
    }

    case k_ESOMsg_UpdateMultiple:
    {
        CMsgSOMultipleObjects multiple;
        if (!read.ReadProtobuf(multiple))
        {
            break;
        }
        bool changed = false;
        for (auto &object : *multiple.mutable_objects_modified())
        {
            if (object.type_id() == SOTypeItem)
            {
                changed = ShapeItem(shown, *object.mutable_object_data(), false, shownChanged, shed) || changed;
            }
        }
        if (changed)
        {
            shaped.emplace(k_ESOMsg_UpdateMultiple, multiple);
        }
        break;
    }

    case k_ESOMsg_CacheSubscribed:
    {
        CMsgSOCacheSubscribed cache;
        if (!read.ReadProtobuf(cache))
        {
            break;
        }
        // the whole of what the client shows, from now
        shownChanged = !shown.empty();
        shown.clear();
        bool changed = false;
        for (auto &objects : *cache.mutable_objects())
        {
            if (objects.type_id() != SOTypeItem)
            {
                continue;
            }
            for (std::string &bytes : *objects.mutable_object_data())
            {
                changed = ShapeItem(shown, bytes, false, shownChanged, shed) || changed;
            }
        }
        if (changed)
        {
            shaped.emplace(k_ESOMsg_CacheSubscribed, cache);
        }
        break;
    }

    default:
        break;
    }
    // first to show an item id holds it (m_itemShownBy)
    for (uint64_t id : before)
    {
        const auto claim = m_itemShownBy.find(id);
        if (shown.find(id) == shown.end() && claim != m_itemShownBy.end() && claim->second == steamId)
        {
            m_itemShownBy.erase(claim);
        }
    }
    for (const auto &item : shown)
    {
        m_itemShownBy.emplace(item.first, steamId);
    }
    if (shed)
    {
        // once a minute a player at most: a StatTrak gun with every sticker
        // slot placed is trimmed again on each of its kill updates
        static std::unordered_map<uint64_t, std::chrono::steady_clock::time_point> s_shedLogged;
        const auto now = std::chrono::steady_clock::now();
        auto logged = s_shedLogged.find(steamId);
        if (logged == s_shedLogged.end() || now - logged->second >= std::chrono::minutes{ 1 })
        {
            if (s_shedLogged.size() > 4096)
            {
                s_shedLogged.clear();
            }
            s_shedLogged[steamId] = now;
            Platform::Print("ServerGC: %llu: %d attribute(s) taken off item(s) over the network's %d (packed sticker "
                            "placements first; the exact ones go in their sticker sheet)\n",
                steamId, shed, NetworkedAttributeLimit);
        }
    }
    return shownChanged;
}

// Everything a client shows the match reaches the game through here (after the
// voucher check): each item fitted to what the network can carry
// (FitNetworkedAttributes), and what the client is showing noted for its sticker
// sheet.
void ServerGC::ForwardToGame(uint64_t steamId, uint32_t typeMasked, const void *data, uint32_t size)
{
    std::optional<GCMessageWrite> shaped;
    const bool shownChanged = ShapeForGame(steamId, data, size, shaped);
    if (shaped.has_value())
    {
        PostToHost(HostEvent::Message, shaped->TypeMasked(), shaped->Data(), shaped->Size());
    }
    else
    {
        PostToHost(HostEvent::Message, typeMasked, data, size);
    }
    if (shownChanged)
    {
        PublishStickerSheet(steamId);
        PublishItemLooks(steamId);
    }
}

// ---------------------------------------------------------------------------
// Sticker sheets (sticker_sheet.h)

// Exact sticker placements (sticker_sheet.h, 21 Oct 2026).
void ServerGC::HandleStickerSheet(uint64_t steamId, GCMessageRead &messageRead)
{
    const uint32_t version = messageRead.ReadUint32();
    std::vector<StickerSheet::Entry> entries;
    if (!messageRead.IsValid() || version != StickerSheet::Version || !StickerSheet::ReadEntries(messageRead, entries))
    {
        Platform::Print("ServerGC: malformed sticker sheet from %llu (version %u), ignoring\n", steamId, version);
        return;
    }
    constexpr int kSheetsPerMinute = 12; // a player's sheet changes when what they show changes: rarely
    const auto now = std::chrono::steady_clock::now();
    SheetWindow &window = m_sheetWindows[steamId];
    if (window.count == 0 || now - window.start >= std::chrono::minutes{ 1 })
    {
        window.start = now;
        window.count = 0;
    }
    if (++window.count > kSheetsPerMinute)
    {
        if (window.count == kSheetsPerMinute + 1)
        {
            Platform::Print("ServerGC: %llu is over the sticker sheet budget (%d/min), dropping sheets this minute\n",
                steamId, kSheetsPerMinute);
        }
        return;
    }
    m_sheetsSent[steamId] = std::move(entries);
    PublishStickerSheet(steamId);
}

// Sends everybody the exact sticker places of one player's guns.
void ServerGC::PublishStickerSheet(uint64_t steamId)
{
    std::vector<StickerSheet::Entry> relayed;
    const auto sent = m_sheetsSent.find(steamId);
    const auto shown = m_shownItems.find(steamId);
    if (sent != m_sheetsSent.end() && shown != m_shownItems.end())
    {
        for (const StickerSheet::Entry &entry : sent->second)
        {
            // only the sender's own items, as the match sees them: shown, the
            // same gun, a sticker in that slot
            const auto item = shown->second.find(entry.itemId);
            const auto claim = m_itemShownBy.find(entry.itemId);
            if (item != shown->second.end() && item->second.defIndex == entry.defIndex
                && (item->second.stickerSlots >> entry.slot) & 1u && claim != m_itemShownBy.end()
                && claim->second == steamId)
            {
                relayed.push_back(entry);
            }
        }
    }
    const auto held = m_sheetsRelayed.find(steamId);
    if (held == m_sheetsRelayed.end() ? relayed.empty() : StickerSheet::Same(held->second, relayed))
    {
        return; // nothing new to say
    }
    size_t recipients = 0;
    for (uint64_t recipient : m_gcClients)
    {
        if (recipient != steamId)
        {
            SendStickerSheet(recipient, steamId, relayed);
            recipients++;
        }
    }
    Platform::Print("ServerGC: %llu's sticker placements: %zu of %zu passed on to %zu player(s)\n", steamId,
        relayed.size(), sent != m_sheetsSent.end() ? sent->second.size() : static_cast<size_t>(0), recipients);
    m_sheetsRelayed[steamId] = std::move(relayed);
}

void ServerGC::SendStickerSheetsTo(uint64_t steamId)
{
    for (const auto &held : m_sheetsRelayed)
    {
        if (held.first != steamId && !held.second.empty())
        {
            SendStickerSheet(steamId, held.first, held.second);
        }
    }
}

void ServerGC::SendStickerSheet(uint64_t recipient, uint64_t owner, const std::vector<StickerSheet::Entry> &entries)
{
    GCMessageWrite write{ k_EMsgNetworkStickerSheets };
    write.WriteUint32(StickerSheet::Version);
    write.WriteUint64(owner);
    StickerSheet::WriteEntries(write, entries);
    PostToHost(HostEvent::NetMessage, recipient, write.Data(), write.Size());
}

// ---------------------------------------------------------------------------
// Item looks (item_looks.h)

// What each client's shown items look like (item_looks.h, 24 Oct 2026): worked
// out from m_shownItems whenever what a client shows changes, and sent to every
// other csgo_gc client when it does, so they can make the skins and sticker
// materials before they first see them.
void ServerGC::PublishItemLooks(uint64_t steamId)
{
    std::vector<ItemLooks::Look> looks;
    const auto shown = m_shownItems.find(steamId);
    if (shown != m_shownItems.end())
    {
        for (const auto &item : shown->second)
        {
            // only items this client holds the claim on (as for its sheet),
            // and only ones with something to make
            const auto claim = m_itemShownBy.find(item.first);
            if (claim != m_itemShownBy.end() && claim->second == steamId && ItemLooks::Worth(item.second.look)
                && looks.size() < ItemLooks::MaxLooks)
            {
                looks.push_back(item.second.look);
            }
        }
    }
    std::sort(looks.begin(), looks.end(),
        [](const ItemLooks::Look &a, const ItemLooks::Look &b) { return a.itemId < b.itemId; });
    const auto held = m_looksRelayed.find(steamId);
    if (held == m_looksRelayed.end() ? looks.empty() : ItemLooks::Same(held->second, looks))
    {
        return; // nothing new to say
    }
    size_t recipients = 0;
    for (uint64_t recipient : m_gcClients)
    {
        if (recipient != steamId)
        {
            SendItemLooks(recipient, steamId, looks);
            recipients++;
        }
    }
    Platform::Print("ServerGC: %llu's item looks: %zu passed on to %zu player(s)\n", steamId, looks.size(), recipients);
    m_looksRelayed[steamId] = std::move(looks);
}

void ServerGC::SendItemLooksTo(uint64_t steamId)
{
    for (const auto &held : m_looksRelayed)
    {
        if (held.first != steamId && !held.second.empty())
        {
            SendItemLooks(steamId, held.first, held.second);
        }
    }
}

void ServerGC::SendItemLooks(uint64_t recipient, uint64_t owner, const std::vector<ItemLooks::Look> &looks)
{
    GCMessageWrite write{ k_EMsgNetworkItemLooks };
    write.WriteUint32(ItemLooks::Version);
    write.WriteUint64(owner);
    ItemLooks::WriteLooks(write, looks);
    PostToHost(HostEvent::NetMessage, recipient, write.Data(), write.Size());
}

void ServerGC::IncrementKillCountAttribute(GCMessageRead &messageRead)
{
    CMsgIncrementKillCountAttribute message;
    if (!messageRead.ReadProtobuf(message))
    {
        Platform::Print("Parsing CMsgIncrementKillCountAttribute failed, ignoring\n");
        return;
    }

    // just forward it to the killer
    GCMessageWrite messageWrite{ k_EMsgGC_IncrementKillCountAttribute, message };
    CSteamID killerId{ message.killer_account_id(), k_EUniversePublic, k_EAccountTypeIndividual };
    PostToHost(HostEvent::NetMessage, killerId.ConvertToUint64(), messageWrite.Data(), messageWrite.Size());
}

// the sender wants to use a gift, tell it who the recipients would be so it
// can roll exactly the right amount of items
void ServerGC::GiftRequest(uint64_t steamId, GCMessageRead &messageRead)
{
    uint64_t giftItemId = messageRead.ReadUint64();
    uint32_t giftDefIndex = messageRead.ReadUint32();
    if (!messageRead.IsValid())
    {
        Platform::Print("GiftRequest: malformed message from %llu, ignoring\n", steamId);
        return;
    }

    std::vector<uint32_t> recipients;
    for (uint64_t recipientId : m_gcClients)
    {
        if (recipientId == steamId || recipients.size() >= MaxGiftRecipients)
        {
            continue;
        }

        recipients.push_back(static_cast<uint32_t>(recipientId & 0xffffffff));
    }

    GCMessageWrite messageWrite{ k_EMsgNetworkGiftRoster };
    messageWrite.WriteUint64(giftItemId);
    messageWrite.WriteUint32(giftDefIndex);
    messageWrite.WriteUint32(static_cast<uint32_t>(recipients.size()));
    for (uint32_t accountId : recipients)
    {
        messageWrite.WriteUint32(accountId);
    }

    Platform::Print("GiftRequest: %llu wants to use gift %u, %zu recipients\n",
        steamId, giftDefIndex, recipients.size());

    PostToHost(HostEvent::NetMessage, steamId, messageWrite.Data(), messageWrite.Size());
}

// Gift deliveries carry NO ITEMS any more.
//
// They used to: the sender's GC rolled the batch locally, serialized each
// CSOEconItem into this message, and this function handed them out. That made
// the game server a delivery mechanism for items a client had minted, which is
// the forge path wearing a friend's name -- a hooked client could roll itself
// knives and post them to everyone on the server, and nothing here could tell.
//
// The rolls happen inside the host's mint transaction now and land directly in
// each recipient's database inventory. What crosses the server is the
// announcement: sender, gift definition, recipient count. Any attached payload
// from a pre-mint peer is refused, not relayed.
void ServerGC::RelayGiftDelivery(uint64_t steamId, GCMessageRead &messageRead)
{
    uint32_t giftDefIndex = messageRead.ReadUint32();
    uint32_t count = messageRead.ReadUint32();
    if (!messageRead.IsValid())
    {
        Platform::Print("RelayGiftDelivery: malformed message from %llu, ignoring\n", steamId);
        return;
    }

    if (count)
    {
        Platform::Print("RelayGiftDelivery: %llu attached %u item payload(s) - refusing the whole "
                        "message; items are minted on the host and never relayed\n",
            steamId, count);
        return;
    }

    // 7 Oct 2026: the gift's item number comes straight from the sender and
    // was passed on to every other player's game unchecked. A real gift is
    // always one of these three items (they are the only ones the sender's
    // own GC will start a gift for), so anything else is refused here rather
    // than handed to everyone's game to make sense of.
    if (giftDefIndex != ItemSchema::ItemGiftPackage
        && giftDefIndex != ItemSchema::ItemPalletOfPresents
        && giftDefIndex != ItemSchema::ItemAudienceParticipationParcel)
    {
        Platform::Print("RelayGiftDelivery: %llu named item %u, which is not a gift - not announced\n",
            steamId, giftDefIndex);
        return;
    }

    // the sender identity comes from the authenticated session, not from the payload
    uint32_t senderAccountId = static_cast<uint32_t>(steamId & 0xffffffff);

    size_t totalRecipients = 0;
    for (uint64_t recipientId : m_gcClients)
    {
        if (recipientId != steamId)
        {
            totalRecipients++;
        }
    }

    size_t delivered = 0;
    for (uint64_t recipientId : m_gcClients)
    {
        if (recipientId == steamId)
        {
            continue;
        }

        GCMessageWrite messageWrite{ k_EMsgNetworkGiftDelivery };
        messageWrite.WriteUint32(senderAccountId);
        messageWrite.WriteUint32(giftDefIndex);
        messageWrite.WriteUint32(static_cast<uint32_t>(totalRecipients));
        messageWrite.WriteUint32(0); // no item payloads, ever

        PostToHost(HostEvent::NetMessage, recipientId, messageWrite.Data(), messageWrite.Size());
        delivered++;
    }

    Platform::Print("RelayGiftDelivery: %llu used gift %u, announced to %zu of %zu gc clients\n",
        steamId, giftDefIndex, delivered, m_gcClients.size());
}
