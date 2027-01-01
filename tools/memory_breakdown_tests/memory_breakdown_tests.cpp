// Tests for the memory breakdown sent with a crash (20 Dec 2026).
//
// HOW TO RUN: build.bat in this folder (needs the Visual Studio build tools).
// It copies the real client_error_note.cpp, client_error_note.h,
// client_memory_breakdown.h and composite_fix.h from the GC folder beside
// this file, builds a 32-bit program with the three stand-in headers here
// (stdafx.h, platform.h, config.h) and runs it. So the walk over the address
// space and the line that is written are the real code, run on this small
// program's own memory. Nothing of the game is started.

#include "client_error_note.cpp" // the copy build.bat makes

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

static std::string s_lastLine;
static int s_linesPrinted;

namespace Platform
{
void Print(const char *format, ...)
{
    char buffer[4096];
    va_list ap;
    va_start(ap, format);
    vsnprintf(buffer, sizeof(buffer), format, ap);
    va_end(ap);
    s_lastLine = buffer;
    ++s_linesPrinted;
}
bool PrintFromFatalListener(const char *line)
{
    Print("%s", line);
    return true;
}
} // namespace Platform

const GCConfig &GetConfig()
{
    static GCConfig config;
    return config;
}

static bool s_keptKnown = true;
namespace CompositeFix
{
bool KeptSkinsNow(unsigned &count, unsigned &mb)
{
    if (!s_keptKnown)
    {
        return false;
    }
    count = 128;
    mb = 138;
    return true;
}
} // namespace CompositeFix

