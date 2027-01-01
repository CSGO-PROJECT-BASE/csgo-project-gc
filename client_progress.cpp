// Level, XP, rating and rank inside the running game: fills in what the menu
// and the scoreboard show. Its bigger parts are in the client_progress_ files.

#include "stdafx.h"
#include "client_progress.h"
#include "demo_timeline.h"
#include "platform.h"

#include <chrono>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

namespace
{
// Shared between the GC worker and the game thread.
std::mutex s_mutex;
std::unordered_map<uint64_t, int> s_ratings;   // what the host said
// 13 Dec 2026: who to ask about, and when. A player used to be asked about
// once per map, so one lost or blank answer left their scoreboard rank empty
// for the whole match. Now a player with no answer yet is asked again after
// kAskAgainNoAnswer, and a player whose answer was "show nothing" (placements,
// or a lookup that failed on the host) is asked again kBlankRetries more
// times, kAskAgainBlank apart. A real rating is never asked again that map.
struct RatingAsk
{
    std::chrono::steady_clock::time_point next; // ask again from this time
    int blanks = 0;                             // "show nothing" answers so far
    bool settled = false;                       // a real rating came, or we gave up
};
constexpr std::chrono::seconds kAskAgainNoAnswer{ 15 };
constexpr std::chrono::seconds kAskAgainBlank{ 30 };
constexpr int kBlankRetries = 3;
std::unordered_map<uint64_t, RatingAsk> s_asks;
std::vector<uint64_t> s_wanted;                // seen, due to be asked about
// 16 Dec 2026: the match is Wingman (game_type 0, game_mode 2), so the
// scoreboard asks for Wingman ratings instead of the 5v5 ones.
bool s_wingman;
std::vector<std::pair<int, std::string>> s_messages;
std::vector<std::string> s_coach;  // the after-match coach, one hex string per cvar slot
bool s_coachDirty;
std::vector<std::string> s_duelOut;  // pressed in the scoreboard, for the GC to send
std::string s_duelIn;                // for cs_duel_in
bool s_duelInDirty;
std::string s_opAnswer;              // for cs_armory_answer (3 Dec 2026)
bool s_opAnswerDirty;
unsigned s_opAnswerCount;
bool s_matchEnded;
bool s_playingDemo;
// Case Watch in the game's Watch tab (8 Dec 2026, see client_progress.h)
std::vector<std::string> s_watchOut; // pressed in the Watch tab, for the GC
// The three start dirty so every one of these cvars is found once soon
// after start-up, which also takes off the userinfo flag setinfo gave them
// (so they are never sent to a server).
std::string s_watchIn;               // for cs_watch_in
bool s_watchInDirty = true;
std::string s_watchNote;             // for cs_watch_note
bool s_watchNoteDirty = true;
std::vector<std::string> s_recSlots; // for cs_rec_0 ... (kRecSlots of them)
bool s_recDirty = true;
bool s_reviewing; // a case is being reviewed: the view stays on the Suspect
uint32_t s_ownAccount; // the player's Steam account, for whose kills the replay bar marks
// The replay bar's marks (11 Dec 2026): what cs_tl_0 ... should say. Written by
// the reading thread, put into the cvars on the game thread.
std::vector<std::string> s_timeline;
} // namespace

