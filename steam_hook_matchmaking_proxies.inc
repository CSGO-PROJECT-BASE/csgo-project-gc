// Part of steam_hook.cpp: ISteamMatchmakingServers, and ISteamMatchmaking for Looking to Play invites
// Not built on its own: steam_hook.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
class SteamMatchmakingServersProxy : public ISteamMatchmakingServers
{
    ISteamMatchmakingServers *m_original;

public:
    SteamMatchmakingServersProxy(ISteamMatchmakingServers *original)
        : m_original{ original }
    {
    }

    static MatchMakingKeyValuePair_t *ModifyFilters(MatchMakingKeyValuePair_t *pchFilters, uint32 nFilters, std::vector<MatchMakingKeyValuePair_t> &buffer)
    {
        buffer.reserve(nFilters + 1);
        buffer.assign(pchFilters, pchFilters + nFilters);

        if (GetConfig().ShowCsgoGCServersOnly())
        {
            buffer.push_back({ "gametagsand", "csgo_gc" });
        }

        return buffer.data();
    }

    HServerListRequest RequestInternetServerList(AppId_t iApp,
        MatchMakingKeyValuePair_t **ppchFilters,
        uint32 nFilters,
        ISteamMatchmakingServerListResponse *pRequestServersResponse) override
    {
        CheckServerBrowserPatch();

        std::vector<MatchMakingKeyValuePair_t> buffer;
        MatchMakingKeyValuePair_t *filters = ModifyFilters(*ppchFilters, nFilters, buffer);
        return m_original->RequestInternetServerList(iApp, &filters, buffer.size(), pRequestServersResponse);
    }

    HServerListRequest RequestLANServerList(AppId_t iApp,
        ISteamMatchmakingServerListResponse *pRequestServersResponse) override
    {
        CheckServerBrowserPatch();

        return m_original->RequestLANServerList(iApp, pRequestServersResponse);
    }

    HServerListRequest RequestFriendsServerList(AppId_t iApp,
        MatchMakingKeyValuePair_t **ppchFilters,
        uint32 nFilters,
        ISteamMatchmakingServerListResponse *pRequestServersResponse) override
    {
        CheckServerBrowserPatch();

        std::vector<MatchMakingKeyValuePair_t> buffer;
        MatchMakingKeyValuePair_t *filters = ModifyFilters(*ppchFilters, nFilters, buffer);
        return m_original->RequestFriendsServerList(iApp, &filters, buffer.size(), pRequestServersResponse);
    }

    HServerListRequest RequestFavoritesServerList(AppId_t iApp,
        MatchMakingKeyValuePair_t **ppchFilters,
        uint32 nFilters,
        ISteamMatchmakingServerListResponse *pRequestServersResponse) override
    {
        CheckServerBrowserPatch();

        std::vector<MatchMakingKeyValuePair_t> buffer;
        MatchMakingKeyValuePair_t *filters = ModifyFilters(*ppchFilters, nFilters, buffer);
        return m_original->RequestFavoritesServerList(iApp, &filters, buffer.size(), pRequestServersResponse);
    }

    HServerListRequest RequestHistoryServerList(AppId_t iApp,
        MatchMakingKeyValuePair_t **ppchFilters,
        uint32 nFilters,
        ISteamMatchmakingServerListResponse *pRequestServersResponse) override
    {
        CheckServerBrowserPatch();

        std::vector<MatchMakingKeyValuePair_t> buffer;
        MatchMakingKeyValuePair_t *filters = ModifyFilters(*ppchFilters, nFilters, buffer);
        return m_original->RequestHistoryServerList(iApp, &filters, buffer.size(), pRequestServersResponse);
    }

    HServerListRequest RequestSpectatorServerList(AppId_t iApp,
        MatchMakingKeyValuePair_t **ppchFilters,
        uint32 nFilters,
        ISteamMatchmakingServerListResponse *pRequestServersResponse) override
    {
        CheckServerBrowserPatch();

        std::vector<MatchMakingKeyValuePair_t> buffer;
        MatchMakingKeyValuePair_t *filters = ModifyFilters(*ppchFilters, nFilters, buffer);
        return m_original->RequestSpectatorServerList(iApp, &filters, buffer.size(), pRequestServersResponse);
    }

    void ReleaseRequest(HServerListRequest hServerListRequest) override
    {
        m_original->ReleaseRequest(hServerListRequest);
    }

    gameserveritem_t *GetServerDetails(HServerListRequest hRequest, int iServer) override
    {
        return m_original->GetServerDetails(hRequest, iServer);
    }

    void CancelQuery(HServerListRequest hRequest) override
    {
        m_original->CancelQuery(hRequest);
    }

    void RefreshQuery(HServerListRequest hRequest) override
    {
        m_original->RefreshQuery(hRequest);
    }

    bool IsRefreshing(HServerListRequest hRequest) override
    {
        return m_original->IsRefreshing(hRequest);
    }

