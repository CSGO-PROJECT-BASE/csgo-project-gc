// Part of steam_hook.cpp: ISteamUserStats, and the stats Steam does not have
// Not built on its own: steam_hook.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
static std::vector<UserStatsReceived_t> s_userStatsReceivedCallbacks;

static void QueueUserStatsCallback()
{
    UserStatsReceived_t callback{};
    // m_nGameID not used
    callback.m_eResult = k_EResultOK;
    // m_steamIDUser not used
    s_userStatsReceivedCallbacks.push_back(callback);
}

// STATS THAT STEAM DOES NOT HAVE (14 Nov 2026). Under this app id Steam has
// none of CS:GO's stats, so every GetStat failed and the console said
// "RetrieveSteamStats: failed to get 244 stats" at every start. When Steam
// cannot answer, the answer now comes from here: 0 until the game sets a
// value this session, then that value. Under the original app id Steam
// answers as before. Nothing here is sent anywhere; the game's own numbers
// (the stats screen, the launcher) come from the GC and the host.
static std::unordered_map<std::string, int32> s_localIntStats;
static std::unordered_map<std::string, float> s_localFloatStats;

class SteamUserStatsProxy : public ISteamUserStats
{
    ISteamUserStats *const m_original;

public:
    SteamUserStatsProxy(ISteamUserStats *original)
        : m_original{ original }
    {
    }

    bool RequestCurrentStats() override
    {
        if (!AppId::IsOriginal())
        {
            Platform::Print("Spoofing RequestCurrentStats\n");
            QueueUserStatsCallback();
            return true;
        }

        return m_original->RequestCurrentStats();
    }

    bool GetStat(const char *pchName, int32 *pData) override
    {
        if (m_original->GetStat(pchName, pData))
        {
            return true;
        }
        if (AppId::IsOriginal() || !pchName || !pData)
        {
            return false;
        }
        const auto it = s_localIntStats.find(pchName);
        *pData = it != s_localIntStats.end() ? it->second : 0;
        return true;
    }

    bool GetStat(const char *pchName, float *pData) override
    {
        if (m_original->GetStat(pchName, pData))
        {
            return true;
        }
        if (AppId::IsOriginal() || !pchName || !pData)
        {
            return false;
        }
        const auto it = s_localFloatStats.find(pchName);
        *pData = it != s_localFloatStats.end() ? it->second : 0.0f;
        return true;
    }

    // What Steam is told is unchanged (and so is what the game hears back);
    // the value is also kept here so a later GetStat that Steam cannot answer
    // gives it back.
    bool SetStat(const char *pchName, int32 nData) override
    {
        if (!AppId::IsOriginal() && pchName)
        {
            s_localIntStats[pchName] = nData;
        }
        return m_original->SetStat(pchName, nData);
    }

    bool SetStat(const char *pchName, float fData) override
    {
        if (!AppId::IsOriginal() && pchName)
        {
            s_localFloatStats[pchName] = fData;
        }
        return m_original->SetStat(pchName, fData);
    }

    bool UpdateAvgRateStat(const char *pchName, float flCountThisSession, double dSessionLength) override
    {
        return m_original->UpdateAvgRateStat(pchName, flCountThisSession, dSessionLength);
    }

    bool GetAchievement(const char *pchName, bool *pbAchieved) override
    {
        return m_original->GetAchievement(pchName, pbAchieved);
    }

    bool SetAchievement(const char *pchName) override
    {
        return m_original->SetAchievement(pchName);
    }

    bool ClearAchievement(const char *pchName) override
    {
        return m_original->ClearAchievement(pchName);
    }

    bool GetAchievementAndUnlockTime(const char *pchName, bool *pbAchieved, uint32 *punUnlockTime) override
    {
        return m_original->GetAchievementAndUnlockTime(pchName, pbAchieved, punUnlockTime);
    }

    bool StoreStats() override
    {
        return m_original->StoreStats();
    }

