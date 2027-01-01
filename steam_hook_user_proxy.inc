// Part of steam_hook.cpp: ISteamUser
// Not built on its own: steam_hook.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
class SteamUserProxy : public ISteamUser
{
    ISteamUser *m_original;

public:
    SteamUserProxy(ISteamUser *original)
        : m_original{ original }
    {
    }

    HSteamUser GetHSteamUser() override
    {
        return m_original->GetHSteamUser();
    }

    bool BLoggedOn() override
    {
        return m_original->BLoggedOn();
    }

    CSteamID GetSteamID() override
    {
        return m_original->GetSteamID();
    }

    int InitiateGameConnection_DEPRECATED(void *pAuthBlob, int cbMaxAuthBlob, CSteamID steamIDGameServer, uint32 unIPServer, uint16 usPortServer, bool bSecure) override
    {
        return m_original->InitiateGameConnection_DEPRECATED(pAuthBlob, cbMaxAuthBlob, steamIDGameServer, unIPServer, usPortServer, bSecure);
    }

    void TerminateGameConnection_DEPRECATED(uint32 unIPServer, uint16 usPortServer) override
    {
        m_original->TerminateGameConnection_DEPRECATED(unIPServer, usPortServer);
    }

    void TrackAppUsageEvent(CGameID gameID, int eAppUsageEvent, const char *pchExtraInfo) override
    {
        m_original->TrackAppUsageEvent(gameID, eAppUsageEvent, pchExtraInfo);
    }

    bool GetUserDataFolder(char *pchBuffer, int cubBuffer) override
    {
        return m_original->GetUserDataFolder(pchBuffer, cubBuffer);
    }

    void StartVoiceRecording() override
    {
        m_original->StartVoiceRecording();
    }

    void StopVoiceRecording() override
    {
        m_original->StopVoiceRecording();
    }

    EVoiceResult GetAvailableVoice(uint32 *pcbCompressed, uint32 *pcbUncompressed_Deprecated, uint32 nUncompressedVoiceDesiredSampleRate_Deprecated) override
    {
        return m_original->GetAvailableVoice(pcbCompressed, pcbUncompressed_Deprecated, nUncompressedVoiceDesiredSampleRate_Deprecated);
    }

    EVoiceResult GetVoice(bool bWantCompressed, void *pDestBuffer, uint32 cbDestBufferSize, uint32 *nBytesWritten, bool bWantUncompressed_Deprecated, void *pUncompressedDestBuffer_Deprecated, uint32 cbUncompressedDestBufferSize_Deprecated, uint32 *nUncompressBytesWritten_Deprecated, uint32 nUncompressedVoiceDesiredSampleRate_Deprecated) override
    {
        return m_original->GetVoice(bWantCompressed, pDestBuffer, cbDestBufferSize, nBytesWritten, bWantUncompressed_Deprecated, pUncompressedDestBuffer_Deprecated, cbUncompressedDestBufferSize_Deprecated, nUncompressBytesWritten_Deprecated, nUncompressedVoiceDesiredSampleRate_Deprecated);
    }

    EVoiceResult DecompressVoice(const void *pCompressed, uint32 cbCompressed, void *pDestBuffer, uint32 cbDestBufferSize, uint32 *nBytesWritten, uint32 nDesiredSampleRate) override
    {
        return m_original->DecompressVoice(pCompressed, cbCompressed, pDestBuffer, cbDestBufferSize, nBytesWritten, nDesiredSampleRate);
    }

    uint32 GetVoiceOptimalSampleRate() override
    {
        return m_original->GetVoiceOptimalSampleRate();
    }

    HAuthTicket GetAuthSessionTicket(void *pTicket, int cbMaxTicket, uint32 *pcbTicket, const SteamNetworkingIdentity *pSteamNetworkingIdentity) override
    {
        HAuthTicket ticket = m_original->GetAuthSessionTicket(pTicket, cbMaxTicket, pcbTicket, pSteamNetworkingIdentity);
        if (s_clientGC && ticket != k_HAuthTicketInvalid)
        {
            s_clientGC->m_networking.SetAuthTicket(ticket, pTicket, *pcbTicket);
        }

        return ticket;
    }

    EBeginAuthSessionResult BeginAuthSession(const void *pAuthTicket, int cbAuthTicket, CSteamID steamID) override
    {
        return m_original->BeginAuthSession(pAuthTicket, cbAuthTicket, steamID);
    }

    void EndAuthSession(CSteamID steamID) override
    {
        m_original->EndAuthSession(steamID);
    }

    void CancelAuthTicket(HAuthTicket hAuthTicket) override
    {
        if (s_clientGC)
        {
            s_clientGC->m_networking.ClearAuthTicket(hAuthTicket);
        }

        m_original->CancelAuthTicket(hAuthTicket);
    }

    EUserHasLicenseForAppResult UserHasLicenseForApp(CSteamID steamID, AppId_t appID) override
    {
        return m_original->UserHasLicenseForApp(steamID, appID);
    }

    bool BIsBehindNAT() override
    {
        return m_original->BIsBehindNAT();
    }

    void AdvertiseGame(CSteamID steamIDGameServer, uint32 unIPServer, uint16 usPortServer) override
    {
        m_original->AdvertiseGame(steamIDGameServer, unIPServer, usPortServer);
    }

    SteamAPICall_t RequestEncryptedAppTicket(void *pDataToInclude, int cbDataToInclude) override
    {
        return m_original->RequestEncryptedAppTicket(pDataToInclude, cbDataToInclude);
    }

    bool GetEncryptedAppTicket(void *pTicket, int cbMaxTicket, uint32 *pcbTicket) override
    {
        return m_original->GetEncryptedAppTicket(pTicket, cbMaxTicket, pcbTicket);
    }

    int GetGameBadgeLevel(int nSeries, bool bFoil) override
    {
        return m_original->GetGameBadgeLevel(nSeries, bFoil);
    }

    int GetPlayerSteamLevel() override
    {
        return m_original->GetPlayerSteamLevel();
    }

    SteamAPICall_t RequestStoreAuthURL(const char *pchRedirectURL) override
    {
        return m_original->RequestStoreAuthURL(pchRedirectURL);
    }

    bool BIsPhoneVerified() override
    {
        return m_original->BIsPhoneVerified();
    }

    bool BIsTwoFactorEnabled() override
    {
        return m_original->BIsTwoFactorEnabled();
    }

    bool BIsPhoneIdentifying() override
    {
        return m_original->BIsPhoneIdentifying();
    }

    bool BIsPhoneRequiringVerification() override
    {
        return m_original->BIsPhoneRequiringVerification();
    }

    SteamAPICall_t GetMarketEligibility() override
    {
        return m_original->GetMarketEligibility();
    }

    SteamAPICall_t GetDurationControl() override
    {
        return m_original->GetDurationControl();
    }

    bool BSetDurationControlOnlineState(EDurationControlOnlineState eNewState) override
    {
        return m_original->BSetDurationControlOnlineState(eNewState);
    }
};

