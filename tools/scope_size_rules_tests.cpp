// Tests for scope_size_rules.h (26 Dec 2026). Build from the GC folder's tools folder with any C++17 compiler.
#include "../scope_size_rules.h"
#include <cstdio>
using namespace ScopeSize;
static int s_run, s_failed;
static void Expect(bool ok, const char *what)
{
    s_run++;
    if (!ok) { s_failed++; std::printf("FAIL: %s\n", what); }
}
static Look Full(uint32_t now, int w = 1920, int h = 1080) { return { now, true, w, h, w, h, 0, 0, w, h }; }
static Look Small(uint32_t now, int w = 1920, int h = 1080) { return { now, true, w, h, w, h, 0, 0, w * 3 / 4, h }; }
// looks every 250 ms from 'from'; answers after how many ms the first "put right" came, or -1
template <typename F> static int First(Judge &j, uint32_t from, int looks, F make)
{
    for (int i = 0; i < looks; i++)
        if (j.Decide(make(from + 250u * i))) return 250 * i;
    return -1;
}
int main()
{
    { Judge j; Expect(First(j, 0, 4000, [](uint32_t t) { return Full(t); }) == -1, "a full frame is never touched"); }
    { Judge j; Expect(First(j, 0, 40, [](uint32_t t) { return Small(t); }) == 1250, "a small frame: after the calm second and two looks"); }
    { Judge j; First(j, 0, 20, [](uint32_t t) { return Full(t); });
      Expect(First(j, 5000, 40, [](uint32_t t) { return Small(t); }) == 250, "in a calm map: at the second wrong look"); }
    { Judge j; First(j, 0, 20, [](uint32_t t) { return Full(t); });
      Expect(!j.Decide(Small(5000)) && !j.Decide(Full(5250)) && !j.Decide(Small(5500)), "one wrong look alone does nothing"); }
    { Judge j; First(j, 0, 20, [](uint32_t t) { return Full(t); }); // screen changes, the frame is late
      Look late = { 5000, true, 1280, 960, 1280, 960, 0, 0, 1920, 1080 };
      Expect(!j.Decide(late), "a new resolution is not fought");
      late.now = 5750; Expect(!j.Decide(late), "nor within the second after it");
      Expect(First(j, 6000, 10, [](uint32_t t) { return Full(t, 1280, 960); }) == -1, "the game did it itself: nothing"); }
    { Judge j; Expect(First(j, 0, 40, [](uint32_t t) { return Small(t, t % 500 ? 1920 : 1280, 1080); }) == -1, "a screen that keeps changing: never"); }
    { Judge j; Expect(First(j, 0, 40, [](uint32_t t) { Look l = Small(t); l.inMap = false; return l; }) == -1, "not in a map: never"); }
    { Judge j; First(j, 0, 20, [](uint32_t t) { return Full(t); }); Look l = Small(5000); l.inMap = false; j.Decide(l);
      Expect(First(j, 5250, 40, [](uint32_t t) { return Small(t); }) == 1250, "after a map load the second starts again"); }
    { Judge j; Expect(First(j, 0, 40, [](uint32_t t) { return Look{ t, true, 0, 0, 0, 0, 0, 0, 5, 5 }; }) == -1, "no screen size: never"); }
    { Judge j; Expect(First(j, 0, 40, [](uint32_t t) { return Look{ t, true, 160, 28, 160, 28, 0, 0, 5, 5 }; }) == -1, "a window put away: never"); }
    { Judge j; Expect(First(j, 0, 40, [](uint32_t t) { return Look{ t, true, 1920, 1080, 1920, 1080, 0, 0, 0, 0 }; }) == 1250, "a frame with no size is put right"); }
    { Judge j; Expect(First(j, 0, 40, [](uint32_t t) { return Look{ t, true, 1920, 1080, 1920, 1080, 240, 0, 1920, 1080 }; }) == 1250, "a frame in the wrong place is put right"); }
    { Judge j; Expect(First(j, 0xFFFFFE00u, 40, [](uint32_t t) { return Small(t); }) == 1250, "the clock running over changes nothing"); }
    { Judge j; int n = 0; for (int i = 0; i < 40; i++) n += j.Decide(Small(250u * i)); Expect(n == 18, "undone every time: put right at every second look"); }
    { Judge j; Expect(First(j, 0, 40, [](uint32_t t) { return Look{ t, true, 512, 512, 1920, 1080, 0, 0, 1920, 1080 }; }) == -1, "drawing into a smaller picture: a full frame is never cut"); }
    { Judge j; Expect(First(j, 0, 40, [](uint32_t t) { return Look{ t, true, 512, 512, 1920, 1080, 0, 0, 512, 512 }; }) == -1, "the two sizes differ: never, also with a wrong frame"); }
    { Judge j; First(j, 0, 20, [](uint32_t t) { return Full(t); }); j.Decide(Look{ 5000, true, 512, 512, 1920, 1080, 0, 0, 512, 512 });
      Expect(First(j, 5250, 40, [](uint32_t t) { return Small(t); }) == 1250, "after a smaller picture the second starts again"); }
    Expect(!WholeScreen(1920, 1080, 1920, 1200) && !WholeScreen(100, 100, 100, 100) && WholeScreen(1280, 960, 1280, 960), "whole screen means both sizes the same");
    std::printf("%d run, %d failed\n", s_run, s_failed);
    return s_failed != 0;
}
