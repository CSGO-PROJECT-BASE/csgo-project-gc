// ---------------------------------------------------------------------------
// XP, RATINGS, REPORTS, COMMENDS AND CASE WATCH IN THE GC (2 Nov 2026).
//
// The game still has all of Valve's screens for these; until now this GC
// answered none of them, so every player was Level 1 with no rank, the
// scoreboard's Report and Commend did nothing and the Overwatch panel never
// appeared. Now (all on the GC worker, everything through the launcher over
// the mint bridge, see web_view_host.cpp and inventory_progression.cpp):
//
//  - "xp": level, XP, prestige, ratings and commends from the host. Sent to
//    the game in the welcome / matchmaking hello (the main menu's XP bar,
//    rank and commends) and the rank update. Kept in csgo_gc/profile_cache.txt
//    so the next start shows the right numbers at once. Asked again every two
//    minutes and after every match.
//  - After a match (ClientProgress::TakeMatchEnded): the newest XP grant and
//    rating change become CS_UM_XpUpdate and CS_UM_ServerRankUpdate, the
//    messages a Valve server sent for the end of match XP and rating screens.
//  - "ratings": the players in the match, for the scoreboard
//    (ClientProgress writes them into the player resource).
//  - Report and Commend on the scoreboard: "ingame_report", "ingame_commend".
//  - The player card: "profile_of".
//  - Case Watch: "watch_get" gives a case (the launcher downloads the
//    anonymous recording into csgo\cs_watch). 8 Dec 2026: the game's own
//    Overwatch panel never shows in this game, so the case is no longer sent
//    as PlayerOverwatchCaseAssignment. Its state goes into the cs_watch_in
//    cvar for our Case Watch panel and pop-up (GC/tools/pbin_watch.py),
//    and the panel's buttons come back through cs_watch_out (WatchTick). The
//    verdict goes back as "watch_verdict", and the launcher then deletes the
//    recording. The same panel lists the player's own recordings
//    ("demo_list") and plays one through the launcher ("demo_play"), which
//    makes it safe to play first, the same as the launcher's Demos page.
//
// A launcher that is not there, or a host that does not answer, changes
// nothing: the game keeps the last numbers it was given.
// ---------------------------------------------------------------------------

#include "stdafx.h"
#include "gc_client.h"
#include "client_progress.h"
#include "gc_const_csgo.h"
#include "mint_bridge.h"
#include "platform.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <sstream>

namespace
{

constexpr const char *ProfileCachePath = "csgo_gc/profile_cache.txt";
constexpr uint64_t SteamIdBase = 76561197960265728ULL;
constexpr uint32_t GameXpBase = 327680000u; // 5000 << 16: "5,000 XP a level", see progression.hpp
constexpr int UserMessageServerRankUpdate = 52; // CS_UM_ServerRankUpdate
constexpr int UserMessageXpUpdate = 65;         // CS_UM_XpUpdate

int ToInt(const std::string &text)
{
    return static_cast<int>(std::strtol(text.c_str(), nullptr, 10));
}

uint64_t ToU64(const std::string &text)
{
    return std::strtoull(text.c_str(), nullptr, 10);
}

// Hand-written protobuf for the two user messages (the game's user message
// .proto is not in this tree), the same way client_winchance.cpp writes its.
void PutVarint(std::string &out, uint64_t value)
{
    while (value >= 0x80)
    {
        out.push_back(static_cast<char>((value & 0x7F) | 0x80));
        value >>= 7;
    }
    out.push_back(static_cast<char>(value));
}

void PutUInt(std::string &out, int field, uint64_t value)
{
    PutVarint(out, static_cast<uint64_t>(field) << 3);
    PutVarint(out, value);
}

void PutFloat(std::string &out, int field, float value)
{
    PutVarint(out, (static_cast<uint64_t>(field) << 3) | 5);
    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));
    for (int i = 0; i < 4; i++)
    {
        out.push_back(static_cast<char>((bits >> (8 * i)) & 0xFF));
    }
}

void PutBytes(std::string &out, int field, const std::string &body)
{
    PutVarint(out, (static_cast<uint64_t>(field) << 3) | 2);
    PutVarint(out, body.size());
    out += body;
}

// "x" + hex: the engine never reads it as a number, and any letter is safe.
std::string WatchHex(const std::string &text)
{
    static const char kHex[] = "0123456789abcdef";
    std::string out = "x";
    for (unsigned char c : text)
    {
        out += kHex[c >> 4];
        out += kHex[c & 15];
    }
    return out;
}

// Turns hex text back into bytes.
bool WatchUnhex(const std::string &hex, std::string &out)
{
    if (hex.size() % 2 != 0)
    {
        return false;
    }
    out.clear();
    for (size_t i = 0; i < hex.size(); i += 2)
    {
        int value = 0;
        for (size_t j = i; j < i + 2; ++j)
        {
            const char c = hex[j];
            value <<= 4;
            if (c >= '0' && c <= '9') value |= c - '0';
            else if (c >= 'a' && c <= 'f') value |= c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') value |= c - 'A' + 10;
            else return false;
        }
        out.push_back(static_cast<char>(value));
    }
    return true;
}

