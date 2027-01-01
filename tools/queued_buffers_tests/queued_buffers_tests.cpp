// Tests for the smaller drawing buffers (client_queued_buffers.cpp,
// client_queued_buffers_place.h, 20 Dec 2026).
//
// HOW TO RUN: build.bat in this folder (needs the Visual Studio build tools).
// It copies the real three files from the GC folder, builds a 32-bit program
// around them and runs it.
//
// Three parts:
//  1. The sums and the search, checked directly, with made-up wrong files.
//  2. The real materialsystem.dll on A: and C:, read as plain files: the
//     place must be there exactly once, where it was read on 20 Dec 2026.
//  3. THE REAL THING. This program starts itself again, and that copy loads
//     the real materialsystem.dll from C:\CSGO Project\bin the way the
//     game does, with the GC's real code waiting for it. When the load
//     returns (long before the engine sets the drawing queues up) the two
//     numbers in the loaded file must already be the new ones. It then
//     calls the file's own buffer set-up function (the one the two numbers
//     are handed to, materialsystem + 0x6B020) with the number now in the
//     code, and looks at the block Windows set aside: 16 MB with the
//     setting off, 8 MB at 8, 4 MB at 4. No window, and none of the game
//     runs: a program file's start-up code and that one function only.

#include "stdafx.h"
#include "config.h"
#include "platform.h"

#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

static GCConfig s_config;
const GCConfig &GetConfig()
{
    return s_config;
}
static std::string s_printed;
void Platform::Print(const char *format, ...)
{
    char text[1024];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    s_printed += text;
}

#include "client_queued_buffers.cpp"

using namespace QueuedBuffersPlace;

