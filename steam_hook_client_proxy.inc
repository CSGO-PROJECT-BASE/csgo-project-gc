// Part of steam_hook.cpp: ISteamClient, which hands out all the proxies above
// Not built on its own: steam_hook.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
template<typename Interface, typename Proxy, typename... Args>
inline Interface *GetOrCreate(std::unique_ptr<Proxy> &pointer, Args &&...args)
{
    if (!pointer)
    {
        pointer = std::make_unique<Proxy>(std::forward<Args>(args)...);
    }

    return static_cast<Interface *>(pointer.get());
}

class SteamInterfaceProxy
{
public:
    SteamInterfaceProxy(HSteamPipe pipe)
        : m_pipe{ pipe }
    {
    }

    void *GetInterface(const char *version, void *original)
    {
        // S5: which side of the split is asking.
        //
        // "Returning nullptr from any branch below is SAFE -- ProxyInterface
        // falls back to the real Steam interface" was the reasoning, and it is
        // true only in the memory-safety sense. Falling back to real Steam is
        // a BEHAVIOUR change, and on the srcds file-signature path it is the
        // difference between the server letting a player in and not.
        // S-H6 (2026-08-26): the strip is OFF unless the operator asks for it.
        //
        // Turning it on is what broke the dedicated server: it was a tidy-up
        // with no bug behind it, and it is the only change in that build that
        // altered what srcds sees from Steam. SteamUtils is the load-bearing
        // one -- CheckFileSignature is answered locally with
        // NoSignaturesFoundForThisApp because under the override appid there
        // are no signatures, and the real Steam call does not answer that way.
        // With the proxy gone the server asked real Steam and got a different
        // answer, on the one code path the engine runs before it will let
        // anybody in.
        const bool stripClientSide = s_dedicated && GetConfig().ServerStripClientProxies();

        // Unchanged from the original, and independent of the switch above:
        // the GC wrapper needs to know which side it is serving, and asking
        // SteamUser() on a server pipe would dereference null.
        const bool gameServerPipe = s_dedicated || (SteamGameServer_GetHSteamPipe() == m_pipe);

        if (InterfaceMatches(version, STEAMGAMECOORDINATOR_INTERFACE_VERSION))
        {
            // pass 0 as steamid for servers so the wrapper knows it's for a server
            uint64_t steamId = 0;

            if (!gameServerPipe)
            {
                if (ISteamUser *user = SteamUser())
                {
                    steamId = user->GetSteamID().ConvertToUint64();
                }
            }

            return GetOrCreate<ISteamGameCoordinator>(m_steamGameCoordinator, steamId);
        }
        // The four branches below are the ones the switch controls: the
        // file-signature fake in SteamUtils, the rank/XP fake in
        // SteamUserStats, the auth-ticket capture in SteamUser and the
        // server-browser filter in SteamMatchmakingServers. Three of them look
        // client-only and the fourth is not -- srcds does use SteamUtils --
        // which is exactly why the whole set is proxied by default again.
        // SteamGameServer is never guarded: it is where
        // BeginAuthSession/EndAuthSession are hooked, the entire server side
        // of the GC.
        else if (!stripClientSide && InterfaceMatches(version, STEAMUTILS_INTERFACE_VERSION))
        {
            return GetOrCreate<ISteamUtils>(m_steamUtils, static_cast<ISteamUtils *>(original));
        }
        else if (!stripClientSide && InterfaceMatches(version, STEAMUSERSTATS_INTERFACE_VERSION))
        {
            return GetOrCreate<ISteamUserStats>(m_steamUserStats, static_cast<ISteamUserStats *>(original));
        }
        else if (InterfaceMatches(version, STEAMGAMESERVER_INTERFACE_VERSION))
        {
            return GetOrCreate<ISteamGameServer>(m_steamGameServer, static_cast<ISteamGameServer *>(original));
        }
        else if (!stripClientSide && InterfaceMatches(version, STEAMUSER_INTERFACE_VERSION))
        {
            return GetOrCreate<ISteamUser>(m_steamUser, static_cast<ISteamUser *>(original));
        }
        else if (!stripClientSide && InterfaceMatches(version, STEAMMATCHMAKINGSERVERS_INTERFACE_VERSION))
        {
            return GetOrCreate<ISteamMatchmakingServers>(m_steamMatchmakingServers, static_cast<ISteamMatchmakingServers *>(original));
        }
        // Looking to Play (2 Nov 2026): the game client's lobby invites, see
        // SteamMatchmakingProxy. Never on a server pipe.
        else if (!stripClientSide && !gameServerPipe && original
                 && InterfaceMatches(version, STEAMMATCHMAKING_INTERFACE_VERSION))
        {
            return GetOrCreate<ISteamMatchmaking>(m_steamMatchmaking, static_cast<ISteamMatchmaking *>(original));
        }
        // C2 (2026-09-11): Steam Cloud, answered from csgo_gc/cloud/ on the
        // client. The game keeps its weapon-shuffle lists there, and under the
        // override app id the real cloud refuses every write. Client only --
        // srcds never asks for this interface -- and off with
        // "cloud_files_local" "0" in config.txt.
        else if (!stripClientSide && !gameServerPipe && GetConfig().CloudFilesLocal() && original
                 && InterfaceMatches(version, STEAMREMOTESTORAGE_INTERFACE_VERSION))
        {
            if (!m_steamRemoteStorage)
            {
                m_steamRemoteStorage.reset(CloudFiles::CreateProxy(static_cast<ISteamRemoteStorage *>(original)));
            }
            return m_steamRemoteStorage.get();
        }

        return nullptr;
    }

private:
    const HSteamPipe m_pipe;
    std::unique_ptr<ISteamRemoteStorage, void (*)(ISteamRemoteStorage *)> m_steamRemoteStorage{ nullptr, &CloudFiles::DestroyProxy };