    int GetServerCount(HServerListRequest hRequest) override
    {
        return m_original->GetServerCount(hRequest);
    }

    void RefreshServer(HServerListRequest hRequest, int iServer) override
    {
        m_original->RefreshServer(hRequest, iServer);
    }

    HServerQuery PingServer(uint32 unIP, uint16 usPort, ISteamMatchmakingPingResponse *pRequestServersResponse) override
    {
        return m_original->PingServer(unIP, usPort, pRequestServersResponse);
    }

    HServerQuery PlayerDetails(uint32 unIP, uint16 usPort, ISteamMatchmakingPlayersResponse *pRequestServersResponse) override
    {
        return m_original->PlayerDetails(unIP, usPort, pRequestServersResponse);
    }

    HServerQuery ServerRules(uint32 unIP, uint16 usPort, ISteamMatchmakingRulesResponse *pRequestServersResponse) override
    {
        return m_original->ServerRules(unIP, usPort, pRequestServersResponse);
    }

    void CancelServerQuery(HServerQuery hServerQuery) override
    {
        m_original->CancelServerQuery(hServerQuery);
    }
};

// Looking to Play (2 Nov 2026, gc_lfp.cpp). Everything goes straight to
// Steam; InviteUserToLobby also tells the GC, so an invite to a player on the
// Looking to Play list becomes a launcher party invite as well (the
// launcher's party is what queues for matches). Game client only.
class SteamMatchmakingProxy final : public ISteamMatchmaking
{
    ISteamMatchmaking *const m_original;

public:
    SteamMatchmakingProxy(ISteamMatchmaking *original)
        : m_original{ original }
    {
    }

