// Desk tests for fps_measure_rules.h (22 Dec 2026). No game needed. build.bat
// builds and runs them; "time" as the first word also times the per-picture work.
#include "../../fps_measure_rules.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <string>
#include <vector>

using namespace FpsMeasure;

static int s_checks, s_failed;
#define CHECK(x) \
    do \
    { \
        s_checks++; \
        if (!(x)) \
        { \
            s_failed++; \
            printf("FAILED line %d: %s\n", __LINE__, #x); \
        } \
    } while (0)

static bool Near(double got, double want, double share) { return std::fabs(got - want) <= want * share; }

// A pretend game: a clock in microseconds, pictures of a given length, and
// the look every 250 ms exactly as client_fps_measure.cpp does it.
struct Game
{
    Recorder recorder;
    int64_t us = 5000000000ll;
    uint32_t msOffset = 0;
    uint32_t lastLook = 0;
    State state;

    uint32_t Ms() const { return static_cast<uint32_t>(us / 1000) + msOffset; }
    void Picture(int64_t took)
    {
        us += took;
        recorder.Picture(us);
        if (Recorder::LookDue(Ms(), lastLook))
        {
            lastLook = Ms();
            recorder.Look(lastLook, state);
        }
    }
    void Play(double seconds, int64_t took)
    {
        const int64_t end = us + static_cast<int64_t>(seconds * 1e6);
        while (us < end)
        {
            Picture(took);
        }
    }
    double Live() const { return recorder.Get(kLive).totalUs / 1e6; }
    double Other() const { return recorder.Get(kOther).totalUs / 1e6; }
};

static Game InRound()
{
    Game game;
    game.state.inGame = true;
    game.state.inFront = true;
    game.state.roundLive = true;
    return game;
}

static void TestBuckets()
{
    uint32_t last = 0;
    bool rising = true, inside = true;
    for (uint32_t us = 256; us <= Counts::kFrozenUs; us += us / 200 + 1)
    {
        const uint32_t i = Counts::BucketOf(us);
        rising = rising && i >= last && i < Counts::kBuckets;
        inside = inside && Counts::LowEdge(i) <= us && us < Counts::LowEdge(i + 1);
        last = i;
    }
    CHECK(rising);
    CHECK(inside);
    CHECK(Counts::BucketOf(0) == 0);
    CHECK(Counts::BucketOf(255) == 0);
    CHECK(Counts::BucketOf(256) == 0);
    CHECK(Counts::BucketOf(0xFFFFFFFFu) == Counts::kBuckets - 1);
}

static void TestFigures()
{
    Counts none;
    CHECK(none.AverageTenths() == 0);
    CHECK(none.FpsTenthsAt(0.99) == 0);

    Counts even;
    for (int i = 0; i < 10000; i++)
    {
        even.Add(5000);
    }
    CHECK(even.AverageTenths() == 2000);
    CHECK(Near(even.FpsTenthsAt(0.5), 2000, 0.035));
    CHECK(Near(even.FpsTenthsAt(0.99), 2000, 0.035));

    // 98% at 5 ms, 2% at 20 ms: the slowest 1% are the 20 ms ones
    Counts mixed;
    for (int i = 0; i < 10000; i++)
    {
        mixed.Add(i % 50 == 0 ? 20000 : 5000);
    }
    CHECK(Near(mixed.AverageTenths(), 1e7 / 5300, 0.001));
    CHECK(Near(mixed.FpsTenthsAt(0.5), 2000, 0.035));
    CHECK(Near(mixed.FpsTenthsAt(0.99), 500, 0.035));

    // against a sorted list, with uneven pictures
    Counts uneven;
    std::vector<uint32_t> all;
    uint32_t seed = 12345;
    for (int i = 0; i < 50000; i++)
    {
        seed = seed * 1664525u + 1013904223u;
        const uint32_t us = 2000 + (seed >> 16) % 9000 + ((seed >> 8) % 70 == 0 ? 30000 : 0);
        all.push_back(us);
        uneven.Add(us);
    }
    std::sort(all.begin(), all.end());
    CHECK(Near(uneven.FpsTenthsAt(0.5), 1e7 / all[25000], 0.02));
    CHECK(Near(uneven.FpsTenthsAt(0.99), 1e7 / all[49500], 0.02));

    Counts slow;
    slow.Add(33000);
    slow.Add(33001);
    slow.Add(100000);
    slow.Add(100001);
    slow.Add(2000000);
    slow.Add(2000001);
    CHECK(slow.over33 == 4);
    CHECK(slow.over100 == 2);
    CHECK(slow.frozen == 1);
    CHECK(slow.pictures == 5);
    CHECK(slow.totalUs == 2266002);
}

static void TestCounted()
{
    Game game = InRound();
    game.Play(60, 5000);
    // the last second is still waiting, and the pictures before the first look
    CHECK(game.Live() > 58 && game.Live() < 59.5);
    CHECK(game.recorder.Get(kLive).AverageTenths() == 2000);
    CHECK(game.Other() == 0);
    CHECK(game.recorder.Get(kLive).over33 == 0);

    game.Picture(60000); // one hitch
    game.Play(3, 5000);
    CHECK(game.recorder.Get(kLive).over33 == 1);
    CHECK(game.recorder.Get(kLive).over100 == 0);

    game.recorder.Reset();
    CHECK(game.Live() == 0);
    game.Play(5, 5000);
    CHECK(game.Live() > 3);
}

static void TestSets()
{
    Game game = InRound();
    game.state.roundLive = false; // freeze time, warm-up, deathmatch
    game.Play(20, 4000);
    CHECK(game.Live() == 0);
    CHECK(game.Other() > 18);
    const double other = game.Other();
    game.state.roundLive = true;
    game.Play(30, 4000);
    game.state.roundLive = false;
    game.Play(5, 4000);
    CHECK(game.Live() > 29 && game.Live() <= 30.1);
    CHECK(game.Other() - other < 6.5); // the edges go to the other set, never to live
}

static void TestTabbedOut()
{
    Game game = InRound();
    game.Play(30, 5000);
    game.state.inFront = false;
    game.Play(20, 50000); // Windows slows a game that is not in front
    game.state.inFront = true;
    game.Play(30, 5000);
    CHECK(game.recorder.Get(kLive).over33 == 0);
    CHECK(game.Live() > 55 && game.Live() < 58);

    // the slow second just before the window changed is left out as well
    Game before = InRound();
    before.Play(30, 5000);
    before.Play(0.7, 70000);
    before.state.inFront = false;
    before.Play(5, 5000);
    before.state.inFront = true;
    before.Play(30, 5000);
    CHECK(before.recorder.Get(kLive).over33 == 0);
}

static void TestLoadsAndRecordings()
{
    Game game = InRound();
    game.state.inGame = false; // the menu
    game.Play(20, 3000);
    CHECK(game.Live() + game.Other() == 0);
    game.state.inGame = true;
    game.Play(9.5, 40000); // still settling
    CHECK(game.Live() + game.Other() == 0);
    game.Play(20, 5000);
    CHECK(game.recorder.Get(kLive).over33 <= 13); // only what fell after the ten seconds
    CHECK(game.Live() > 17);

    // tabbing out and back during the ten seconds does not shorten them
    Game tab = InRound();
    tab.state.inGame = false;
    tab.Play(2, 5000);
    tab.state.inGame = true;
    tab.Play(1, 5000);
    tab.state.inFront = false;
    tab.Play(1, 5000);
    tab.state.inFront = true;
    tab.Play(6, 5000);
    CHECK(tab.Live() + tab.Other() == 0);
    tab.Play(5, 5000);
    CHECK(tab.Live() > 0);

    Game recording = InRound();
    recording.state.recording = true;
    recording.Play(60, 3000);
    CHECK(recording.Live() + recording.Other() == 0);
}

static void TestOddities()
{
    // a freeze is counted by itself and does not touch the average
    Game game = InRound();
    game.Play(10, 5000);
    game.Picture(8000000);
    game.Play(10, 5000);
    CHECK(game.recorder.Get(kLive).frozen == 1);
    CHECK(game.recorder.Get(kLive).AverageTenths() == 2000);

    // the millisecond clock wraps round
    Game wrap = InRound();
    wrap.msOffset = 0xFFFFFFFFu - 5000000u - 15000u;
    wrap.Play(60, 5000);
    CHECK(wrap.Live() > 58);
    CHECK(wrap.recorder.Get(kLive).AverageTenths() == 2000);

    // faster than a batch can hold: left out, nothing overwritten
    Game quick = InRound();
    quick.Play(5, 300);
    CHECK(quick.Live() == 0);
    quick.Play(5, 5000);
    CHECK(quick.Live() > 3);

    // very slow PCs: one picture can be longer than the time between looks
    Game slow = InRound();
    slow.Play(120, 400000);
    CHECK(slow.recorder.Get(kLive).AverageTenths() == 25);
    CHECK(slow.Live() > 110);

    // a clock that is not in microseconds (Windows: 10,000,000 a second)
    Recorder ticks(10000000.0);
    State state;
    state.inGame = state.inFront = state.roundLive = true;
    int64_t at = 0;
    for (uint32_t i = 1; i <= 4000; i++)
    {
        at += 50000;
        ticks.Picture(at);
        if (i % 50 == 0)
        {
            ticks.Look(i * 5, state);
        }
    }
    CHECK(ticks.Get(kLive).AverageTenths() == 2000);

    // a clock that jumps back does no harm
    ticks.Picture(at - 1000000);
    CHECK(ticks.Get(kLive).over33 == 0);
}

static void TestGateAndSwitch()
{
    WriteGate gate;
    gate.Started(1000);
    CHECK(!gate.Due(100000, false));
    CHECK(!gate.Due(400000, true)); // never in a live round
    CHECK(gate.Due(400000, false));
    CHECK(!gate.Due(400250, false));
    CHECK(gate.Due(580000, false));

    CHECK(Wanted(1, "1", nullptr));
    CHECK(Wanted(2, "1", ""));
    CHECK(Wanted(1, "1", "0"));
    CHECK(!Wanted(0, "1", nullptr));
    CHECK(!Wanted(1, "0", nullptr));
    CHECK(!Wanted(1, "", nullptr));
    CHECK(!Wanted(1, nullptr, nullptr));
    CHECK(!Wanted(1, "1", "1"));
}

static void TestLine()
{
    char word[12];
    CleanWord("de_mirage", word, sizeof(word));
    CHECK(!strcmp(word, "de_mirage"));
    CleanWord("a b=c\n\"d\"", word, sizeof(word));
    CHECK(!strcmp(word, "a_b_c__d_"));
    CleanWord("a very long name", word, sizeof(word));
    CHECK(strlen(word) == 11);
    CleanWord("", word, sizeof(word));
    CHECK(!strcmp(word, "?"));
    CleanWord(nullptr, word, sizeof(word));
    CHECK(!strcmp(word, "?"));

    Counts live, other;
    for (int i = 0; i < 1000; i++)
    {
        live.Add(5000);
    }
    Result result;
    result.started = 1798000000;
    result.done = true;
    result.map = "de_mirage";
    result.width = 1920;
    result.height = 1080;
    result.leastFreeMb = 812;
    result.settings = "fps_max=300 mat_vsync=0";
    char line[900];
    const size_t length = WriteLine(line, sizeof(line), result, live, other);
    const std::string text = line;
    CHECK(length == text.size() && length > 0);
    CHECK(text.rfind("v=1 id=1798000000 done=1 map=de_mirage w=1920 h=1080 changed=0 free_mb=812 live_s=5 live_avg=2000 ", 0) == 0);
    CHECK(text.find(" other_s=0 other_avg=0 ") != std::string::npos);
    CHECK(text.size() > 23 && text.compare(text.size() - 23, 23, "fps_max=300 mat_vsync=0") == 0);
    CHECK(text.find('\n') == std::string::npos);
    for (size_t room = 1; room < length; room += 7)
    {
        std::vector<char> small(room + 1, '#');
        CHECK(WriteLine(small.data(), room, result, live, other) == 0);
        CHECK(small[room] == '#'); // nothing written past the end
    }

    // the longest there can be still fits the room the game side keeps
    Counts big;
    big.pictures = big.over33 = big.over100 = big.frozen = 0xFFFFFFFFu;
    big.totalUs = 4294967295000000ull;
    const std::string settings(319, 'x');
    const std::string map(47, 'm');
    result.settings = settings.c_str();
    result.map = map.c_str();
    result.leastFreeMb = 0xFFFFFFFFu;
    CHECK(WriteLine(line, sizeof(line), result, big, big) > 0);
}

static void TimeIt()
{
    static Recorder recorder(10000000.0);
    State state;
    state.inGame = state.inFront = state.roundLive = true;
    int64_t at = 0;
    uint32_t ms = 0;
    const int kPictures = 20000000;
    const auto began = std::chrono::steady_clock::now();
    for (int i = 0; i < kPictures; i++)
    {
        at += 25000; // 400 FPS
        recorder.Picture(at);
        if (i % 100 == 0)
        {
            ms += 250;
            recorder.Look(ms, state);
        }
    }
    const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - began).count() / kPictures;
    printf("the counting alone, looks included, no clock or Windows calls: %.1f ns a picture (%u counted)\n", ns,
        recorder.Get(kLive).pictures);
}

int main(int argc, char **argv)
{
    TestBuckets();
    TestFigures();
    TestCounted();
    TestSets();
    TestTabbedOut();
    TestLoadsAndRecordings();
    TestOddities();
    TestGateAndSwitch();
    TestLine();
    printf("room in memory: %u bytes\n", static_cast<unsigned>(sizeof(Recorder)));
    CHECK(sizeof(Recorder) < 16 * 1024);
    printf("%d checks, %d failed\n", s_checks, s_failed);
    if (argc > 1 && !strcmp(argv[1], "time"))
    {
        TimeIt();
    }
    return s_failed ? 1 : 0;
}
