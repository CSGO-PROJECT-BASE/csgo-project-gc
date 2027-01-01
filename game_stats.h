#pragma once

// ---------------------------------------------------------------------------
// The in-game CS:GO Project Stats screen (4 Oct 2026).
//
// The game's stats screen (it was "CS:GO 360 Stats") gets its numbers by
// sending the GC the message k_EMsgGCCStrike15_ClientDeepStats and reading
// the same message back. It asks two different things with it:
//
//   with no range      "send me the community's spread" -- the table it uses
//                      to tell a player they are better than N% of players.
//   with a range       "send me my matches between these two times".
//
// The numbers come from the host's match analysis (the reader that goes
// through every match recording). This GC never talks to the host: it asks
// the player's launcher over the mint bridge (action "game_stats"), the
// launcher asks the host, and what comes back is plain lines of text:
//
//   P  mode pct won lost score deaths kills headshots 2ks 3ks 4ks damage
//      entries entryWins 1v1s 1v1Wins 1v2s 1v2Wins hes heHits flashes flashHits
//          one step of the community's spread for a game mode (8 competitive,
//          10 wingman). pct is 0, 5 ... 100.
//   M  time tag mode map startedCt outcome won lost score deaths mvps kills
//      headshots 2ks 3ks 4ks damage entries entryWins 1v1s 1v1Wins 1v2s
//      1v2Wins hes heHits flashes flashHits mate,mate,...
//          one played map and the player's totals on it.
//   H  weapon head chest stomach arms legs
//          that map's hits with one weapon, by body area. One line a weapon.
//   E  type ct x y z weapon otherX otherY otherZ otherWeapon data
//          one kill (type 1), death (0) or grenade (2) on that map.
//
// These functions turn those lines into the message the game reads. They are
// kept apart from ClientGC so they can be tested on their own.
//
// WHAT THE GAME EXPECTS, worked out from client.dll (4 Oct 2026):
//   - a match's time is its match_id shifted right by 31 bits, so the id is
//     (end time << 31) + a 31-bit tag.
//   - mm_game_mode's low four bits are 8 for competitive and 10 for wingman.
//   - mapid is the game's own map number (the host sends it).
//   - match_outcome's low two bits: 1 won, 2 lost, 0 tied.
//   - event_type: 0 a death, 1 a kill, 2 a grenade (user_defidx says which:
//     43 flashbang, 44 explosive, 45 smoke, 46 or 48 fire), 3 a hit
//     (user_defidx is the weapon, which is what the weapon filter looks at).
//     For a death, user_defidx is what the player was holding.
//   - for a hit, event_data's low byte is the body part plus one (1 head,
//     4 stomach, 6 chest, 10 and 11 the legs, 17 and 19 the arms).
//   - the spread is sent as made-up matches with no account and no range:
//     match_id is the percentage, and every figure is read per round.
// ---------------------------------------------------------------------------

namespace GameStats
{

uint64_t MatchId(uint32_t endTime, uint32_t tag);

// The community's spread, from the P lines. With no P lines (the launcher or
// the host did not answer) a plain built-in spread is sent instead, because
// the game asks again for ever when the answer holds nothing.
void BuildSpread(const std::vector<std::string> &lines, CMsgGCCStrike15_ClientDeepStats &message);

// Adds every match that ended at or after `begin` and before `end` (0 means
// no upper limit). A match whose id is in `skip` is left out. Every id added
// is appended to `added`. Returns how many matches were added. Does not set
// the message's account or range; the caller does.
int BuildMatches(const std::vector<std::string> &lines, uint32_t accountId, uint32_t begin, uint32_t end,
    const std::unordered_set<uint64_t> *skip, std::vector<uint64_t> *added,
    CMsgGCCStrike15_ClientDeepStats &message);

} // namespace GameStats
