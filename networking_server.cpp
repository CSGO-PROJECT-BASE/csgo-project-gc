// The match server's side of the link between the game and the server: joins,
// tries again, keep-alives, and limits for each player.

#include "stdafx.h"
#include "networking_server.h"
#include "config.h"
#include "gc_message.h"
#include "gc_server.h"
#include "gc_const.h"
#include "server_stats.h"

static void SendMessageToUser(ISteamNetworkingMessages *networkingMessages, uint64_t steamId, const void *data, uint32_t size);

NetworkingServer::NetworkingServer(ISteamNetworkingMessages *networkingMessages)
    : m_networkingMessages{ networkingMessages }
    , m_sessionRequest{ this, &NetworkingServer::OnSessionRequest }
    , m_sessionFailed{ this, &NetworkingServer::OnSessionFailed }
{
}

NetworkingServer::~NetworkingServer()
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

void NetworkingServer::Start(ServerGC *gc)
{
    m_gc = gc;
    m_thread = std::thread{ &NetworkingServer::WorkerLoop, this };
}

void NetworkingServer::WorkerLoop()
{
    constexpr auto pollInterval = std::chrono::milliseconds{ 50 };

    // well inside the GNS session idle timeout so established sessions are
    // never destroyed and re-handshaked mid-match (both stall the game thread
    // through the GNS global lock)
    constexpr auto keepaliveInterval = std::chrono::seconds{ 30 };
    auto lastKeepalive = std::chrono::steady_clock::now();

    std::vector<Op> ops;

    while (true)
    {
        {
            std::unique_lock lock{ m_mutex };

            // wake up early if ops get queued so sends stay responsive
            m_cv.wait_for(lock, pollInterval, [this]
                { return !m_ops.empty() || m_stopping; });

            if (m_stopping)
            {
                break;
            }

            std::swap(ops, m_ops);
        }

        for (Op &op : ops)
        {
            if (op.type == OpType::Send)
            {
                SendMessageToUser(m_networkingMessages, op.steamId, op.buffer.data(), static_cast<uint32_t>(op.buffer.size()));
            }
            else // OpType::CloseChannel
            {
                SteamNetworkingIdentity identity;
                identity.SetSteamID64(op.steamId);
                m_networkingMessages->CloseChannelWithUser(identity, NetMessageChannel);
            }
        }

        ops.clear();

        // poll received messages and forward them to the gc thread
        SteamNetworkingMessage_t *message;
        while (m_networkingMessages->ReceiveMessagesOnChannel(NetMessageChannel, &message, 1))
        {
            uint64_t steamId = message->m_identityPeer.GetSteamID64();
            uint32_t messageSize = message->GetSize();

            // S-H2/S-H3: the admission decision, made HERE -- before the copy,
            // before the post to the GC worker, before the protobuf parse and
            // before the log line. Everything downstream of this point costs
            // real work per message (up to the ~512KB GNS cap), and a client
            // looping gift deliveries used to get all of it for free: no
            // per-client budget, no cooldown, and a gift fanning out to ~63
            // recipients of ~12KB each.
            bool hasClient = false;
            bool allowed = false;
            bool giftMessage = false;

            {
                GCMessageRead peek{ 0, message->GetData(), messageSize };
                if (peek.IsValid() && !peek.IsProtobuf())
                {
                    const uint32_t type = peek.TypeUnmasked();
                    giftMessage = (type == k_EMsgNetworkGiftRequest || type == k_EMsgNetworkGiftDelivery);
                }
            }

            {
                std::lock_guard lock{ m_mutex };
                auto it = m_clients.find(steamId);
                hasClient = (it != m_clients.end());
                if (hasClient)
                {
                    Client &client = it->second;
                    const auto now = std::chrono::steady_clock::now();
                    client.lastSeen = now;

                    // A message from this peer PROVES the GNS session exists,
                    // which is the one thing the connect retries were fighting
                    // for. If they gave up (or are still going) and the cache
                    // never arrived, re-arm them now -- this is the moment they
                    // cannot lose (Appendix A: "re-trigger the handshake on the
                    // first inbound message from that steamId").
                    if (!client.cacheReceived && client.connectAttempts >= MaxConnectAttempts)
                    {
                        client.connectAttempts = 0;
                        client.nextConnectSend = now;
                        client.exhaustionLogged = false;
                        Platform::Print("NetworkingServer: %llu is alive but never sent a cache; "
                                        "re-arming the connect handshake\n", steamId);
                    }

                    allowed = ClaimBudget(client, steamId, messageSize, giftMessage);
                }
            }

            if (hasClient && allowed)
            {
                m_gc->PostToGC(GCEvent::NetMessage, steamId, message->GetData(), messageSize);
            }
            else if (!hasClient)
            {
                // S-H3: rate-limited. This line is reachable by anyone whose
                // session we once accepted (including a client we just swept),
                // and one line per message is exactly the console flood the
                // budgets above exist to prevent -- it would be perverse to
                // leave the "we refused it" path uncapped. Only this thread
                // touches these, so plain statics are fine.
                static std::chrono::steady_clock::time_point s_nextNoSessionLog;
                static uint64_t s_suppressed;

                const auto now = std::chrono::steady_clock::now();
                if (now >= s_nextNoSessionLog)
                {
                    Platform::Print("NetworkingServer: ignored message from %llu (no session)%s\n",
                        steamId,
                        s_suppressed ? " [and others suppressed]" : "");
                    s_nextNoSessionLog = now + std::chrono::seconds{ 5 };
                    s_suppressed = 0;
                }
                else
                {
                    s_suppressed++;
                }
            }

            message->Release();
        }

        SendConnectRetries();
        SweepGhostClients();

        auto now = std::chrono::steady_clock::now();
        if (now - lastKeepalive >= keepaliveInterval)
        {
            lastKeepalive = now;
            SendKeepalives();
        }
    }
}

