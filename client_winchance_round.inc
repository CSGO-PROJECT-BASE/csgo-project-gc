// Part of client_winchance.cpp: pulled into that file by #include, in the order written there.
// Not built on its own and not in CMakeLists.txt.
//
// WIN CHANCE: THE ROUND AND THE MESSAGE (no Windows in this part).
// WinChance::Round: follows one round (spawns, buys, damage, deaths, the bomb), works out the
// T side's chance at each step (EquipmentEdge, TerroristOdds) and writes the message the
// game's round-end graph reads. WinChance::LiveRound: whether a round is being played, for
// ClientWinChance::RoundLive. tools/run_win_chance_tests.sh tests this part.

namespace
{

constexpr int TeamT = 2;
constexpr int TeamCT = 3;

// round_end "reason" values the graph has an icon for
constexpr int kEndTargetBombed = 1;
constexpr int kEndBombDefused = 7;
constexpr int kEndTargetSaved = 12; // the clock ran down

// The victim of a closing point for a round not seen: nobody known by name.
constexpr int kUnknownVictim = -1;

// --- protobuf, written by hand -------------------------------------------------
//
// The message is small and fixed, and the game reads it with its own (much
// older) protobuf, so it is written here byte by byte rather than through the
// GC's protobuf library. The field numbers are the game's own, read out of
// the message description inside client.dll (4 Oct 2026):
//
//   CCSUsrMsg_RoundImpactScoreData
//     1 init_conditions      { 1 ct_equip_value, 2 t_equip_value, 3 terrorist_odds }
//     2 all_ris_event_data   (repeated) {
//         1 timestamp (float)   2 terrorist_odds   3 ct_alive   4 t_alive
//         5 victim_data     { 1 team_number, 2 entindex, 3 xuid, 4 color, 5 is_bot, 6 is_dead }
//         6 objective_data  { 1 type }
//         7 all_damage_data (repeated) { 1 target_entindex, 2 target_xuid,
//             3 health_removed, 4 num_hits, 5 return_health_removed, 6 num_return_hits } }

void PutVarint(std::string &out, uint64_t value)
{
    while (value >= 0x80)
    {
        out.push_back(static_cast<char>((value & 0x7f) | 0x80));
        value >>= 7;
    }
    out.push_back(static_cast<char>(value));
}

void PutInt(std::string &out, int field, int64_t value)
{
    PutVarint(out, static_cast<uint64_t>(field) << 3); // wire type 0
    PutVarint(out, static_cast<uint64_t>(value));      // a negative int32 is sent as 64 bits
}

void PutFloat(std::string &out, int field, float value)
{
    PutVarint(out, (static_cast<uint64_t>(field) << 3) | 5);
    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));
    for (int i = 0; i < 4; i++)
    {
        out.push_back(static_cast<char>((bits >> (8 * i)) & 0xff));
    }
}

void PutMessage(std::string &out, int field, const std::string &body)
{
    PutVarint(out, (static_cast<uint64_t>(field) << 3) | 2);
    PutVarint(out, body.size());
    out += body;
}

} // namespace

// What each side had when the round went live, as a push on the T side's chance.
// It works on the average per player, so a side that is a player short is not
// counted as poorer for it.
double EquipmentEdge(int tValue, int tPlayers, int ctValue, int ctPlayers)
{
    if (tPlayers <= 0 || ctPlayers <= 0 || (tValue <= 0 && ctValue <= 0))
    {
        return 0.0;
    }

    double difference =
        (static_cast<double>(tValue) / tPlayers - static_cast<double>(ctValue) / ctPlayers) / 2500.0;
    difference = difference > 1.5 ? 1.5 : difference < -1.5 ? -1.5 : difference;
    return 0.6 * difference;
}

// The T side's chance of taking the round, 0 to 100.
int TerroristOdds(int tAlive, int ctAlive, bool planted, double edge)
{
    if (ctAlive <= 0)
    {
        return 100;
    }
    if (tAlive <= 0)
    {
        return planted ? 25 : 0; // the bomb still has to be defused
    }

    double x = 0.85 * (tAlive - ctAlive) - 0.08 + edge;
    if (planted)
    {
        x += 1.3;
    }
    const int odds = static_cast<int>(std::lround(100.0 / (1.0 + std::exp(-x))));
    // 0 and 100 mean "lost" and "won" on the graph, so a round still being
    // played never shows either.
    return odds < 1 ? 1 : odds > 99 ? 99 : odds;
}

void Round::Reset()
{
    m_players.clear();
    m_hurts.clear();
    m_steps.clear();
    m_live = false;
    m_ended = false;
    m_planted = false;
    m_startT = 0;
    m_startCT = 0;
    m_liveAt = 0;
}