    std::unique_ptr<SteamGameCoordinatorProxy> m_steamGameCoordinator;
    std::unique_ptr<SteamUtilsProxy> m_steamUtils;
    std::unique_ptr<SteamUserStatsProxy> m_steamUserStats;
    std::unique_ptr<SteamGameServerProxy> m_steamGameServer;
    std::unique_ptr<SteamUserProxy> m_steamUser;
    std::unique_ptr<SteamMatchmakingServersProxy> m_steamMatchmakingServers;
    std::unique_ptr<SteamMatchmakingProxy> m_steamMatchmaking;
};

class SteamClientProxy : public ISteamClient
{
    ISteamClient *m_original{};
    std::unordered_map<uint64_t, SteamInterfaceProxy> m_proxies;

    uint64_t ProxyKey(HSteamPipe pipe, HSteamUser user)
    {
        return static_cast<uint64_t>(pipe) | (static_cast<uint64_t>(user) << 32);
    }

    SteamInterfaceProxy &GetProxy(HSteamPipe pipe, HSteamUser user, [[maybe_unused]] bool allowNoUser)
    {
        assert(pipe);
        assert(user || allowNoUser);

        auto result = m_proxies.try_emplace(ProxyKey(pipe, user), pipe);
        return result.first->second;
    }

    void RemoveProxy(HSteamPipe pipe, HSteamUser user)
    {
        auto it = m_proxies.find(ProxyKey(pipe, user));
        if (it != m_proxies.end())
        {
            m_proxies.erase(it);
        }
        else
        {
            assert(false);
        }
    }

public:
    void SetOriginal(ISteamClient *original)
    {
        assert(!m_original || m_original == original);
        m_original = original;
    }

    ~SteamClientProxy()
    {
        // debug schizo
        assert(m_proxies.empty());
    }

    HSteamPipe CreateSteamPipe() override
    {
        return m_original->CreateSteamPipe();
    }

    bool BReleaseSteamPipe(HSteamPipe hSteamPipe) override
    {
        // remove proxies not tied to a specific user, e.g. ISteamUtils
        RemoveProxy(hSteamPipe, 0);

        return m_original->BReleaseSteamPipe(hSteamPipe);
    }

    HSteamUser ConnectToGlobalUser(HSteamPipe hSteamPipe) override
    {
        return m_original->ConnectToGlobalUser(hSteamPipe);
    }

    HSteamUser CreateLocalUser(HSteamPipe *phSteamPipe, EAccountType eAccountType) override
    {
        return m_original->CreateLocalUser(phSteamPipe, eAccountType);
    }

    void ReleaseUser(HSteamPipe hSteamPipe, HSteamUser hUser) override
    {
        RemoveProxy(hSteamPipe, hUser);

        m_original->ReleaseUser(hSteamPipe, hUser);
    }

    template<typename T>
    T *ProxyInterface(T *original, HSteamUser user, HSteamPipe pipe, const char *version, bool allowNoUser = false)
    {
        SteamInterfaceProxy &proxy = GetProxy(pipe, user, allowNoUser);
        T *result = static_cast<T *>(proxy.GetInterface(version, original));
        return result ? result : original;
    }

