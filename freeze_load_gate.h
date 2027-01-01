#pragma once

// Map loads are not freezes (21 Dec 2026). Plain logic only, no game calls,
// so tools/freeze_load_gate_tests.cpp can try every case.
//
// While a map or a recording loads the game draws no frame for a few seconds
// at a time. In the game tests of 21 Dec 2026 every load gave one to three
// "freeze:" lines of 2.8 to 6.3 s (the longest single stall in any of that
// day's logs was 7.9 s), and the first seconds after the game starts gave one
// more of 2.9 to 3.5 s. Nothing was wrong, but they used up the six reports a
// game and hid the real freezes among them.
//
// So the freeze watch asks the engine, every 10 ms, whether it is loading: the
// loading screen flag (what IVEngineClient::IsDrawingLoadingImage reads) or a
// connection that is not yet in the game (signon state 1 to 5, or 7 for a
// level change; 6 is in the game, 0 at the menu). A stall counts as a load if
//   * the engine said "loading" at any moment of it, or within
//     kAfterLoadMs before it began (the first picture of a new map can still
//     be on its way just after the loading screen goes), or
//   * it began within kStartupMs of the game's first frame (the menu loading).
// A stall that is a load is still watched, with longer limits:
//   * a report in gc_log only past kLoadReportFromMs (20 s, about two and a
//     half times the longest normal load stall seen), and
//   * a dump only past kLoadDumpMs (20 s, the same moment as the line, so a
//     player who closes a stuck loading screen still leaves one), or the player's own
//     freeze_dump_seconds if that is longer.
// So a load that really hangs is still caught, and every other stall keeps
// the old limits: a report past 2.5 s, a dump past freeze_dump_seconds.
//
// The game start freeze (about 1 start in 25 before the 20 Dec repair: the log
// stops at "steam.inf app id") happens before the first frame, before this
// watch starts. It was never caught here and nothing here changes it.
// SCREEN CHANGES (22 Dec 2026). A screen mode change (full screen to window
// and back, a new screen size) and coming back from alt-tab out of full screen
// make the game read every texture again, with no frame drawn: 8.6 s and
// 15 s in the test of 22 Dec, and the 15 s one saved a freeze file although
// nothing was wrong. The engine's loading signals stay off through it. So the
// watch also looks at the game's window every 10 ms (style, inner size,
// minimised: read straight from Windows, nothing is sent to the game's thread)
// and a change in any of them counts as "loading" for that look: going
// minimised and coming back are each a change, but the time spent minimised
// is not, so a real freeze while tabbed out is still reported at the normal
// limits (review of 22 Dec). The window changes as the mode change starts,
// before the textures are read, and a look that says "loading" also marks a
// stall already under way, so the whole stall gets the load limits (a line
// only past 20 s). ScreenChangeGate is that rule.
struct ScreenChangeGate
{
    struct Window
    {
        unsigned long style = 0;
        int width = 0;
        int height = 0;
        bool minimised = false;
        bool known = false; // false when the window could not be read
    };

    Window last;

    // True when this look should count as "loading": the window's style, size
    // or minimised state is not what it was at the last look. A look that
    // could not read the window says nothing and forgets the last one, so a
    // window found again is not taken for a change.
    bool Look(const Window &now)
    {
        if (!now.known)
        {
            last = Window{};
            return false;
        }
        const bool changed = last.known && (now.style != last.style || now.width != last.width ||
                                            now.height != last.height || now.minimised != last.minimised);
        last = now;
        return changed;
    }
};

