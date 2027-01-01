#pragma once

// "Your Team's Win Chance": the graph on the round-end panel that shows how
// each kill, the bomb going down and the bomb being defused moved the round.
//
// The panel and its graph are still in the game (hudwinpanel.js draws them
// from the message CCSUsrMsg_RoundImpactScoreData). What is missing is the
// sender: on Valve's own servers the game server worked the numbers out and
// sent the message, and in this build that server code is an empty shell.
//
// So the client half of the GC does it, in each player's own game: it hears
// the round's events (the same ones every player's game is sent), works the
// chance out after each one, and at the end of the round hands the game the
// message exactly as if the server had sent it. The chance takes in what
// each side bought, which the game tells every player for both teams. Nothing is sent or decided
// by the player, and every player's game works out the same numbers from the
// same events. The game servers are not touched.
namespace ClientWinChance
{
// Called every frame from the client's SteamAPI_RunCallbacks hook. Installs
// itself once client.dll is loaded. Compiles to an empty function on every
// build except the 32-bit Windows game.
void Update();

// True from the moment a round goes live (the end of freeze time) until it
// ends, outside warmup: when a hitch is felt most. Work that can wait (the
// sticker models made ahead of time) waits for it to be false. Heard from the
// same game events as the graph; false whenever they are not being heard, and
// in a mode with no rounds (WinChance::LiveRound says which events and when).
// The game's thread only. (24 Oct 2026)
bool RoundLive();

// Whether RoundLive can ever say true in this game: 1 the round's events are
// heard, 0 not known yet (client.dll not loaded), -1 they never will be (the
// set-up found something it did not expect). For the FPS measuring, which
// counts a match only while a round is live. (23 Dec 2026)
int HearsRounds();

// A new map (or server) is about to load, or the game is disconnecting:
// called from the game's CHLClient::LevelShutdown (and, should it arrive, the
// client-side "server_spawn" event) -- the moment the sticker models' engine
// references must be let go, or the end of the load leaves them unloaded for
// good (client_stickers.cpp, ReleaseGeneratedRefs). One callback; the game's
// thread. (24 Oct 2026)
void SetLevelChangeCallback(void (*callback)());

// Whether the engine says a map is fully loaded and we are in it
// (IVEngineClient::IsInGame). True when that cannot be asked.
bool InGame();

// Whether the game is playing a recording right now (IVEngineClient::
// IsPlayingDemo), asked of the engine there and then. False when that cannot
// be asked. The game's thread only. (19 Dec 2026, for charms: nothing is held
// back for a quiet moment in a recording, so a clip looks the same each time.)
bool PlayingDemo();

// Which side a player is on, by Steam id: 2 = T, 3 = CT, 0 = not known (not
// spawned or moved to a team on this map yet, a spectator, or the events are
// not being heard). From the same player_spawn and player_team events. The
// game's thread only. (5 Dec 2026, for the skins made ahead per side.)
int TeamOf(uint64_t xuid);
} // namespace ClientWinChance

// The part with no Windows in it: follows one round and writes the message.
// Kept apart so it can be tested on its own (tools/run_win_chance_tests.sh).
namespace WinChance
{

// The T side's chance of taking the round, 0 to 100. The same simple model
// the match analysis uses for "round swing": players alive on each side,
// whether the bomb is down, and what the two sides bought (`edge`, from
// EquipmentEdge).
int TerroristOdds(int tAlive, int ctAlive, bool planted, double edge = 0.0);

// What each side had when the round went live, as a push on the T side's
// chance. It works on the average per player, so a side that is a player
// short is not counted as poorer for it. A full buy against a pistol-only
// side is worth about as much as being one player up. The match analysis
// reader has the same sums (equipmentEdge in analyze.go).
double EquipmentEdge(int tValue, int tPlayers, int ctValue, int ctPlayers);

struct Identity
{
    int entityIndex{};
    uint64_t xuid{};
    bool bot{};
};

class Round
{
public:
    // A new round is being set up: forget everything.
    void Reset();
    void PlayerSpawned(int userId, int team, const Identity &identity);
    void PlayerLeft(int userId);
    // What the player had bought when the round went live, in dollars. May
    // be told at any time before Message(): the game only learns it a moment
    // after the round starts.
    void Equipment(int userId, int value);
    // The entity numbers of everybody who has spawned this round.
    std::vector<int> Entities() const;
    int UserIdOfEntity(int entityIndex) const;
    // The buy time is over and the round is live. `seconds` is any clock.
    void WentLive(double seconds);
    void PlayerHurt(int attackerUserId, int victimUserId, int damage);
    void PlayerDied(int victimUserId, double seconds);
    void BombPlanted(double seconds);
    void BombExploded(double seconds);
    void BombDefused(double seconds);
    // winner: 2 terrorists, 3 counter-terrorists, anything else a draw.
    // reason: round_end's "reason" (1 bomb exploded, 7 defused, 12 the clock
    // ran down). warmup: the round was a warm-up one (nothing to show).
    // The graph's last point always says who won (21 Dec 2026): the game's
    // panel takes the winner from that point alone, and without it shows
    // "RIS_TEAM WIN!" over an empty box. A round whose start was never heard
    // (a jump in a recording, joining in the middle of a round) gets a graph
    // of that one point.
    void Ended(int winner, int reason, double seconds, bool warmup);

