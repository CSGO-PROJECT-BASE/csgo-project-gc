// ---------------------------------------------------------------------------
// Honour duels from the game (2 Nov 2026).
//
// The scoreboard's player menu has "Challenge to an honour duel", and, when
// that player has challenged you, "Accept the honour duel"
// (GC/tools/pbin_duel.py). The button writes into the cs_duel_out cvar; the
// game thread reads it (client_progress.cpp, UpdateDuel) and hands it here,
// and this sends it to the launcher, which asks the host
// (launcher/src/web_view_host.cpp, "duel_out"):
//   "c<Steam id>"  challenge that player (AK-47, a random duel map)
//   "a<duel id>"   accept their challenge
//
// Every few seconds this also asks the launcher what is waiting ("duel_poll").
// Its answer is
//   in=<steam id>|<duel id>|<name>   a challenge for this player, or empty
//   tell=<text>                      something to say in the game's chat once
// "in" goes into cs_duel_in (as "x" + hex, so the engine never reads it as a
// number), which is how the scoreboard knows to offer Accept.
//
// The duel itself is played on a duel server the launcher joins.
// ---------------------------------------------------------------------------

#include "stdafx.h"
#include "gc_client.h"
#include "client_progress.h"
#include "mint_bridge.h"
#include "platform.h"

#include <chrono>

namespace
{

constexpr auto DuelPollEvery = std::chrono::seconds{ 4 };

std::string Hex(const std::string &text)
{
    static const char digits[] = "0123456789abcdef";
    std::string out = "x";
    for (unsigned char c : text)
    {
        out.push_back(digits[c >> 4]);
        out.push_back(digits[c & 15]);
    }
    return out;
}

bool PlainDuelText(const std::string &text)
{
    if (text.size() < 2 || text.size() > 64)
    {
        return false;
    }
    for (char c : text)
    {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '_'))
        {
            return false;
        }
    }
    return true;
}

} // namespace

// Every 500 ms, from ProgressTick.
void ClientGC::DuelTick()
{
    for (const std::string &text : ClientProgress::TakeDuelOut())
    {
        if (!PlainDuelText(text))
        {
            continue;
        }
        PendingProgress pending;
        pending.kind = "duel_out";
        pending.requestNumber = text[0] == 'a' ? 1 : 0;
        const uint64_t requestId = m_nextMintRequestId++;
        m_progressRequests[requestId] = pending;
        if (!MintBridge::Instance().Send(this, requestId, "duel_out", "text=" + text + "\n"))
        {
            m_progressRequests.erase(requestId);
            TellPlayer("Honour duel: the launcher did not answer. Is it open?");
        }
    }

    const auto now = std::chrono::steady_clock::now();
    if (m_duelPollPending || now < m_duelPollAt)
    {
        return;
    }
    m_duelPollAt = now + DuelPollEvery;
    PendingProgress pending;
    pending.kind = "duel_poll";
    const uint64_t requestId = m_nextMintRequestId++;
    m_progressRequests[requestId] = pending;
    if (MintBridge::Instance().Send(this, requestId, "duel_poll", std::string()))
    {
        m_duelPollPending = true;
    }
    else
    {
        m_progressRequests.erase(requestId);
    }
}

// Passes the host's answer about an honour duel on to the player.
void ClientGC::AnswerDuel(const PendingProgress &pending, const MintBridge::Response &response)
{
    if (pending.kind == "duel_out")
    {
        if (!response.ok)
        {
            TellPlayer("Honour duel: " + response.error);
        }
        else
        {
            TellPlayer(pending.requestNumber == 1
                           ? "Honour duel accepted. The launcher gets the duel server ready: join it from the launcher."
                           : "Honour duel challenge sent. They have two minutes to accept.");
        }
        m_duelPollAt = {};  // ask again straight away
        return;
    }
    // duel_poll
    m_duelPollPending = false;
    if (!response.ok)
    {
        return;
    }
    std::string in;
    for (const std::string &line : response.lines)
    {
        if (line.rfind("in=", 0) == 0)
        {
            in = line.substr(3);
        }
        else if (line.rfind("tell=", 0) == 0 && line.size() > 5)
        {
            TellPlayer(line.substr(5));
        }
    }
    ClientProgress::SetDuelIn(in.empty() ? std::string() : Hex(in));
}