// S-H2/S-H3: per-client sliding-window rate limits.
//
// Two budgets, because two different things go wrong. The message/byte budget
// stops a client pinning the GC worker and the console with volume (every
// inbound message is copied, posted, logged and protobuf-parsed, up to the
// ~512KB GNS cap). The gift budget is separate and much tighter because a
// gift is the one message where ONE sender costs EVERYONE: a single
// k_EMsgNetworkGiftDelivery fans out to up to ~63 reliable sends of ~12KB.
//
// A drop is silent to the sender by design -- there is no error to send that a
// hostile client would honour, and a legitimate client never comes close to
// these ceilings. The counters are what the operator sees.
//
// Caller holds m_mutex.
bool NetworkingServer::ClaimBudget(Client &client, uint64_t steamId, uint32_t messageSize, bool giftMessage)
{
    const auto now = std::chrono::steady_clock::now();
    const GCConfig &config = GetConfig();

    if (giftMessage)
    {
        const int giftBudget = config.ServerGiftBudget();
        if (giftBudget > 0)
        {
            if (now - client.giftWindowStart >= std::chrono::minutes{ 1 })
            {
                client.giftWindowStart = now;
                client.giftWindowCount = 0;
            }

            if (client.giftWindowCount >= giftBudget)
            {
                g_serverStats.giftDrops.fetch_add(1, std::memory_order_relaxed);
                if (client.giftWindowCount == giftBudget)
                {
                    // once per window, not once per message
                    client.giftWindowCount++;
                    Platform::Print("NetworkingServer: %llu is over the gift budget (%d/min), "
                                    "dropping further gift messages this minute\n", steamId, giftBudget);
                }
                return false;
            }

            client.giftWindowCount++;
        }
    }

    const int messageBudget = config.ServerClientMessageBudget();
    const int byteBudget = config.ServerClientByteBudget();
    if (messageBudget <= 0 && byteBudget <= 0)
    {
        return true;
    }

    if (now - client.windowStart >= std::chrono::seconds{ 1 })
    {
        client.windowStart = now;
        client.windowMessages = 0;
        client.windowBytes = 0;
    }

    client.windowMessages++;
    client.windowBytes += static_cast<int>(messageSize);

    const bool overMessages = (messageBudget > 0 && client.windowMessages > messageBudget);
    const bool overBytes = (byteBudget > 0 && client.windowBytes > byteBudget);
    if (!overMessages && !overBytes)
    {
        return true;
    }

    g_serverStats.budgetDrops.fetch_add(1, std::memory_order_relaxed);

    // One line per client per window: enough to name who is doing it, not
    // enough to become the flood itself.
    if ((overMessages && client.windowMessages == messageBudget + 1)
        || (overBytes && client.windowBytes - static_cast<int>(messageSize) <= byteBudget))
    {
        Platform::Print("NetworkingServer: %llu is over its inbound budget (%d msgs / %d bytes per "
                        "second), dropping\n", steamId, messageBudget, byteBudget);
    }

    return false;
}