// No new lines, tabs or "|" (the cvar's separator).
std::string WatchField(std::string text)
{
    for (char &c : text)
    {
        if (c == '\n' || c == '\r' || c == '\t' || c == '|')
        {
            c = ' ';
        }
    }
    return text;
}

std::string Clean(std::string text)
{
    for (char &c : text)
    {
        if (c == '\n' || c == '\r' || c == '\t')
        {
            c = ' ';
        }
    }
    return text;
}

} // namespace

// ---------------------------------------------------------------------------
// The profile
// ---------------------------------------------------------------------------

void ClientGC::LoadProfileCache()
{
    std::ifstream in(ProfileCachePath);
    std::string line;
    std::vector<std::string> lines;
    while (std::getline(in, line))
    {
        lines.push_back(line);
    }
    if (!lines.empty())
    {
        ReadProfileLines(lines);
    }
}

void ClientGC::SaveProfileCache()
{
    std::ofstream out(ProfileCachePath, std::ios::trunc);
    out << "level=" << m_profile.level << "\nlevelXp=" << m_profile.levelXp << "\nprestige=" << m_profile.prestige
        << "\nrating=" << m_profile.rating << "\nratingShown=" << (m_profile.ratingShown ? 1 : 0)
        << "\nplacements=" << m_profile.placements << "\nratingWingman=" << m_profile.ratingWingman
        << "\nratingWingmanShown=" << (m_profile.ratingWingmanShown ? 1 : 0)
        << "\nplacementsWingman=" << m_profile.placementsWingman << "\nmatches=" << m_profile.matches
        << "\nmatchesWingman=" << m_profile.matchesWingman << "\ncommends=" << m_profile.commends
        << "\ngrantId=" << m_lastShownGrantId << "\n";
}

// Reads the profile lines the launcher sends: level, XP, rating, wins.
void ClientGC::ReadProfileLines(const std::vector<std::string> &lines)
{
    for (const std::string &line : lines)
    {
        const size_t eq = line.find('=');
        if (eq == std::string::npos)
        {
            continue;
        }
        const std::string key = line.substr(0, eq);
        const std::string value = line.substr(eq + 1);
        if (key == "level") m_profile.level = std::max(1, std::min(40, ToInt(value)));
        else if (key == "levelXp") m_profile.levelXp = std::max(0, std::min(4999, ToInt(value)));
        else if (key == "prestige") m_profile.prestige = std::max(0, ToInt(value));
        else if (key == "rating") m_profile.rating = std::max(0, ToInt(value));
        else if (key == "ratingShown") m_profile.ratingShown = value == "1";
        else if (key == "placements") m_profile.placements = std::max(0, ToInt(value));
        else if (key == "ratingWingman") m_profile.ratingWingman = std::max(0, ToInt(value));
        else if (key == "ratingWingmanShown") m_profile.ratingWingmanShown = value == "1";
        else if (key == "placementsWingman") m_profile.placementsWingman = std::max(0, ToInt(value));
        else if (key == "matches") m_profile.matches = std::max(0, ToInt(value));
        else if (key == "matchesWingman") m_profile.matchesWingman = std::max(0, ToInt(value));
        else if (key == "commends") m_profile.commends = std::max(0, ToInt(value));
        else if (key == "watchEligible") m_profile.watchEligible = value == "1";
        else if (key == "grantId" && m_lastShownGrantId == 0) m_lastShownGrantId = ToU64(value);
    }
    m_profile.known = true;
}

int ClientGC::ProfileLevel() const
{
    return m_profile.known ? m_profile.level : GetConfig().Level();
}

void ClientGC::FillProfileHello(CMsgGCCStrike15_v2_MatchmakingGC2ClientHello &message) const
{
    if (!m_profile.known)
    {
        return; // keep config.txt's numbers until the host has answered once
    }
    message.mutable_commendation()->set_cmd_friendly(static_cast<uint32_t>(m_profile.commends));
    message.mutable_commendation()->set_cmd_teaching(0);
    message.mutable_commendation()->set_cmd_leader(0);
    message.set_player_level(m_profile.level);
    message.set_player_cur_xp(static_cast<int32_t>(GameXpBase + static_cast<uint32_t>(m_profile.levelXp)));
    // The rank the main menu shows is the CS:GO Project rating itself;
    // the menus (GC/tools/pbin_ranks_xp.py) turn it into "B2 · 1640".
    PlayerRankingInfo *ranking = message.mutable_ranking();
    ranking->set_account_id(AccountId());
    ranking->set_rank_id(m_profile.ratingShown ? static_cast<uint32_t>(m_profile.rating) : 0);
    ranking->set_wins(static_cast<uint32_t>(m_profile.matches));
    ranking->set_rank_type_id(RankTypeCompetitive);
}