    int GetAchievementIcon(const char *pchName) override
    {
        return m_original->GetAchievementIcon(pchName);
    }

    const char *GetAchievementDisplayAttribute(const char *pchName, const char *pchKey) override
    {
        return m_original->GetAchievementDisplayAttribute(pchName, pchKey);
    }

    bool IndicateAchievementProgress(const char *pchName, uint32 nCurProgress, uint32 nMaxProgress) override
    {
        return m_original->IndicateAchievementProgress(pchName, nCurProgress, nMaxProgress);
    }

    uint32 GetNumAchievements() override
    {
        return m_original->GetNumAchievements();
    }

    const char *GetAchievementName(uint32 iAchievement) override
    {
        return m_original->GetAchievementName(iAchievement);
    }

    SteamAPICall_t RequestUserStats(CSteamID steamIDUser) override
    {
        if (!AppId::IsOriginal())
        {
            // not used by csgo, but warn anyway
            Platform::Print("RequestUserStats not spoofed!!!\n");
        }

        return m_original->RequestUserStats(steamIDUser);
    }

    bool GetUserStat(CSteamID steamIDUser, const char *pchName, int32 *pData) override
    {
        return m_original->GetUserStat(steamIDUser, pchName, pData);
    }

    bool GetUserStat(CSteamID steamIDUser, const char *pchName, float *pData) override
    {
        return m_original->GetUserStat(steamIDUser, pchName, pData);
    }

    bool GetUserAchievement(CSteamID steamIDUser, const char *pchName, bool *pbAchieved) override
    {
        return m_original->GetUserAchievement(steamIDUser, pchName, pbAchieved);
    }

    bool GetUserAchievementAndUnlockTime(CSteamID steamIDUser, const char *pchName, bool *pbAchieved, uint32 *punUnlockTime) override
    {
        return m_original->GetUserAchievementAndUnlockTime(steamIDUser, pchName, pbAchieved, punUnlockTime);
    }

    bool ResetAllStats(bool bAchievementsToo) override
    {
        return m_original->ResetAllStats(bAchievementsToo);
    }

    SteamAPICall_t FindOrCreateLeaderboard(const char *pchLeaderboardName,
        ELeaderboardSortMethod eLeaderboardSortMethod,
        ELeaderboardDisplayType eLeaderboardDisplayType) override
    {
        return m_original->FindOrCreateLeaderboard(pchLeaderboardName, eLeaderboardSortMethod, eLeaderboardDisplayType);
    }

    SteamAPICall_t FindLeaderboard(const char *pchLeaderboardName) override
    {
        return m_original->FindLeaderboard(pchLeaderboardName);
    }

    const char *GetLeaderboardName(SteamLeaderboard_t hSteamLeaderboard) override
    {
        return m_original->GetLeaderboardName(hSteamLeaderboard);
    }

    int GetLeaderboardEntryCount(SteamLeaderboard_t hSteamLeaderboard) override
    {
        return m_original->GetLeaderboardEntryCount(hSteamLeaderboard);
    }

    ELeaderboardSortMethod GetLeaderboardSortMethod(SteamLeaderboard_t hSteamLeaderboard) override
    {
        return m_original->GetLeaderboardSortMethod(hSteamLeaderboard);
    }

    ELeaderboardDisplayType GetLeaderboardDisplayType(SteamLeaderboard_t hSteamLeaderboard) override
    {
        return m_original->GetLeaderboardDisplayType(hSteamLeaderboard);
    }

    SteamAPICall_t DownloadLeaderboardEntries(SteamLeaderboard_t hSteamLeaderboard,
        ELeaderboardDataRequest eLeaderboardDataRequest,
        int nRangeStart,
        int nRangeEnd) override
    {
        return m_original->DownloadLeaderboardEntries(hSteamLeaderboard, eLeaderboardDataRequest, nRangeStart, nRangeEnd);
    }

