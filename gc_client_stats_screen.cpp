// The in-game CS:GO Project Stats screen (game_stats.h).
// Part of the class in gc_client.h; split out of gc_client.cpp on 19 Dec 2026.

#include "stdafx.h"
#include "gc_client.h"
#include "game_stats.h"
#include "graffiti.h"
#include "keyvalue.h"
#include "mint_bridge.h"
#include "networking_shared.h"
#include "random.h"
#include "client_stickers.h"
#include "client_item_prewarm.h"
#include "client_progress.h" // the after-match coach for the stats screen (2 Nov 2026)
#include "cs2_items.h"
#include "item_looks.h"
#include "charm_placement.h" // the main menu's charm (PushMenuCharms, 7 Dec 2026)

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem> // 7 Oct 2026: the price sheet's "has it changed" check

// ---------------------------------------------------------------------------
// The in-game CS:GO Project Stats screen (4 Oct 2026). See game_stats.h.
//
// The game asks twice over when the screen opens: once with no range (the
// community's spread) and once with a range (the player's matches from a
// time until now). Both wait here while the launcher is asked; one answer
// from the launcher serves everything waiting. An answer is reused for a
// minute, so flicking between the screen's filters does not ask the host
// again.
//
// The game is ALWAYS answered, even when the launcher or the host is not:
// it then gets no matches and a plain built-in spread. An unanswered ask
// makes the game ask again every few seconds and finally put up a
// "connection error" box.
// ---------------------------------------------------------------------------
void ClientGC::ClientDeepStats(GCMessageRead &messageRead)
{
    CMsgGCCStrike15_ClientDeepStats request;
    if (!messageRead.ReadProtobuf(request))
    {
        Platform::Print("Parsing CMsgGCCStrike15_ClientDeepStats failed, ignoring\n");
        return;
    }

    GameStatsAsk ask;
    ask.spread = !request.has_range();
    ask.begin = request.range().begin();
    ask.end = request.range().end();
    if (m_gameStatsWaiting.size() < 16)
    {
        m_gameStatsWaiting.push_back(ask);
    }

    if (ask.spread)
    {
        Platform::Print("Stats screen: the game asked for the community's spread\n");
    }
    else
    {
        Platform::Print("Stats screen: the game asked for matches from %u to %u\n", ask.begin, ask.end);
    }

    const bool fresh = m_gameStatsLoaded
        && std::chrono::steady_clock::now() - m_gameStatsLoadedAt < std::chrono::seconds(60);
    if (fresh)
    {
        AnswerGameStats();
        return;
    }

    RequestGameStats();
}

// Asks the launcher, unless an ask is already on its way.
void ClientGC::RequestGameStats()
{
    if (m_gameStatsRequestId != 0)
    {
        return; // already asked; that answer serves everything waiting
    }

    const uint64_t requestId = m_nextMintRequestId++;
    m_gameStatsRequestId = requestId;
    if (!MintBridge::Instance().Send(this, requestId, "game_stats", std::string()))
    {
        // No launcher. Answer with what there is (nothing, the first time).
        m_gameStatsRequestId = 0;
        Platform::Print("Stats screen: the launcher is not there to ask\n");
        m_gameStatsLoaded = true;
        m_gameStatsLoadedAt = std::chrono::steady_clock::now();
        AnswerGameStats();
    }
}