namespace ClientProgress
{

// Ratings by 64-bit Steam id. 0 means "show nothing" (placements or unknown).
void SetRatings(const std::vector<std::pair<uint64_t, int>> &ratings)
{
    std::lock_guard<std::mutex> lock(s_mutex);
    const auto now = std::chrono::steady_clock::now();
    for (const auto &rating : ratings)
    {
        int &stored = s_ratings[rating.first];
        if (rating.second > 0 || stored <= 0)
        {
            stored = rating.second; // a late blank never hides a rating already shown
        }
        RatingAsk &ask = s_asks[rating.first];
        if (rating.second > 0)
        {
            ask.settled = true;
        }
        else if (++ask.blanks > kBlankRetries)
        {
            ask.settled = true; // placements: nothing to show this map
        }
        else
        {
            ask.next = now + kAskAgainBlank;
        }
    }
}

bool WantWingman()
{
    std::lock_guard<std::mutex> lock(s_mutex);
    return s_wingman;
}

std::vector<uint64_t> TakeWantedPlayers()
{
    std::lock_guard<std::mutex> lock(s_mutex);
    std::vector<uint64_t> wanted;
    wanted.swap(s_wanted);
    return wanted;
}

bool TakeMatchEnded()
{
    std::lock_guard<std::mutex> lock(s_mutex);
    const bool ended = s_matchEnded;
    s_matchEnded = false;
    return ended;
}

bool PlayingDemo()
{
    std::lock_guard<std::mutex> lock(s_mutex);
    return s_playingDemo;
}

void QueueUserMessage(int type, const std::string &bytes)
{
    std::lock_guard<std::mutex> lock(s_mutex);
    if (s_messages.size() < 16)
    {
        s_messages.emplace_back(type, bytes);
    }
}

void SetCoach(const std::vector<std::string> &slots)
{
    std::lock_guard<std::mutex> lock(s_mutex);
    if (slots != s_coach)
    {
        s_coach = slots;
        s_coachDirty = true;
    }
}

std::vector<std::string> TakeDuelOut()
{
    std::lock_guard<std::mutex> lock(s_mutex);
    std::vector<std::string> out;
    out.swap(s_duelOut);
    return out;
}

void SetDuelIn(const std::string &value)
{
    std::lock_guard<std::mutex> lock(s_mutex);
    if (value != s_duelIn)
    {
        s_duelIn = value;
        s_duelInDirty = true;
    }
}

std::vector<std::string> TakeWatchOut()
{
    std::lock_guard<std::mutex> lock(s_mutex);
    std::vector<std::string> out;
    out.swap(s_watchOut);
    return out;
}

void SetWatchIn(const std::string &value)
{
    std::lock_guard<std::mutex> lock(s_mutex);
    if (value != s_watchIn)
    {
        s_watchIn = value;
        s_watchInDirty = true;
    }
}

void SetWatchNote(const std::string &value)
{
    std::lock_guard<std::mutex> lock(s_mutex);
    s_watchNote = value;
    s_watchNoteDirty = true;
}

void SetRecordings(const std::vector<std::string> &slots)
{
    std::lock_guard<std::mutex> lock(s_mutex);
    if (slots != s_recSlots)
    {
        s_recSlots = slots;
        s_recDirty = true;
    }
}

// NOT CONNECTED: nothing in this release calls this. It is here if you need it.
bool Reviewing()
{
    std::lock_guard<std::mutex> lock(s_mutex);
    return s_reviewing;
}

void SetOwnAccount(uint32_t account)
{
    std::lock_guard<std::mutex> lock(s_mutex);
    s_ownAccount = account;
}

void SetOperationRefused(char kind, const std::string &reason)
{
    // Kept short, and never cut in the middle of a UTF-8 letter: the page
    // decodes the text with decodeURIComponent, which refuses a broken one.
    size_t keep = reason.size() < 240 ? reason.size() : 240;
    while (keep > 0 && keep < reason.size() && (static_cast<unsigned char>(reason[keep]) & 0xC0) == 0x80)
    {
        --keep;
    }
    std::lock_guard<std::mutex> lock(s_mutex);
    ++s_opAnswerCount;
    const std::string text = std::to_string(s_opAnswerCount) + "|" + kind + "|" + reason.substr(0, keep);
    static const char kHex[] = "0123456789abcdef";
    std::string value = "x"; // never read by the engine as a number
    for (unsigned char c : text)
    {
        value += kHex[c >> 4];
        value += kHex[c & 15];
    }
    s_opAnswer = value;
    s_opAnswerDirty = true;
}

} // namespace ClientProgress

#if defined(_WIN32) && !defined(_WIN64)

#include <atomic>
#include <chrono>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <share.h>
#include <thread>
#include <windows.h>
#include "quick_table_look.h" // a look through the network tables without asking Windows (26 Dec 2026)

namespace
{

#include "client_progress_scoreboard_ratings.inc" // the scoreboard's ratings, the game's own objects, start-up, queued user messages

#include "client_progress_coach_cvars.inc" // the after-match coach's cvars, and finding and reading the launcher's cvars

#include "client_progress_duel_watch_armory.inc" // honour duels, Case Watch and the Armory answer, passed through cvars

#include "client_progress_watch_case_view.inc" // Case Watch: the view stays on the Suspect while a case is reviewed

#include "client_progress_replay_bar.inc" // the replay bar's kills, deaths and rounds, read from the demo file

// Hands the coach's lines for the last match to the menu.
void UpdateCoach()
{
    std::vector<std::string> slots;
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        if (!s_coachDirty)
        {
            return;
        }
        slots = s_coach;
    }
    if (PublishCoach(slots))
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        if (slots == s_coach)
        {
            s_coachDirty = false;
        }
        Platform::Print("coach: the stats screen has the last match's coach\n");
    }
}

} // namespace

namespace ClientProgress
{

// Called every tick: sets up once the game's DLL is there, then sends what is
// waiting.
void Update()
{
    static bool s_done;
    static bool s_enabled;
    static Clock::time_point s_next;
    const auto now = Clock::now();
    if (!s_done)
    {
        if (now < s_next)
        {
            return;
        }
        s_next = now + std::chrono::milliseconds{ 500 };
        HMODULE client = GetModuleHandleA("client.dll");
        if (!client || !GetModuleHandleA("engine.dll"))
        {
            return;
        }
        s_done = true;
        s_enabled = Install(client);
        return;
    }
    if (!s_enabled)
    {
        return;
    }
    SendQueued();
    UpdateOperationAnswer(); // every frame, so a refused Armory buy stops the page at once
    static Clock::time_point s_nextWatch;
    UpdateCaseLock(); // every frame, at most every 100 ms inside
    if (now >= s_nextWatch)
    {
        s_nextWatch = now + std::chrono::milliseconds{ 250 };
        UpdateWatch();
        UpdateTimeline();
    }
    if (now >= s_next)
    {
        s_next = now + std::chrono::seconds{ 1 };
        WriteRatings();
        UpdateCoach();
        UpdateDuel();
    }
}

} // namespace ClientProgress

#else // not the 32-bit Windows game

namespace ClientProgress
{
void Update()
{
}
} // namespace ClientProgress

#endif
