// Tests for freeze_load_gate.h (21 Dec 2026): map loads are not reported as
// freezes, real freezes still are, and a load that really hangs is still caught.
// Build: g++ -std=c++17 -I.. freeze_load_gate_tests.cpp (or cl /EHsc /I..)
//
// Each case plays the watch thread's looks every 10 ms, as client_freeze_watch.cpp
// does: frames drawn or not, the engine loading or not, and says what the watch
// would have written: reports (a "freeze:" line) and dumps.
#include "freeze_load_gate.h"
#include <cstdio>
#include <vector>

static int s_failed, s_passed;

static void Check(bool ok, const char *what)
{
    if (ok)
    {
        s_passed++;
    }
    else
    {
        s_failed++;
        std::printf("FAIL: %s\n", what);
    }
}

// One stretch of time: ms long, drawing frames or not, engine loading or not.
struct Part
{
    unsigned ms;
    bool drawing;
    bool loading;
};

struct Result
{
    int reports = 0;
    int dumps = 0;
    unsigned longestStall = 0;
    int stuckLines = 0; // "stuck before the first frame?" lines (no dump)
    int stuckDumps = 0; // "STUCK BEFORE THE FIRST FRAME" with a dump
};

// The same order of steps as Watch() in client_freeze_watch.cpp. The game's
// first frame comes at startMs; parts follow. dumpMs: freeze_dump_seconds.
// staleMs (23 Dec 2026): how old the last frame already is when the watch
// starts (the watch is started from inside a long run of Steam callbacks).
static Result Play(const std::vector<Part> &parts, unsigned long long startMs = 100000, unsigned long long dumpMs = 12000,
    unsigned long long staleMs = 0)
{
    FreezeLoadGate load;
    FirstFrameGate first;
    unsigned frames = 0;
    Result result;
    unsigned long long now = startMs;
    const unsigned long long watchOn = startMs; // the watch comes on at the start of the play
    unsigned long long last = startMs - staleMs; // the last frame
    bool inStall = false;
    unsigned long long stallFrom = 0, stallLongest = 0;
    bool dumped = false;
    for (const Part &part : parts)
    {
        for (unsigned t = 0; t < part.ms; t += 10)
        {
            now += 10;
            if (part.drawing)
            {
                last = now;
                frames++;
            }
            const bool seen = first.Look(frames);
            load.Look(now, part.loading, seen);
            if (!seen)
            {
                const FirstFrameGate::Note note = first.Waiting(now - watchOn);
                if (note == FirstFrameGate::Note::Line)
                {
                    result.stuckLines++;
                }
                else if (note == FirstFrameGate::Note::Dump)
                {
                    result.stuckDumps++;
                    result.dumps++;
                }
                continue;
            }
            if (inStall && part.drawing)
            {
                if (stallLongest >= load.ReportFromMs())
                {
                    result.reports++;
                }
                inStall = false;
                stallLongest = 0;
                dumped = false;
                load.StallEnds();
            }
            if (now - last < 1000)
            {
                continue;
            }
            if (!inStall)
            {
                inStall = true;
                stallFrom = last;
                load.StallBegins(last);
            }
            stallLongest = now - last;
            if (stallLongest > result.longestStall)
            {
                result.longestStall = static_cast<unsigned>(stallLongest);
            }
            if (stallLongest >= load.DumpFromMs(dumpMs) && !dumped)
            {
                dumped = true;
                result.dumps++;
            }
        }
    }
    (void)stallFrom;
    return result;
}

