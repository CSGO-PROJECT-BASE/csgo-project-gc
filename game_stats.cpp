// Turns the host's match numbers into the message the stats screen reads.

#include "stdafx.h"
#include "game_stats.h"

#include <cstdlib>
#include <initializer_list>

namespace GameStats
{

namespace
{

// At most this many hit events are made for one map, so one long match cannot
// crowd every other map out of the game's heat map (it draws 10,000 at most).
constexpr uint32_t MaxHitEventsPerMatch = 300;

std::vector<std::string> SplitTabs(const std::string &line)
{
    std::vector<std::string> parts;
    size_t start = 0;
    for (;;)
    {
        const size_t tab = line.find('\t', start);
        if (tab == std::string::npos)
        {
            parts.push_back(line.substr(start));
            return parts;
        }
        parts.push_back(line.substr(start, tab - start));
        start = tab + 1;
    }
}

uint32_t Number(const std::vector<std::string> &parts, size_t index)
{
    if (index >= parts.size())
    {
        return 0;
    }
    return static_cast<uint32_t>(strtoul(parts[index].c_str(), nullptr, 10));
}

int32_t Signed(const std::vector<std::string> &parts, size_t index)
{
    if (index >= parts.size())
    {
        return 0;
    }
    return static_cast<int32_t>(strtol(parts[index].c_str(), nullptr, 10));
}

// Adds one match to the "how your matches are spread" part of the stats screen.
void AddSpreadEntry(CMsgGCCStrike15_ClientDeepStats &message, uint32_t mode, uint32_t percent,
    const uint32_t figures[20])
{
    DeepPlayerStatsEntry *entry = message.add_matches()->mutable_player();
    entry->set_mm_game_mode(mode);
    entry->set_match_id(percent);
    entry->set_rounds_won(figures[0]);
    entry->set_rounds_lost(figures[1]);
    entry->set_stat_score(figures[2]);
    entry->set_stat_deaths(figures[3]);
    entry->set_enemy_kills(figures[4]);
    entry->set_enemy_headshots(figures[5]);
    entry->set_enemy_2ks(figures[6]);
    entry->set_enemy_3ks(figures[7]);
    entry->set_enemy_4ks(figures[8]);
    entry->set_total_damage(figures[9]);
    entry->set_engagements_entry_count(figures[10]);
    entry->set_engagements_entry_wins(figures[11]);
    entry->set_engagements_1v1_count(figures[12]);
    entry->set_engagements_1v1_wins(figures[13]);
    entry->set_engagements_1v2_count(figures[14]);
    entry->set_engagements_1v2_wins(figures[15]);
    entry->set_utility_count(figures[16]);
    entry->set_utility_success(figures[17]);
    entry->set_flash_count(figures[18]);
    entry->set_flash_success(figures[19]);
}

// One H line: a weapon and its hits on the head, chest, stomach, arms, legs.
struct WeaponHits
{
    uint32_t weapon{};
    uint32_t areas[5]{};
};

// Turns a match's H lines into hit events. Called once the whole match has
// been read, because the limit is on the match, not on each weapon: a match
// with too many hits to send one by one keeps every weapon's and every body
// area's share the same.
void AddHits(CMsgGCCStrike15_ClientDeepStats_DeepStatsMatch *match, uint32_t accountId, uint64_t matchId,
    uint32_t &eventId, const std::vector<WeaponHits> &hits)
{
    // head, chest, stomach, arms, legs -- and the body part numbers the game
    // knows them by. Arms and legs are not told apart left from right in the
    // recording reader's totals, so they are shared between the two sides.
    static const uint32_t bodyParts[5][2] = { { 1, 1 }, { 6, 6 }, { 4, 4 }, { 17, 19 }, { 10, 11 } };

    uint64_t total = 0;
    for (const WeaponHits &weapon : hits)
    {
        for (uint32_t count : weapon.areas)
        {
            total += count;
        }
    }

    for (const WeaponHits &weapon : hits)
    {
        for (size_t area = 0; area < 5; area++)
        {
            uint64_t count = weapon.areas[area];
            if (total > MaxHitEventsPerMatch)
            {
                count = count * MaxHitEventsPerMatch / total;
            }
            for (uint64_t i = 0; i < count; i++)
            {
                DeepPlayerMatchEvent *event = match->add_events();
                event->set_accountid(accountId);
                event->set_match_id(matchId);
                event->set_event_id(eventId++);
                event->set_event_type(3);
                event->set_user_defidx(weapon.weapon);
                event->set_event_data(static_cast<int32_t>(bodyParts[area][i % 2]));
            }
        }
    }
}

} // namespace

uint64_t MatchId(uint32_t endTime, uint32_t tag)
{
    return (static_cast<uint64_t>(endTime) << 31) | (tag & 0x7fffffffu);
}

// The community's spread, from the P lines. With no P lines (the launcher or the
// host did not answer) a plain built-in spread is sent instead, because the game
// asks again for ever when the answer holds nothing.
void BuildSpread(const std::vector<std::string> &lines, CMsgGCCStrike15_ClientDeepStats &message)
{
    for (const std::string &line : lines)
    {
        if (line.size() < 2 || line[0] != 'P' || line[1] != '\t')
        {
            continue;
        }
        const std::vector<std::string> parts = SplitTabs(line);
        if (parts.size() < 23)
        {
            continue;
        }
        uint32_t figures[20];
        for (size_t i = 0; i < 20; i++)
        {
            figures[i] = Number(parts, i + 3);
        }
        AddSpreadEntry(message, Number(parts, 1), Number(parts, 2), figures);
    }

    if (message.matches_size() > 0)
    {
        return;
    }

    // Nothing from the host. The lowest and the highest player, each as a
    // 1000-round match; the game draws a straight line between them.
    static const uint32_t lowest[20] = { 500, 500, 900, 750, 300, 45, 20, 0, 0, 35000,
        40, 9, 5, 1, 5, 0, 50, 10, 50, 10 };
    static const uint32_t highest[20] = { 500, 500, 3600, 523, 1150, 863, 260, 100, 40, 125000,
        320, 231, 80, 72, 60, 36, 600, 540, 900, 810 };
    for (uint32_t mode : { 8u, 10u })
    {
        AddSpreadEntry(message, mode, 0, lowest);
        AddSpreadEntry(message, mode, 100, highest);
    }
}

// Adds every match that ended at or after `begin` and before `end` (0 means no
// upper limit). A match whose id is in `skip` is left out. Every id added is
// appended to `added`. Returns how many matches were added.
int BuildMatches(const std::vector<std::string> &lines, uint32_t accountId, uint32_t begin, uint32_t end,
    const std::unordered_set<uint64_t> *skip, std::vector<uint64_t> *added,
    CMsgGCCStrike15_ClientDeepStats &message)
{
    int count = 0;
    CMsgGCCStrike15_ClientDeepStats_DeepStatsMatch *match = nullptr;
    uint64_t matchId = 0;
    uint32_t eventId = 0;
    std::vector<WeaponHits> hits;
    const auto finishMatch = [&]() {
        if (match && !hits.empty())
        {
            AddHits(match, accountId, matchId, eventId, hits);
        }
        hits.clear();
    };

    for (const std::string &line : lines)
    {
        if (line.size() < 2 || line[1] != '\t')
        {
            continue;
        }

        if (line[0] == 'M')
        {
            finishMatch();
            match = nullptr;
            const std::vector<std::string> parts = SplitTabs(line);
            if (parts.size() < 28)
            {
                continue;
            }
            const uint32_t time = Number(parts, 1);
            if (time == 0 || time < begin || (end != 0 && time >= end))
            {
                continue;
            }
            matchId = MatchId(time, Number(parts, 2));
            if (skip && skip->count(matchId))
            {
                continue;
            }

            match = message.add_matches();
            eventId = 1;
            count++;
            if (added)
            {
                added->push_back(matchId);
            }

            DeepPlayerStatsEntry *entry = match->mutable_player();
            entry->set_accountid(accountId);
            entry->set_match_id(matchId);
            entry->set_mm_game_mode(Number(parts, 3));
            entry->set_mapid(Number(parts, 4));
            entry->set_b_starting_ct(Number(parts, 5) != 0);
            entry->set_match_outcome(Number(parts, 6));
            entry->set_rounds_won(Number(parts, 7));
            entry->set_rounds_lost(Number(parts, 8));
            entry->set_stat_score(Number(parts, 9));
            entry->set_stat_deaths(Number(parts, 10));
            entry->set_stat_mvps(Number(parts, 11));
            entry->set_enemy_kills(Number(parts, 12));
            entry->set_enemy_headshots(Number(parts, 13));
            entry->set_enemy_2ks(Number(parts, 14));
            entry->set_enemy_3ks(Number(parts, 15));
            entry->set_enemy_4ks(Number(parts, 16));
            entry->set_total_damage(Number(parts, 17));
            entry->set_engagements_entry_count(Number(parts, 18));
            entry->set_engagements_entry_wins(Number(parts, 19));
            entry->set_engagements_1v1_count(Number(parts, 20));
            entry->set_engagements_1v1_wins(Number(parts, 21));
            entry->set_engagements_1v2_count(Number(parts, 22));
            entry->set_engagements_1v2_wins(Number(parts, 23));
            entry->set_utility_count(Number(parts, 24));
            entry->set_utility_success(Number(parts, 25));
            entry->set_flash_count(Number(parts, 26));
            entry->set_flash_success(Number(parts, 27));
            if (parts.size() > 28 && !parts[28].empty())
            {
                size_t start = 0;
                const std::string &mates = parts[28];
                while (start < mates.size())
                {
                    size_t comma = mates.find(',', start);
                    if (comma == std::string::npos)
                    {
                        comma = mates.size();
                    }
                    const uint32_t mate = static_cast<uint32_t>(
                        strtoul(mates.substr(start, comma - start).c_str(), nullptr, 10));
                    if (mate != 0)
                    {
                        entry->add_mates(mate);
                    }
                    start = comma + 1;
                }
            }
        }
        else if (line[0] == 'E' && match)
        {
            const std::vector<std::string> parts = SplitTabs(line);
            if (parts.size() < 12)
            {
                continue;
            }
            DeepPlayerMatchEvent *event = match->add_events();
            event->set_accountid(accountId);
            event->set_match_id(matchId);
            event->set_event_id(eventId++);
            event->set_event_type(Number(parts, 1));
            event->set_b_playing_ct(Number(parts, 2) != 0);
            event->set_user_pos_x(Signed(parts, 3));
            event->set_user_pos_y(Signed(parts, 4));
            event->set_user_pos_z(Signed(parts, 5));
            event->set_user_defidx(Number(parts, 6));
            event->set_other_pos_x(Signed(parts, 7));
            event->set_other_pos_y(Signed(parts, 8));
            event->set_other_pos_z(Signed(parts, 9));
            event->set_other_defidx(Number(parts, 10));
            event->set_event_data(Signed(parts, 11));
        }
        else if (line[0] == 'H' && match)
        {
            // H, the weapon's number, then head, chest, stomach, arms, legs.
            const std::vector<std::string> parts = SplitTabs(line);
            if (parts.size() < 7 || hits.size() >= 64)
            {
                continue;
            }
            WeaponHits weapon;
            weapon.weapon = Number(parts, 1);
            for (size_t i = 0; i < 5; i++)
            {
                weapon.areas[i] = Number(parts, i + 2);
            }
            hits.push_back(weapon);
        }
    }

    finishMatch();

    return count;
}

} // namespace GameStats