static int s_checks, s_failed;
#define CHECK(what)                                              \
    do                                                           \
    {                                                            \
        ++s_checks;                                              \
        if (!(what))                                             \
        {                                                        \
            ++s_failed;                                          \
            printf("FAILED line %d: %s\n", __LINE__, #what);     \
        }                                                        \
    } while (0)

static const char *kGameBin = "C:\\CSGO Project\\bin";

static bool ReadWhole(const char *path, std::vector<unsigned char> &out)
{
    FILE *file = fopen(path, "rb");
    if (!file)
    {
        return false;
    }
    fseek(file, 0, SEEK_END);
    const long size = ftell(file);
    fseek(file, 0, SEEK_SET);
    out.resize(size > 0 ? static_cast<size_t>(size) : 0);
    const size_t got = out.empty() ? 0 : fread(out.data(), 1, out.size(), file);
    fclose(file);
    return got == out.size() && !out.empty();
}

static void TheSums()
{
    CHECK(BytesFor(8) == 8 * kMb);
    CHECK(BytesFor(4) == 4 * kMb);
    CHECK(BytesFor(15) == 15 * kMb);
    CHECK(BytesFor(0) == 0);   // off
    CHECK(BytesFor(-3) == 0);
    CHECK(BytesFor(16) == 0);  // the engine's own: nothing to change
    CHECK(BytesFor(64) == 0);  // never bigger than the engine's own
    CHECK(BytesFor(1) == 2 * kMb); // never under 2 MB
    CHECK(sizeof(kPlace) / sizeof(kPlace[0]) == 85);
    CHECK(kPlace[kVerticesNumberAt - 1] == 0xBE && kPlace[kVerticesNumberAt + 3] == 0x01);
    CHECK(kPlace[kIndicesNumberAt - 1] == 0x68 && kPlace[kIndicesNumberAt + 3] == 0x01);

    // A made-up file with the place in it once.
    std::vector<unsigned char> made(4096, 0x90);
    for (size_t i = 0; i < kPlaceSize; ++i)
    {
        made[1000 + i] = kPlace[i] == kAny ? static_cast<unsigned char>(0x40 + i) : static_cast<unsigned char>(kPlace[i]);
    }
    size_t at = 0;
    CHECK(Find(made.data(), made.size(), at) == 1 && at == 1000);
    // The same with any one fixed byte different: not found (so a different
    // build of the file is never changed).
    int stillFound = 0;
    for (size_t i = 0; i < kPlaceSize; ++i)
    {
        if (kPlace[i] == kAny)
        {
            continue;
        }
        std::vector<unsigned char> wrong = made;
        wrong[1000 + i] ^= 0x04;
        stillFound += Find(wrong.data(), wrong.size(), at);
    }
    CHECK(stillFound == 0);
    // Twice in the file: 2, which the GC treats as not found.
    std::vector<unsigned char> twice = made;
    memcpy(&twice[3000], &made[1000], kPlaceSize);
    CHECK(Find(twice.data(), twice.size(), at) == 2);
    // At the very end, and cut short by one byte.
    std::vector<unsigned char> atEnd(made.begin(), made.begin() + 1000 + kPlaceSize);
    CHECK(Find(atEnd.data(), atEnd.size(), at) == 1);
    CHECK(Find(atEnd.data(), atEnd.size() - 1, at) == 0);
    CHECK(Find(made.data(), 10, at) == 0);
}

static void RealFile(const char *path)
{
    std::vector<unsigned char> d;
    if (!ReadWhole(path, d))
    {
        printf("   %s: not there, skipped\n", path);
        return;
    }
    size_t at = 0;
    const int found = Find(d.data(), d.size(), at);
    // .text starts 0x1000 into the file in memory and 0x400 on disk.
    printf("   %s: the place found %d time(s), at materialsystem + 0x%zX\n", path, found, at + 0xC00);
    CHECK(found == 1);
    if (found != 1)
    {
        return;
    }
    CHECK(at + 0xC00 == 0x31B83);
    unsigned vertices = 0, indices = 0;
    memcpy(&vertices, &d[at + kVerticesNumberAt], 4);
    memcpy(&indices, &d[at + kIndicesNumberAt], 4);
    CHECK(vertices == 16 * kMb && indices == 16 * kMb);
}

// ---- the copy that loads the real file ----

static void CountBlocks(std::map<uintptr_t, size_t> &blocks)
{
    MEMORY_BASIC_INFORMATION info;
    for (uintptr_t address = 0x10000; address < 0x7FFE0000u && VirtualQuery(reinterpret_cast<void *>(address), &info, sizeof(info));)
    {
        if (info.State != MEM_FREE && info.Type == MEM_PRIVATE)
        {
            blocks[reinterpret_cast<uintptr_t>(info.AllocationBase)] += info.RegionSize;
        }
        const uintptr_t next = reinterpret_cast<uintptr_t>(info.BaseAddress) + info.RegionSize;
        if (next <= address)
        {
            break;
        }
        address = next;
    }
}

// Prints "RESULT <loaded> <16 MB blocks> <8 MB> <4 MB> <2 MB> | what the GC said".
static int LoadForReal(int configMb)
{
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX | SEM_NOGPFAULTERRORBOX);
    s_config.queuedBuffersMb = configMb;
    SetDllDirectoryA(kGameBin);
    // tier0 and vstdlib first, as in the game, so only materialsystem.dll's own blocks are counted
    LoadLibraryA((std::string(kGameBin) + "\\tier0.dll").c_str());
    LoadLibraryA((std::string(kGameBin) + "\\vstdlib.dll").c_str());
    ClientQueuedBuffers::StartEarly();
    HMODULE module = LoadLibraryExA((std::string(kGameBin) + "\\materialsystem.dll").c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    ClientQueuedBuffers::Report();
    // the numbers as they stand in the loaded file now
    unsigned vertices = 0, indices = 0;
    int of16 = 0, of8 = 0, of4 = 0, of2 = 0;
    if (module)
    {
        unsigned char *base = reinterpret_cast<unsigned char *>(module);
        memcpy(&vertices, base + 0x31B84, 4);
        memcpy(&indices, base + 0x31BC8, 4);
        // The file's own set-up function, given the number the code now holds,
        // exactly as the code at + 0x31BB3 hands it over.
        using InitFn = bool(__thiscall *)(void *, const char *, unsigned, unsigned, unsigned, unsigned);
        static unsigned char buffer[1024];
        static const char kOwner[] = "test";
        const char *owner = kOwner;
        memcpy(buffer + 0x1C, &owner, sizeof(owner)); // the name the object already carries, as its constructor leaves one
        std::map<uintptr_t, size_t> before, after;
        CountBlocks(before);
        reinterpret_cast<InitFn>(base + 0x6B020)(buffer, kOwner, vertices, 0x20000, 0, 16);
        CountBlocks(after);
        for (const auto &block : after)
        {
            if (before.count(block.first))
            {
                continue;
            }
            of16 += block.second == 16 * kMb;
            of8 += block.second == 8 * kMb;
            of4 += block.second == 4 * kMb;
            of2 += block.second == 2 * kMb;
        }
    }
    while (!s_printed.empty() && (s_printed.back() == '\n' || s_printed.back() == '\r'))
    {
        s_printed.pop_back();
    }
    printf("RESULT %d %d %d %d %d %u %u | %s\n", module ? 1 : 0, of16, of8, of4, of2, vertices / kMb, indices / kMb, s_printed.c_str());
    fflush(stdout);
    TerminateProcess(GetCurrentProcess(), 0); // no unloading of game files
    return 0;
}

struct Result
{
    bool ran = false;
    int loaded = 0, of16 = 0, of8 = 0, of4 = 0, of2 = 0;
    unsigned vertices = 0, indices = 0;
    std::string said;
};

static Result RunCopy(const char *self, int configMb)
{
    Result result;
    char command[1024];
    snprintf(command, sizeof(command), "\"%s\" load %d", self, configMb);
    FILE *pipe = _popen(command, "r");
    if (!pipe)
    {
        return result;
    }
    char line[2048];
    while (fgets(line, sizeof(line), pipe))
    {
        if (strncmp(line, "RESULT ", 7) == 0)
        {
            result.ran = sscanf(line + 7, "%d %d %d %d %d %u %u", &result.loaded, &result.of16, &result.of8, &result.of4, &result.of2,
                             &result.vertices, &result.indices) == 7;
            const char *bar = strchr(line, '|');
            result.said = bar ? bar + 2 : "";
            while (!result.said.empty() && (result.said.back() == '\n' || result.said.back() == '\r'))
            {
                result.said.pop_back();
            }
        }
    }
    _pclose(pipe);
    return result;
}

static void TheRealThing(const char *self)
{
    if (GetFileAttributesA((std::string(kGameBin) + "\\materialsystem.dll").c_str()) == INVALID_FILE_ATTRIBUTES)
    {
        printf("   the game is not at %s, skipped\n", kGameBin);
        return;
    }
    struct Case
    {
        int configMb, want16, want8, want4, want2;
        unsigned wantNumber;
        const char *wantSaid;
    };
    const Case cases[] = {
        { 0, 1, 0, 0, 0, 16, "left at the engine's own 16 MB" },
        { 16, 1, 0, 0, 0, 16, "left at the engine's own 16 MB" },
        { 8, 0, 1, 0, 0, 8, "sets aside 8 MB for each instead of 16" },
        { 4, 0, 0, 1, 0, 4, "sets aside 4 MB for each instead of 16" },
        { 1, 0, 0, 0, 1, 2, "sets aside 2 MB for each instead of 16" },
    };
    for (const Case &c : cases)
    {
        const Result r = RunCopy(self, c.configMb);
        printf("   queued_buffers_mb %2d: loaded %d, numbers in the file now %u and %u, a buffer set up with it: blocks of 16 MB %d, 8 MB %d, 4 MB %d, 2 MB %d; "
               "the GC said: %s\n",
            c.configMb, r.loaded, r.vertices, r.indices, r.of16, r.of8, r.of4, r.of2, r.said.c_str());
        CHECK(r.ran && r.loaded == 1);
        CHECK(r.of16 == c.want16 && r.of8 == c.want8 && r.of4 == c.want4 && r.of2 == c.want2);
        CHECK(r.vertices == c.wantNumber && r.indices == c.wantNumber);
        CHECK(r.said.find(c.wantSaid) != std::string::npos);
    }
}

// Loaded before the GC asks: nothing is changed and it says so.
static int TooLate()
{
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX | SEM_NOGPFAULTERRORBOX);
    SetDllDirectoryA(kGameBin);
    HMODULE module = LoadLibraryExA((std::string(kGameBin) + "\\materialsystem.dll").c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    ClientQueuedBuffers::StartEarly();
    ClientQueuedBuffers::Report();
    unsigned vertices = 0;
    if (module)
    {
        memcpy(&vertices, reinterpret_cast<unsigned char *>(module) + 0x31B84, 4);
    }
    printf("RESULT %d 0 0 0 0 %u %u | %s", module ? 1 : 0, vertices / kMb, vertices / kMb, s_printed.c_str());
    fflush(stdout);
    TerminateProcess(GetCurrentProcess(), 0);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 3 && strcmp(argv[1], "load") == 0)
    {
        return atoi(argv[2]) == 99 ? TooLate() : LoadForReal(atoi(argv[2]));
    }
    TheSums();
    printf("the real materialsystem.dll, read as a file:\n");
    RealFile("C:\\CSGO Project\\bin\\materialsystem.dll");
    RealFile("C:\\Program Files (x86)\\CSGO Project\\bin\\materialsystem.dll");
    printf("the real materialsystem.dll, loaded with the GC's code waiting for it:\n");
    char self[MAX_PATH] = "";
    GetModuleFileNameA(nullptr, self, MAX_PATH);
    TheRealThing(self);
    {
        const Result r = RunCopy(self, 99);
        printf("   loaded before the GC asked: numbers in the file %u; the GC said: %s\n", r.vertices, r.said.c_str());
        CHECK(r.ran && r.loaded == 1 && r.vertices == 16);
        CHECK(r.said.find("was loaded before the GC") != std::string::npos);
    }
    printf("%d checks, %d failed\n", s_checks, s_failed);
    return s_failed ? 1 : 0;
}