int main()
{
    // The game's start: 20 s of play first so the start-up window is over,
    // unless the case is about the start.
    const Part warm = { 20000, true, false };

    // A normal map load as seen on 21 Dec: loading screen, stalls of 4.5 and
    // 6.3 s with a few loading pictures between them.
    {
        Result r = Play({ warm, { 500, true, true }, { 4500, false, true }, { 300, true, true }, { 6300, false, true },
                          { 500, true, true }, { 5000, true, false } });
        Check(r.reports == 0, "normal map load: no freeze line");
        Check(r.dumps == 0, "normal map load: no dump");
    }
    // The last stall of a load ends just as the loading flag goes off.
    {
        Result r = Play({ warm, { 200, true, true }, { 5500, false, true }, { 2000, true, false } });
        Check(r.reports == 0, "load whose last stall ends as loading ends: no line");
    }
    // The first world picture still on its way just after the loading screen
    // went: a 4 s stall starting 1 s after the flag went off.
    {
        Result r = Play({ warm, { 3000, true, true }, { 1000, true, false }, { 4000, false, false }, { 2000, true, false } });
        Check(r.reports == 0, "stall right after a load (within 3 s): no line");
    }
    // The menu loading just after the first frame: 3.5 s, engine not "loading".
    {
        Result r = Play({ { 500, true, false }, { 3500, false, false }, { 5000, true, false } });
        Check(r.reports == 0, "start-up stall in the first 10 s: no line");
    }

    // Real freezes in play are reported exactly as before.
    {
        Result r = Play({ warm, { 3000, false, false }, { 1000, true, false } });
        Check(r.reports == 1, "3 s freeze in play: one line");
        Check(r.dumps == 0, "3 s freeze in play: no dump");
    }
    {
        Result r = Play({ warm, { 2600, false, false }, { 1000, true, false } });
        Check(r.reports == 1, "2.6 s freeze in play: one line (limit 2.5 s as before)");
    }
    {
        Result r = Play({ warm, { 2000, false, false }, { 1000, true, false } });
        Check(r.reports == 0, "2 s stall in play: no line, as before");
    }
    {
        Result r = Play({ warm, { 13000, false, false }, { 1000, true, false } });
        Check(r.reports == 1 && r.dumps == 1, "13 s freeze in play: line and dump at 12 s, as before");
    }
    // A freeze in play long after a load (more than 3 s after) is a freeze.
    {
        Result r = Play({ warm, { 3000, true, true }, { 4000, true, false }, { 3000, false, false }, { 1000, true, false } });
        Check(r.reports == 1, "freeze 4 s after a load ended: one line");
    }
    // A freeze after the start-up window is a freeze.
    {
        Result r = Play({ { 11000, true, false }, { 3000, false, false }, { 1000, true, false } });
        Check(r.reports == 1, "freeze 11 s after the first frame: one line");
    }

    // A load that really hangs is still caught.
    {
        Result r = Play({ warm, { 500, true, true }, { 25000, false, true }, { 1000, true, false } });
        Check(r.reports == 1, "25 s hang in a load: one line");
        Check(r.dumps == 1, "25 s hang in a load: one dump (at 20 s)");
    }
    {
        Result r = Play({ warm, { 500, true, true }, { 31000, false, true } });
        Check(r.dumps == 1, "hang in a load that never ends: dump");
    }
    {
        Result r = Play({ warm, { 500, true, true }, { 19000, false, true }, { 1000, true, false } });
        Check(r.reports == 0 && r.dumps == 0, "19 s load stall: nothing (under 20 s)");
    }
    {
        Result r = Play({ { 500, true, false }, { 40000, false, false } });
        Check(r.dumps == 1, "hang at start-up after the first frame: dump");
    }
    // A player stuck on a loading screen who closes the game at 21 s (the
    // review of 21 Dec): the dump is already written. At 19 s: nothing yet.
    {
        Result r = Play({ warm, { 500, true, true }, { 21000, false, true } });
        Check(r.dumps == 1, "stuck load closed at 21 s: dump already written");
    }
    {
        Result r = Play({ warm, { 500, true, true }, { 19500, false, true } });
        Check(r.dumps == 0, "load stall of 19.5 s: no dump");
    }
    // Dump and line at the same moment for a load.
    Check(FreezeLoadGate::kLoadDumpMs == FreezeLoadGate::kLoadReportFromMs, "load dump comes with the load line (20 s)");
    {
        FreezeLoadGate g;
        g.stallIsLoad = true;
        Check(g.DumpFromMs(12000) == 20000, "load with freeze_dump_seconds 12: dump at 20 s");
    }
    // The player's freeze_dump_seconds longer than 30 s is kept for loads too.
    {
        Result r = Play({ warm, { 500, true, true }, { 45000, false, true } }, 100000, 60000);
        Check(r.dumps == 0, "freeze_dump_seconds 60: no dump at 45 s in a load");
    }
    // The engine starts loading in the middle of a stall (signal comes late):
    // the stall becomes a load.
    {
        Result r = Play({ warm, { 2000, false, false }, { 3000, false, true }, { 1000, true, true } });
        Check(r.reports == 0, "loading seen part way into a stall: no line");
    }
    // Loading in one stall does not carry on to a later real freeze.
    {
        Result r = Play({ warm, { 200, true, true }, { 5000, false, true }, { 10000, true, false }, { 3000, false, false },
                          { 1000, true, false } });
        Check(r.reports == 1, "load, 10 s play, freeze: only the freeze gets a line");
    }
    // The limits themselves.
    Check(FreezeLoadGate::kLoadReportFromMs >= 2 * 7900, "load report limit at least twice the longest load stall seen (7.9 s)");
    Check(FreezeLoadGate().DumpFromMs(12000) == 12000, "not a load: dump at freeze_dump_seconds");

    // THE FIRST FRAME (23 Dec 2026). The false dump of 22 Dec 23:36: the
    // watch came on with the last frame already 20 s old, the next frame 1.5 s later.
    {
        Result r = Play({ { 1500, false, false }, { 20000, true, false } }, 100000, 12000, 20000);
        Check(r.reports == 0 && r.dumps == 0 && r.stuckLines == 0 && r.stuckDumps == 0,
            "watch starts 20 s after the last frame: no line, no dump");
    }
    {
        // slow first frame with a busy PC: 30 s more before it
        Result r = Play({ { 30000, false, false }, { 20000, true, false } }, 100000, 12000, 20000);
        Check(r.reports == 0 && r.dumps == 0, "first frame 50 s after the last one: no freeze line");
    }
    {
        // a start that never draws: one line at 30 s, one line and dump at 90 s
        Result r = Play({ { 200000, false, false } }, 100000, 12000, 0);
        Check(r.stuckLines == 1 && r.stuckDumps == 1 && r.dumps == 1 && r.reports == 0,
            "no frame at all: a line at 30 s and a dump at 90 s, nothing else");
    }
    {
        // the player closes the game at 40 s: the line is already written
        Result r = Play({ { 40000, false, false } }, 100000, 12000, 0);
        Check(r.stuckLines == 1 && r.dumps == 0, "closed at 40 s with no frame: the 30 s line is there, no dump");
    }
    {
        Result r = Play({ { 85000, false, false }, { 5000, true, false } }, 100000, 12000, 0);
        Check(r.stuckLines == 1 && r.stuckDumps == 0 && r.dumps == 0, "first frame at 85 s: the line only, no dump");
    }
    {
        Result r = Play({ { 25000, false, false }, { 5000, true, false } }, 100000, 12000, 0);
        Check(r.stuckLines == 0 && r.dumps == 0, "first frame at 25 s: nothing");
    }
    {
        // the review's case: last frame 100 s old when the watch comes on (slow first callbacks)
        Result r = Play({ { 20000, false, false }, { 5000, true, false } }, 200000, 12000, 100000);
        Check(r.stuckDumps == 0 && r.stuckLines == 0 && r.dumps == 0,
            "last frame 100 s old at watch on, first frame 20 s later: nothing (counted from the watch)");
    }
    {
        // after the first frame the normal rules apply at once (10 s start-up grace, then 2.5 s)
        Result r = Play({ { 1000, false, false }, { 15000, true, false }, { 3000, false, false }, { 1000, true, false } },
            100000, 12000, 20000);
        Check(r.reports == 1, "freeze 15 s after the first frame: one line");
        Result g = Play({ { 1000, false, false }, { 2000, true, false }, { 13000, false, false }, { 1000, true, false } },
            100000, 12000, 20000);
        Check(g.reports == 0 && g.dumps == 0, "13 s stall 2 s after the first frame: start-up limits (20 s), nothing");
        Result h = Play({ { 1000, false, false }, { 2000, true, false }, { 25000, false, false }, { 1000, true, false } },
            100000, 12000, 20000);
        Check(h.reports == 1 && h.dumps == 1, "25 s stall 2 s after the first frame: line and dump");
    }
    {
        FirstFrameGate g;
        Check(!g.Look(5) && !g.Look(5), "first frame gate: same count is not a frame");
        Check(g.Waiting(29999) == FirstFrameGate::Note::None && g.Waiting(30000) == FirstFrameGate::Note::Line &&
                  g.Waiting(60000) == FirstFrameGate::Note::None,
            "first frame gate: line once, at 30 s");
        Check(g.Waiting(89999) == FirstFrameGate::Note::None && g.Waiting(90000) == FirstFrameGate::Note::Dump &&
                  g.Waiting(120000) == FirstFrameGate::Note::None,
            "first frame gate: dump once, at 90 s");
        FirstFrameGate late;
        late.Look(0);
        Check(late.Waiting(95000) == FirstFrameGate::Note::Dump && late.Waiting(96000) == FirstFrameGate::Note::None,
            "first frame gate: first look already past 90 s gives the dump alone, once");
        Check(g.Look(6) && g.Look(6), "first frame gate: a count that moves is the first frame, and stays seen");
        FirstFrameGate h;
        h.Look(0);
        h.Look(1);
        Check(h.Waiting(200000) == FirstFrameGate::Note::None, "first frame gate: nothing after the first frame");
    }

    // SCREEN CHANGES (22 Dec 2026): a window change seen for one look counts
    // as loading, as client_freeze_watch.cpp passes it to Look.
    {
        // the 15 s window mode change of 22 Dec: the window changes, then no frame for 15 s
        Result r = Play({ warm, { 10, true, true }, { 15000, false, false }, { 2000, true, false } });
        Check(r.reports == 0 && r.dumps == 0, "15 s screen mode change: no line, no dump");
    }
    {
        // the change is seen 1 s into the stall (window moved a moment late)
        Result r = Play({ warm, { 1000, false, false }, { 10, false, true }, { 14000, false, false }, { 1000, true, false } });
        Check(r.reports == 0, "screen change seen part way into the stall: no line");
    }
    {
        Result r = Play({ warm, { 10, true, true }, { 25000, false, false }, { 1000, true, false } });
        Check(r.reports == 1 && r.dumps == 1, "screen change that hangs 25 s: line and dump (at 20 s)");
    }
    {
        // a real freeze 5 s after a screen change is still a freeze
        Result r = Play({ warm, { 10, true, true }, { 5000, true, false }, { 3000, false, false }, { 1000, true, false } });
        Check(r.reports == 1, "freeze 5 s after a screen change: one line");
    }
    {
        // a real freeze while tabbed out: minimised 10 s before it, frames on
        Result r = Play({ warm, { 10, true, true }, { 10000, true, false }, { 3000, false, false }, { 1000, true, false } });
        Check(r.reports == 1, "freeze while tabbed out, 10 s after going minimised: one line");
        Result d = Play({ warm, { 10, true, true }, { 10000, true, false }, { 13000, false, false }, { 1000, true, false } });
        Check(d.dumps == 1, "13 s freeze while tabbed out: dump at 12 s, as in play");
    }
    {
        ScreenChangeGate g;
        ScreenChangeGate::Window w;
        w.known = true;
        w.style = 0x14CA0000;
        w.width = 1920;
        w.height = 1080;
        Check(!g.Look(w), "screen gate: first look is not a change");
        Check(!g.Look(w), "screen gate: same window is not a change");
        ScreenChangeGate::Window small = w;
        small.width = 1280;
        small.height = 720;
        Check(g.Look(small), "screen gate: new size is a change");
        Check(!g.Look(small), "screen gate: and only once");
        ScreenChangeGate::Window windowed = small;
        windowed.style = 0x16CF0000;
        Check(g.Look(windowed), "screen gate: full screen to window is a change");
        ScreenChangeGate::Window minimised = windowed;
        minimised.minimised = true;
        Check(g.Look(minimised), "screen gate: going minimised (alt-tab out) is a change");
        Check(!g.Look(minimised), "screen gate: staying minimised is not");
        Check(g.Look(windowed), "screen gate: coming back from minimised is a change");
        Check(!g.Look(windowed), "screen gate: then quiet");
        Check(!g.Look(ScreenChangeGate::Window{}), "screen gate: window not readable says nothing");
        Check(!g.Look(windowed), "screen gate: window read again after that is not a change");
    }

    std::printf("%d passed, %d failed\n", s_passed, s_failed);
    return s_failed ? 1 : 0;
}