// S-H4: ghost client entries.
//
// m_clients and ServerGC::m_gcClients were freed ONLY by EndAuthSession. A
// missed one -- a hard crash on the client, an engine path that skips it, a
// fast reconnect -- leaked the entry, including its copy of the auth ticket,
// until that same steam id reconnected. Worse, a ghost still in m_gcClients
// kept RECEIVING gift relays: reliable sends, forever, to somebody who left.
// Over days of srcds uptime that is real memory and real bandwidth.
//
// "Provably gone" here means: no GNS session, no inbound message, for five
// minutes. A player who is actually still on the server keeps a session alive
// through the keepalives, and anyone whose session merely blipped re-arms the
// handshake on their next message (see WorkerLoop) rather than being swept.
void NetworkingServer::SweepGhostClients()
{
    int sweepInterval = GetConfig().ServerSweepInterval();
    if (sweepInterval <= 0)
    {
        return;
    }

    static constexpr auto ghostAge = std::chrono::minutes{ 5 };

    const auto now = std::chrono::steady_clock::now();

    static std::chrono::steady_clock::time_point s_nextSweep;
    if (now < s_nextSweep)
    {
        return;
    }
    s_nextSweep = now + std::chrono::seconds{ sweepInterval };

    // Candidates under the lock, GNS queried outside it: the same discipline
    // SendKeepalives uses. GetSessionConnectionInfo takes the GNS global lock,
    // and holding m_mutex across it would put the game thread (which takes
    // m_mutex in SendMessage on every outgoing GC message) behind it.
    std::vector<uint64_t> candidates;
    {
        std::lock_guard lock{ m_mutex };
        candidates.reserve(m_clients.size());
        for (const auto &pair : m_clients)
        {
            candidates.push_back(pair.first);
        }
    }

    std::vector<uint64_t> alive;
    std::vector<uint64_t> silent;
    alive.reserve(candidates.size());
    for (uint64_t steamId : candidates)
    {
        SteamNetworkingIdentity identity;
        identity.SetSteamID64(steamId);

        ESteamNetworkingConnectionState state =
            m_networkingMessages->GetSessionConnectionInfo(identity, nullptr, nullptr);
        if (state == k_ESteamNetworkingConnectionState_Connected)
        {
            alive.push_back(steamId);
        }
        else
        {
            silent.push_back(steamId);
        }
    }

    std::vector<uint64_t> ghosts;
    {
        std::lock_guard lock{ m_mutex };

        for (uint64_t steamId : alive)
        {
            auto it = m_clients.find(steamId);
            if (it != m_clients.end())
            {
                it->second.lastSeen = now;
            }
        }

        for (uint64_t steamId : silent)
        {
            auto it = m_clients.find(steamId);
            if (it != m_clients.end() && now - it->second.lastSeen >= ghostAge)
            {
                m_clients.erase(it);
                ghosts.push_back(steamId);
            }
        }

        g_serverStats.sessionClients.store(static_cast<uint32_t>(m_clients.size()),
            std::memory_order_relaxed);
    }

    for (uint64_t steamId : ghosts)
    {
        g_serverStats.ghostsSwept.fetch_add(1, std::memory_order_relaxed);

        // Rare by design: a non-zero swept count means EndAuthSession is being
        // missed, which is itself the diagnostic.
        Platform::Print("NetworkingServer: swept ghost client %llu (no session and no traffic for "
                        "5 minutes, EndAuthSession was missed)\n", steamId);

        SteamNetworkingIdentity identity;
        identity.SetSteamID64(steamId);
        m_networkingMessages->CloseChannelWithUser(identity, NetMessageChannel);

        // Same notification a clean disconnect produces, so the server GC drops
        // them from m_gcClients (no more gift relays) and the game unsubscribes
        // their cache.
        m_gc->PostToGC(GCEvent::ClientSOCacheUnsubscribe, steamId, nullptr, 0);
    }
}