// Takes the host's answer for the stats screen and turns it into the game's own
// messages.
void ClientGC::HandleGameStatsResponse(const std::vector<uint8_t> &buffer)
{
    MintBridge::Response response = MintBridge::ParseResponse(buffer);
    if (response.ok)
    {
        m_gameStatsLines = std::move(response.lines);
        Platform::Print("Stats screen: the launcher sent %u lines\n",
            static_cast<unsigned>(m_gameStatsLines.size()));
        // The after-match coach (2 Nov 2026): "Q\t<slot>\t<hex>" lines, for
        // the coach strip at the top of the stats screen.
        std::vector<std::string> coach;
        for (const std::string &line : m_gameStatsLines)
        {
            if (line.size() < 4 || line[0] != 'Q' || line[1] != '\t')
            {
                continue;
            }
            const size_t tab = line.find('\t', 2);
            if (tab == std::string::npos)
            {
                continue;
            }
            const int slot = atoi(line.substr(2, tab - 2).c_str());
            if (slot < 0 || slot >= 13)
            {
                continue;
            }
            if (coach.size() <= static_cast<size_t>(slot))
            {
                coach.resize(slot + 1);
            }
            coach[slot] = line.substr(tab + 1);
        }
        if (!coach.empty())
        {
            ClientProgress::SetCoach(coach);
        }
    }
    else
    {
        // Keep whatever an earlier answer held.
        Platform::Print("Stats screen: the launcher could not get the stats (%s)\n", response.error.c_str());
    }
    m_gameStatsLoaded = true;
    m_gameStatsLoadedAt = std::chrono::steady_clock::now();

    AnswerGameStats();
    PushNewGameStats();
}

// Answers everything the game is waiting on from the lines held.
void ClientGC::AnswerGameStats()
{
    const uint32_t now = static_cast<uint32_t>(time(nullptr));

    for (const GameStatsAsk &ask : m_gameStatsWaiting)
    {
        CMsgGCCStrike15_ClientDeepStats message;
        if (ask.spread)
        {
            // No account and no range: that is how the game tells this
            // answer from a range of matches.
            GameStats::BuildSpread(m_gameStatsLines, message);
            SendMessageToGame(false, k_EMsgGCCStrike15_ClientDeepStats, message);
            continue;
        }

        message.set_account_id(AccountId());
        message.mutable_range()->set_begin(ask.begin);
        message.mutable_range()->set_end(ask.end != 0 ? ask.end : now);
        // Never "frozen". A frozen range tells the game the newest stretch is
        // closed, and it then asks for a newer one every time it looks.
        message.mutable_range()->set_frozen(false);

        std::vector<uint64_t> added;
        const int count = GameStats::BuildMatches(m_gameStatsLines, AccountId(), ask.begin, ask.end,
            nullptr, &added, message);
        m_gameStatsSent.insert(added.begin(), added.end());

        if (!m_gameStatsRangeAnswered || ask.begin < m_gameStatsBegin)
        {
            m_gameStatsBegin = ask.begin;
        }
        if (ask.end == 0)
        {
            m_gameStatsEnd = now;
        }
        m_gameStatsRangeAnswered = true;

        Platform::Print("Stats screen: sent the game %d match(es)\n", count);
        SendMessageToGame(false, k_EMsgGCCStrike15_ClientDeepStats, message);
    }

    m_gameStatsWaiting.clear();
}

// Sends the game any match it has not been sent yet (a match analysed since it
// last asked), the way the real GC told it about a new match.
void ClientGC::PushNewGameStats()
{
    if (!m_gameStatsRangeAnswered)
    {
        return; // the game has not asked for matches yet; it will
    }

    const uint32_t now = static_cast<uint32_t>(time(nullptr));

    CMsgGCCStrike15_ClientDeepStats message;
    std::vector<uint64_t> added;
    const int count = GameStats::BuildMatches(m_gameStatsLines, AccountId(), m_gameStatsBegin, 0,
        &m_gameStatsSent, &added, message);
    if (count == 0)
    {
        return;
    }
    m_gameStatsSent.insert(added.begin(), added.end());

    // A new stretch that starts where the last one sent ended, so the game
    // sees no gap between them to ask about.
    message.set_account_id(AccountId());
    message.mutable_range()->set_begin(m_gameStatsEnd != 0 ? m_gameStatsEnd : m_gameStatsBegin);
    message.mutable_range()->set_end(now);
    message.mutable_range()->set_frozen(false);
    m_gameStatsEnd = now;

    Platform::Print("Stats screen: sent the game %d new match(es)\n", count);
    SendMessageToGame(false, k_EMsgGCCStrike15_ClientDeepStats, message);
}