void ClientGC::SendProfileToGame()
{
    CMsgGCCStrike15_v2_MatchmakingGC2ClientHello hello;
    BuildMatchmakingHello(hello);
    SendMessageToGame(false, k_EMsgGCCStrike15_v2_MatchmakingGC2ClientHello, hello);
    SendRankUpdate();
}

void ClientGC::RequestProfile(const char *why)
{
    if (m_profileRequestId != 0)
    {
        return;
    }
    const uint64_t requestId = m_nextMintRequestId++;
    if (MintBridge::Instance().Send(this, requestId, "xp", std::string()))
    {
        m_profileRequestId = requestId;
        Platform::Print("progress: asked for the profile (%s)\n", why);
    }
}

// Takes the player's own profile from the host and tells the game.
void ClientGC::HandleProfileResponse(const std::vector<uint8_t> &buffer)
{
    const MintBridge::Response response = MintBridge::ParseResponse(buffer);
    if (!response.ok)
    {
        Platform::Print("progress: the profile did not come (%s)\n", response.error.c_str());
        return;
    }
    ReadProfileLines(response.lines);
    SaveProfileCache();

    // After a match: show the XP and rating screens once, for a grant made
    // for this match (made at most a few minutes before it ended).
    if (m_matchEndPending)
    {
        const uint64_t grantId = ToU64(response.Value("grantId"));
        const long long grantAt = std::strtoll(response.Value("grantAt").c_str(), nullptr, 10);
        const bool fresh = response.Value("grantSource") == "match" && grantId != 0 &&
                           grantId != m_lastShownGrantId &&
                           grantAt >= static_cast<long long>(m_matchEndedAtUnix) - 300;
        if (fresh)
        {
            m_matchEndPending = false;
            m_lastShownGrantId = grantId;
            SaveProfileCache();
            QueueEndOfMatchMessages(response);
        }
        else if (++m_matchEndTries >= 15)
        {
            m_matchEndPending = false; // about a minute: the host did not record this match
            Platform::Print("progress: no XP arrived for the match that just ended\n");
        }
    }
    SendProfileToGame();
}

// Queues the messages for the screens after a match: XP earned and the rating
// change.
void ClientGC::QueueEndOfMatchMessages(const MintBridge::Response &response)
{
    if (ClientProgress::PlayingDemo())
    {
        return;
    }
    // CS_UM_XpUpdate: CMsgGCCstrike15_v2_GC2ServerNotifyXPRewarded in field 1.
    CMsgGCCstrike15_v2_GC2ServerNotifyXPRewarded rewarded;
    rewarded.set_account_id(AccountId());
    rewarded.set_current_level(static_cast<uint32_t>(std::max(1, ToInt(response.Value("grantLevelBefore")))));
    rewarded.set_current_xp(GameXpBase + static_cast<uint32_t>(std::max(0, ToInt(response.Value("grantLevelXpBefore")))));
    const int medal = ToInt(response.Value("grantMedalDef"));
    if (medal > 0)
    {
        rewarded.set_upgraded_defidx(static_cast<uint32_t>(medal));
    }
    std::istringstream lines(response.Value("grantLines"));
    std::string entry;
    while (std::getline(lines, entry, ','))
    {
        const size_t colon = entry.find(':');
        if (colon == std::string::npos)
        {
            continue;
        }
        XpProgressData *data = rewarded.add_xp_progress_data();
        data->set_xp_category(ToInt(entry.substr(0, colon)));
        data->set_xp_points(static_cast<uint32_t>(std::max(0, ToInt(entry.substr(colon + 1)))));
    }
    std::string xpMessage;
    PutBytes(xpMessage, 1, rewarded.SerializeAsString());
    ClientProgress::QueueUserMessage(UserMessageXpUpdate, xpMessage);

    // CS_UM_ServerRankUpdate: one RankUpdate (field 1) for this player:
    // account_id 1, rank_old 2, rank_new 3, num_wins 4, rank_change 5 (float),
    // rank_type_id 6. The ranks are the ratings themselves, 0 in placements.
    const std::string rankMatch = response.Value("rankMatch");
    if (!rankMatch.empty() && rankMatch == response.Value("grantRef"))
    {
        const bool wingman = response.Value("rankMode") == "wingman";
        const bool placement = response.Value("rankPlacement") == "1";
        const int before = ToInt(response.Value("rankBefore"));
        const int after = ToInt(response.Value("rankAfter"));
        const bool shownNow = wingman ? m_profile.ratingWingmanShown : m_profile.ratingShown;
        std::string update;
        PutUInt(update, 1, AccountId());
        PutUInt(update, 2, placement ? 0 : static_cast<uint64_t>(std::max(0, before)));
        PutUInt(update, 3, shownNow ? static_cast<uint64_t>(std::max(0, after)) : 0);
        PutUInt(update, 4, static_cast<uint64_t>(wingman ? m_profile.matchesWingman : m_profile.matches));
        PutFloat(update, 5, static_cast<float>(after - before));
        PutUInt(update, 6, wingman ? RankTypeWingman : RankTypeCompetitive);
        std::string rankMessage;
        PutBytes(rankMessage, 1, update);
        ClientProgress::QueueUserMessage(UserMessageServerRankUpdate, rankMessage);
    }
    Platform::Print("progress: end of match XP and rating sent to the game\n");
}

