// What other files may use from networking_server.cpp, the match server's side
// of the link between the game and the server.

#pragma once

#include "networking_shared.h"

#include <chrono>

class GCMessageWrite;

class ServerGC;

// ~2 minutes of 5-second retries. Named rather than local because the sweep,
// the exhaustion counter and the "re-arm on first inbound message" path all
// have to agree on what "gave up" means.
constexpr int MaxConnectAttempts = 24;

// all GNS calls happen on a worker thread: touching SteamNetworkingSockets from
// the game's main thread stalls frames whenever the SDR service thread holds the
// global lock (ThinkPingProbes etc), which spikes sv var
class NetworkingServer
{
public:
    NetworkingServer(ISteamNetworkingMessages *networkingMessages);
    ~NetworkingServer();

    // launches the worker thread, received messages get posted to gc
    void Start(ServerGC *gc);

    void ClientConnected(uint64_t steamId, const void *ticket, uint32_t ticketSize);
    void ClientDisconnected(uint64_t steamId);

    void SendMessage(uint64_t steamId, const void *data, uint32_t size);

private:
    enum class OpType
    {
        Send,
        CloseChannel,
    };

    struct Op
    {
        OpType type;
        uint64_t steamId;
        std::vector<uint8_t> buffer;
    };

    void WorkerLoop();
    void SendKeepalives();
    void SendConnectRetries();

    // S3: reclaims client entries whose session is provably gone (see the
    // definition for what "provably" means here).
    void SweepGhostClients();

    // per-connected-client handshake state (E1/E4): the k_EMsgNetworkConnect
    // carrying the auth ticket is re-sent until the peer's SOCache arrives,
    // because the first send races GNS session establishment and is often lost
    struct Client
    {
        std::vector<uint8_t> connectMessage;
        std::chrono::steady_clock::time_point nextConnectSend{};
        int connectAttempts{};
        bool cacheReceived{};

        // S4: an exhausted handshake used to be SILENT -- the retry loop simply
        // stopped and the player was skinless with nothing in any log saying
        // so. Logged and counted exactly once per client, because the check
        // runs every 50ms and "once per client" is the diagnostic, not "60 a
        // second".
        bool exhaustionLogged{};

        // S3: last time we saw any evidence this peer still exists -- an
        // inbound message, or a live GNS session.
        std::chrono::steady_clock::time_point lastSeen{ std::chrono::steady_clock::now() };

        // S2: per-client sliding-window budgets. A legitimate client sends a
        // cache push, a handful of equips and the odd gift; these ceilings are
        // orders of magnitude above that and exist only to stop one client
        // pinning the GC worker or the console (S-H2/S-H3).
        std::chrono::steady_clock::time_point windowStart{ std::chrono::steady_clock::now() };
        int windowMessages{};
        int windowBytes{};

        std::chrono::steady_clock::time_point giftWindowStart{ std::chrono::steady_clock::now() };
        int giftWindowCount{};
    };

    // S2: charges one inbound message against this client's budgets and says
    // whether to process it. Caller holds m_mutex. Declared AFTER Client,
    // which it takes by reference.
    bool ClaimBudget(Client &client, uint64_t steamId, uint32_t messageSize, bool giftMessage);

    ISteamNetworkingMessages *const m_networkingMessages;
    ServerGC *m_gc{};

    std::mutex m_mutex; // guards m_ops, m_clients and m_stopping
    std::condition_variable m_cv;
    std::vector<Op> m_ops;
    std::unordered_map<uint64_t, Client> m_clients;
    bool m_stopping{};
    std::thread m_thread;

    STEAM_GAMESERVER_CALLBACK(NetworkingServer,
        OnSessionRequest,
        SteamNetworkingMessagesSessionRequest_t,
        m_sessionRequest);

    STEAM_GAMESERVER_CALLBACK(NetworkingServer,
        OnSessionFailed,
        SteamNetworkingMessagesSessionFailed_t,
        m_sessionFailed);
};
