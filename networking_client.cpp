// The player's side of the link between the player's GC and the match server's
// GC: joins, tries again, keep-alives.

#include "stdafx.h"
#include "networking_client.h"
#include "gc_client.h"
#include "silent_reload.h"
#include "config.h"
#include "gc_link_rules.h" // 22 Dec 2026: links tidied when the player leaves

NetworkingClient::NetworkingClient(ISteamNetworkingMessages *networkingMessages)
    : m_networkingMessages{ networkingMessages }
    , m_sessionRequest{ this, &NetworkingClient::OnSessionRequest }
    , m_sessionFailed{ this, &NetworkingClient::OnSessionFailed }
{
    // A4: started here rather than from a Start() call, because unlike the
    // server's worker this one needs nothing from the GC -- it only drains ops
    // that already carry their destination.
    m_thread = std::thread{ &NetworkingClient::WorkerLoop, this };
}

NetworkingClient::~NetworkingClient()
{
    if (m_thread.joinable())
    {
        {
            std::lock_guard lock{ m_mutex };
            m_stopping = true;
        }

        m_cv.notify_one();
        m_thread.join();
    }
}

void NetworkingClient::WorkerLoop()
{
    GC_THREAD_NAME("gc.net"); // profiling build only
    // Same shape as NetworkingServer::WorkerLoop: a bounded wait so a wedged
    // notify can never park the thread forever, and an early wake as soon as
    // anything is queued so a single delta still leaves within a frame.
    constexpr auto idleInterval = std::chrono::milliseconds{ 50 };

    std::vector<Op> ops;

    while (true)
    {
        {
            std::unique_lock lock{ m_mutex };

            m_cv.wait_for(lock, idleInterval, [this]
                { return !m_ops.empty() || m_stopping; });

            if (m_stopping)
            {
                break;
            }

            std::swap(ops, m_ops);
        }

        for (Op &op : ops)
        {
            SteamNetworkingIdentity identity;
            identity.SetSteamID64(op.steamId);

            if (op.type == OpType::Send)
            {
                [[maybe_unused]] EResult result = m_networkingMessages->SendMessageToUser(
                    identity,
                    op.buffer.data(),
                    static_cast<uint32_t>(op.buffer.size()),
                    NetMessageSendFlags,
                    NetMessageChannel);

                assert(result == k_EResultOK);
            }
            else if (op.type == OpType::CloseChannel)
            {
                m_networkingMessages->CloseChannelWithUser(identity, NetMessageChannel);
            }
            else // OpType::CloseSession
            {
                m_networkingMessages->CloseSessionWithUser(identity);
            }
        }

        ops.clear();
    }
}

// Called every tick: reads the messages from the match server and sends the ones
// that are waiting.
void NetworkingClient::Update(ClientGC *gc)
{
    SteamNetworkingMessage_t *message;
    while (m_networkingMessages->ReceiveMessagesOnChannel(NetMessageChannel, &message, 1))
    {
        uint64_t steamId = message->m_identityPeer.GetSteamID64();

        // pass 0 as type so it gets parsed from the message
        GCMessageRead messageRead{ 0, message->GetData(), message->GetSize() };
        if (!messageRead.IsValid())
        {
            assert(false);
            message->Release();
            continue;
        }

        if (HandleMessage(gc, steamId, messageRead))
        {
            // that was an internal message
            message->Release();
            continue;
        }

        // don't pass messages to the gc unless it's our gameserver
        if (!m_serverSteamId || steamId != m_serverSteamId)
        {
            Platform::Print("NetworkingClient: ignored message from %llu (not our gs %llu)\n", steamId, m_serverSteamId);
            message->Release();
            continue;
        }

        // let the gc have a whack at it
        gc->PostToGC(GCEvent::NetMessage, 0, message->GetData(), message->GetSize());

        message->Release();
    }

    // E1: re-send the socache until the server acknowledges it - the first send
    // races the GNS session handshake and was often lost, permanently for the
    // session. Old servers never ack, so the cap bounds the retries there.
    if (m_serverSteamId && !m_cacheAcked && m_cacheSends > 0)
    {
        constexpr auto resendInterval = std::chrono::seconds{ 10 };
        constexpr int maxSends = 18; // ~3 minutes

        const auto now = std::chrono::steady_clock::now();
        if (m_cacheSends < maxSends && now >= m_nextCacheSend)
        {
            m_cacheSends++;
            m_nextCacheSend = now + resendInterval;
            Platform::Print("NetworkingClient: socache not acked by %llu yet, re-sending (attempt %d)\n",
                m_serverSteamId, m_cacheSends);
            gc->PostToGC(GCEvent::SOCacheRequest, 0, nullptr, 0);
        }
    }
}