// Every 500 ms, from HandleInventoryRefresh.
void ClientGC::ProgressTick()
{
    ++m_progressTicks;

    LookingToPlayTick(); // gc_lfp.cpp
    DuelTick();          // gc_duel.cpp
    WatchTick();         // Case Watch panel buttons

    if (ClientProgress::TakeMatchEnded())
    {
        m_matchEndPending = true;
        m_matchEndTries = 0;
        m_matchEndedAtUnix = static_cast<uint64_t>(time(nullptr));
        m_matchEndNextAsk = m_progressTicks + 12; // six seconds: the server sends the result first
    }
    if (m_matchEndPending && m_progressTicks >= m_matchEndNextAsk)
    {
        m_matchEndNextAsk = m_progressTicks + 8;
        RequestProfile("match ended");
    }
    else if (m_progressTicks % 240 == 0 || m_progressTicks == 4)
    {
        RequestProfile(m_progressTicks == 4 ? "game started" : "every two minutes");
    }

    // Scoreboard ratings for players with no rating yet. 13 Dec 2026: the
    // game side now asks again for a player whose answer was lost or blank,
    // so a player can come back here while still waiting; keep one of each.
    for (const uint64_t steamId : ClientProgress::TakeWantedPlayers())
    {
        if (std::find(m_ratingsWanted.begin(), m_ratingsWanted.end(), steamId) == m_ratingsWanted.end())
        {
            m_ratingsWanted.push_back(steamId);
        }
    }
    if (!m_ratingsWanted.empty() && m_ratingsRequestId == 0 && m_progressTicks % 2 == 0)
    {
        std::string ids;
        size_t taken = 0;
        while (taken < m_ratingsWanted.size() && taken < 20)
        {
            ids += (taken ? "," : "") + std::to_string(m_ratingsWanted[taken]);
            ++taken;
        }
        const uint64_t requestId = m_nextMintRequestId++;
        // 16 Dec 2026: in Wingman the host is asked for Wingman ratings
        const std::string mode = ClientProgress::WantWingman() ? "mode=wingman\n" : std::string();
        if (MintBridge::Instance().Send(this, requestId, "ratings", "ids=" + ids + "\n" + mode))
        {
            m_ratingsRequestId = requestId;
            m_ratingsWanted.erase(m_ratingsWanted.begin(), m_ratingsWanted.begin() + static_cast<long>(taken));
        }
    }

    // Case Watch: a case being got ready is looked at every 3 s;
    // otherwise a new case is asked for every 2 minutes (first after 10 s).
    if (m_watchRequestId == 0)
    {
        if (m_watchPreparing && m_progressTicks % 6 == 0)
        {
            const uint64_t requestId = m_nextMintRequestId++;
            if (MintBridge::Instance().Send(this, requestId, "watch_progress", std::string()))
            {
                m_watchRequestId = requestId;
            }
        }
        else if (!m_watchPreparing && !m_watchVerdictPending &&
                 (m_progressTicks == 20 || (m_progressTicks > m_watchNextAsk && m_progressTicks % 240 == 0)))
        {
            const uint64_t requestId = m_nextMintRequestId++;
            if (MintBridge::Instance().Send(this, requestId, "watch_get", std::string()))
            {
                m_watchRequestId = requestId;
            }
        }
    }
}

// Takes other players' ratings for the scoreboard.
void ClientGC::HandleRatingsResponse(const std::vector<uint8_t> &buffer)
{
    const MintBridge::Response response = MintBridge::ParseResponse(buffer);
    if (!response.ok)
    {
        // The game side asks for these players again in a few seconds.
        Platform::Print("progress: scoreboard ratings not answered (%s); asking again shortly\n",
                        response.error.empty() ? "no reason given" : response.error.c_str());
        return;
    }
    std::vector<std::pair<uint64_t, int>> ratings;
    for (const std::string &line : response.lines)
    {
        // R <steam id> <rating, 0 = show nothing> <placements played>
        if (line.rfind("R\t", 0) != 0)
        {
            continue;
        }
        std::istringstream in(line.substr(2));
        std::string steam, rating;
        std::getline(in, steam, '\t');
        std::getline(in, rating, '\t');
        ratings.emplace_back(ToU64(steam), std::max(0, ToInt(rating)));
    }
    size_t shown = 0;
    for (const auto &rating : ratings)
    {
        shown += rating.second > 0 ? 1 : 0;
    }
    Platform::Print("progress: scoreboard ratings for %u player(s), %u shown, %u blank (placements or not found)\n",
                    static_cast<unsigned>(ratings.size()), static_cast<unsigned>(shown),
                    static_cast<unsigned>(ratings.size() - shown));
    ClientProgress::SetRatings(ratings);
}

// ---------------------------------------------------------------------------
// The scoreboard: Report and Commend
// ---------------------------------------------------------------------------