    SteamAPICall_t DownloadLeaderboardEntriesForUsers(SteamLeaderboard_t hSteamLeaderboard, CSteamID *prgUsers, int cUsers) override
    {
        return m_original->DownloadLeaderboardEntriesForUsers(hSteamLeaderboard, prgUsers, cUsers);
    }

    bool GetDownloadedLeaderboardEntry(SteamLeaderboardEntries_t hSteamLeaderboardEntries,
        int index,
        LeaderboardEntry_t *pLeaderboardEntry,
        int32 *pDetails,
        int cDetailsMax) override
    {
        return m_original->GetDownloadedLeaderboardEntry(hSteamLeaderboardEntries, index, pLeaderboardEntry, pDetails, cDetailsMax);
    }

    SteamAPICall_t UploadLeaderboardScore(SteamLeaderboard_t hSteamLeaderboard,
        ELeaderboardUploadScoreMethod eLeaderboardUploadScoreMethod,
        int32 nScore,
        const int32 *pScoreDetails,
        int cScoreDetailsCount) override
    {
        return m_original->UploadLeaderboardScore(hSteamLeaderboard, eLeaderboardUploadScoreMethod, nScore, pScoreDetails, cScoreDetailsCount);
    }

    SteamAPICall_t AttachLeaderboardUGC(SteamLeaderboard_t hSteamLeaderboard,
        UGCHandle_t hUGC) override
    {
        return m_original->AttachLeaderboardUGC(hSteamLeaderboard, hUGC);
    }

    SteamAPICall_t GetNumberOfCurrentPlayers() override
    {
        return m_original->GetNumberOfCurrentPlayers();
    }

    SteamAPICall_t RequestGlobalAchievementPercentages() override
    {
        return m_original->RequestGlobalAchievementPercentages();
    }

    int GetMostAchievedAchievementInfo(char *pchName, uint32 unNameBufLen,
        float *pflPercent, bool *pbAchieved) override
    {
        return m_original->GetMostAchievedAchievementInfo(pchName, unNameBufLen, pflPercent, pbAchieved);
    }

    int GetNextMostAchievedAchievementInfo(int iIteratorPrevious,
        char *pchName,
        uint32 unNameBufLen,
        float *pflPercent,
        bool *pbAchieved) override
    {
        return m_original->GetNextMostAchievedAchievementInfo(iIteratorPrevious, pchName, unNameBufLen, pflPercent, pbAchieved);
    }

    bool GetAchievementAchievedPercent(const char *pchName, float *pflPercent) override
    {
        return m_original->GetAchievementAchievedPercent(pchName, pflPercent);
    }

    SteamAPICall_t RequestGlobalStats(int nHistoryDays) override
    {
        return m_original->RequestGlobalStats(nHistoryDays);
    }

    bool GetGlobalStat(const char *pchStatName, int64 *pData) override
    {
        return m_original->GetGlobalStat(pchStatName, pData);
    }

    bool GetGlobalStat(const char *pchStatName, double *pData) override
    {
        return m_original->GetGlobalStat(pchStatName, pData);
    }

    int32 GetGlobalStatHistory(const char *pchStatName, int64 *pData, uint32 cubData) override
    {
        return m_original->GetGlobalStatHistory(pchStatName, pData, cubData);
    }

    int32 GetGlobalStatHistory(const char *pchStatName, double *pData, uint32 cubData) override
    {
        return m_original->GetGlobalStatHistory(pchStatName, pData, cubData);
    }

    bool GetAchievementProgressLimits(const char *pchName, int32 *pnMinProgress, int32 *pnMaxProgress) override
    {
        return m_original->GetAchievementProgressLimits(pchName, pnMinProgress, pnMaxProgress);
    }

    bool GetAchievementProgressLimits(const char *pchName, float *pfMinProgress, float *pfMaxProgress) override
    {
        return m_original->GetAchievementProgressLimits(pchName, pfMinProgress, pfMaxProgress);
    }
};