// E1: the initial k_EMsgNetworkConnect is sent while the client is still
// connecting and often races GNS session establishment; re-send it until the
// peer's SOCache lands (marked when the cache ack goes out) or we give up.
// The re-sends are also what forces the half-open GNS session to establish,
// which the keepalives deliberately never do.
void NetworkingServer::SendConnectRetries()
{
    constexpr auto retryInterval = std::chrono::seconds{ 5 };

    const auto now = std::chrono::steady_clock::now();

    std::vector<std::pair<uint64_t, std::vector<uint8_t>>> resends;
    uint32_t pending = 0;
    {
        std::lock_guard lock{ m_mutex };

        for (auto &pair : m_clients)
        {
            Client &client = pair.second;
            if (client.cacheReceived)
            {
                continue;
            }

            if (client.connectAttempts >= MaxConnectAttempts)
            {
                // S4: this is the silent failure Appendix A cannot be
                // diagnosed without. ~2 minutes of retries went unanswered:
                // either this client has no csgo_gc (normal, and harmless), or
                // it does and its GNS session never established (a skinless
                // player who will report a bug). We cannot tell those apart
                // from here -- but the COUNT is what separates bucket 3b from
                // everything else across a weekend of matches.
                if (!client.exhaustionLogged)
                {
                    client.exhaustionLogged = true;
                    g_serverStats.handshakesExhausted.fetch_add(1, std::memory_order_relaxed);
                    Platform::Print("NetworkingServer: connect handshake to %llu exhausted after %d "
                                    "attempts; they will have no skins on this server unless they "
                                    "talk to us first\n", pair.first, MaxConnectAttempts);
                }
                continue;
            }

            pending++;
            if (now < client.nextConnectSend)
            {
                continue;
            }

            client.connectAttempts++;
            client.nextConnectSend = now + retryInterval;
            resends.emplace_back(pair.first, client.connectMessage);
        }
    }

    g_serverStats.pendingHandshakes.store(pending, std::memory_order_relaxed);

    for (const auto &resend : resends)
    {
        Platform::Print("NetworkingServer: re-sending connect handshake to %llu\n", resend.first);
        SendMessageToUser(m_networkingMessages, resend.first, resend.second.data(),
            static_cast<uint32_t>(resend.second.size()));
    }
}