// The player reports somebody: passes it to the host.
void ClientGC::ClientReportPlayer(GCMessageRead &messageRead)
{
    CMsgGCCStrike15_v2_ClientReportPlayer report;
    if (!messageRead.ReadProtobuf(report) || !report.account_id())
    {
        return;
    }
    std::ostringstream body;
    body << "target=" << (SteamIdBase + report.account_id()) << "\naim=" << (report.rpt_aimbot() ? 1 : 0)
         << "\nwall=" << (report.rpt_wallhack() ? 1 : 0) << "\nother=" << (report.rpt_speedhack() ? 1 : 0)
         << "\ngrief=" << (report.rpt_teamharm() ? 1 : 0) << "\ntext=" << (report.rpt_textabuse() ? 1 : 0)
         << "\nvoice=" << (report.rpt_voiceabuse() ? 1 : 0) << "\n";
    const uint64_t requestId = m_nextMintRequestId++;
    PendingProgress pending;
    pending.kind = "report";
    pending.jobId = messageRead.JobId();
    pending.accountId = report.account_id();
    if (MintBridge::Instance().Send(this, requestId, "ingame_report", body.str()))
    {
        m_progressRequests[requestId] = pending;
    }
    else
    {
        AnswerReport(pending, false);
    }
}

void ClientGC::AnswerReport(const PendingProgress &pending, bool ok)
{
    CMsgGCCStrike15_v2_ClientReportResponse response;
    response.set_confirmation_id(static_cast<uint64_t>(time(nullptr)));
    response.set_account_id(pending.accountId);
    response.set_response_type(1);
    response.set_response_result(ok ? 1 : 2);
    SendMessageToGame(false, k_EMsgGCCStrike15_v2_ClientReportResponse, response, pending.jobId);
}

// The player commends somebody: passes it to the host.
void ClientGC::ClientCommendPlayer(GCMessageRead &messageRead)
{
    CMsgGCCStrike15_v2_ClientCommendPlayer commend;
    if (!messageRead.ReadProtobuf(commend) || !commend.account_id())
    {
        return;
    }
    const PlayerCommendationInfo &info = commend.commendation();
    if (!info.cmd_friendly() && !info.cmd_teaching() && !info.cmd_leader())
    {
        return; // nothing ticked
    }
    std::ostringstream body;
    body << "target=" << (SteamIdBase + commend.account_id()) << "\nfriendly=" << (info.cmd_friendly() ? 1 : 0)
         << "\nteaching=" << (info.cmd_teaching() ? 1 : 0) << "\nleader=" << (info.cmd_leader() ? 1 : 0) << "\n";
    const uint64_t requestId = m_nextMintRequestId++;
    PendingProgress pending;
    pending.kind = "commend";
    if (MintBridge::Instance().Send(this, requestId, "ingame_commend", body.str()))
    {
        m_progressRequests[requestId] = pending;
    }
}

// The commend window asks what this player has already given and how many
// they may give. CS:GO Project has no tokens: three a match, one a player.
void ClientGC::ClientCommendPlayerQuery(GCMessageRead &messageRead)
{
    CMsgGCCStrike15_v2_ClientCommendPlayer query;
    messageRead.ReadProtobuf(query);
    CMsgGCCStrike15_v2_ClientCommendPlayer answer;
    answer.set_account_id(query.account_id());
    answer.set_match_id(query.match_id());
    answer.mutable_commendation()->set_cmd_friendly(0);
    answer.mutable_commendation()->set_cmd_teaching(0);
    answer.mutable_commendation()->set_cmd_leader(0);
    answer.set_tokens(3);
    SendMessageToGame(false, k_EMsgGCCStrike15_v2_ClientCommendPlayerQueryResponse, answer, messageRead.JobId());
}

// ---------------------------------------------------------------------------
// The player card
// ---------------------------------------------------------------------------

// The game asks for other players' profiles: asks the host.
void ClientGC::ClientRequestPlayersProfile(GCMessageRead &messageRead)
{
    CMsgGCCStrike15_v2_ClientRequestPlayersProfile request;
    if (!messageRead.ReadProtobuf(request))
    {
        return;
    }
    uint32_t accountId = request.account_id();
    if (!accountId && request.account_ids__deprecated_size() > 0)
    {
        accountId = request.account_ids__deprecated(0);
    }
    if (!accountId)
    {
        return;
    }
    PendingProgress pending;
    pending.kind = "profile_of";
    pending.jobId = messageRead.JobId();
    pending.accountId = accountId;
    pending.requestNumber = request.request_id__deprecated();
    if (accountId == AccountId())
    {
        AnswerPlayersProfile(pending, nullptr);
        return;
    }
    const uint64_t requestId = m_nextMintRequestId++;
    if (MintBridge::Instance().Send(this, requestId, "profile_of",
            "target=" + std::to_string(SteamIdBase + accountId) + "\n"))
    {
        m_progressRequests[requestId] = pending;
    }
    else
    {
        AnswerPlayersProfile(pending, nullptr);
    }
}