    // temp macro
#define PROXY_INTERFACE(func, user, pipe, version, ...) ProxyInterface(m_original->func(user, pipe, version), user, pipe, version, ##__VA_ARGS__)

    ISteamUser *GetISteamUser(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override
    {
        return PROXY_INTERFACE(GetISteamUser, hSteamUser, hSteamPipe, pchVersion);
    }

    ISteamGameServer *GetISteamGameServer(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override
    {
        return PROXY_INTERFACE(GetISteamGameServer, hSteamUser, hSteamPipe, pchVersion);
    }

    void SetLocalIPBinding(const SteamIPAddress_t &unIP, uint16 usPort) override
    {
        m_original->SetLocalIPBinding(unIP, usPort);
    }

    ISteamFriends *GetISteamFriends(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override
    {
        return PROXY_INTERFACE(GetISteamFriends, hSteamUser, hSteamPipe, pchVersion);
    }

    ISteamUtils *GetISteamUtils(HSteamPipe hSteamPipe, const char *pchVersion) override
    {
        return ProxyInterface(m_original->GetISteamUtils(hSteamPipe, pchVersion), 0, hSteamPipe, pchVersion, true);
    }

    ISteamMatchmaking *GetISteamMatchmaking(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override
    {
        return PROXY_INTERFACE(GetISteamMatchmaking, hSteamUser, hSteamPipe, pchVersion);
    }

    ISteamMatchmakingServers *GetISteamMatchmakingServers(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override
    {
        return PROXY_INTERFACE(GetISteamMatchmakingServers, hSteamUser, hSteamPipe, pchVersion);
    }

    void *GetISteamGenericInterface(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override
    {
        return PROXY_INTERFACE(GetISteamGenericInterface, hSteamUser, hSteamPipe, pchVersion, true);
    }

    ISteamUserStats *GetISteamUserStats(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override
    {
        return PROXY_INTERFACE(GetISteamUserStats, hSteamUser, hSteamPipe, pchVersion);
    }

    ISteamGameServerStats *GetISteamGameServerStats(HSteamUser hSteamuser, HSteamPipe hSteamPipe, const char *pchVersion) override
    {
        return PROXY_INTERFACE(GetISteamGameServerStats, hSteamuser, hSteamPipe, pchVersion);
    }

    ISteamApps *GetISteamApps(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override
    {
        return PROXY_INTERFACE(GetISteamApps, hSteamUser, hSteamPipe, pchVersion);
    }

    ISteamNetworking *GetISteamNetworking(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override
    {
        return PROXY_INTERFACE(GetISteamNetworking, hSteamUser, hSteamPipe, pchVersion);
    }

    ISteamRemoteStorage *GetISteamRemoteStorage(HSteamUser hSteamuser, HSteamPipe hSteamPipe, const char *pchVersion) override
    {
        return PROXY_INTERFACE(GetISteamRemoteStorage, hSteamuser, hSteamPipe, pchVersion);
    }

    ISteamScreenshots *GetISteamScreenshots(HSteamUser hSteamuser, HSteamPipe hSteamPipe, const char *pchVersion) override
    {
        return PROXY_INTERFACE(GetISteamScreenshots, hSteamuser, hSteamPipe, pchVersion);
    }

    ISteamGameSearch *GetISteamGameSearch(HSteamUser hSteamuser, HSteamPipe hSteamPipe, const char *pchVersion) override
    {
        return PROXY_INTERFACE(GetISteamGameSearch, hSteamuser, hSteamPipe, pchVersion);
    }

    void RunFrame() override
    {
        m_original->RunFrame();
    }

    uint32 GetIPCCallCount() override
    {
        return m_original->GetIPCCallCount();
    }

    void SetWarningMessageHook(SteamAPIWarningMessageHook_t pFunction) override
    {
        m_original->SetWarningMessageHook(pFunction);
    }

    bool BShutdownIfAllPipesClosed() override
    {
        return m_original->BShutdownIfAllPipesClosed();
    }

    ISteamHTTP *GetISteamHTTP(HSteamUser hSteamuser, HSteamPipe hSteamPipe, const char *pchVersion) override
    {
        return PROXY_INTERFACE(GetISteamHTTP, hSteamuser, hSteamPipe, pchVersion);
    }

    void *DEPRECATED_GetISteamUnifiedMessages(HSteamUser hSteamuser, HSteamPipe hSteamPipe, const char *pchVersion) override
    {
        return PROXY_INTERFACE(DEPRECATED_GetISteamUnifiedMessages, hSteamuser, hSteamPipe, pchVersion);
    }

    ISteamController *GetISteamController(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override
    {
        return PROXY_INTERFACE(GetISteamController, hSteamUser, hSteamPipe, pchVersion);
    }

    ISteamUGC *GetISteamUGC(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override
    {
        return PROXY_INTERFACE(GetISteamUGC, hSteamUser, hSteamPipe, pchVersion);
    }

    ISteamAppList *GetISteamAppList(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override
    {
        return PROXY_INTERFACE(GetISteamAppList, hSteamUser, hSteamPipe, pchVersion);
    }

    ISteamMusic *GetISteamMusic(HSteamUser hSteamuser, HSteamPipe hSteamPipe, const char *pchVersion) override
    {
        return PROXY_INTERFACE(GetISteamMusic, hSteamuser, hSteamPipe, pchVersion);
    }

    ISteamMusicRemote *GetISteamMusicRemote(HSteamUser hSteamuser, HSteamPipe hSteamPipe, const char *pchVersion) override
    {
        return PROXY_INTERFACE(GetISteamMusicRemote, hSteamuser, hSteamPipe, pchVersion);
    }

    ISteamHTMLSurface *GetISteamHTMLSurface(HSteamUser hSteamuser, HSteamPipe hSteamPipe, const char *pchVersion) override
    {
        return PROXY_INTERFACE(GetISteamHTMLSurface, hSteamuser, hSteamPipe, pchVersion);
    }

    void DEPRECATED_Set_SteamAPI_CPostAPIResultInProcess(void (*func)()) override
    {
        m_original->DEPRECATED_Set_SteamAPI_CPostAPIResultInProcess(func);
    }

    void DEPRECATED_Remove_SteamAPI_CPostAPIResultInProcess(void (*func)()) override
    {
        m_original->DEPRECATED_Remove_SteamAPI_CPostAPIResultInProcess(func);
    }

    void Set_SteamAPI_CCheckCallbackRegisteredInProcess(SteamAPI_CheckCallbackRegistered_t func) override
    {
        m_original->Set_SteamAPI_CCheckCallbackRegisteredInProcess(func);
    }

    ISteamInventory *GetISteamInventory(HSteamUser hSteamuser, HSteamPipe hSteamPipe, const char *pchVersion) override
    {
        return PROXY_INTERFACE(GetISteamInventory, hSteamuser, hSteamPipe, pchVersion);
    }

    ISteamVideo *GetISteamVideo(HSteamUser hSteamuser, HSteamPipe hSteamPipe, const char *pchVersion) override
    {
        return PROXY_INTERFACE(GetISteamVideo, hSteamuser, hSteamPipe, pchVersion);
    }

    ISteamParentalSettings *GetISteamParentalSettings(HSteamUser hSteamuser, HSteamPipe hSteamPipe, const char *pchVersion) override
    {
        return PROXY_INTERFACE(GetISteamParentalSettings, hSteamuser, hSteamPipe, pchVersion);
    }

    ISteamInput *GetISteamInput(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override
    {
        return PROXY_INTERFACE(GetISteamInput, hSteamUser, hSteamPipe, pchVersion);
    }

    ISteamParties *GetISteamParties(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override
    {
        return PROXY_INTERFACE(GetISteamParties, hSteamUser, hSteamPipe, pchVersion);
    }

    ISteamRemotePlay *GetISteamRemotePlay(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override
    {
        return PROXY_INTERFACE(GetISteamRemotePlay, hSteamUser, hSteamPipe, pchVersion);
    }

    void DestroyAllInterfaces() override
    {
        m_proxies.clear();
        m_original->DestroyAllInterfaces();
    }
};

static SteamClientProxy s_steamClientProxy;

static void *(*Og_CreateInterface)(const char *, int *errorCode);

static void *Hk_CreateInterface(const char *name, int *errorCode)
{
    void *result = Og_CreateInterface(name, errorCode);

    if (InterfaceMatches(name, STEAMCLIENT_INTERFACE_VERSION))
    {
        s_steamClientProxy.SetOriginal(static_cast<ISteamClient *>(result));
        return &s_steamClientProxy;
    }

    return result;
}

