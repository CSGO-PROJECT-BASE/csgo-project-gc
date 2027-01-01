// Tests for paused_frame_gate.h (21 Dec 2026): when the GC's picture work runs
// from a drawn picture instead of the Steam callbacks.
// Build: g++ -std=c++17 -I.. paused_frame_gate_tests.cpp (or cl /EHsc /I..)
#include "paused_frame_gate.h"
#include <cstdio>
#include <string>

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

// Plays a string of events: C = callbacks, D = a drawn picture. Counts how
// many times the picture path ran, and how often the callbacks left the work
// out. "ran" says, per event, who ran the work: c callbacks, d picture, - none.
struct Play
{
    int pictureRuns = 0;
    int skipped = 0;
    int asked = 0;
    std::string ran;
};

// Each event moves the clock on by stepMs (100 ms unless said, so the quarter
// second without callbacks has always passed by the third quiet picture).
static Play Run(const char *events, bool recording, unsigned stepMs = 100, unsigned startMs = 1000)
{
    PausedFrameGate gate;
    Play play;
    unsigned now = startMs;
    for (const char *e = events; *e; e++, now += stepMs)
    {
        if (*e == 'C')
        {
            const bool skip = gate.Callbacks(now);
            play.skipped += skip;
            play.ran += skip ? '-' : 'c';
        }
        else
        {
            const bool run = gate.DrawEnd(now, [&] {
                play.asked++;
                return recording;
            });
            play.pictureRuns += run;
            play.ran += run ? 'd' : '-';
        }
    }
    return play;
}