static bool ValidateTicket(std::unordered_map<uint32_t, AuthTicket> &tickets, uint64_t steamId, const void *data, uint32_t size)
{
    for (auto &pair : tickets)
    {
        if (pair.second.buffer.size() == size && !memcmp(pair.second.buffer.data(), data, size))
        {
            pair.second.steamId = steamId;
            return true;
        }
    }

    return false;
}

// return false if it wasn't handled, in which case we pass it to m_clientGC.
bool NetworkingClient::HandleMessage(ClientGC *gc, uint64_t steamId, GCMessageRead &message)
{
    if (message.IsProtobuf())
    {
        // internal messages are not protobuf based
        return false;
    }

    uint32_t typeUnmasked = message.TypeUnmasked();
    if (typeUnmasked == k_EMsgNetworkKeepalive)
    {
        // session refresh only, nothing to do
        return true;
    }

    if (typeUnmasked == k_EMsgNetworkSilentReload)
    {
        // 11 Dec 2026: how another player's silent reload should sound. Only
        // from our own game server, which is the one that decides it.
        if (steamId == m_serverSteamId)
        {
            SilentReload::ClientMessage(message);
        }
        return true;
    }

    if (typeUnmasked == k_EMsgNetworkCacheAck)
    {
        if (steamId == m_serverSteamId)
        {
            Platform::Print("NetworkingClient: server %llu acked our socache\n", steamId);
            m_cacheAcked = true;
        }
        return true;
    }

    if (typeUnmasked == k_EMsgNetworkConnect)
    {
        uint32_t ticketSize = message.ReadUint32();
        const void *ticket = message.ReadData(ticketSize);
        if (!message.IsValid())
        {
            Platform::Print("NetworkingClient: ignored connection from %llu (malfored message)\n", steamId);
            return true;
        }

        if (!ValidateTicket(m_tickets, steamId, ticket, ticketSize))
        {
            Platform::Print("NetworkingClient: ignored connection from %llu (ticket mismatch)\n", steamId);
            return true;
        }

        // always honoured, even right after an ack: a late handshake retry costs
        // one redundant (idempotent) cache send, but a restarted server genuinely
        // needs the cache again and must never be ignored
        Platform::Print("NetworkingClient: sending socache to %llu\n", steamId);
        m_serverSteamId = steamId;
        m_cacheAcked = false;
        m_cacheSends = 1;
        m_nextCacheSend = std::chrono::steady_clock::now() + std::chrono::seconds{ 10 };
        gc->PostToGC(GCEvent::SOCacheRequest, 0, nullptr, 0);

        return true;
    }

    return false;
}

void NetworkingClient::SendMessage(const void *data, uint32_t size)
{
    if (!m_serverSteamId)
    {
        // not connected to a server. P1: said once, not once per message --
        // an inventory refresh with deltas used to print a line per delta,
        // on the main thread, mid-frame.
        if (!m_dropLogged)
        {
            m_dropLogged = true;
            Platform::Print("NetworkingClient: no gc session with a server, dropping outgoing messages\n");
        }
        return;
    }

    m_dropLogged = false;

    // A4: queued, not sent. The destination is resolved HERE, on the thread
    // that owns m_serverSteamId, so the worker needs no lock and a reconnect
    // racing this send cannot redirect it.
    const uint8_t *bytes = reinterpret_cast<const uint8_t *>(data);
    {
        std::lock_guard lock{ m_mutex };
        Op &op = m_ops.emplace_back();
        op.type = OpType::Send;
        op.steamId = m_serverSteamId;
        op.buffer.assign(bytes, bytes + size);
    }

    m_cv.notify_one();
}