Round::Player *Round::Find(int userId)
{
    for (Player &player : m_players)
    {
        if (player.userId == userId)
        {
            return &player;
        }
    }
    return nullptr;
}

const Round::Player *Round::Find(int userId) const
{
    for (const Player &player : m_players)
    {
        if (player.userId == userId)
        {
            return &player;
        }
    }
    return nullptr;
}

// looks came quicker than they should; the oldest one goes in.
void Round::Count(int &tAlive, int &ctAlive) const
{
    tAlive = 0;
    ctAlive = 0;
    for (const Player &player : m_players)
    {
        if (player.alive)
        {
            (player.team == TeamT ? tAlive : ctAlive)++;
        }
    }
}

// A player spawned: notes their team and who they are.
void Round::PlayerSpawned(int userId, int team, const Identity &identity)
{
    if (userId <= 0 || (team != TeamT && team != TeamCT) || m_ended)
    {
        return;
    }

    Player *player = Find(userId);
    if (!player)
    {
        if (m_players.size() >= 64)
        {
            return;
        }
        m_players.emplace_back();
        player = &m_players.back();
        player->userId = userId;
    }
    player->team = team;
    player->alive = true;
    player->identity = identity;
    if (m_live)
    {
        return; // somebody spawning into a live round was not part of its start
    }
    player->startedLive = false;
    player->equipment = 0;
}

void Round::Equipment(int userId, int value)
{
    if (Player *player = Find(userId))
    {
        // Anything outside what a player can carry is not a real figure
        // (the game's running totals were reset, say) and is left out.
        player->equipment = (value > 0 && value <= 20000) ? value : 0;
    }
}

// The entity numbers of everybody who has spawned this round.
std::vector<int> Round::Entities() const
{
    std::vector<int> entities;
    for (const Player &player : m_players)
    {
        if (player.identity.entityIndex > 0)
        {
            entities.push_back(player.identity.entityIndex);
        }
    }
    return entities;
}

int Round::UserIdOfEntity(int entityIndex) const
{
    for (const Player &player : m_players)
    {
        if (player.identity.entityIndex == entityIndex)
        {
            return player.userId;
        }
    }
    return 0;
}

// What the two sides' buys are worth to the T side, from the players who
// were alive when the round went live.
double Round::Edge(int &tValue, int &ctValue) const
{
    tValue = 0;
    ctValue = 0;
    int tPlayers = 0, ctPlayers = 0;
    for (const Player &player : m_players)
    {
        if (!player.startedLive)
        {
            continue;
        }
        if (player.team == TeamT)
        {
            tValue += player.equipment;
            tPlayers++;
        }
        else
        {
            ctValue += player.equipment;
            ctPlayers++;
        }
    }
    return EquipmentEdge(tValue, tPlayers, ctValue, ctPlayers);
}

int Round::Odds(const Step &step, double edge) const
{
    return step.decided >= 0 ? step.decided : TerroristOdds(step.tAlive, step.ctAlive, step.planted, edge);
}

void Round::PlayerLeft(int userId)
{
    // Somebody who leaves in the middle of a live round is one fewer alive,
    // but it is not a kill and gets no point on the graph.
    if (Player *player = Find(userId))
    {
        player->alive = false;
    }
}

// The buy time is over and the round is live. `seconds` is any clock.
void Round::WentLive(double seconds)
{
    if (m_ended)
    {
        return;
    }
    m_live = true;
    m_liveAt = seconds;
    m_hurts.clear();
    m_steps.clear();
    m_planted = false;

    Count(m_startT, m_startCT);
    for (Player &player : m_players)
    {
        player.startedLive = player.alive;
    }
}

// The chance at each step is worked out when the message is written, not
// here, because the buys are only known a moment after the round starts.
void Round::AddStep(double seconds, int decided, int victim, int objective)
{
    if (m_steps.size() >= 80)
    {
        return;
    }

    Step step;
    step.time = static_cast<float>(seconds - m_liveAt);
    step.decided = decided;
    step.planted = m_planted;
    Count(step.tAlive, step.ctAlive);
    step.victim = victim;
    step.objective = objective;
    m_steps.push_back(step);
}

// A player was hit: adds the damage to both players.
void Round::PlayerHurt(int attackerUserId, int victimUserId, int damage)
{
    if (!m_live || damage <= 0 || attackerUserId <= 0 || attackerUserId == victimUserId)
    {
        return;
    }

    for (Hurt &hurt : m_hurts)
    {
        if (hurt.attacker == attackerUserId && hurt.victim == victimUserId)
        {
            hurt.damage += damage;
            hurt.hits++;
            return;
        }
    }

    if (m_hurts.size() < 512)
    {
        m_hurts.push_back({ attackerUserId, victimUserId, damage, 1 });
    }
}

