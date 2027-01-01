// Checks the round-end "win chance" graph's round tracking and its message
// (client_winchance.cpp, the half with no Windows in it).
//
//   tools/run_win_chance_tests.sh
//
// With a file name as the first argument it also writes the message of the
// sample round there, so it can be read back with the game's own message
// description.

#include "stdafx.h"
#include "client_winchance.h"

#include <cstdio>
#include <iostream>

static int failures = 0;

#define CHECK(what) \
    do { if (!(what)) { std::cout << "FAILED: " #what " (line " << __LINE__ << ")\n"; failures++; } } while (0)

namespace Platform { void Print(const char *, ...) {} }

static WinChance::Identity Who(int entity, uint64_t xuid, bool bot = false)
{
    WinChance::Identity identity;
    identity.entityIndex = entity;
    identity.xuid = xuid;
    identity.bot = bot;
    return identity;
}

// ---- reading the message back, the way the game's panel does (21 Dec 2026) ----
// hudwinpanel.js: the timeline is every event that is not a living player;
// the winner is its last point's terrorist_odds, and only 100 or 0 count.
static bool ReadVarint(const std::string &in, size_t &at, uint64_t &value)
{
    value = 0;
    for (int shift = 0; at < in.size() && shift < 64; shift += 7)
    {
        const uint8_t byte = static_cast<uint8_t>(in[at++]);
        value |= static_cast<uint64_t>(byte & 0x7f) << shift;
        if (!(byte & 0x80))
        {
            return true;
        }
    }
    return false;
}

struct ReadEvent
{
    int odds = -1;
    bool victim = false, dead = false, objective = false;
    int objectiveType = -1, victimTeam = 0;
};

// Calls back with (field, varint value or -1, length-delimited body).
template <typename F> static bool Walk(const std::string &in, F each)
{
    size_t at = 0;
    while (at < in.size())
    {
        uint64_t key, value;
        if (!ReadVarint(in, at, key))
        {
            return false;
        }
        const int field = static_cast<int>(key >> 3), type = static_cast<int>(key & 7);
        if (type == 0)
        {
            if (!ReadVarint(in, at, value))
            {
                return false;
            }
            each(field, static_cast<int64_t>(value), std::string());
        }
        else if (type == 2)
        {
            if (!ReadVarint(in, at, value) || at + value > in.size())
            {
                return false;
            }
            each(field, -1, in.substr(at, static_cast<size_t>(value)));
            at += static_cast<size_t>(value);
        }
        else if (type == 5)
        {
            at += 4;
        }
        else
        {
            return false;
        }
    }
    return true;
}

static std::vector<ReadEvent> Timeline(const std::string &message)
{
    std::vector<ReadEvent> timeline;
    Walk(message, [&](int field, int64_t, const std::string &body) {
        if (field != 2)
        {
            return;
        }
        ReadEvent event;
        Walk(body, [&](int f, int64_t v, const std::string &b) {
            if (f == 2) event.odds = static_cast<int>(v);
            if (f == 5)
            {
                event.victim = true;
                Walk(b, [&](int g, int64_t w, const std::string &) {
                    if (g == 1) event.victimTeam = static_cast<int>(w);
                    if (g == 6) event.dead = w != 0;
                });
            }
            if (f == 6)
            {
                event.objective = true;
                event.objectiveType = 0;
                Walk(b, [&](int g, int64_t w, const std::string &) { if (g == 1) event.objectiveType = static_cast<int>(w); });
            }
        });
        if (!(event.victim && !event.dead))
        {
            timeline.push_back(event);
        }
    });
    return timeline;
}

// What the panel's banner would say: 2 terrorists, 3 counter-terrorists, 0 nobody.
static int PanelWinner(const WinChance::Round &round)
{
    const std::vector<ReadEvent> timeline = Timeline(round.Message());
    if (timeline.empty())
    {
        return 0;
    }
    return timeline.back().odds == 100 ? 2 : timeline.back().odds == 0 ? 3 : 0;
}

// Told a list of events ("round_start:115" carries its time), is the round live after the last?
static WinChance::LiveRound s_watch;
static double s_now = 1000.0; // the clock the events are told with
static bool LiveAfter(std::initializer_list<const char *> events)
{
    for (const char *event : events)
    {
        const std::string text = event;
        const size_t colon = text.find(':');
        s_watch.Heard(text.substr(0, colon).c_str(),
            colon == std::string::npos ? 0 : atoi(text.c_str() + colon + 1), s_now);
        s_now += 0.001;
    }
    return s_watch.Live(s_now);
}

static bool LiveLater(double seconds)
{
    s_now += seconds;
    return s_watch.Live(s_now);
}

// The orders are the ones in real recordings (our server's, a player's own, three professional matches).
static void LiveRoundTests()
{
#define SETUP "cs_pre_restart", "round_prestart", "round_start:115"
    // warm-up, into the match by two restarts, as on our servers
    CHECK(!LiveAfter({ "round_prestart", "round_start:999", "round_announce_warmup", "round_freeze_end" }));
    CHECK(!LiveAfter({ "round_end", "cs_pre_restart", "round_prestart", "round_start:999", "round_announce_warmup" }));
    CHECK(!LiveAfter({ "round_freeze_end" }));
    CHECK(!LiveAfter({ "round_prestart", "round_start:115", "begin_new_match" }));
    CHECK(!LiveAfter({ SETUP, "begin_new_match" }));
    // the first round: live through its "match start" (the 20 Dec 2026 fault), until it ends
    CHECK(LiveAfter({ "round_freeze_end" }));
    CHECK(LiveAfter({ "round_announce_match_start" }));
    CHECK(LiveAfter({ "player_death", "bomb_planted" }));
    CHECK(!LiveAfter({ "round_end" }));
    CHECK(!LiveAfter({ SETUP }));
    CHECK(LiveAfter({ "round_freeze_end" }));
    // a restart in the middle of a round (no round_end), "begin" some ticks after the set-up
    CHECK(!LiveAfter({ "cs_pre_restart" }));
    CHECK(!LiveAfter({ "round_prestart", "round_start:115", "begin_new_match" }));
    CHECK(LiveAfter({ "round_freeze_end", "round_announce_match_start" }));
    // knife round: its end, the wait for a side, the swap, then the real first round
    CHECK(!LiveAfter({ "round_end" }));
    CHECK(!LiveAfter({ SETUP })); // paused in freeze time while the captain chooses
    CHECK(!LiveAfter({ "player_team", SETUP, "begin_new_match" }));
    CHECK(LiveAfter({ "round_freeze_end", "round_announce_match_start" }));
    // last round of a half, the sides swap; the same into and through overtime
    for (int swap = 0; swap < 4; swap++)
    {
        CHECK(!LiveAfter({ "round_end", "announce_phase_end" }));
        CHECK(!LiveAfter({ SETUP, "round_announce_last_round_half" }));
        CHECK(LiveAfter({ "round_freeze_end" }));
    }
    // a drawn round is a round_end like any other; a round whose end is never heard ends at the next set-up
    CHECK(!LiveAfter({ "round_end" }));
    CHECK(LiveAfter({ SETUP, "round_freeze_end" }));
    CHECK(!LiveAfter({ SETUP }));
    CHECK(LiveAfter({ "round_freeze_end" }));
    // the match ends: one more round_freeze_end, and nothing after it until the map changes
    CHECK(!LiveAfter({ "round_end", "cs_win_panel_match", "round_freeze_end", "announce_phase_end" }));
    CHECK(LiveAfter({ SETUP, "round_freeze_end" })); // a rematch on the same map
    CHECK(!LiveAfter({ "server_spawn" }));
    CHECK(LiveAfter({ SETUP, "round_freeze_end" }));
    CHECK(!LiveAfter({ "game_newmap" }));

    // joining halfway: freeze time, a live round, and warm-up
    s_watch.Reset();
    CHECK(LiveAfter({ "round_freeze_end" }));
    s_watch.Reset();
    CHECK(!LiveAfter({ "player_death" })); // not known to be live: as always
    CHECK(LiveAfter({ "round_end", SETUP, "round_freeze_end" }));
    s_watch.Reset();
    CHECK(LiveAfter({ "player_spawn", "round_prestart", "round_start:115", "begin_new_match", "round_freeze_end",
        "round_announce_match_start" }));

    // no rounds: deathmatch (10 minutes) and the duel server (60 minutes, no freeze time)
    for (const char *start : { "round_start:600", "round_start:3600" })
    {
        s_watch.Reset();
        CHECK(!LiveAfter({ "round_prestart", start, "begin_new_match" }));
        CHECK(!LiveAfter({ "round_freeze_end" }));
        CHECK(!LiveAfter({ "round_announce_match_start", "player_death" }));
    }
    // then a map with rounds on the same server, and casual's longest (a 5 minute round still counts)
    CHECK(LiveAfter({ "round_prestart", "round_start:300", "round_freeze_end", "round_announce_match_start" }));

    // a round that never ends: Arms Race and Danger Zone at 5 minutes, and with no time sent
    for (const char *start : { "round_start:300", "round_start", "round_start:-1" })
    {
        s_watch.Reset();
        CHECK(LiveAfter({ "round_prestart", start, "round_freeze_end", "round_announce_match_start" }));
        CHECK(LiveLater(299));
        CHECK(!LiveLater(92));
        CHECK(!LiveAfter({ "player_death", "player_spawn" }));
        CHECK(!LiveAfter({ "round_freeze_end" })); // heard twice: the time is not started again
        CHECK(!LiveLater(3600));
    }
    // the next map: live again, with its own time
    CHECK(!LiveAfter({ "game_newmap" }));
    CHECK(LiveAfter({ SETUP, "round_freeze_end" }));
    CHECK(LiveLater(114));
    // the bomb planted in the last second, blown up 40 seconds later; a hostage's extra minute
    CHECK(LiveAfter({ "bomb_planted" }));
    CHECK(LiveLater(40));
    CHECK(LiveLater(21));
    CHECK(!LiveAfter({ "bomb_exploded", "round_end" }));
    // a 5 minute round of that kind, the bomb down in its last second
    CHECK(LiveAfter({ "round_prestart", "round_start:300", "round_freeze_end" }));
    CHECK(LiveLater(299));
    CHECK(LiveAfter({ "bomb_planted" }));
    CHECK(LiveLater(40));
    CHECK(!LiveAfter({ "round_end" }));
    // a pause between rounds, however long, is freeze time: the round after it has its whole time
    CHECK(!LiveAfter({ SETUP }));
    CHECK(!LiveLater(1800));
    CHECK(LiveAfter({ "round_freeze_end" }));
    CHECK(LiveLater(114));
    // everything stopped in the middle of a round: live for a short stop, not for a long one, and the
    // next round is live as always
    CHECK(LiveLater(30));
    CHECK(!LiveLater(600));
    CHECK(!LiveAfter({ "player_death", "bomb_planted", "round_end", SETUP }));
    CHECK(LiveAfter({ "round_freeze_end" }));
    // recordings: sped up or skipped through, a whole match in one second
    for (int i = 0; i < 24; i++)
    {
        CHECK(!LiveAfter({ "round_end", SETUP }));
        CHECK(LiveAfter({ "round_freeze_end", "player_death" }));
    }
    CHECK(!s_watch.Live(s_now - 100.0)); // a clock gone backwards: not live
    // deathmatch at 5 minutes: not live once well past it. Joined between the set-up and going live,
    // when its time was never heard: the same, taken as 5 minutes
    s_watch.Reset();
    CHECK(LiveAfter({ "round_start:300", "begin_new_match", "round_freeze_end" }));
    CHECK(!LiveLater(391));
    s_watch.Reset();
    CHECK(LiveAfter({ "player_spawn", "round_freeze_end" }));
    CHECK(LiveLater(389));
    CHECK(!LiveLater(2));
    CHECK(LiveAfter({ "round_end", SETUP, "round_freeze_end" })); // and a mode with rounds carries on
#undef SETUP
}

static void FiveAgainstFive(WinChance::Round &round)
{
    round.Reset();
    for (int i = 1; i <= 5; i++)
    {
        round.PlayerSpawned(i, 2, Who(i, 76561198000000000ull + i));           // terrorists 1-5
        round.PlayerSpawned(10 + i, 3, Who(10 + i, 76561198000000010ull + i)); // counter-terrorists 11-15
    }
}

int main(int argc, char **argv)
{
    using WinChance::TerroristOdds;

    // ---- the model ---------------------------------------------------------
    CHECK(TerroristOdds(5, 5, false) == 48);
    CHECK(TerroristOdds(5, 4, false) > TerroristOdds(5, 5, false));
    CHECK(TerroristOdds(4, 5, false) < TerroristOdds(5, 5, false));
    CHECK(TerroristOdds(3, 3, true) > TerroristOdds(3, 3, false));
    CHECK(TerroristOdds(1, 0, false) == 100);
    CHECK(TerroristOdds(0, 2, false) == 0);
    CHECK(TerroristOdds(0, 2, true) == 25);
    CHECK(TerroristOdds(5, 1, true) == 99); // still being played: never 100
    CHECK(TerroristOdds(1, 5, false) >= 1);

    // ---- the buys ----------------------------------------------------------
    using WinChance::EquipmentEdge;
    CHECK(EquipmentEdge(0, 5, 0, 5) == 0.0);                 // nothing known: no push
    CHECK(EquipmentEdge(25000, 5, 25000, 5) == 0.0);         // the same on both sides
    CHECK(EquipmentEdge(25000, 5, 5000, 5) > 0.0);           // terrorists better armed
    CHECK(EquipmentEdge(5000, 5, 25000, 5) < 0.0);
    CHECK(EquipmentEdge(20000, 4, 25000, 5) == 0.0);         // a player short, not poorer
    CHECK(EquipmentEdge(99999, 1, 0, 1) <= 0.9001);          // never more than the limit
    CHECK(TerroristOdds(5, 5, false, EquipmentEdge(27500, 5, 5000, 5)) > 65);
    CHECK(TerroristOdds(5, 5, false, EquipmentEdge(5000, 5, 27500, 5)) < 35);

    // ---- a round the terrorists win by planting ----------------------------
    WinChance::Round round;
    FiveAgainstFive(round);
    CHECK(!round.Ready());
    round.PlayerDied(11, 1.0);          // before the round is live: ignored
    round.WentLive(100.0);
    // The terrorists bought rifles, the counter-terrorists are on pistols.
    // Told after the round went live, as it is in the game.
    for (int i = 1; i <= 5; i++)
    {
        round.Equipment(i, 5200);
        round.Equipment(10 + i, 900);
    }
    round.Equipment(3, 9999999); // nonsense is left out
    CHECK(round.Entities().size() == 10);
    CHECK(round.UserIdOfEntity(12) == 12);
    CHECK(round.UserIdOfEntity(40) == 0);
    round.PlayerHurt(1, 11, 60);
    round.PlayerHurt(1, 11, 45);
    round.PlayerHurt(11, 1, 30);
    round.PlayerDied(11, 110.0);        // 5 v 4
    round.PlayerDied(11, 111.0);        // the same death twice: ignored
    round.PlayerDied(2, 120.0);         // 4 v 4
    round.BombPlanted(130.0);
    round.BombPlanted(131.0);           // ignored
    round.PlayerDied(12, 140.0);        // 4 v 3
    round.BombExploded(170.0);
    CHECK(round.Live());
    round.Ended(2, 1, 171.0, false);    // reason 1: the bomb exploded
    CHECK(!round.Live());
    CHECK(round.Ready());
    const std::string message = round.Message();
    CHECK(!message.empty());
    CHECK(PanelWinner(round) == 2);
    CHECK(Timeline(message).size() == 5); // three deaths, the plant, the explosion
    if (argc > 1)
    {
        if (FILE *file = fopen(argv[1], "wb"))
        {
            fwrite(message.data(), 1, message.size(), file);
            fclose(file);
        }
    }

    // ---- the clock runs out with nobody killed -----------------------------
    FiveAgainstFive(round);
    round.WentLive(0.0);
    round.Ended(3, 12, 115.0, false);   // reason 12: the clock ran down
    CHECK(round.Ready());
    CHECK(!round.Message().empty());
    CHECK(PanelWinner(round) == 3);
    if (argc > 2)
    {
        const std::string timeout = round.Message();
        if (FILE *file = fopen(argv[2], "wb"))
        {
            fwrite(timeout.data(), 1, timeout.size(), file);
            fclose(file);
        }
    }

    // ---- warm-up: never live, nothing to show ------------------------------
    FiveAgainstFive(round);
    round.PlayerDied(1, 5.0);
    round.Ended(3, 8, 6.0, true);
    CHECK(!round.Ready());

    // ---- 21 Dec 2026: the "RIS_TEAM WIN!" banner with an empty box ---------
    // A round whose start a jump in a recording skipped: one point, the winner's.
    FiveAgainstFive(round);
    round.PlayerDied(11, 50.0);          // not heard as live: ignored, as before
    round.Ended(2, 9, 60.0, false);      // reason 9: terrorists win
    CHECK(round.Ready());
    CHECK(PanelWinner(round) == 2);
    {
        const std::vector<ReadEvent> timeline = Timeline(round.Message());
        CHECK(timeline.size() == 1);
        CHECK(!timeline.empty() && timeline.back().victim && timeline.back().dead
            && timeline.back().victimTeam == 3); // the last counter-terrorist falling
    }
    // The same, but a bomb round: the bomb's own icon.
    FiveAgainstFive(round);
    round.Ended(3, 7, 60.0, false);      // reason 7: defused
    CHECK(PanelWinner(round) == 3);
    {
        const std::vector<ReadEvent> timeline = Timeline(round.Message());
        CHECK(!timeline.empty() && timeline.back().objectiveType == 2);
    }
    // A draw in a round not seen: still nothing.
    FiveAgainstFive(round);
    round.Ended(10, 10, 60.0, false);
    CHECK(!round.Ready());

    // The reset before a round skipped as well: the round before must not be
    // shown again with its winner.
    FiveAgainstFive(round);
    round.WentLive(0.0);
    round.PlayerDied(1, 10.0);
    round.Ended(3, 8, 20.0, false);      // counter-terrorists won that one
    CHECK(PanelWinner(round) == 3);
    round.WentLive(30.0);                // ignored: no reset heard since
    round.PlayerDied(12, 40.0);          // ignored
    round.Ended(2, 9, 50.0, false);      // terrorists won this one
    CHECK(round.Ready());
    CHECK(PanelWinner(round) == 2);
    CHECK(Timeline(round.Message()).size() == 1);
    // ... and if that one is a warm-up round, nothing at all, not the old graph.
    round.Ended(2, 9, 55.0, true);
    CHECK(!round.Ready());

    // Jumped into the middle: the start was heard, then the kills were skipped.
    FiveAgainstFive(round);
    round.WentLive(0.0);
    round.BombPlanted(30.0);
    round.Ended(3, 8, 90.0, false);
    CHECK(PanelWinner(round) == 3);

    // More steps than the round keeps (80): the winner still has the last point.
    FiveAgainstFive(round);
    round.WentLive(0.0);
    for (int i = 0; i < 100; i++)
    {
        round.PlayerSpawned(1, 2, Who(1, 76561198000000001ull)); // back again (a respawn mode)
        round.PlayerDied(1, 1.0 + i);
    }
    round.Ended(3, 12, 115.0, false);
    CHECK(PanelWinner(round) == 3);

    // ---- a new round forgets the last --------------------------------------
    round.Reset();
    CHECK(!round.Ready());
    CHECK(!round.Live());

    LiveRoundTests();

    if (failures == 0)
    {
        std::cout << "win chance tests: all passed\n";
        return 0;
    }
    std::cout << "win chance tests: " << failures << " FAILED\n";
    return 1;
}