static int s_checks, s_failed;
#define CHECK(what)                                                    \
    do                                                                 \
    {                                                                  \
        ++s_checks;                                                    \
        if (!(what))                                                   \
        {                                                              \
            ++s_failed;                                                \
            printf("FAILED line %d: %s\n", __LINE__, #what);           \
        }                                                              \
    } while (0)

using namespace MemoryBreakdown;

static bool Has(const std::string &text, const char *part)
{
    return text.find(part) != std::string::npos;
}

static void PlainSums()
{
    CHECK(SizeClass(1) == 0);
    CHECK(SizeClass(kMb) == 0);
    CHECK(SizeClass(kMb + 1) == 1);
    CHECK(SizeClass(4 * kMb) == 1);
    CHECK(SizeClass(4 * kMb + 1) == 2);
    CHECK(SizeClass(16 * kMb) == 2);
    CHECK(SizeClass(16 * kMb + 1) == 3);
    CHECK(SizeClass(64 * kMb) == 3);
    CHECK(SizeClass(64 * kMb + 1) == 4);
    CHECK(SizeClass(224 * kMb) == 4);

    Figures f;
    AddBlock(f, 0); // nothing
    AddBlock(f, 192 * 1024);
    AddBlock(f, 192 * 1024);
    AddBlock(f, 14 * kMb);
    AddBlock(f, 224 * kMb);
    CHECK(f.blockCount[0] == 2 && f.blockBytes[0] == 2 * 192 * 1024);
    CHECK(f.blockCount[1] == 0);
    CHECK(f.blockCount[2] == 1 && f.blockBytes[2] == 14 * kMb);
    CHECK(f.blockCount[4] == 1 && f.blockBytes[4] == 224 * kMb);

    CHECK(strcmp(LeafName("\\Device\\HarddiskVolume3\\Windows\\System32\\ntdll.dll"), "ntdll.dll") == 0);
    CHECK(strcmp(LeafName("a/b/c.dll"), "c.dll") == 0);
    CHECK(strcmp(LeafName("plain.dll"), "plain.dll") == 0);
    CHECK(strcmp(LeafName("ends\\"), "") == 0);

    CHECK(InFolder("\\Device\\V3\\Game\\bin\\engine.dll", "\\device\\v3\\game\\"));
    CHECK(InFolder("\\Device\\V3\\Game\\csgo_gc\\csgc.dll", "\\Device\\V3\\Game\\"));
    CHECK(!InFolder("\\Device\\V3\\Games\\x.dll", "\\Device\\V3\\Game\\"));
    CHECK(!InFolder("\\Device\\V3\\Windows\\ntdll.dll", "\\Device\\V3\\Game\\"));
    CHECK(!InFolder("\\Device\\V3", "\\Device\\V3\\Game\\")); // shorter than the folder
    CHECK(!InFolder("anything", ""));                         // folder not known: everything counts as outside

    char plain[12];
    CopyPlain(plain, sizeof(plain), "de_dust2");
    CHECK(strcmp(plain, "de_dust2") == 0);
    CopyPlain(plain, sizeof(plain), "a b;c\n\"d\\");
    CHECK(strcmp(plain, "a_b_c__d_") == 0);
    CopyPlain(plain, sizeof(plain), "a_very_long_map_name_indeed");
    CHECK(strlen(plain) == sizeof(plain) - 1);
    CopyPlain(plain, sizeof(plain), nullptr);
    CHECK(plain[0] == '\0');

    // The biggest five are kept, biggest first; all seven are counted.
    Figures o;
    const unsigned sizes[7] = { 5, 70, 1, 65, 21, 24, 9 };
    for (int i = 0; i < 7; ++i)
    {
        char name[64];
        snprintf(name, sizeof(name), "C:\\somewhere\\file%u.dll", sizes[i]);
        AddOutside(o, name, sizes[i] * kMb);
    }
    CHECK(o.outsideCount == 7 && o.outsideBytes == 195 * kMb);
    CHECK(strcmp(o.outside[0].name, "file70.dll") == 0 && o.outside[0].bytes == 70 * kMb);
    CHECK(strcmp(o.outside[1].name, "file65.dll") == 0);
    CHECK(strcmp(o.outside[2].name, "file24.dll") == 0);
    CHECK(strcmp(o.outside[3].name, "file21.dll") == 0);
    CHECK(strcmp(o.outside[4].name, "file9.dll") == 0);
    Figures longName;
    AddOutside(longName, "C:\\x\\a_file_name_that_is_far_longer_than_the_room_kept_for_it.dll", kMb);
    CHECK(strlen(longName.outside[0].name) == sizeof(longName.outside[0].name) - 1);
}

static void WhenToWrite()
{
    CHECK(WriteAnother(340, 0, 0, 0));    // the first of a spell, whatever the figures
    CHECK(!WriteAnother(340, 340, 1, 1)); // nothing changed
    CHECK(!WriteAnother(293, 340, 1, 1)); // 47 lower: not yet
    CHECK(WriteAnother(292, 340, 1, 1));  // 48 lower
    CHECK(!WriteAnother(500, 340, 1, 1)); // memory came back: nothing
    CHECK(!WriteAnother(10, 340, kMostPerSpell, kMostPerSpell));
    CHECK(WriteAnother(340, 4, 0, 8));    // a new spell after the net was taken back: its first is written
    // Free memory falling from 340 MB to nothing 1 MB at a time.
    unsigned spell = 0, run = 0, last = 0;
    std::vector<unsigned> at;
    for (int free = 340; free >= 0; --free)
    {
        if (WriteAnother(static_cast<unsigned>(free), last, spell, run))
        {
            ++spell;
            ++run;
            last = static_cast<unsigned>(free);
            at.push_back(last);
        }
    }
    CHECK(spell == 8); // 340, 292, 244, 196, 148, 100, 52, 4
    CHECK(at.size() == 8 && at[1] == 292 && at[7] == 4);

    // One spell that goes up and down without the net being taken back never
    // writes more than the limit for a spell.
    spell = run = last = 0;
    for (int wave = 0; wave < 100; ++wave)
    {
        for (int free = 340; free >= 0; free -= 7)
        {
            if (WriteAnother(static_cast<unsigned>(free), last, spell, run))
            {
                ++spell;
                ++run;
                last = static_cast<unsigned>(free);
            }
        }
        last = 0xFFFFFF00u; // as if every wave started high again
    }
    CHECK(spell == kMostPerSpell);

    // THE REVIEW'S CASE. A long session that runs short many times, the net
    // taken back in between (the count for the spell starts again, as the
    // safety net thread does it). Each time memory falls to 200 MB and comes
    // back: 3 lines a spell (340, 292, 244). Then the last spell goes all the
    // way down to the crash.
    spell = run = last = 0;
    unsigned spellsWithNoLine = 0;
    for (int visit = 0; visit < 40; ++visit)
    {
        const unsigned before = run;
        for (int free = 340; free >= 200; --free)
        {
            if (WriteAnother(static_cast<unsigned>(free), last, spell, run))
            {
                ++spell;
                ++run;
                last = static_cast<unsigned>(free);
            }
        }
        if (run == before)
        {
            ++spellsWithNoLine;
        }
        spell = 0; // the net is taken back
    }
    CHECK(spellsWithNoLine == 0);          // every spell said something
    CHECK(run >= kMostPerRun && run <= kMostPerRun + 40); // and the whole run stays bounded: one line a spell past the limit
    printf("40 short spells in one run: %u lines in all\n", run);
    // The spell that ends in the crash, long after the run's limit was reached:
    // its first line, and one more close to the end.
    std::vector<unsigned> crash;
    for (int free = 340; free >= 0; --free)
    {
        if (WriteAnother(static_cast<unsigned>(free), last, spell, run))
        {
            ++spell;
            ++run;
            last = static_cast<unsigned>(free);
            crash.push_back(last);
        }
    }
    CHECK(crash.size() == 2 && crash[0] == 340 && crash[1] == 149);
    // (With the old rule, one count of 12 for the whole run, the 12 were gone
    // after the fourth visit and that spell got none.)

    // A spell early in the run still gets its full 12 if it needs them, and
    // the next spell gets a fresh 12.
    spell = run = last = 0;
    for (int free = 700; free >= 0; free -= 10)
    {
        if (WriteAnother(static_cast<unsigned>(free), last, spell, run))
        {
            ++spell;
            ++run;
            last = static_cast<unsigned>(free);
        }
    }
    CHECK(spell == kMostPerSpell && run == kMostPerSpell);
    spell = 0;
    CHECK(WriteAnother(340, last, spell, run));
}

static void TheLine()
{
    Figures f;
    f.inUseMb = 3745;
    f.freeMb = 350;
    f.biggestFreeMb = 96;
    f.bigGaps = 7;
    f.ownBytes = 2400 * kMb;
    f.setAsideBytes = 600 * kMb;
    f.imageBytes = 499 * kMb;
    f.mappedBytes = 105 * kMb;
    AddBlock(f, 192 * 1024);
    AddBlock(f, 14 * kMb);
    AddBlock(f, 224 * kMb);
    f.modelMb = 349;
    f.modelItems = 6769;
    f.soundMb = 127;
    f.soundLimitMb = 300;
    f.keptSkins = 128;
    f.keptSkinsMb = 138;
    strcpy_s(f.map, "de_inferno");
    AddOutside(f, "C:\\Windows\\System32\\DriverStore\\nvd3dum.dll", 65 * kMb);
    AddOutside(f, "C:\\Steam\\gameoverlayrenderer.dll", 2 * kMb);
    char line[900];
    const size_t length = Format(f, line, sizeof(line));
    CHECK(length == strlen(line));
    const std::string text = line;
    printf("example line (%zu characters):\n  %s\n", length, line);
    CHECK(text.rfind("memory: breakdown: map de_inferno; 3745 MB in use, 350 MB free, biggest gap 96 MB, "
                     "7 gaps of 16 MB or more; own 2400, set aside 600, program files 499, mapped 105; blocks up to 1 MB 1=0 MB, "
                     "1-4 MB 0=0 MB, 4-16 MB 1=14 MB, 16-64 MB 0=0 MB, over 64 MB 1=224 MB; models 349 MB (6769), "
                     "sounds 127 of 300 MB, kept skins 128=138 MB; from outside the game folder 2 files 67 MB: nvd3dum.dll 65, "
                     "gameoverlayrenderer.dll 2",
              0) == 0);
    CHECK(text.find('\n') == std::string::npos);

    // Nothing known from the game, no map.
    Figures empty;
    Format(empty, line, sizeof(line));
    CHECK(Has(line, "map none;"));
    CHECK(Has(line, "models not known, sounds not known, kept skins not known"));
    CHECK(Has(line, "from outside the game folder 0 files 0 MB"));

    // The longest line there can be still fits what the launcher sends (700
    // characters after "memory: breakdown: ").
    Figures big;
    big.inUseMb = big.freeMb = big.biggestFreeMb = 4095;
    big.bigGaps = 99999;
    big.ownBytes = big.setAsideBytes = big.imageBytes = big.mappedBytes = 4095 * kMb;
    for (int i = 0; i < kClasses; ++i)
    {
        big.blockCount[i] = 999999;
        big.blockBytes[i] = 4095 * kMb;
    }
    big.modelMb = big.soundMb = big.soundLimitMb = big.keptSkinsMb = 4095;
    big.modelItems = 9999999;
    big.keptSkins = 256;
    CopyPlain(big.map, sizeof(big.map), "a_map_name_as_long_as_the_room_allows_and_longer");
    for (int i = 0; i < 9; ++i)
    {
        AddOutside(big, "C:\\x\\a_file_name_that_is_far_longer_than_the_room_kept_for_it.dll", 4095 * kMb);
    }
    const size_t longest = Format(big, line, sizeof(line));
    printf("longest line there can be: %zu characters\n", longest);
    CHECK(longest - strlen("memory: breakdown: ") <= 700);
    CHECK(longest < sizeof(line) - 1);

    // A buffer far too small: cut, ended properly, nothing written past it.
    char tiny[24];
    memset(tiny, 'x', sizeof(tiny));
    const size_t cut = Format(big, tiny, 16);
    CHECK(cut == 15 && strlen(tiny) == 15 && tiny[16] == 'x');
    CHECK(Format(big, tiny, 0) == 0);
}

static void TheRealWalk()
{
    using namespace ClientErrorNote;
    MEMORYSTATUSEX status;
    memset(&status, 0, sizeof(status));
    status.dwLength = sizeof(status);
    GlobalMemoryStatusEx(&status);

    Figures before;
    WalkForBreakdown(before);
    const unsigned long long counted = before.ownBytes + before.setAsideBytes + before.imageBytes + before.mappedBytes;
    const unsigned long long inUse = status.ullTotalVirtual - status.ullAvailVirtual;
    printf("this program: %llu MB counted by the walk, %llu MB in use by Windows' count\n", counted / kMb, inUse / kMb);
    const long long apart = static_cast<long long>(counted) - static_cast<long long>(inUse);
    CHECK(apart > -static_cast<long long>(8 * kMb) && apart < static_cast<long long>(8 * kMb));
    unsigned long long inBlocks = 0;
    for (int i = 0; i < kClasses; ++i)
    {
        inBlocks += before.blockBytes[i];
    }
    CHECK(inBlocks >= before.ownBytes);                        // everything of our own is in some block
    CHECK(inBlocks <= before.ownBytes + before.setAsideBytes); // and a block is only own or set aside
    CHECK(before.biggestFreeMb > 1024 && before.bigGaps >= 1);
    // This program's folder is "the game folder", so Windows' own files are
    // the ones from outside it and the program itself is not.
    CHECK(before.outsideCount >= 3);
    bool sawNtdll = false, sawSelf = false;
    for (int i = 0; i < kOutsideKept; ++i)
    {
        printf("  from outside: %s %llu KB\n", before.outside[i].name, before.outside[i].bytes / 1024);
        sawNtdll = sawNtdll || _stricmp(before.outside[i].name, "ntdll.dll") == 0;
        sawSelf = sawSelf || _stricmp(before.outside[i].name, "memory_breakdown_tests.exe") == 0;
    }
    CHECK(sawNtdll);
    CHECK(!sawSelf);
    // a program file is counted whole here, its set-aside parts too
    CHECK(before.outsideBytes <= before.imageBytes + before.setAsideBytes);

    // One block of 20 MB set aside with 3 MB of it used, and 200 of 64 KB.
    void *big = VirtualAlloc(nullptr, 20 * 1024 * 1024, MEM_RESERVE, PAGE_NOACCESS);
    CHECK(big != nullptr);
    CHECK(VirtualAlloc(big, 3 * 1024 * 1024, MEM_COMMIT, PAGE_READWRITE) != nullptr);
    void *pieces[200];
    for (void *&piece : pieces)
    {
        piece = VirtualAlloc(nullptr, 64 * 1024, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    }
    Figures after;
    WalkForBreakdown(after);
    CHECK(after.blockCount[3] == before.blockCount[3] + 1);
    CHECK(after.blockBytes[3] == before.blockBytes[3] + 20 * kMb);
    CHECK(after.setAsideBytes >= before.setAsideBytes + 17 * kMb && after.setAsideBytes <= before.setAsideBytes + 19 * kMb);
    const unsigned long long grew = after.ownBytes - before.ownBytes;
    printf("  own memory grew by %llu KB for 3 MB + 200 x 64 KB (15,872 KB)\n", grew / 1024);
    CHECK(grew >= 15872ull * 1024 && grew <= 15872ull * 1024 + 2 * kMb);
    CHECK(after.blockCount[0] >= before.blockCount[0] + 200 && after.blockCount[0] <= before.blockCount[0] + 210);
    VirtualFree(big, 0, MEM_RELEASE);
    for (void *piece : pieces)
    {
        VirtualFree(piece, 0, MEM_RELEASE);
    }
    Figures back;
    WalkForBreakdown(back);
    CHECK(back.blockCount[3] == before.blockCount[3]);

    // The line as the safety net thread writes it.
    s_linesPrinted = 0;
    WriteBreakdown(340);
    CHECK(s_linesPrinted == 1);
    CHECK(s_lastLine.rfind("memory: breakdown: map none; ", 0) == 0);
    {
        // The free figure in the line is asked afresh, so the line adds up
        // (the 340 is only kept for deciding when to write the next one).
        MEMORYSTATUSEX now;
        memset(&now, 0, sizeof(now));
        now.dwLength = sizeof(now);
        GlobalMemoryStatusEx(&now);
        unsigned usedInLine = 0, freeInLine = 0;
        CHECK(sscanf(s_lastLine.c_str(), "memory: breakdown: map none; %u MB in use, %u MB free", &usedInLine, &freeInLine) == 2);
        const unsigned total = static_cast<unsigned>(now.ullTotalVirtual >> 20);
        CHECK(usedInLine + freeInLine + 1 >= total && usedInLine + freeInLine <= total + 1);
        CHECK(freeInLine > 1024);
    }
    CHECK(Has(s_lastLine, "models not known, sounds not known, kept skins 128=138 MB"));
    CHECK(s_lastLine.back() == '\n' && s_lastLine.find('\n') == s_lastLine.size() - 1);
    CHECK(s_breakdownsThisSpell == 1 && s_breakdownsThisRun == 1 && s_breakdownLastFreeMb == 340);

    NoteMap("de_inferno");
    NoteCaches(349, 6769, 127, 300);
    WriteBreakdown(292);
    CHECK(Has(s_lastLine, "map de_inferno; "));
    CHECK(Has(s_lastLine, "models 349 MB (6769), sounds 127 of 300 MB, kept skins 128=138 MB"));
    CHECK(s_breakdownsThisSpell == 2 && s_breakdownsThisRun == 2 && s_breakdownLastFreeMb == 292);
    NoteMap("bad name;\n\"x\"");
    NoteCaches(-1, -1, 119, 300);
    s_keptKnown = false;
    WriteBreakdown(244);
    CHECK(Has(s_lastLine, "map bad_name___x_; "));
    CHECK(Has(s_lastLine, "models not known, sounds 119 of 300 MB, kept skins not known"));
    NoteMap("a_map_name_that_is_much_longer_than_the_room_for_one");
    WriteBreakdown(196);
    CHECK(Has(s_lastLine, "map a_map_name_that_is_much_longer_; "));
    NoteMap("");
    WriteBreakdown(148);
    CHECK(Has(s_lastLine, "map none; "));
    NoteMap(nullptr); // ignored
    printf("the real line for this program:\n  %s", s_lastLine.c_str());

    // What one breakdown costs (on the safety net thread, never the game's).
    LARGE_INTEGER frequency, start, end;
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&start);
    const int kRuns = 200;
    for (int i = 0; i < kRuns; ++i)
    {
        Figures timed;
        WalkForBreakdown(timed);
    }
    QueryPerformanceCounter(&end);
    printf("one walk of this small program: %.3f ms (average of %d)\n",
        (end.QuadPart - start.QuadPart) * 1000.0 / frequency.QuadPart / kRuns, kRuns);
}

int main()
{
    PlainSums();
    WhenToWrite();
    TheLine();
    TheRealWalk();
    printf("%d checks, %d failed\n", s_checks, s_failed);
    return s_failed ? 1 : 0;
}