void Round::PlayerDied(int victimUserId, double seconds)
{
    if (!m_live)
    {
        return;
    }

    Player *victim = Find(victimUserId);
    if (!victim || !victim->alive)
    {
        return;
    }
    victim->alive = false;

    AddStep(seconds, -1, victimUserId, -1);
}

void Round::BombPlanted(double seconds)
{
    if (!m_live || m_planted)
    {
        return;
    }
    m_planted = true;
    AddStep(seconds, -1, 0, 0);
}

void Round::BombExploded(double seconds)
{
    if (m_live)
    {
        AddStep(seconds, 100, 0, 1);
    }
}

void Round::BombDefused(double seconds)
{
    if (m_live)
    {
        AddStep(seconds, 0, 0, 2);
    }
}

// winner: 2 terrorists, 3 counter-terrorists, anything else a draw. reason:
// round_end's "reason" (1 bomb exploded, 7 defused, 12 the clock ran down).
// warmup: the round was a warm-up one (nothing to show).
void Round::Ended(int winner, int reason, double seconds, bool warmup)
{
    const bool timeRanOut = reason == kEndTargetSaved;
    const bool hasWinner = winner == TeamT || winner == TeamCT;
    const int decided = winner == TeamT ? 100 : 0;

    if (!m_live)
    {
        // This round's start was never heard: a jump in a recording skipped
        // it (or the reset before it, so m_ended is still up from the round
        // before), or the game was joined in the middle of the round. Until
        // 21 Dec 2026 nothing was sent then (or the round before was sent
        // again), and the panel showed "RIS_TEAM WIN!" over an empty box.
        // Now: a graph of one point, the winner's, with the icon the round's
        // end gives (the bomb, the defuse kit, the clock), or else the last
        // of the losing side falling. A warm-up round, or a draw, still has
        // nothing to show.
        m_hurts.clear();
        m_steps.clear();
        m_planted = false;
        if (warmup || !hasWinner)
        {
            return;
        }
        m_ended = true;
        m_startT = 0;
        m_startCT = 0;
        m_liveAt = seconds;
        const int objective = reason == kEndTargetBombed ? 1 : reason == kEndBombDefused ? 2 : timeRanOut ? 3 : -1;
        AddStep(seconds, decided, objective >= 0 ? 0 : kUnknownVictim, objective);
        if (objective < 0)
        {
            m_steps.back().victimTeam = winner == TeamT ? TeamCT : TeamT;
            (winner == TeamT ? m_steps.back().ctAlive : m_steps.back().tAlive) = 0;
        }
        return;
    }
    m_live = false;
    m_ended = true;

    if (!hasWinner)
    {
        return; // a draw: the line simply stops where it was
    }

    // The graph's last point says who won: 100 for the terrorists, 0 for the
    // counter-terrorists. A round the clock decided gets a point of its own.
    if (m_steps.empty() || (timeRanOut && Odds(m_steps.back(), 0.0) != decided))
    {
        AddStep(seconds, decided, 0, 3);
    }
    // Whatever happened above (AddStep takes no more past 80 steps), the last
    // point is the winner's (21 Dec 2026).
    m_steps.back().decided = decided;
}

// Writes one step of the win chance as a line for the menu page.
void Round::WriteVictimStep(std::string &out, const Step &step, const Player &victim, bool dead) const
{
    int tValue, ctValue;
    const double edge = Edge(tValue, ctValue);

    std::string event;
    PutFloat(event, 1, step.time);
    PutInt(event, 2, Odds(step, edge));
    PutInt(event, 3, step.ctAlive);
    PutInt(event, 4, step.tAlive);

    std::string who;
    PutInt(who, 1, victim.team);
    PutInt(who, 2, victim.identity.entityIndex);
    PutInt(who, 3, static_cast<int64_t>(victim.identity.xuid));
    PutInt(who, 4, -1); // team colour: not known here, the panel draws it grey
    PutInt(who, 5, victim.identity.bot ? 1 : 0);
    PutInt(who, 6, dead ? 1 : 0);
    PutMessage(event, 5, who);

    // For everybody who traded damage with this player: what they did to
    // them, and what they took back. The panel picks out the line for the
    // player looking at it ("64 in 6").
    for (const Player &other : m_players)
    {
        if (other.userId == victim.userId)
        {
            continue;
        }

        int given = 0, givenHits = 0, taken = 0, takenHits = 0;
        for (const Hurt &hurt : m_hurts)
        {
            if (hurt.attacker == other.userId && hurt.victim == victim.userId)
            {
                given = hurt.damage;
                givenHits = hurt.hits;
            }
            else if (hurt.attacker == victim.userId && hurt.victim == other.userId)
            {
                taken = hurt.damage;
                takenHits = hurt.hits;
            }
        }
        if (given == 0 && taken == 0)
        {
            continue;
        }

        std::string damage;
        PutInt(damage, 1, other.identity.entityIndex);
        PutInt(damage, 2, static_cast<int64_t>(other.identity.xuid));
        PutInt(damage, 3, given > 100 ? 100 : given);
        PutInt(damage, 4, givenHits);
        PutInt(damage, 5, taken > 100 ? 100 : taken);
        PutInt(damage, 6, takenHits);
        PutMessage(event, 7, damage);
    }

    PutMessage(out, 2, event);
}

