// Part of steam_hook.cpp: ISteamGameServer
// Not built on its own: steam_hook.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
class SteamGameServerProxy final : public ISteamGameServer
{
private:
    ISteamGameServer *m_original;

public:
    SteamGameServerProxy(ISteamGameServer *original)
        : m_original{ original }
    {
    }

    bool InitGameServer(uint32 unIP, uint16 usGamePort, uint16 usQueryPort, uint32 unFlags, AppId_t nGameAppId, const char *pchVersionString) override
    {
        // no longer present in steamworks sdk
        constexpr uint32 k_unServerFlagSecure = 2;

        // never run secure!!!
        unFlags &= ~k_unServerFlagSecure;

        // make sure we're up to date
        pchVersionString = "1.99.9.9";

        // i recall this wasn't used for anything important, but check anyway
        assert(nGameAppId == AppId::GetOverride());

        if (m_original->InitGameServer(unIP, usGamePort, usQueryPort, unFlags, nGameAppId, pchVersionString))
        {
            // add the csgo_gc gametag
            m_original->SetGameTags("csgo_gc");
            return true;
        }

        return false;
    }

    void SetProduct(const char *pszProduct) override
    {
        m_original->SetProduct(pszProduct);
    }

    void SetGameDescription(const char *pszGameDescription) override
    {
        m_original->SetGameDescription(pszGameDescription);
    }

    void SetModDir(const char *pszModDir) override
    {
        m_original->SetModDir(pszModDir);
    }

    void SetDedicatedServer(bool bDedicated) override
    {
        m_original->SetDedicatedServer(bDedicated);
    }

    void LogOn(const char *pszToken) override
    {
        m_original->LogOn(pszToken);
    }

    void LogOnAnonymous() override
    {
        m_original->LogOnAnonymous();
    }

    void LogOff() override
    {
        m_original->LogOff();
    }

    bool BLoggedOn() override
    {
        return m_original->BLoggedOn();
    }

    bool BSecure() override
    {
        return m_original->BSecure();
    }

    CSteamID GetSteamID() override
    {
        return m_original->GetSteamID();
    }

    bool WasRestartRequested() override
    {
        return m_original->WasRestartRequested();
    }

    void SetMaxPlayerCount(int cPlayersMax) override
    {
        m_original->SetMaxPlayerCount(cPlayersMax);
    }

    void SetBotPlayerCount(int cBotplayers) override
    {
        m_original->SetBotPlayerCount(cBotplayers);
    }

    void SetServerName(const char *pszServerName) override
    {
        m_original->SetServerName(pszServerName);
    }

    void SetMapName(const char *pszMapName) override
    {
        m_original->SetMapName(pszMapName);
    }

    void SetPasswordProtected(bool bPasswordProtected) override
    {
        m_original->SetPasswordProtected(bPasswordProtected);
    }

    void SetSpectatorPort(uint16 unSpectatorPort) override
    {
        m_original->SetSpectatorPort(unSpectatorPort);
    }

    void SetSpectatorServerName(const char *pszSpectatorServerName) override
    {
        m_original->SetSpectatorServerName(pszSpectatorServerName);
    }

    void ClearAllKeyValues() override
    {
        m_original->ClearAllKeyValues();
    }

    void SetKeyValue(const char *pKey, const char *pValue) override
    {
        m_original->SetKeyValue(pKey, pValue);
    }

    void SetGameTags(const char *pchGameTags) override
    {
        std::string tags = pchGameTags;

        if (tags.size())
        {
            tags.append(",csgo_gc");
        }
        else
        {
            tags.append("csgo_gc");
        }

        m_original->SetGameTags(tags.c_str());
    }

    void SetGameData(const char *pchGameData) override
    {
        m_original->SetGameData(pchGameData);
    }

    void SetRegion(const char *pszRegion) override
    {
        m_original->SetRegion(pszRegion);
    }

    void SetAdvertiseServerActive(bool bActive) override
    {
        m_original->SetAdvertiseServerActive(bActive);
    }

