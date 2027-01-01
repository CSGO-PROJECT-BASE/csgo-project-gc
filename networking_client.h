// What other files may use from networking_client.cpp, the player's side of
// the link between the game and the server.

#pragma once

#include "networking_shared.h"

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

class ClientGC;
class GCMessageRead;
class GCMessageWrite;

struct AuthTicket
{
    uint64_t steamId{}; // gameserver
    std::vector<uint8_t> buffer;
};

// A4: outgoing GNS calls happen on a worker thread, for the same reason
// NetworkingServer's do (see the note above that class): touching
// SteamNetworkingSockets from the game's MAIN thread stalls frames whenever the
// SDR service thread holds the global lock (ThinkPingProbes etc).
//
// On the client that main thread is the one drawing the game. An inventory
// refresh that produced deltas sent one GNS message per delta, inline, in a
// single frame -- so a mass adoption or a re-key storm was 2N blocking calls
// between two frames and a visible hitch.
//
// Receives are still polled from the main thread (Update, throttled to 50ms):
// they carry the auth-ticket and server-identity state that the main thread
// also writes, and moving them would need that state locked as well. Sends
// need none of it -- the destination is resolved at enqueue time -- which is
// what makes this half both the valuable one and the safe one.
class NetworkingClient
{
public:
    NetworkingClient(ISteamNetworkingMessages *networkingMessages);
    ~NetworkingClient();

    NetworkingClient(const NetworkingClient &) = delete;
    NetworkingClient &operator=(const NetworkingClient &) = delete;

    void Update(ClientGC *gc);

    void SendMessage(const void *data, uint32_t size);

    // Phase 3 (flicker doc): true when we have a game server to send to. Read
    // on the game's main thread, where m_serverSteamId is also written, and
    // published to the GC worker once per frame -- see
    // ClientGC::SetServerSessionActive for why the GC wants to know.
    bool HasServerSession() const { return m_serverSteamId != 0; }

    // for gameserver validation
    void SetAuthTicket(uint32_t handle, const void *data, uint32_t size);
    void ClearAuthTicket(uint32_t handle);

private:
    enum class OpType
    {
        Send,
        CloseChannel,
        CloseSession, // 22 Dec 2026: gc_link_rules.h
    };

    // The destination is captured when the op is QUEUED, on the thread that
    // owns m_serverSteamId. The worker never reads that member, so no lock is
    // needed and no send can be misdirected by a reconnect racing it.
    struct Op
    {
        OpType type;
        uint64_t steamId;
        std::vector<uint8_t> buffer;
    };

    void WorkerLoop();

    // return false if it wasn't handled, in which case we pass it to m_clientGC
    bool HandleMessage(ClientGC *gc, uint64_t steamId, GCMessageRead &message);

    std::thread m_thread;
    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::vector<Op> m_ops;
    bool m_stopping{};

    // P1: "no gc session with a server, dropping outgoing message" used to
    // print once per dropped message, on the main thread, in the middle of a
    // frame. Logged once per state change instead.
    bool m_dropLogged{};

    ISteamNetworkingMessages *const m_networkingMessages;
    uint64_t m_serverSteamId{};

    // E1: the socache is re-sent every 10 s until the server acks it with
    // k_EMsgNetworkCacheAck (old servers never ack; the attempt cap bounds that)
    bool m_cacheAcked{};
    int m_cacheSends{};
    std::chrono::steady_clock::time_point m_nextCacheSend{};

    std::unordered_map<uint32_t, AuthTicket> m_tickets;

    // 22 Dec 2026 (gc_link_rules.h): game servers whose link we accepted
    // since the last time the player was in no server, closed by us once the
    // last ticket goes. Main thread only, like m_tickets.
    std::unordered_set<uint64_t> m_acceptedServers;
    int m_turnedDownLogged{};

    STEAM_CALLBACK(NetworkingClient,
        OnSessionRequest,
        SteamNetworkingMessagesSessionRequest_t,
        m_sessionRequest);

    STEAM_CALLBACK(NetworkingClient,
        OnSessionFailed,
        SteamNetworkingMessagesSessionFailed_t,
        m_sessionFailed);
};