// Answers the game with those profiles.
void ClientGC::AnswerPlayersProfile(const PendingProgress &pending, const MintBridge::Response *response)
{
    CMsgGCCStrike15_v2_PlayersProfile answer;
    answer.set_request_id(pending.requestNumber);
    CMsgGCCStrike15_v2_MatchmakingGC2ClientHello *profile = answer.add_account_profiles();
    profile->set_account_id(pending.accountId);
    if (pending.accountId == AccountId() || !response || !response->ok)
    {
        if (pending.accountId == AccountId())
        {
            FillProfileHello(*profile);
            profile->set_account_id(pending.accountId);
        }
    }
    else
    {
        const int level = std::max(1, std::min(40, ToInt(response->Value("level"))));
        profile->set_player_level(level);
        profile->set_player_cur_xp(static_cast<int32_t>(
            GameXpBase + static_cast<uint32_t>(std::max(0, std::min(4999, ToInt(response->Value("levelXp")))))));
        profile->mutable_commendation()->set_cmd_friendly(static_cast<uint32_t>(std::max(0, ToInt(response->Value("commends")))));
        profile->mutable_commendation()->set_cmd_teaching(0);
        profile->mutable_commendation()->set_cmd_leader(0);
        PlayerRankingInfo *ranking = profile->mutable_ranking();
        ranking->set_account_id(pending.accountId);
        ranking->set_rank_id(response->Value("ratingShown") == "1" ? static_cast<uint32_t>(ToInt(response->Value("rating"))) : 0);
        ranking->set_wins(static_cast<uint32_t>(std::max(0, ToInt(response->Value("matches")))));
        ranking->set_rank_type_id(RankTypeCompetitive);
        PlayerRankingInfo *wingman = profile->add_rankings();
        wingman->set_account_id(pending.accountId);
        wingman->set_rank_id(response->Value("ratingWingmanShown") == "1" ? static_cast<uint32_t>(ToInt(response->Value("ratingWingman"))) : 0);
        wingman->set_wins(static_cast<uint32_t>(std::max(0, ToInt(response->Value("matchesWingman")))));
        wingman->set_rank_type_id(RankTypeWingman);
    }
    SendMessageToGame(false, k_EMsgGCCStrike15_v2_PlayersProfile, answer, pending.jobId);
}

// ---------------------------------------------------------------------------
// Case Watch
// ---------------------------------------------------------------------------

// Takes the host's answer about a Case Watch case.
void ClientGC::HandleWatchResponse(const std::vector<uint8_t> &buffer)
{
    const MintBridge::Response response = MintBridge::ParseResponse(buffer);
    if (!response.ok)
    {
        m_watchPreparing = false;
        m_watchNextAsk = m_progressTicks + 240;
        if (m_watchCase != 0 && !m_watchSent)
        {
            PublishWatch("error", "The launcher could not get the case. It tries again in a few minutes.");
        }
        return;
    }
    const std::string caseText = response.Value("case");
    if (!caseText.empty())
    {
        // A watch_get answer (watch_progress only has the prep lines).
        const uint64_t caseId = ToU64(caseText);
        if (caseId == 0)
        {
            m_watchCase = 0;
            m_watchSent = false;
            m_watchPreparing = false;
            m_watchFile.clear();
            PublishWatch("none");
            return;
        }
        if (caseId != m_watchCase)
        {
            m_watchSent = false;
            m_watchFile.clear();
        }
        m_watchCase = caseId;
        m_watchSuspect = static_cast<uint32_t>(ToU64(response.Value("suspect")) & 0xFFFFFFFFULL);
        m_watchRounds = std::max(1, ToInt(response.Value("rounds")));
    }
    const bool ready = response.Value("ready") == "1" && ToU64(response.Value("prepCase")) == m_watchCase;
    m_watchPercent = std::max(0, std::min(100, ToInt(response.Value("percent"))));
    const std::string error = response.Value("prepError");
    if (ready && m_watchCase != 0)
    {
        m_watchPreparing = false;
        if (!m_watchSent)
        {
            const std::string file = response.Value("prepFile");
            m_watchFile = !file.empty() ? file : "cs_watch/case_" + std::to_string(m_watchCase);
            m_watchSent = true;
            PublishWatch("ready");
            Platform::Print("progress: Case Watch case %llu is ready\n",
                static_cast<unsigned long long>(m_watchCase));
        }
    }
    else if (!error.empty())
    {
        m_watchPreparing = false;
        m_watchNextAsk = m_progressTicks + 240; // try again in a couple of minutes
        PublishWatch("error", Clean(error));
        Platform::Print("progress: Case Watch case could not be prepared: %s\n", Clean(error).c_str());
    }
    else if (m_watchCase != 0)
    {
        m_watchPreparing = true;
        PublishWatch(response.Value("preparing") == "1" ? "preparing" : "downloading");
    }
}

