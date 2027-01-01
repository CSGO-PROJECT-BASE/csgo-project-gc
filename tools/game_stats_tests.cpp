// Checks game_stats.cpp: the lines of text the host sends for the in-game
// CS:GO Project Stats screen, turned into the message the game reads.
//
//   tools/run_game_stats_tests.sh
//
// The sample (tools/game_stats_sample.txt) is the host's real answer for one
// player of a real 22-round match on de_cache: 41 kills, 12 deaths.

#include "stdafx.h"
#include "game_stats.h"

#include <fstream>
#include <iostream>

static int failures = 0;

#define CHECK(what) \
    do { if (!(what)) { std::cout << "FAILED: " #what " (line " << __LINE__ << ")\n"; failures++; } } while (0)

static std::vector<std::string> ReadLines(const char *path)
{
    std::vector<std::string> lines;
    std::ifstream in{ path };
    std::string line;
    while (std::getline(in, line))
    {
        if (!line.empty() && line.back() == '\r')
        {
            line.pop_back();
        }
        lines.push_back(line);
    }
    return lines;
}

int main(int argc, char **argv)
{
    const std::vector<std::string> lines = ReadLines(argc > 1 ? argv[1] : "tools/game_stats_sample.txt");
    CHECK(lines.size() > 40);

    // ---- the spread ------------------------------------------------------
    {
        CMsgGCCStrike15_ClientDeepStats built;
        GameStats::BuildSpread(lines, built);
        // Through the wire and back, as the game would get it.
        CMsgGCCStrike15_ClientDeepStats message;
        CHECK(message.ParseFromString(built.SerializeAsString()));
        CHECK(!message.has_account_id());
        CHECK(!message.has_range());
        CHECK(message.matches_size() == 42); // 21 steps for each of two modes
        CHECK(message.matches(0).player().mm_game_mode() == 8);
        CHECK(message.matches(0).player().match_id() == 0);
        CHECK(message.matches(20).player().match_id() == 100);
        CHECK(message.matches(21).player().mm_game_mode() == 10);
        CHECK(message.matches(10).player().rounds_won() + message.matches(10).player().rounds_lost() == 1000);
        // Each step is at least as good as the one before it.
        for (int i = 1; i < 21; i++)
        {
            CHECK(message.matches(i).player().enemy_kills() >= message.matches(i - 1).player().enemy_kills());
            CHECK(message.matches(i).player().total_damage() >= message.matches(i - 1).player().total_damage());
        }
    }
    {
        // Nothing from the host: the built-in spread, never an empty answer.
        CMsgGCCStrike15_ClientDeepStats message;
        GameStats::BuildSpread({}, message);
        CHECK(message.matches_size() == 4);
        CHECK(message.matches(1).player().match_id() == 100);
    }

    // ---- the matches -----------------------------------------------------
    {
        CMsgGCCStrike15_ClientDeepStats built;
        std::vector<uint64_t> added;
        const int count = GameStats::BuildMatches(lines, 1888460301u, 0, 0, nullptr, &added, built);
        CMsgGCCStrike15_ClientDeepStats message;
        CHECK(message.ParseFromString(built.SerializeAsString()));
        CHECK(count == 1);
        CHECK(added.size() == 1);
        CHECK(message.matches_size() == 1);
        const DeepPlayerStatsEntry &player = message.matches(0).player();
        CHECK(player.accountid() == 1888460301u);
        CHECK(player.match_id() == added[0]);
        // The game reads the match's time as its id shifted right by 31.
        CHECK((player.match_id() >> 31) == 1791078484u);
        CHECK(player.mm_game_mode() == 8);
        CHECK(player.mapid() == 24); // de_cache
        CHECK(player.b_starting_ct());
        CHECK((player.match_outcome() & 3) == 1); // won
        CHECK(player.rounds_won() == 15);
        CHECK(player.rounds_lost() == 7);
        CHECK(player.enemy_kills() == 41);
        CHECK(player.stat_deaths() == 12);
        CHECK(player.enemy_headshots() == 27);
        CHECK(player.total_damage() == 3879);
        CHECK(player.mates_size() == 4);

        int kills = 0, deaths = 0, grenades = 0, hits = 0, headHits = 0, other = 0, rifleHits = 0, heldOnDeath = 0;
        for (const DeepPlayerMatchEvent &event : message.matches(0).events())
        {
            CHECK(event.match_id() == player.match_id());
            switch (event.event_type())
            {
            case 0: deaths++; heldOnDeath += event.user_defidx() != 0 ? 1 : 0; break;
            case 1: kills++; CHECK(event.user_defidx() != 0); break;
            case 2: grenades++; CHECK(event.user_defidx() >= 43 && event.user_defidx() <= 48); break;
            case 3:
                hits++;
                headHits += (event.event_data() & 0xff) == 1 ? 1 : 0;
                rifleHits += event.user_defidx() == 7 ? 1 : 0; // the AK-47
                CHECK(event.user_defidx() != 0);
                break;
            default: other++; break;
            }
        }
        CHECK(kills == 41);
        CHECK(deaths == 12);
        CHECK(grenades == 17);
        CHECK(hits == 88);     // 30 head, 38 chest, 14 stomach, 4 arms, 2 legs
        CHECK(headHits == 30);
        CHECK(rifleHits == 32);  // the AK-47's 11 + 13 + 6 + 2
        CHECK(heldOnDeath == 12); // every death says what the player was holding
        CHECK(other == 0);

        // A range that ends before the match, and one that starts after it.
        CMsgGCCStrike15_ClientDeepStats before, after, again;
        CHECK(GameStats::BuildMatches(lines, 1, 0, 1791078484u, nullptr, nullptr, before) == 0);
        CHECK(GameStats::BuildMatches(lines, 1, 1791078485u, 0, nullptr, nullptr, after) == 0);
        CHECK(GameStats::BuildMatches(lines, 1, 1791078484u, 0, nullptr, nullptr, again) == 1);

        // A match the game already has is not sent twice.
        const std::unordered_set<uint64_t> sent{ added.begin(), added.end() };
        CMsgGCCStrike15_ClientDeepStats nothingNew;
        CHECK(GameStats::BuildMatches(lines, 1888460301u, 0, 0, &sent, nullptr, nothingNew) == 0);
        CHECK(nothingNew.matches_size() == 0);
    }

    // ---- lines that are cut short or are not ours are ignored ------------
    {
        CMsgGCCStrike15_ClientDeepStats message;
        const std::vector<std::string> bad{ "ok=1", "M\t1\t2", "E\t1\t0\t5", "H\t1", "", "X\tnonsense",
            "H\t7\t1\t2\t3\t4\t5",
            "E\t1\t0\t1\t2\t3\t7\t4\t5\t6\t0\t0" };
        CHECK(GameStats::BuildMatches(bad, 1, 0, 0, nullptr, nullptr, message) == 0);
        CHECK(message.matches_size() == 0);
    }

    // ---- a very long match keeps its hit shares --------------------------
    {
        CMsgGCCStrike15_ClientDeepStats message;
        const std::vector<std::string> big{
            "M\t1700000000\t5\t8\t2\t0\t2\t3\t16\t10\t20\t0\t5\t1\t0\t0\t0\t900\t1\t0\t0\t0\t0\t0\t0\t0\t0\t0\t",
            "H\t7\t300\t150\t30\t15\t5", "H\t9\t300\t150\t30\t15\t5" };
        CHECK(GameStats::BuildMatches(big, 1, 0, 0, nullptr, nullptr, message) == 1);
        CHECK(message.matches(0).events_size() <= 300);
        CHECK(message.matches(0).events_size() >= 295);
        int head = 0;
        for (const DeepPlayerMatchEvent &event : message.matches(0).events())
        {
            head += event.event_data() == 1 ? 1 : 0;
            CHECK(event.user_defidx() == 7 || event.user_defidx() == 9);
        }
        CHECK(head == 180); // 600 of 1000, of 300
        CHECK(message.matches(0).player().mates_size() == 0);
    }

    if (failures == 0)
    {
        std::cout << "game stats tests: all passed\n";
        return 0;
    }
    std::cout << "game stats tests: " << failures << " FAILED\n";
    return 1;
}