    HAuthTicket GetAuthSessionTicket(void *pTicket, int cbMaxTicket, uint32 *pcbTicket) override
    {
        return m_original->GetAuthSessionTicket(pTicket, cbMaxTicket, pcbTicket);
    }

    EBeginAuthSessionResult BeginAuthSession(const void *pAuthTicket, int cbAuthTicket, CSteamID steamID) override
    {
        EBeginAuthSessionResult result = m_original->BeginAuthSession(pAuthTicket, cbAuthTicket, steamID);
        if (s_serverGC && result == k_EBeginAuthSessionResultOK)
        {
            s_serverGC->m_networking.ClientConnected(steamID.ConvertToUint64(), pAuthTicket, cbAuthTicket);
        }

        return result;
    }

    void EndAuthSession(CSteamID steamID) override
    {
        if (s_serverGC)
        {
            s_serverGC->m_networking.ClientDisconnected(steamID.ConvertToUint64());

            // also remember to unsub from the socache!!! not sure if this does anything in newer builds though
            s_serverGC->m_gc.PostToGC(GCEvent::ClientSOCacheUnsubscribe, steamID.ConvertToUint64(), nullptr, 0);
        }

        m_original->EndAuthSession(steamID);
    }

    void CancelAuthTicket(HAuthTicket hAuthTicket) override
    {
        m_original->CancelAuthTicket(hAuthTicket);
    }

    EUserHasLicenseForAppResult UserHasLicenseForApp(CSteamID steamID, AppId_t appID) override
    {
        return m_original->UserHasLicenseForApp(steamID, appID);
    }

    bool RequestUserGroupStatus(CSteamID steamIDUser, CSteamID steamIDGroup) override
    {
        return m_original->RequestUserGroupStatus(steamIDUser, steamIDGroup);
    }

    void GetGameplayStats() override
    {
        m_original->GetGameplayStats();
    }

    SteamAPICall_t GetServerReputation() override
    {
        return m_original->GetServerReputation();
    }

    SteamIPAddress_t GetPublicIP() override
    {
        return m_original->GetPublicIP();
    }

    bool HandleIncomingPacket(const void *pData, int cbData, uint32 srcIP, uint16 srcPort) override
    {
        return m_original->HandleIncomingPacket(pData, cbData, srcIP, srcPort);
    }

    int GetNextOutgoingPacket(void *pOut, int cbMaxOut, uint32 *pNetAdr, uint16 *pPort) override
    {
        return m_original->GetNextOutgoingPacket(pOut, cbMaxOut, pNetAdr, pPort);
    }

    SteamAPICall_t AssociateWithClan(CSteamID steamIDClan) override
    {
        return m_original->AssociateWithClan(steamIDClan);
    }

    SteamAPICall_t ComputeNewPlayerCompatibility(CSteamID steamIDNewPlayer) override
    {
        return m_original->ComputeNewPlayerCompatibility(steamIDNewPlayer);
    }

    bool SendUserConnectAndAuthenticate_DEPRECATED(uint32 unIPClient, const void *pvAuthBlob, uint32 cubAuthBlobSize, CSteamID *pSteamIDUser) override
    {
        return m_original->SendUserConnectAndAuthenticate_DEPRECATED(unIPClient, pvAuthBlob, cubAuthBlobSize, pSteamIDUser);
    }

    CSteamID CreateUnauthenticatedUserConnection() override
    {
        return m_original->CreateUnauthenticatedUserConnection();
    }

    void SendUserDisconnect_DEPRECATED(CSteamID steamIDUser) override
    {
        m_original->SendUserDisconnect_DEPRECATED(steamIDUser);
    }

    bool BUpdateUserData(CSteamID steamIDUser, const char *pchPlayerName, uint32 uScore) override
    {
        return m_original->BUpdateUserData(steamIDUser, pchPlayerName, uScore);
    }

    void SetMasterServerHeartbeatInterval_DEPRECATED(int iHeartbeatInterval) override
    {
        m_original->SetMasterServerHeartbeatInterval_DEPRECATED(iHeartbeatInterval);
    }

    void ForceMasterServerHeartbeat_DEPRECATED() override
    {
        m_original->ForceMasterServerHeartbeat_DEPRECATED();
    }
};