// The case for the page: "count|case|state|percent|message|file".
void ClientGC::PublishWatch(const char *state, const std::string &message)
{
    const std::string stateText = state;
    std::ostringstream text;
    text << ++m_watchCount << '|' << m_watchCase << '|' << stateText << '|' << m_watchPercent << '|' << WatchField(message)
         << '|' << WatchField(stateText == "ready" ? m_watchFile : std::string());
    ClientProgress::SetWatchIn(WatchHex(text.str()));
}

// Sends the player's Case Watch verdict to the host.
void ClientGC::SendWatchVerdict(uint64_t caseId, bool postpone, bool aim, bool wall, bool other, bool grief)
{
    std::ostringstream body;
    body << "case=" << caseId << '\n';
    if (postpone)
    {
        body << "postpone=1\n";
    }
    else
    {
        body << "aim=" << (aim ? 1 : 0) << "\nwall=" << (wall ? 1 : 0) << "\nother=" << (other ? 1 : 0)
             << "\ngrief=" << (grief ? 1 : 0) << '\n';
    }
    const uint64_t requestId = m_nextMintRequestId++;
    PendingProgress pending;
    pending.kind = "verdict";
    if (MintBridge::Instance().Send(this, requestId, "watch_verdict", body.str()))
    {
        m_progressRequests[requestId] = pending;
        m_watchVerdictPending = true;
    }
    // Done with this case either way; the panel goes back to waiting.
    PublishWatch("sent", postpone ? "Skipped. Another case comes along soon."
                                  : "Verdict sent. Thank you for keeping CS:GO Project fair.");
    m_watchCase = 0;
    m_watchSent = false;
    m_watchFile.clear();
    m_watchPreparing = false;
    m_watchNextAsk = m_progressTicks + 60; // the next case in about 30 seconds
}

// Every 500 ms, from ProgressTick: what the Case Watch panel pressed.
void ClientGC::WatchTick()
{
    for (const std::string &text : ClientProgress::TakeWatchOut())
    {
        if (text[0] == 'v' || text[0] == 's')
        {
            const uint64_t caseId = ToU64(text.substr(1));
            if (caseId == 0 || caseId != m_watchCase)
            {
                continue;
            }
            if (text[0] == 's')
            {
                SendWatchVerdict(caseId, true, false, false, false, false);
                continue;
            }
            const size_t colon = text.find(':');
            const std::string answers = colon == std::string::npos ? std::string() : text.substr(colon + 1);
            if (answers.size() != 4 || answers.find_first_not_of("01") != std::string::npos)
            {
                continue;
            }
            SendWatchVerdict(caseId, false, answers[0] == '1', answers[1] == '1', answers[2] == '1', answers[3] == '1');
        }
        else if (text[0] == 'r')
        {
            Platform::Print("progress: Case Watch case %s is being reviewed\n", text.c_str() + 1);
        }
        else if (text[0] == 'l')
        {
            if (m_recListPending)
            {
                continue;
            }
            const uint64_t requestId = m_nextMintRequestId++;
            PendingProgress pending;
            pending.kind = "demo_list";
            m_progressRequests[requestId] = pending;
            if (MintBridge::Instance().Send(this, requestId, "demo_list", std::string()))
            {
                m_recListPending = true;
            }
            else
            {
                m_progressRequests.erase(requestId);
            }
        }
        else if (text[0] == 'p')
        {
            std::string file;
            if (!WatchUnhex(text.substr(1), file) || file.empty() || file.find_first_of("\r\n") != std::string::npos)
            {
                continue;
            }
            const uint64_t requestId = m_nextMintRequestId++;
            PendingProgress pending;
            pending.kind = "demo_play";
            m_progressRequests[requestId] = pending;
            if (!MintBridge::Instance().Send(this, requestId, "demo_play", "file=" + file + "\n"))
            {
                m_progressRequests.erase(requestId);
                ClientProgress::SetWatchNote(WatchHex(std::to_string(++m_watchNoteCount) +
                                                      "|The launcher did not answer. Is it open?"));
            }
        }
    }
}

// "D\tfile\tmap\tplayed at\tseconds\tbytes\tflags" lines from the launcher.
void ClientGC::AnswerRecordings(const MintBridge::Response &response)
{
    std::vector<std::string> slots;
    for (const std::string &line : response.lines)
    {
        if (line.rfind("D\t", 0) != 0 || static_cast<int>(slots.size()) >= ClientProgress::kRecordingSlots)
        {
            continue;
        }
        std::string fields = line.substr(2);
        for (char &c : fields)
        {
            if (c == '\t')
            {
                c = '|';
            }
        }
        slots.push_back(WatchHex(fields));
    }
    ClientProgress::SetRecordings(slots);
}

