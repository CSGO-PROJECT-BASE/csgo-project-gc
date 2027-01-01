// Tests for GC/demo_timeline.cpp (11 Dec 2026): run tools/run_demo_timeline_tests.sh.
// With a real recording given, prints what the replay bar would get; the
// checks below need no recording.
#include "demo_timeline.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

static int s_failed;

static void Check(bool ok, const char *what)
{
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok)
    {
        ++s_failed;
    }
}

int main(int argc, char **argv)
{
    // Not a recording.
    {
        FILE *file = tmpfile();
        fputs("not a demo", file);
        rewind(file);
        const auto result = DemoTimeline::Read(file, 0);
        fclose(file);
        Check(!result.ok, "a file that is not a recording is refused");
    }
    // Encoding: places in ten-thousandths, slots no longer than asked.
    {
        DemoTimeline::Result result;
        result.ok = true;
        result.totalTicks = 1000;
        result.focus = DemoTimeline::Focus::Suspect;
        for (int i = 0; i < 100; ++i)
        {
            result.marks.push_back({ i % 2 ? 'K' : 'D', i * 10 });
        }
        result.marks.push_back({ 'R', 999 });
        result.marks.push_back({ 'H', 5000 }); // past the end: kept at the end
        const auto slots = DemoTimeline::Encode(result, 3, 13, 50);
        Check(!slots.empty() && slots[0] == "3|" + std::to_string(slots.size() - 1) + "|s", "first slot names the run, slots and whose");
        bool shortEnough = true;
        size_t items = 0;
        for (size_t i = 1; i < slots.size(); ++i)
        {
            shortEnough = shortEnough && slots[i].size() <= 50 && slots[i].size() % 5 == 0;
            items += slots[i].size() / 5;
        }
        Check(shortEnough, "every slot is whole marks and no longer than asked");
        Check(items == 102, "every mark is there");
        Check(slots[1].compare(0, 5, "D0000") == 0, "the first mark is a death at the very start");
        Check(slots.back().size() >= 10 && slots.back().compare(slots.back().size() - 10, 10, "R9990H9999") == 0,
              "a mark past the end sits at 9999");
        const auto full = DemoTimeline::Encode(result, 3, 3, 50);
        Check(full.size() == 3, "never more slots than asked");
    }
    for (int i = 1; i < argc; ++i)
    {
        FILE *file = fopen(argv[i], "rb");
        const auto result = DemoTimeline::Read(file, 0);
        if (file)
        {
            fclose(file);
        }
        int count[128] = {};
        for (const auto &mark : result.marks)
        {
            count[static_cast<unsigned char>(mark.kind)]++;
        }
        printf("%s: %s, %d ticks, whose %d, %d rounds, %d kills, %d headshots, %d deaths\n", argv[i],
               result.ok ? "read" : result.error.c_str(), result.totalTicks, static_cast<int>(result.focus), count['R'],
               count['K'], count['H'], count['D']);
        Check(result.ok && count['R'] > 0, "a real recording gives round marks");
    }
    printf(s_failed ? "%d FAILED\n" : "all passed\n", s_failed);
    return s_failed ? 1 : 0;
}