// refreshes established sessions, and brings back the dropped session of a
// client whose cache we have: sending to a peer without an active session
// (vanilla client, failed handshake) would kick off a new P2P handshake
// attempt every interval, churning the very lock we're protecting, so those
// are left alone. Pending handshakes get their session-forcing traffic from
// SendConnectRetries.
//
// (21 Oct 2026: a player's session went down while he was still in the match
// -- he had left and rejoined a few minutes before -- and, sent nothing while
// it was down, it stayed down: five minutes on, SweepGhostClients took him
// for a ghost and dropped him from the GC, his cache and his sticker sheet
// with him, so a player joining after got none of his placements. A client
// that sent us its cache is a csgo_gc client that accepts our sessions
// (NetworkingClient::OnSessionRequest), so a keepalive sent to it reopens
// the session within one interval; one who really left never answers, and
// is swept as before.)
void NetworkingServer::SendKeepalives()
{
    std::vector<std::pair<uint64_t, bool>> clients; // steam id, cache received
    {
        std::lock_guard lock{ m_mutex };
        clients.reserve(m_clients.size());
        for (const auto &pair : m_clients)
        {
            clients.emplace_back(pair.first, pair.second.cacheReceived);
        }
    }

    if (clients.empty())
    {
        return;
    }

    const GCMessageWrite messageWrite{ k_EMsgNetworkKeepalive };

    for (const auto &client : clients)
    {
        const uint64_t steamId = client.first;
        SteamNetworkingIdentity identity;
        identity.SetSteamID64(steamId);

        ESteamNetworkingConnectionState state =
            m_networkingMessages->GetSessionConnectionInfo(identity, nullptr, nullptr);
        if (state != k_ESteamNetworkingConnectionState_Connected)
        {
            if (!client.second)
            {
                continue;
            }
            // being set up already: let it finish
            if (state == k_ESteamNetworkingConnectionState_Connecting
                || state == k_ESteamNetworkingConnectionState_FindingRoute)
            {
                continue;
            }
            Platform::Print("NetworkingServer: %llu's session is down (state %d) but they sent us their cache; "
                            "reopening it\n", steamId, static_cast<int>(state));
            if (state != k_ESteamNetworkingConnectionState_None)
            {
                // a session that ended (closed by the peer, or a problem
                // found here) is kept until closed, and sends to it fail:
                // closed first, so the send below opens a new one
                m_networkingMessages->CloseSessionWithUser(identity);
            }
        }

        m_networkingMessages->SendMessageToUser(
            identity,
            messageWrite.Data(),
            static_cast<uint32_t>(messageWrite.Size()),
            NetMessageSendFlags,
            NetMessageChannel);
    }
}

// helper for SteamNetworkingMessages::SendMessageToUser that attempts to do some kind of error handling
static void SendMessageToUser(ISteamNetworkingMessages *networkingMessages, uint64_t steamId, const void *data, uint32_t size)
{
    SteamNetworkingIdentity identity;
    identity.SetSteamID64(steamId);

    EResult result = networkingMessages->SendMessageToUser(
        identity,
        data,
        size,
        NetMessageSendFlags,
        NetMessageChannel);

    if (result != k_EResultOK)
    {
        Platform::Print("SendMessageToUser failed for %llu: %d, closing session and trying again\n", steamId, result);

        networkingMessages->CloseChannelWithUser(identity, NetMessageChannel);

        result = networkingMessages->SendMessageToUser(
            identity,
            data,
            size,
            NetMessageSendFlags,
            NetMessageChannel);

        if (result != k_EResultOK)
        {
            // not much we can do in this situation i guess
            Platform::Print("SendMessageToUser failed for %llu\n", steamId);
        }
    }
}

