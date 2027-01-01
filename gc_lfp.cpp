// ---------------------------------------------------------------------------
// LOOKING TO PLAY IN THE GAME, LINKED TO THE LAUNCHER (2 Nov 2026).
//
// CS:GO has a Looking to Play button (the antenna on the main menu's left
// bar) and a Looking to Play list in the friends panel. Valve's GC kept that
// list; until now this GC answered none of it, so the button did nothing and
// the list was always empty. Now it uses the launcher's "looking for group"
// list on the host, the same one the launcher's Players page shows, so
// players in the game and players in the launcher see each other.
//
// What the game sends (found in client.dll, PartyList / PartyBrowser):
//   Party_Register (9189)    the button switched on, with game_type: 8
//                            Competitive, 10 Wingman (13 Danger Zone is
//                            ignored). -> "lfp_register" mode=...
//   Party_Unregister (9190)  the button switched off. -> "lfp_unregister"
//   Party_Search (9191)      the friends panel's list opened or refreshed.
//                            -> "lfp_search", answered with Party_Search
//                            carrying CMsgGCCStrike15_v2_Party_SearchResults.
//
// How the game reads an answer: each entry's id is a player's account id. The
// game asks Steam for their name and picture and builds the tile from the
// entry itself: apr is Prime (always 1 here), ark goes into the tile's
// game/ark as it is (the tile's badge divides it by 10, so it is the rating
// times 10), loc is the country as two letters packed low byte first
// ("GB" = 'G' | 'B' << 8), and game_type picks Competitive or Wingman.
//
// The tile's invite button invites the player to the game's own lobby
// through Steam (ISteamMatchmaking::InviteUserToLobby). The Steam hook tells
// this file (NoteLobbyInvite); when the player invited is on the Looking to
// Play list, the launcher also sends them a launcher party invite
// ("lfp_invite"), because the launcher's party is what queues for matches.
//
// A launcher that is not there changes nothing: the button does nothing and
// the list stays empty, as before.
// ---------------------------------------------------------------------------

#include "stdafx.h"
#include "gc_lfp.h"
#include "gc_client.h"
#include "gc_const_csgo.h"
#include "mint_bridge.h"
#include "platform.h"

#include <cstdlib>
#include <mutex>
#include <sstream>
#include <unordered_set>
#include <vector>

namespace
{

constexpr uint64_t SteamIdBase = 76561197960265728ULL;
constexpr uint32_t GameTypeCompetitive = 8;
constexpr uint32_t GameTypeWingman = 10;

// Shared with the Steam hook (game thread): the players on the last list the
// game was given, and lobby invites waiting to be looked at.
std::mutex s_lock;
std::unordered_set<uint32_t> s_listed;
std::vector<uint64_t> s_invites;

std::vector<std::string> SplitTabs(const std::string &line)
{
    std::vector<std::string> parts;
    std::string part;
    for (const char ch : line)
    {
        if (ch == '\t')
        {
            parts.push_back(part);
            part.clear();
        }
        else
        {
            part.push_back(ch);
        }
    }
    parts.push_back(part);
    return parts;
}

} // namespace

void LookingToPlay::NoteLobbyInvite(uint64_t inviteeSteamId)
{
    if (inviteeSteamId <= SteamIdBase)
    {
        return;
    }
    std::lock_guard<std::mutex> lock(s_lock);
    if (s_listed.count(static_cast<uint32_t>(inviteeSteamId - SteamIdBase)) != 0 && s_invites.size() < 16)
    {
        s_invites.push_back(inviteeSteamId);
    }
}

// gc_lfp.cpp. Uses PendingProgress and HandleProgressResponse above.
void ClientGC::PartyRegister(GCMessageRead &messageRead)
{
    CMsgGCCStrike15_v2_Party_Register message;
    if (!messageRead.ReadProtobuf(message))
    {
        return;
    }
    const uint32_t gameType = message.game_type() & 0xf;
    if (gameType != GameTypeCompetitive && gameType != GameTypeWingman)
    {
        Platform::Print("looking to play: game type %u is not one the launcher lists\n", message.game_type());
        return;
    }
    const std::string mode = gameType == GameTypeWingman ? "wingman" : "competitive";
    PendingProgress pending;
    pending.kind = "lfp_register";
    const uint64_t requestId = m_nextMintRequestId++;
    if (MintBridge::Instance().Send(this, requestId, "lfp_register", "mode=" + mode + "\n"))
    {
        m_progressRequests[requestId] = pending;
    }
    else
    {
        TellPlayer("Looking to Play needs the CS:GO Project launcher open.");
    }
}

