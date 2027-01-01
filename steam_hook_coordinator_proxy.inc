// Part of steam_hook.cpp: ISteamGameCoordinator, the way every GC message comes in and goes out
// Not built on its own: steam_hook.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// this class sucks but we need to do it this way because
class SteamGameCoordinatorProxy final : public ISteamGameCoordinator
{
    const bool m_server;

public:
    SteamGameCoordinatorProxy(uint64_t steamId)
        : m_server{ !steamId }
    {
        if (m_server)
        {
            assert(!s_serverGC);

            // gc p2p sessions activate SDR relay ping probing on the GNS service
            // thread, which starves the game thread and spikes sv; tune it down
            if (ISteamNetworkingUtils *utils = GetGameServerNetworkingUtils())
            {
                // errors only: the "lock held" perf warnings otherwise get printed
                // through the engine console from the service thread
                utils->SetDebugOutputFunction(k_ESteamNetworkingSocketsDebugOutputType_Error, &GnsDebugOutput);

                utils->SetGlobalConfigValueInt32(k_ESteamNetworkingConfig_P2P_Transport_ICE_Enable,
                    k_nSteamNetworkingConfig_P2P_Transport_ICE_Enable_All);
                utils->SetGlobalConfigValueInt32(k_ESteamNetworkingConfig_P2P_Transport_SDR_Penalty, 1000);

                // NOTE: do NOT set SDRClient_ForceRelayCluster here: on servers running
                // with SDR_LISTEN_PORT it empties the POP list and fatally asserts
            }
            else
            {
                Platform::Print("GC networking: no ISteamNetworkingUtils, skipping tuning\n");
            }

            s_serverGC = new GCWrapper<ServerGC, NetworkingServer>{ SteamGameServerNetworkingMessages() };

            // all GNS polling/sending happens on this worker so the game's main
            // thread never blocks on the GNS global lock (sv var spikes)
            s_serverGC->m_networking.Start(&s_serverGC->m_gc);
        }
        else
        {
            assert(!s_clientGC);
            s_clientGC = new GCWrapper<ClientGC, NetworkingClient>{ SteamNetworkingMessages(), steamId };
            ClientCleanExit::GcOpened(); // 21 Dec 2026: the clean exit waits until this GC has closed
        }
    }

    ~SteamGameCoordinatorProxy()
    {
        if (m_server)
        {
            assert(s_serverGC);
            delete s_serverGC;
            s_serverGC = nullptr;
            ClearLogonHold();
        }
        else
        {
            assert(s_clientGC);
            delete s_clientGC;
            s_clientGC = nullptr;
            ClientCleanExit::GcClosed(); // inventory.txt written for the last time
            ClientQuitTimer::GcClosed(); // 29 Dec 2026: on a real quit, waits for config.cfg and starts the 5 seconds
#if defined(CSGC_TEST_QUIT_HOLD) && defined(_WIN32)
            // TEST BUILD ONLY, never for players: Steam not answering, as on 28 Dec 2026
            Platform::Print("TEST-ONLY-QUIT-HOLD-NOT-FOR-PLAYERS: test quit hold: closing is held for 90 s here\n");
            std::this_thread::sleep_for(std::chrono::seconds{ 90 });
#endif
        }
    }

    EGCResults SendMessage(uint32 unMsgType, const void *pubData, uint32 cubData) override
    {
        if (m_server)
        {
            assert(s_serverGC);
            s_serverGC->m_gc.PostToGC(GCEvent::Message, unMsgType, pubData, cubData);
        }
        else
        {
            assert(s_clientGC);
            s_clientGC->m_gc.PostToGC(GCEvent::Message, unMsgType, pubData, cubData);
        }

        return k_EGCResultOK;
    }

    bool IsMessageAvailable(uint32 *pcubMsgSize) override
    {
        if (m_server)
        {
            return s_serverGC->m_messageQueue.IsMessageAvailable(*pcubMsgSize);
        }
        else
        {
            return s_clientGC->m_messageQueue.IsMessageAvailable(*pcubMsgSize);
        }
    }

    EGCResults RetrieveMessage(uint32 *punMsgType, void *pubDest, uint32 cubDest, uint32 *pcubMsgSize) override
    {
        bool result;

        if (m_server)
        {
            result = s_serverGC->m_messageQueue.RetrieveMessage(*punMsgType, pubDest, cubDest, *pcubMsgSize);
        }
        else
        {
            result = s_clientGC->m_messageQueue.RetrieveMessage(*punMsgType, pubDest, cubDest, *pcubMsgSize);
        }

        if (!result)
        {
            if (cubDest < *pcubMsgSize)
            {
                return k_EGCResultBufferTooSmall;
            }

            return k_EGCResultNoMessage;
        }

        return k_EGCResultOK;
    }
};