int main()
{
    // Normal play: callbacks every frame, one or two pictures a frame. Nothing changes.
    {
        const Play p = Run("CDCDCDCDCDCDCDCDCDCD", false);
        Check(p.pictureRuns == 0 && p.skipped == 0 && p.asked == 0, "normal play: picture path never runs, engine never asked");
        const Play q = Run("CDDCDDCDDCDD", true);
        Check(q.pictureRuns == 0 && q.skipped == 0 && q.asked == 0, "two pictures a frame in a recording: still nothing");
        const Play r = Run("DCDCDCDC", true);
        Check(r.pictureRuns == 0 && r.skipped == 0, "pictures before the callbacks each frame: nothing");
    }
    // Loading: many callbacks, no pictures. Never left out.
    {
        const Play p = Run("CCCCCCCCCC", true);
        Check(p.skipped == 0 && p.ran == "cccccccccc", "callbacks with no pictures: always run");
    }
    // Normal play but the callbacks stop (not a recording): nothing runs from pictures.
    {
        const Play p = Run("CDDDDDDDDDC", false);
        Check(p.pictureRuns == 0 && p.skipped == 0, "callbacks stop outside a recording: picture path stays off");
    }
    // A paused recording: from the third quiet picture on, every picture runs the work.
    {
        const Play p = Run("CDDDDDD", true);
        Check(p.ran == "c--dddd", "paused: runs from the third quiet picture on");
        Check(p.asked == 4, "paused: the engine is asked only from the third quiet picture");
    }
    // Carrying on: the first callbacks after a picture run leave the work out once.
    {
        const Play q = Run("CDDDDCDC", true);
        Check(q.ran == "c--dd--c", "carrying on: left out once, then as normal");
        Check(q.skipped == 1, "carrying on: exactly one run left out");
    }
    // Callbacks twice with nothing drawn after the picture path: only the first is left out.
    {
        const Play p = Run("CDDDCC", true);
        Check(p.ran == "c--d-c", "second callbacks run as normal");
    }
    // The recording ends after a picture run: the next picture does not run,
    // and the callbacks after it are not left out.
    {
        PausedFrameGate gate;
        gate.Callbacks(0);
        bool recording = true;
        auto ask = [&] { return recording; };
        gate.DrawEnd(100, ask);
        gate.DrawEnd(200, ask);
        const bool ran = gate.DrawEnd(300, ask);
        recording = false;
        const bool ranAfter = gate.DrawEnd(400, ask);
        Check(ran && !ranAfter && !gate.Callbacks(500), "recording ended: no run, no skip");
    }
    // Never twice in a row with nothing drawn between: check every short string of events.
    {
        bool everOk = true;
        for (int length = 1; length <= 12; length++)
        {
            for (int bits = 0; bits < (1 << length); bits++)
            {
                std::string events;
                for (int i = 0; i < length; i++)
                {
                    events += (bits >> i) & 1 ? 'D' : 'C';
                }
                const Play p = Run(events.c_str(), true);
                // between two runs of the work there must be a picture
                bool workSinceDraw = false;
                for (size_t i = 0; i < events.size(); i++)
                {
                    const bool work = p.ran[i] != '-';
                    if (events[i] == 'D')
                    {
                        // a picture run itself follows the picture
                        workSinceDraw = work;
                        continue;
                    }
                    if (work && workSinceDraw && i > 0 && p.ran[i - 1] == 'd')
                    {
                        everOk = false;
                    }
                    workSinceDraw = work ? true : workSinceDraw;
                }
                // and the callbacks are never left out unless the picture path ran just before
                for (size_t i = 0; i < events.size(); i++)
                {
                    if (events[i] == 'C' && p.ran[i] == '-')
                    {
                        size_t j = i;
                        while (j > 0 && events[j - 1] == 'C')
                        {
                            j--;
                        }
                        everOk = everOk && j > 0 && p.ran[j - 1] == 'd' && j == i;
                    }
                }
                const Play n = Run(events.c_str(), false);
                everOk = everOk && n.pictureRuns == 0 && n.skipped == 0;
            }
        }
        Check(everOk, "every order up to 12 events: no back-to-back run, no stray skip, nothing outside a recording");
    }
    // NORMAL PLAYBACK (21 Dec 2026, as measured in the game): the callbacks
    // come once per recorded tick, 128 a second, while 300 to 450 pictures
    // a second are drawn, so 3 to 6 pictures in a row have no callbacks.
    // The picture path must never run, and the engine is never asked.
    {
        PausedFrameGate gate;
        int runs = 0, skips = 0, asked = 0;
        auto ask = [&] {
            asked++;
            return true;
        };
        // 10 seconds at 1 ms steps: callbacks every 8 ms, a picture every 2 ms
        for (unsigned t = 0; t < 10000; t++)
        {
            if (t % 8 == 0)
            {
                skips += gate.Callbacks(t);
            }
            if (t % 2 == 1)
            {
                runs += gate.DrawEnd(t, ask);
            }
        }
        Check(runs == 0 && skips == 0 && asked == 0, "normal playback, 4 pictures per tick: picture path never runs");
    }
    // The Montage Maker's slow stretch (demo_timescale 0.2): callbacks every
    // 40 ms, 16 to 20 pictures between them. Still never.
    {
        PausedFrameGate gate;
        int runs = 0;
        for (unsigned t = 0; t < 10000; t++)
        {
            if (t % 40 == 0)
            {
                gate.Callbacks(t);
            }
            if (t % 3 == 1)
            {
                runs += gate.DrawEnd(t, [] { return true; });
            }
        }
        Check(runs == 0, "slow playback at 0.2: picture path never runs");
    }
    // A pause in the middle of playback: nothing for the first quarter
    // second, then every picture until the callbacks come back, then one
    // callbacks run left out, then normal again.
    {
        PausedFrameGate gate;
        int before = 0, early = 0, during = 0, skips = 0, after = 0;
        for (unsigned t = 0; t < 1000; t++) // playing
        {
            if (t % 8 == 0)
                gate.Callbacks(t);
            if (t % 2 == 1)
                before += gate.DrawEnd(t, [] { return true; });
        }
        // last callbacks at 992; paused from 1000 to 3000
        for (unsigned t = 1001; t < 3000; t += 2)
        {
            const bool run = gate.DrawEnd(t, [] { return true; });
            (t - 992 < PausedFrameGate::kQuietMs ? early : during) += run;
        }
        skips += gate.Callbacks(3000);
        for (unsigned t = 3001; t < 4000; t++) // playing again
        {
            if (t % 8 == 0)
                skips += gate.Callbacks(t);
            if (t % 2 == 1)
                after += gate.DrawEnd(t, [] { return true; });
        }
        Check(before == 0 && early == 0, "pause: nothing before the quarter second");
        Check(during > 800, "pause: every picture after the quarter second runs the work");
        Check(skips == 1 && after == 0, "pause ends: one callbacks run left out, then normal");
    }
    // The clock wrapping round (GetTickCount after 49 days) changes nothing.
    {
        const Play p = Run("CDDDDDD", true, 100, 0xFFFFFF00u);
        Check(p.ran == "c--dddd", "clock wrapping round: same as ever");
        const Play q = Run("CDDDDDD", true, 30, 0xFFFFFF00u);
        Check(q.ran == "c------", "clock wrapping round, pictures 30 ms apart: under a quarter second, nothing");
    }
    // Pictures before the callbacks have ever run (the game starting): nothing.
    {
        const Play p = Run("DDDDDD", true);
        Check(p.pictureRuns == 0 && p.asked == 0, "no callbacks yet: picture path stays off");
    }
    std::printf("%d passed, %d failed\n", s_passed, s_failed);
    return s_failed ? 1 : 0;
}
