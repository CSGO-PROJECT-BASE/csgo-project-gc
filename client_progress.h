#pragma once

// ---------------------------------------------------------------------------
// XP and ratings inside the player's game (2 Nov 2026). The game thread half.
//
// Three jobs, all in the 32-bit Windows game only (empty elsewhere):
//
//  1. RATINGS ON THE SCOREBOARD. The scoreboard reads each player's rank from
//     the player resource (C_CS_PlayerResource::m_iCompetitiveRanking). Our
//     servers never fill it, so it is always 0. Once a second this writes
//     each player's CS:GO Project rating into it, so the scoreboard's rank
//     column (changed by GC/tools/pbin_ranks_xp.py) can show "B2 · 1640".
//     The ratings come from the host through the GC (ClientGC::RequestRatings);
//     the players to ask about come from here (TakeWantedPlayers). Nothing is
//     written while a demo plays: Case Watch reviews must stay anonymous.
//     13 Dec 2026: a lost answer is asked again after 15 s, and a blank one
//     (placements, or a failed lookup) up to three more times, 30 s apart.
//
//  2. THE END OF THE MATCH. When the game says the match is over
//     (cs_win_panel_match), the GC is told (TakeMatchEnded) so it can ask the
//     host for the XP and rating change and send the game the two messages a
//     real server would have: CS_UM_XpUpdate (65, the XP screen) and
//     CS_UM_ServerRankUpdate (52, the rating screen).
//
//  3. Handing those messages to the game, on the game's own thread, the same
//     way client_winchance.cpp hands it the win chance graph
//     (CHLClient::DispatchUserMessage).
// ---------------------------------------------------------------------------

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace ClientProgress
{
// Every frame, from steam_hook.cpp (game thread).
void Update();

// --- called from the GC worker thread ---
// Ratings by 64-bit Steam id. 0 means "show nothing" (placements or unknown).
void SetRatings(const std::vector<std::pair<uint64_t, int>> &ratings);
// Players seen in the match that the GC has not asked about yet.
std::vector<uint64_t> TakeWantedPlayers();
// True in a Wingman match (16 Dec 2026): the scoreboard then asks the host
// for Wingman ratings. Always false off the 32-bit Windows game.
bool WantWingman();
// True once after each match end.
bool TakeMatchEnded();
// True while the game is playing a demo (nothing is shown then).
bool PlayingDemo();
// A user message for the game, sent on the next frame.
void QueueUserMessage(int type, const std::string &bytes);
// The after-match coach for the stats screen (2 Nov 2026): one hex string per
// cvar slot (cs_coach_0, cs_coach_1 ...), from the launcher's "Q" lines. Put
// into the cvars on the game thread; the stats screen reads them
// (GC/tools/pbin_stats.py). The launcher makes the cvars at start-up.
void SetCoach(const std::vector<std::string> &slots);
// Honour duels (2 Nov 2026). The scoreboard's player menu writes what the
// player pressed into cs_duel_out ("c" + Steam id to challenge, "a" + duel id
// to accept; GC/tools/pbin_duel.py); the game thread reads it, empties it and
// queues it here for the GC to send on to the launcher.
std::vector<std::string> TakeDuelOut();
// The challenge waiting for this player, for the scoreboard's Accept button:
// "x" + hex of "steam id|duel id|name", or "" for none. Put into cs_duel_in
// on the game thread.
void SetDuelIn(const std::string &value);
// Armory and pass refusals (3 Dec 2026). A refused Armory buy or pass claim
// goes into the cs_armory_answer cvar as "x" + hex of "count|kind|reason"
// (kind 'a' for the Armory, 'p' for the pass; count goes up by one each time),
// so the page stops waiting the moment the host says no and shows why
// (GC/tools/pbin_operation.py). Before this the page rolled on for 25 s even
// when the host had refused in 42 ms. The page makes the cvar with setinfo;
// the value is put in on the game thread.
void SetOperationRefused(char kind, const std::string &reason);

// CASE WATCH IN THE WATCH TAB (8 Dec 2026, GC/tools/pbin_watch.py).
// The game's own Overwatch panel never shows in this game (client.dll's
// GetAssignedCaseDescription is empty for a client started -insecure), so
// the Watch tab's Case Watch panel and the main menu's pop-up are ours,
// fed through cvars the launcher makes at every start:
//   cs_watch_in    the case: "x" + hex of
//                  "count|case id|state|percent|message|file", state one of
//                  none, preparing, downloading, ready, error, sent.
//   cs_watch_out   what the panel pressed, emptied once read:
//                  "r<case>"                 the review started (the panel
//                                            runs playdemo itself)
//                  "v<case>:<a><w><o><g>"    the verdict, each 1 or 0 (aim,
//                                            wall, other, griefing)
//                  "s<case>"                 skip for now
//                  "l"                       the recordings list, please
//                  "p" + hex of the file     play this recording of mine
//   cs_watch_note  "x" + hex of "count|text": a message for the panel.
//   cs_rec_0 to cs_rec_29  the player's recordings, newest first: "x" + hex
//                  of "file|map|played at|seconds|bytes|flags" (flags: o own,
//                  g a server's recording, w still being recorded).
// While a review plays the view is kept locked on the Suspect.
constexpr int kRecordingSlots = 30;
std::vector<std::string> TakeWatchOut();
void SetWatchIn(const std::string &value);
void SetWatchNote(const std::string &value);
void SetRecordings(const std::vector<std::string> &slots);
// True from the moment a review starts until its recording stops.
bool Reviewing();

// CASE RECORDINGS ARE LOCKED ON THE SUSPECT (11 Dec 2026). Any recording
// whose player list has "The Suspect" with Steam account 100 (only
// cs_watch_anon.py makes those) is a Case Watch case, however it was
// started (the panel's Review button, the console, the launcher). While one
// plays, the view is put back on the Suspect in first person within a tenth
// of a second of any key or mouse button, and every half second anyway
// (spec_player "The Suspect"; spec_mode 4), with spec_lock_to_accountid 100
// and voice on. spec_lock_to_accountid alone never stopped the view being
// switched in a replay.
//
// KILLS, DEATHS AND ROUNDS ON THE REPLAY BAR (11 Dec 2026). When a replay
// starts, the file the game has open is found (the game's own open files,
// the one ending .dem) and read on a thread of its own (demo_timeline.cpp).
// The marks go into the cs_tl_0 ... cs_tl_12 cvars, made by the replay bar
// with setinfo (GC/tools/pbin_demo_ui.py). They are cleared when the replay
// stops. The player's own Steam account picks whose kills and deaths:
void SetOwnAccount(uint32_t account);
} // namespace ClientProgress