    int GetFavoriteGameCount() override { return m_original->GetFavoriteGameCount(); }
    bool GetFavoriteGame(int iGame, AppId_t *pnAppID, uint32 *pnIP, uint16 *pnConnPort, uint16 *pnQueryPort, uint32 *punFlags, uint32 *pRTime32LastPlayedOnServer) override
    {
        return m_original->GetFavoriteGame(iGame, pnAppID, pnIP, pnConnPort, pnQueryPort, punFlags, pRTime32LastPlayedOnServer);
    }
    int AddFavoriteGame(AppId_t nAppID, uint32 nIP, uint16 nConnPort, uint16 nQueryPort, uint32 unFlags, uint32 rTime32LastPlayedOnServer) override
    {
        return m_original->AddFavoriteGame(nAppID, nIP, nConnPort, nQueryPort, unFlags, rTime32LastPlayedOnServer);
    }
    bool RemoveFavoriteGame(AppId_t nAppID, uint32 nIP, uint16 nConnPort, uint16 nQueryPort, uint32 unFlags) override
    {
        return m_original->RemoveFavoriteGame(nAppID, nIP, nConnPort, nQueryPort, unFlags);
    }
    SteamAPICall_t RequestLobbyList() override { return m_original->RequestLobbyList(); }
    void AddRequestLobbyListStringFilter(const char *pchKeyToMatch, const char *pchValueToMatch, ELobbyComparison eComparisonType) override
    {
        m_original->AddRequestLobbyListStringFilter(pchKeyToMatch, pchValueToMatch, eComparisonType);
    }
    void AddRequestLobbyListNumericalFilter(const char *pchKeyToMatch, int nValueToMatch, ELobbyComparison eComparisonType) override
    {
        m_original->AddRequestLobbyListNumericalFilter(pchKeyToMatch, nValueToMatch, eComparisonType);
    }
    void AddRequestLobbyListNearValueFilter(const char *pchKeyToMatch, int nValueToBeCloseTo) override
    {
        m_original->AddRequestLobbyListNearValueFilter(pchKeyToMatch, nValueToBeCloseTo);
    }
    void AddRequestLobbyListFilterSlotsAvailable(int nSlotsAvailable) override { m_original->AddRequestLobbyListFilterSlotsAvailable(nSlotsAvailable); }
    void AddRequestLobbyListDistanceFilter(ELobbyDistanceFilter eLobbyDistanceFilter) override { m_original->AddRequestLobbyListDistanceFilter(eLobbyDistanceFilter); }
    void AddRequestLobbyListResultCountFilter(int cMaxResults) override { m_original->AddRequestLobbyListResultCountFilter(cMaxResults); }
    void AddRequestLobbyListCompatibleMembersFilter(CSteamID steamIDLobby) override { m_original->AddRequestLobbyListCompatibleMembersFilter(steamIDLobby); }
    CSteamID GetLobbyByIndex(int iLobby) override { return m_original->GetLobbyByIndex(iLobby); }
    SteamAPICall_t CreateLobby(ELobbyType eLobbyType, int cMaxMembers) override { return m_original->CreateLobby(eLobbyType, cMaxMembers); }
    SteamAPICall_t JoinLobby(CSteamID steamIDLobby) override { return m_original->JoinLobby(steamIDLobby); }
    void LeaveLobby(CSteamID steamIDLobby) override { m_original->LeaveLobby(steamIDLobby); }
    bool InviteUserToLobby(CSteamID steamIDLobby, CSteamID steamIDInvitee) override
    {
        const bool sent = m_original->InviteUserToLobby(steamIDLobby, steamIDInvitee);
        LookingToPlay::NoteLobbyInvite(steamIDInvitee.ConvertToUint64());
        return sent;
    }
    int GetNumLobbyMembers(CSteamID steamIDLobby) override { return m_original->GetNumLobbyMembers(steamIDLobby); }
    CSteamID GetLobbyMemberByIndex(CSteamID steamIDLobby, int iMember) override { return m_original->GetLobbyMemberByIndex(steamIDLobby, iMember); }
    const char *GetLobbyData(CSteamID steamIDLobby, const char *pchKey) override { return m_original->GetLobbyData(steamIDLobby, pchKey); }
    bool SetLobbyData(CSteamID steamIDLobby, const char *pchKey, const char *pchValue) override { return m_original->SetLobbyData(steamIDLobby, pchKey, pchValue); }
    int GetLobbyDataCount(CSteamID steamIDLobby) override { return m_original->GetLobbyDataCount(steamIDLobby); }
    bool GetLobbyDataByIndex(CSteamID steamIDLobby, int iLobbyData, char *pchKey, int cchKeyBufferSize, char *pchValue, int cchValueBufferSize) override
    {
        return m_original->GetLobbyDataByIndex(steamIDLobby, iLobbyData, pchKey, cchKeyBufferSize, pchValue, cchValueBufferSize);
    }
    bool DeleteLobbyData(CSteamID steamIDLobby, const char *pchKey) override { return m_original->DeleteLobbyData(steamIDLobby, pchKey); }
    const char *GetLobbyMemberData(CSteamID steamIDLobby, CSteamID steamIDUser, const char *pchKey) override
    {
        return m_original->GetLobbyMemberData(steamIDLobby, steamIDUser, pchKey);
    }
    void SetLobbyMemberData(CSteamID steamIDLobby, const char *pchKey, const char *pchValue) override { m_original->SetLobbyMemberData(steamIDLobby, pchKey, pchValue); }
    bool SendLobbyChatMsg(CSteamID steamIDLobby, const void *pvMsgBody, int cubMsgBody) override { return m_original->SendLobbyChatMsg(steamIDLobby, pvMsgBody, cubMsgBody); }
    int GetLobbyChatEntry(CSteamID steamIDLobby, int iChatID, CSteamID *pSteamIDUser, void *pvData, int cubData, EChatEntryType *peChatEntryType) override
    {
        return m_original->GetLobbyChatEntry(steamIDLobby, iChatID, pSteamIDUser, pvData, cubData, peChatEntryType);
    }
    bool RequestLobbyData(CSteamID steamIDLobby) override { return m_original->RequestLobbyData(steamIDLobby); }
    void SetLobbyGameServer(CSteamID steamIDLobby, uint32 unGameServerIP, uint16 unGameServerPort, CSteamID steamIDGameServer) override
    {
        m_original->SetLobbyGameServer(steamIDLobby, unGameServerIP, unGameServerPort, steamIDGameServer);
    }
    bool GetLobbyGameServer(CSteamID steamIDLobby, uint32 *punGameServerIP, uint16 *punGameServerPort, CSteamID *psteamIDGameServer) override
    {
        return m_original->GetLobbyGameServer(steamIDLobby, punGameServerIP, punGameServerPort, psteamIDGameServer);
    }
    bool SetLobbyMemberLimit(CSteamID steamIDLobby, int cMaxMembers) override { return m_original->SetLobbyMemberLimit(steamIDLobby, cMaxMembers); }
    int GetLobbyMemberLimit(CSteamID steamIDLobby) override { return m_original->GetLobbyMemberLimit(steamIDLobby); }
    bool SetLobbyType(CSteamID steamIDLobby, ELobbyType eLobbyType) override { return m_original->SetLobbyType(steamIDLobby, eLobbyType); }
    bool SetLobbyJoinable(CSteamID steamIDLobby, bool bLobbyJoinable) override { return m_original->SetLobbyJoinable(steamIDLobby, bLobbyJoinable); }
    CSteamID GetLobbyOwner(CSteamID steamIDLobby) override { return m_original->GetLobbyOwner(steamIDLobby); }
    bool SetLobbyOwner(CSteamID steamIDLobby, CSteamID steamIDNewOwner) override { return m_original->SetLobbyOwner(steamIDLobby, steamIDNewOwner); }
    bool SetLinkedLobby(CSteamID steamIDLobby, CSteamID steamIDLobbyDependent) override { return m_original->SetLinkedLobby(steamIDLobby, steamIDLobbyDependent); }
};