void NetworkingServer::ClientConnected(uint64_t steamId, const void *ticket, uint32_t ticketSize)
{
    // send a message, if the client has csgo_gc installed they will
    // reply with their so cache and we'll add them to our list
    GCMessageWrite messageWrite{ k_EMsgNetworkConnect };
    messageWrite.WriteUint32(ticketSize);
    messageWrite.WriteData(ticket, ticketSize);

    {
        std::lock_guard lock{ m_mutex };

        auto [it, inserted] = m_clients.try_emplace(steamId);
        if (!inserted)
        {
            // E4: a fresh BeginAuthSession for a steamId whose old entry never got
            // cleaned up (missed EndAuthSession, fast reconnect). The old behaviour
            // was an early return, which left the whole session without a handshake.
            Platform::Print("got ClientConnected for %llu but they're already on the list, resetting handshake state\n", steamId);
        }

        const uint8_t *data = reinterpret_cast<const uint8_t *>(messageWrite.Data());

        Client &client = it->second;
        client.connectMessage.assign(data, data + messageWrite.Size());
        client.connectAttempts = 1;
        client.nextConnectSend = std::chrono::steady_clock::now() + std::chrono::seconds{ 5 };
        client.cacheReceived = false;

        // first attempt goes out immediately; SendConnectRetries covers the rest
        // (the FIXME that used to sit here: the connection often times out and the
        // socache never reaches the server - that is what the retries are for)
        Op &op = m_ops.emplace_back();
        op.type = OpType::Send;
        op.steamId = steamId;
        op.buffer = client.connectMessage;

        g_serverStats.sessionClients.store(static_cast<uint32_t>(m_clients.size()),
            std::memory_order_relaxed);
    }

    m_cv.notify_one();
}

// A player left the server: closes the link to them.
void NetworkingServer::ClientDisconnected(uint64_t steamId)
{
    {
        std::lock_guard lock{ m_mutex };

        if (m_clients.erase(steamId) == 0)
        {
            Platform::Print("got ClientDisconnected for %llu but they're not on the list! ignoring\n", steamId);
            return;
        }

        g_serverStats.sessionClients.store(static_cast<uint32_t>(m_clients.size()),
            std::memory_order_relaxed);

        Op &op = m_ops.emplace_back();
        op.type = OpType::CloseChannel;
        op.steamId = steamId;
    }

    m_cv.notify_one();
}

// Sends a message to one player.
void NetworkingServer::SendMessage(uint64_t steamId, const void *data, uint32_t size)
{
    {
        std::lock_guard lock{ m_mutex };

        auto it = m_clients.find(steamId);
        if (it == m_clients.end())
        {
            Platform::Print("No csgo_gc session with %llu, not sending message!!!\n", steamId);
            return;
        }

        // an outgoing cache ack means the server GC accepted this peer's SOCache:
        // the handshake is complete, stop the connect retries (E1)
        GCMessageRead peek{ 0, data, size };
        if (peek.IsValid() && !peek.IsProtobuf() && peek.TypeUnmasked() == k_EMsgNetworkCacheAck)
        {
            it->second.cacheReceived = true;
        }

        Op &op = m_ops.emplace_back();
        op.type = OpType::Send;
        op.steamId = steamId;
        const uint8_t *bytes = reinterpret_cast<const uint8_t *>(data);
        op.buffer.assign(bytes, bytes + size);
    }

    m_cv.notify_one();
}

// Somebody wants a link: only accepted from a player who is on the server.
void NetworkingServer::OnSessionRequest(SteamNetworkingMessagesSessionRequest_t *param)
{
    uint64_t steamId = param->m_identityRemote.GetSteamID64();

    bool hasClient;
    {
        std::lock_guard lock{ m_mutex };
        hasClient = (m_clients.find(steamId) != m_clients.end());
    }

    if (!hasClient)
    {
        Platform::Print("%llu sent a session request, we don't have a csgo_gc session, ignoring...\n", steamId);
        return;
    }

    Platform::Print("%llu sent a session request, we were playing GC with them so accept\n", steamId);

    if (!m_networkingMessages->AcceptSessionWithUser(param->m_identityRemote))
    {
        Platform::Print("AcceptSessionWithUser with %llu failed???\n",
            param->m_identityRemote.GetSteamID64());
    }
}

void NetworkingServer::OnSessionFailed(SteamNetworkingMessagesSessionFailed_t *param)
{
    // don't do anything, rely on the auth session
    Platform::Print("OnSessionFailed: %s\n", param->m_info.m_szEndDebug);
}