    bool Live() const { return m_live; }
    // True once the round has ended and there is something to show.
    bool Ready() const { return m_ended && !m_steps.empty(); }
    // CCSUsrMsg_RoundImpactScoreData, as the bytes the game reads.
    std::string Message() const;

private:
    struct Player
    {
        int userId{};
        int team{};
        bool alive{};
        bool startedLive{}; // was alive when the round went live
        int equipment{};
        Identity identity;
    };

    struct Hurt
    {
        int attacker{};
        int victim{};
        int damage{};
        int hits{};
    };

    struct Step
    {
        float time{};
        int decided{ -1 };    // 0 or 100 once this step settled the round, else -1
        bool planted{};
        int ctAlive{};
        int tAlive{};
        int victim{};         // user id, or 0 for an objective
        int objective{ -1 };  // 0 planted, 1 exploded, 2 defused, 3 time ran out
        int victimTeam{};     // set for a player not known by name: the last of the losers in a round not seen
    };

    Player *Find(int userId);
    const Player *Find(int userId) const;
    void Count(int &tAlive, int &ctAlive) const;
    void AddStep(double seconds, int decided, int victim, int objective);
    double Edge(int &tValue, int &ctValue) const;
    int Odds(const Step &step, double edge) const;
    void WriteVictimStep(std::string &out, const Step &step, const Player &victim, bool dead) const;

    std::vector<Player> m_players;
    std::vector<Hurt> m_hurts;
    std::vector<Step> m_steps;
    bool m_live{};
    bool m_ended{};
    bool m_planted{};
    int m_startT{};
    int m_startCT{};
    double m_liveAt{};
};

// Whether a round is being played, for ClientWinChance::RoundLive: told every
// event, answers Live(). The order the game sends them (20 Dec 2026, from five
// recordings):
//   a round:      cs_pre_restart, round_prestart, round_start, [round_announce_warmup],
//                 [begin_new_match], round_freeze_end, ... round_end
//   the first:    the same, with round_announce_match_start straight AFTER
//                 round_freeze_end, in the same tick: it ends the warmup and
//                 nothing else. (Until 20 Dec it also said "not live", so the
//                 whole first round of every match counted as a quiet moment.)
//   the last:     round_end, cs_win_panel_match, then one more round_freeze_end
//                 for a round that never comes: not live.
// A round still going well past its own time is one that never ends (Arms Race,
// Danger Zone): not live from then on. `seconds` is any clock that only goes
// forward. It runs on through a pause in the middle of a round or a recording
// standing still, so there the answer turns to "not live" early, never late.
class LiveRound
{
public:
    // A map is loading or has gone: nothing is known.
    void Reset() { *this = LiveRound{}; }
    // round_announce_warmup heard and the match not begun yet.
    bool Warmup() const { return m_warmup; }
    // roundSeconds: round_start's "timelimit", 0 for every other event.
    void Heard(const char *event, int roundSeconds, double seconds);
    bool Live(double seconds) const
    {
        return m_live && !m_warmup && !m_noRounds && seconds >= m_liveAt && seconds < m_liveUntil;
    }

private:
    bool m_live{};     // freeze time is over and the round has not ended
    bool m_over{};     // the round has ended and no new one has been set up
    bool m_warmup{};   // round_announce_warmup until the match begins
    bool m_noRounds{}; // deathmatch, the duel server: one "round" the length of the game
    int m_roundSeconds{};  // the last round_start's "timelimit", 0 = not known
    double m_liveAt{};     // when freeze time ended
    double m_liveUntil{};  // when a round of this length must be over
};

} // namespace WinChance