void ClientGC::PartyUnregister(GCMessageRead &)
{
    PendingProgress pending;
    pending.kind = "lfp_unregister";
    const uint64_t requestId = m_nextMintRequestId++;
    if (MintBridge::Instance().Send(this, requestId, "lfp_unregister", std::string()))
    {
        m_progressRequests[requestId] = pending;
    }
}

void ClientGC::PartySearch(GCMessageRead &messageRead)
{
    PendingProgress pending;
    pending.kind = "lfp_search";
    pending.jobId = messageRead.JobId();
    const uint64_t requestId = m_nextMintRequestId++;
    if (MintBridge::Instance().Send(this, requestId, "lfp_search", std::string()))
    {
        m_progressRequests[requestId] = pending;
    }
    else
    {
        AnswerPartySearch(pending, nullptr);
    }
}

// Always answers, even with nothing: the friends panel waits for an answer
// before it stops showing that it is looking.
void ClientGC::AnswerPartySearch(const PendingProgress &pending, const MintBridge::Response *response)
{
    CMsgGCCStrike15_v2_Party_SearchResults results;
    std::unordered_set<uint32_t> listed;
    if (response && response->ok)
    {
        for (const std::string &line : response->lines)
        {
            if (line.size() < 3 || line[0] != 'L' || line[1] != '\t')
            {
                continue;
            }
            // L, Steam id, mode, rating, country
            const std::vector<std::string> parts = SplitTabs(line);
            if (parts.size() < 5)
            {
                continue;
            }
            const uint64_t steamId = std::strtoull(parts[1].c_str(), nullptr, 10);
            if (steamId <= SteamIdBase)
            {
                continue;
            }
            const uint32_t accountId = static_cast<uint32_t>(steamId - SteamIdBase);
            if (accountId == AccountId() || listed.count(accountId) != 0 || results.entries_size() >= 30)
            {
                continue;
            }
            const int rating = std::atoi(parts[3].c_str());
            uint32_t loc = 0;
            if (parts[4].size() == 2)
            {
                loc = static_cast<uint8_t>(parts[4][0]) | (static_cast<uint32_t>(static_cast<uint8_t>(parts[4][1])) << 8);
            }
            CMsgGCCStrike15_v2_Party_SearchResults_Entry *entry = results.add_entries();
            entry->set_id(accountId);
            entry->set_accountid(accountId);
            entry->set_game_type(parts[2] == "wingman" ? GameTypeWingman : GameTypeCompetitive);
            entry->set_apr(1);
            entry->set_ark(rating > 0 ? static_cast<uint32_t>(rating) * 10 : 0);
            entry->set_loc(loc);
            entry->set_grp(0);
            listed.insert(accountId);
        }
    }
    {
        std::lock_guard<std::mutex> lock(s_lock);
        s_listed = listed;
    }
    Platform::Print("looking to play: %d players on the list\n", results.entries_size());
    SendMessageToGame(false, k_EMsgGCCStrike15_v2_Party_Search, results, pending.jobId);
}

// Every half second with the rest of ProgressTick: invites the game sent
// through Steam to players on the list become launcher party invites.
void ClientGC::LookingToPlayTick()
{
    std::vector<uint64_t> invites;
    {
        std::lock_guard<std::mutex> lock(s_lock);
        invites.swap(s_invites);
    }
    for (const uint64_t steamId : invites)
    {
        PendingProgress pending;
        pending.kind = "lfp_invite";
        const uint64_t requestId = m_nextMintRequestId++;
        if (MintBridge::Instance().Send(this, requestId, "lfp_invite", "target=" + std::to_string(steamId) + "\n"))
        {
            m_progressRequests[requestId] = pending;
        }
    }
}