// CCSUsrMsg_RoundImpactScoreData, as the bytes the game reads.
std::string Round::Message() const
{
    std::string out;

    int tValue, ctValue;
    const double edge = Edge(tValue, ctValue);

    std::string start;
    PutInt(start, 1, ctValue);
    PutInt(start, 2, tValue);
    PutInt(start, 3, (m_startT > 0 && m_startCT > 0) ? TerroristOdds(m_startT, m_startCT, false, edge) : 50);
    PutMessage(out, 1, start);

    for (const Step &step : m_steps)
    {
        if (step.objective >= 0)
        {
            std::string event;
            PutFloat(event, 1, step.time);
            PutInt(event, 2, Odds(step, edge));
            PutInt(event, 3, step.ctAlive);
            PutInt(event, 4, step.tAlive);
            std::string objective;
            PutInt(objective, 1, step.objective);
            PutMessage(event, 6, objective);
            PutMessage(out, 2, event);
        }
        else if (const Player *victim = Find(step.victim))
        {
            WriteVictimStep(out, step, *victim, true);
        }
        else
        {
            // Nobody known by name (21 Dec 2026): never left out, or the
            // panel loses the winner when this is the last point. Shown as a
            // bot of that side with no picture and no damage.
            Player unknown;
            unknown.userId = kUnknownVictim;
            unknown.team = step.victimTeam;
            unknown.identity.bot = true;
            WriteVictimStep(out, step, unknown, true);
        }
    }

    // Then everybody still standing, so the panel can show the damage the
    // player traded with the ones who got away.
    if (!m_steps.empty())
    {
        Step last = m_steps.back();
        for (const Player &player : m_players)
        {
            if (player.alive)
            {
                WriteVictimStep(out, last, player, false);
            }
        }
    }

    return out;
}

// A "round" longer than this is a mode with no rounds (deathmatch is 10 minutes, the duel server
// 60): it never has a quiet moment to wait for, so it never counts as live. Ours are under 2.
// It is also what a round is taken to last when its time is not known (the game's own default).
constexpr int kLongestRoundSeconds = 300;

// How far past its own time a round can still be going: the bomb planted in the last second
// (40 seconds), or a hostage reached (a minute more). Past that it is a round that never ends.
constexpr int kRoundOvertimeSeconds = 90;

// roundSeconds: round_start's "timelimit", 0 for every other event.
void LiveRound::Heard(const char *event, int roundSeconds, double seconds)
{
    if (!strcmp(event, "round_start"))
    {
        m_roundSeconds = roundSeconds;
        m_noRounds = roundSeconds > kLongestRoundSeconds; // (warmup's 999 too: not live anyway)
    }
    else if (!strcmp(event, "round_freeze_end"))
    {
        if (!m_live)
        {
            m_liveAt = seconds;
            m_liveUntil = seconds + (m_roundSeconds > 0 ? m_roundSeconds : kLongestRoundSeconds) + kRoundOvertimeSeconds;
        }
        m_live = !m_over; // after the match's last round there is one with no round behind it
    }
    else if (!strcmp(event, "round_end"))
    {
        m_live = false;
        m_over = true;
    }
    else if (!strcmp(event, "round_prestart") || !strcmp(event, "cs_pre_restart"))
    {
        m_live = false;
        m_over = false;
    }
    else if (!strcmp(event, "round_announce_warmup"))
    {
        m_warmup = true;
    }
    else if (!strcmp(event, "round_announce_match_start"))
    {
        m_warmup = false; // and not m_live: the first round has just gone live
    }
    else if (!strcmp(event, "begin_new_match"))
    {
        m_warmup = false;
        m_live = false; // a match is being set up; its freeze time comes after
    }
    else if (!strcmp(event, "server_spawn") || !strcmp(event, "game_newmap"))
    {
        Reset();
    }
}
