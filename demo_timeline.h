#pragma once

// ---------------------------------------------------------------------------
// KILLS, DEATHS AND ROUNDS ON THE REPLAY BAR (11 Dec 2026)
//
// Reads a match recording (.dem) and lists, by tick:
//   R  a round start (every round of the match, warm-up left out)
//   K  a kill by the player the bar is about
//   H  the same, a headshot
//   D  that player's death
//
// The player the bar is about ("the focus"), first that fits:
//   1. The Suspect in a Case Watch case (Steam account 100 in Steam's
//      test universe, which only cs_watch_anon.py gives out).
//   2. The person playing (their own Steam account), when they are in it.
//   3. Whoever made the recording (the name in the file header), for a
//      recording someone made in their own game.
//   Otherwise only the round marks.
//
// client_progress.cpp runs this on its own thread when a replay starts and
// hands the result to the replay bar (GC/tools/pbin_demo_ui.py) through the
// cs_tl_0 ... cs_tl_12 cvars. No Windows code here, so it is tested on Linux
// with real recordings (tools/run_demo_timeline_tests.sh).
//
// The file is read a frame at a time: a recording can be 300 MB and the game
// is a 32-bit program that is already short of memory.
// ---------------------------------------------------------------------------

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace DemoTimeline
{
enum class Focus
{
    None,
    Suspect,
    Own,
    Recorder,
};

struct Mark
{
    char kind; // R, K, H or D
    int tick;
};

struct Result
{
    bool ok = false;
    std::string error;
    int totalTicks = 0;     // the end of the timeline (the file header's tick count, or the last tick)
    float seconds = 0;      // the file header's length
    Focus focus = Focus::None;
    std::vector<Mark> marks; // by tick
};

// file: open for reading in binary. ownAccount: the player's Steam account
// id (the low 32 bits of the Steam id), 0 when not known.
Result Read(FILE *file, uint32_t ownAccount);

// The cvar texts. [0] is "<serial>|<slots after it>|<focus letter n s o r>";
// then the marks, each a letter and four digits: the place on the timeline
// in ten-thousandths (0000 to 9999). At most perSlot characters a slot.
std::vector<std::string> Encode(const Result &result, unsigned serial, size_t maxSlots, size_t perSlot);
} // namespace DemoTimeline