// NOT USED, left out of the build by the #if 0: it shows a case in the game's own
// Overwatch panel. The launcher's Case Watch page does that job now.
#if 0
// NOT CONNECTED: nothing in this release calls this. It is here if you need it.
void ClientGC::SendWatchAssignment(uint64_t caseId)
{
    CMsgGCCStrike15_v2_PlayerOverwatchCaseAssignment assignment;
    assignment.set_caseid(caseId);
    assignment.set_timestamp(static_cast<uint32_t>(time(nullptr)));
    if (caseId != 0)
    {
        // The file is already in place, so the game never downloads it; the
        // address is only there because the game expects one.
        assignment.set_caseurl("https://example.com/case-watch");
        assignment.set_verdict(0);
        assignment.set_throttleseconds(0);
        assignment.set_suspectid(m_watchSuspect);
        assignment.set_fractionid(0);
        // The whole match: as many rounds in this part as in the match.
        assignment.set_numrounds(static_cast<uint32_t>(m_watchRounds));
        assignment.set_fractionrounds(static_cast<uint32_t>(m_watchRounds));
        assignment.set_streakconvictions(0);
        assignment.set_reason(1);
    }
    SendMessageToGame(false, k_EMsgGCCStrike15_v2_PlayerOverwatchCaseAssignment, assignment);
    m_watchSent = caseId != 0;
}
#endif

void ClientGC::OverwatchCaseUpdate(GCMessageRead &messageRead)
{
    CMsgGCCStrike15_v2_PlayerOverwatchCaseUpdate update;
    if (!messageRead.ReadProtobuf(update) || update.caseid() == 0 || update.caseid() != m_watchCase)
    {
        return;
    }
    // The verdict screen sends each answer it has (1 guilty, 0 not); a
    // postponed case sends none of them.
    const bool postponed = !update.has_rpt_aimbot() && !update.has_rpt_wallhack() && !update.has_rpt_speedhack() &&
                           !update.has_rpt_teamharm();
    SendWatchVerdict(update.caseid(), postponed, update.rpt_aimbot() != 0, update.rpt_wallhack() != 0,
        update.rpt_speedhack() != 0, update.rpt_teamharm() != 0);
}

void ClientGC::OverwatchCaseStatus(GCMessageRead &messageRead)
{
    CMsgGCCStrike15_v2_PlayerOverwatchCaseStatus status;
    if (messageRead.ReadProtobuf(status))
    {
        Platform::Print("progress: Case Watch case %llu status %u\n",
            static_cast<unsigned long long>(status.caseid()), status.statusid());
    }
}

// ---------------------------------------------------------------------------
// Answers from the launcher
// ---------------------------------------------------------------------------

// Every answer from the launcher about progress comes in here and goes to the
// right function.
bool ClientGC::HandleProgressResponse(uint64_t requestId, const std::vector<uint8_t> &buffer)
{
    if (requestId == 0)
    {
        return false;
    }
    if (requestId == m_profileRequestId)
    {
        m_profileRequestId = 0;
        SetWaveTrigger("progress-profile");
        HandleProfileResponse(buffer);
        return true;
    }
    if (requestId == m_ratingsRequestId)
    {
        m_ratingsRequestId = 0;
        HandleRatingsResponse(buffer);
        return true;
    }
    if (requestId == m_watchRequestId)
    {
        m_watchRequestId = 0;
        SetWaveTrigger("progress-watch");
        HandleWatchResponse(buffer);
        return true;
    }
    const auto found = m_progressRequests.find(requestId);
    if (found == m_progressRequests.end())
    {
        return false;
    }
    const PendingProgress pending = found->second;
    m_progressRequests.erase(found);
    const MintBridge::Response response = MintBridge::ParseResponse(buffer);
    if (pending.kind == "report")
    {
        AnswerReport(pending, response.ok);
    }
    else if (pending.kind == "profile_of")
    {
        AnswerPlayersProfile(pending, &response);
    }
    else if (pending.kind == "verdict")
    {
        m_watchVerdictPending = false;
        if (!response.ok)
        {
            Platform::Print("progress: the verdict was not taken (%s)\n", response.error.c_str());
        }
        RequestProfile("verdict given");
    }
    else if (pending.kind == "demo_list")
    {
        m_recListPending = false;
        if (response.ok)
        {
            AnswerRecordings(response);
        }
    }
    else if (pending.kind == "demo_play")
    {
        const std::string text = response.ok ? response.Value("message") : Clean(response.error);
        ClientProgress::SetWatchNote(WatchHex(std::to_string(++m_watchNoteCount) + "|" +
                                              WatchField(text.empty() ? std::string("Opening the recording.") : text)));
    }
    else if (pending.kind == "commend" && !response.ok)
    {
        TellPlayer("Commend not saved: " + Clean(response.error));
    }
    // Looking to Play (gc_lfp.cpp)
    else if (pending.kind == "lfp_search")
    {
        AnswerPartySearch(pending, &response);
    }
    else if (pending.kind == "lfp_invite")
    {
        TellPlayer(response.ok ? "Party invite sent through the CS:GO Project launcher."
                               : "Party invite not sent: " + Clean(response.error));
    }
    // Honour duels (gc_duel.cpp)
    else if (pending.kind == "duel_out" || pending.kind == "duel_poll")
    {
        AnswerDuel(pending, response);
    }
    else if ((pending.kind == "lfp_register" || pending.kind == "lfp_unregister") && !response.ok)
    {
        TellPlayer("Looking to Play: " + Clean(response.error));
    }
    return true;
}