// THE FIRST FRAME (23 Dec 2026). The watch starts from the Steam callback
// hook, and that same run of callbacks can take many seconds at start-up (the
// game setting up its graphics and the first inventory, slower still with a
// busy PC). The last frame the watch then sees is from the START of that run,
// so on 22 Dec at 23:36 it wrote "no frame for 20 s" one second after it came
// on, with a dump, although the game was only starting. So nothing counts as
// a freeze until the frame count has moved at least once after the watch
// started. A start that never gets that far is still noted, counted from the
// moment the watch came on (review of 23 Dec: a slow PC's first callbacks can
// take long, and the last frame before them says nothing): one plain line in
// gc_log at kNoFirstFrameLineMs (30 s, no dump, so a player who closes the game
// before 90 s still leaves a trace), and at kNoFirstFrameDumpMs (90 s) a line
// and a dump. The words are "stuck before the first frame", never "hung
// start", which is the name of the test 49 fault (before the watch exists).
// FirstFrameGate is that rule.
struct FirstFrameGate
{
    static constexpr unsigned kNoFirstFrameLineMs = 30000;
    static constexpr unsigned kNoFirstFrameDumpMs = 90000;

    enum class Note
    {
        None,
        Line, // a plain line in gc_log, no dump
        Dump, // a line and a dump
    };

    bool haveStart = false;
    unsigned startFrames = 0;
    bool seen = false; // a frame has been drawn since the watch started
    bool lineWritten = false;
    bool dumpWritten = false;

    // Every look, with the watch's frame count. True once a frame has been
    // drawn since the first look; from then on the normal freeze rules apply.
    bool Look(unsigned frames)
    {
        if (!haveStart)
        {
            haveStart = true;
            startFrames = frames;
        }
        else if (frames != startFrames)
        {
            seen = true;
        }
        return seen;
    }

    // Before the first frame only, with the time since the watch came on:
    // Line once at 30 s, Dump once at 90 s, None otherwise.
    Note Waiting(unsigned long long sinceWatchOnMs)
    {
        if (seen)
        {
            return Note::None;
        }
        if (!dumpWritten && sinceWatchOnMs >= kNoFirstFrameDumpMs)
        {
            dumpWritten = true;
            lineWritten = true;
            return Note::Dump;
        }
        if (!lineWritten && sinceWatchOnMs >= kNoFirstFrameLineMs)
        {
            lineWritten = true;
            return Note::Line;
        }
        return Note::None;
    }
};

struct FreezeLoadGate
{
    static constexpr unsigned kReportFromMs = 2500;     // any other stall
    static constexpr unsigned kLoadReportFromMs = 20000; // a stall during a load
    static constexpr unsigned kLoadDumpMs = 20000; // same as the line: a player who closes a stuck load still leaves a dump
    static constexpr unsigned kAfterLoadMs = 3000;
    static constexpr unsigned kStartupMs = 10000;

    bool haveFirstFrame = false;
    unsigned long long firstFrameMs = 0;
    bool loadSeen = false;
    unsigned long long loadSeenMs = 0; // the last time the engine said "loading"
    bool stallIsLoad = false;

    // Every look of the watch thread (10 ms), before anything else, with the
    // time and what the engine says. hookStarted: a frame has been seen.
    void Look(unsigned long long nowMs, bool loading, bool hookStarted)
    {
        if (hookStarted && !haveFirstFrame)
        {
            haveFirstFrame = true;
            firstFrameMs = nowMs;
        }
        if (loading)
        {
            loadSeen = true;
            loadSeenMs = nowMs;
            stallIsLoad = true; // also marks a stall already under way
        }
    }

    // A stall has begun: no frame since lastFrameMs.
    void StallBegins(unsigned long long lastFrameMs)
    {
        stallIsLoad = (loadSeen && lastFrameMs <= loadSeenMs + kAfterLoadMs) ||
                      (haveFirstFrame && lastFrameMs <= firstFrameMs + kStartupMs);
    }

    // The stall has ended (frames came back).
    void StallEnds()
    {
        stallIsLoad = false;
    }

    unsigned ReportFromMs() const
    {
        return stallIsLoad ? kLoadReportFromMs : kReportFromMs;
    }

    // dumpMs: freeze_dump_seconds in ms (the player's setting, 12 s by default).
    unsigned long long DumpFromMs(unsigned long long dumpMs) const
    {
        return stallIsLoad && dumpMs < kLoadDumpMs ? kLoadDumpMs : dumpMs;
    }
};