void NetworkingClient::SetAuthTicket(uint32_t handle, const void *data, uint32_t size)
{
    AuthTicket &ticket = m_tickets[handle];
    ticket.steamId = 0;
    const uint8_t *bytes = reinterpret_cast<const uint8_t *>(data);
    ticket.buffer.assign(bytes, bytes + size);
}

// The player leaves a server: takes the proof of who they are back.
void NetworkingClient::ClearAuthTicket(uint32_t handle)
{
    auto it = m_tickets.find(handle);
    if (it == m_tickets.end())
    {
        assert(false);
        Platform::Print("NetworkingClient: tried to clear a nonexistent auth ticket???\n");
        return;
    }

    if (it->second.steamId)
    {
        Platform::Print("NetworkingClient: closing p2p session with %llu\n", it->second.steamId);

        // A4: queued with the sends, and for the same reason -- this is a GNS
        // call and it runs on the game's main thread (the auth-ticket hook).
        // Queued behind them too, so a close can never overtake a send that was
        // already on its way to the same session.
        {
            std::lock_guard lock{ m_mutex };
            Op &op = m_ops.emplace_back();
            op.type = OpType::CloseChannel;
            op.steamId = it->second.steamId;
        }
        m_cv.notify_one();

        // was this our current gameserver? if it was, clear it
        if (it->second.steamId == m_serverSteamId)
        {
            Platform::Print("NetworkingClient: clearing gs identity\n");
            m_serverSteamId = 0;
            m_cacheAcked = false;
            m_cacheSends = 0;
            m_dropLogged = false;  // a fresh disconnection deserves a fresh line
        }
    }

    m_tickets.erase(it);

    // 22 Dec 2026 (gc_link_rules.h): no ticket left, so the player is in no
    // server: every link accepted since the last time is closed by us now,
    // not left for Steam to time out at the menu. Queued behind the channel
    // close above, on the same worker, so it cannot overtake a send.
    if (GcLinkRules::CloseAllAfterCancel(GetConfig().GcLinkTidy(), static_cast<unsigned>(m_tickets.size()),
            static_cast<unsigned>(m_acceptedServers.size())))
    {
        {
            std::lock_guard lock{ m_mutex };
            for (uint64_t server : m_acceptedServers)
            {
                Op &op = m_ops.emplace_back();
                op.type = OpType::CloseSession;
                op.steamId = server;
            }
        }
        m_cv.notify_one();
        Platform::Print("NetworkingClient: in no server now, closed %u server link(s) ourselves\n",
            static_cast<unsigned>(m_acceptedServers.size()));
        m_acceptedServers.clear();
    }
}

void NetworkingClient::OnSessionRequest(SteamNetworkingMessagesSessionRequest_t *param)
{
    // csgo_gc related connections come from gameservers. 22 Dec 2026
    // (gc_link_rules.h): and only while the game holds a sign-in ticket, that
    // is while it is in or joining a server; one asked for after the player
    // left is closed at once instead of being opened and left idle.
    const GcLinkRules::Request answer = GcLinkRules::OnRequest(param->m_identityRemote.GetSteamID().BGameServerAccount(),
        GetConfig().GcLinkTidy(), static_cast<unsigned>(m_tickets.size()));
    if (answer == GcLinkRules::Request::Ignore)
    {
        return;
    }
    const uint64_t server = param->m_identityRemote.GetSteamID64();
    if (answer == GcLinkRules::Request::TurnDown)
    {
        if (m_turnedDownLogged < 10)
        {
            ++m_turnedDownLogged;
            Platform::Print("NetworkingClient: link request from server %llu after leaving, turned down\n", server);
        }
        // Main thread (Steam callback): one quick call, the link was never opened
        m_networkingMessages->CloseSessionWithUser(param->m_identityRemote);
        return;
    }

    // accept the connection, we should receive the k_EMsgNetworkConnect message
    m_networkingMessages->AcceptSessionWithUser(param->m_identityRemote);
    m_acceptedServers.insert(server);
}

void NetworkingClient::OnSessionFailed(SteamNetworkingMessagesSessionFailed_t *param)
{
    Platform::Print("NetworkingClient::OnSessionFailed: %s\n", param->m_info.m_szEndDebug);
}
