// Tests for the repair of models marked as broken by the memory clear at the
// menu (client_model_error_repair.h, 20 Dec 2026).
//
// HOW TO RUN: build.bat in this folder (needs the Visual Studio build tools).
// It builds a 32-bit program from the real client_model_error_repair.h.
//
// Three parts:
//  1. The real engine.dll and datacache.dll (A: and C:), read as plain files:
//     every byte pattern the GC checks before it does anything is there,
//     where it was read on 20 Dec 2026; the engine's own remedy really is
//     "throw out that one model, take the mark off"; and the place that
//     sets the mark sets the bit the repair looks for.
//  2. The repair run on a stand-in list of models and a stand-in model
//     cache laid out as the real ones are. "Take the mark off" is NOT a
//     stand-in: it is the real function, from the real datacache.dll,
//     mapped into this program (none of its start-up code runs).
//  3. The same on a made-up Dust 2: 700 models marked, the rest not.
// Nothing of the game is started.

#include "../../client_model_error_repair.h"

#include <windows.h>

#include <cstdio>
#include <cstring>
#include <vector>

using namespace ModelErrorRepair;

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

// ---- part 1: the real files ----

struct File
{
    std::vector<unsigned char> d;
    struct Section
    {
        unsigned va, vsize, raw, rawSize;
    };
    std::vector<Section> sections;
    unsigned base = 0;
    bool Load(const char *path)
    {
        FILE *file = fopen(path, "rb");
        if (!file)
        {
            return false;
        }
        fseek(file, 0, SEEK_END);
        const long size = ftell(file);
        fseek(file, 0, SEEK_SET);
        d.resize(size > 0 ? static_cast<size_t>(size) : 0);
        const size_t got = d.empty() ? 0 : fread(d.data(), 1, d.size(), file);
        fclose(file);
        if (got != d.size() || d.size() < 0x400)
        {
            return false;
        }
        const unsigned pe = U32(0x3C);
        const unsigned count = d[pe + 6] | (d[pe + 7] << 8), optional = d[pe + 20] | (d[pe + 21] << 8);
        base = U32(pe + 52);
        for (unsigned i = 0; i < count; ++i)
        {
            const unsigned s = pe + 24 + optional + 40 * i;
            sections.push_back({ U32(s + 12), U32(s + 8), U32(s + 20), U32(s + 16) });
        }
        return true;
    }
    unsigned U32(size_t at) const
    {
        return d[at] | (d[at + 1] << 8) | (d[at + 2] << 16) | (static_cast<unsigned>(d[at + 3]) << 24);
    }
    // a place in the file as loaded (an address less the file's start) to a place in the file on disk
    const unsigned char *At(unsigned rva) const
    {
        for (const Section &s : sections)
        {
            if (rva >= s.va && rva < s.va + s.rawSize)
            {
                return &d[s.raw + rva - s.va];
            }
        }
        return nullptr;
    }
    unsigned Pointer(unsigned rva) const
    {
        const unsigned char *at = At(rva);
        return at ? (at[0] | (at[1] << 8) | (at[2] << 16) | (static_cast<unsigned>(at[3]) << 24)) : 0;
    }
};

static unsigned U32At(const unsigned char *at)
{
    return at[0] | (at[1] << 8) | (at[2] << 16) | (static_cast<unsigned>(at[3]) << 24);
}

static void RealEngine(const char *path)
{
    File engine;
    if (!engine.Load(path))
    {
        printf("   %s: not there, skipped\n", path);
        return;
    }
    // r_flushlod, as the GC is handed it by the game (engine + 0x1436B0)
    const unsigned char *command = engine.At(0x1436B0);
    CHECK(command && Matches(command, kFlushCommand));
    const unsigned loader = U32At(command + kLoaderInCommandAt);
    CHECK(loader == U32At(command + kLoaderInCommandAgainAt));
    // the model loader's table (engine + 0x49CD24): the reload function
    const unsigned reloadRva = engine.Pointer(0x49CD24 + kReloadSlot) - engine.base;
    CHECK(reloadRva == 0x1505A0);
    const unsigned char *reload = engine.At(reloadRva);
    CHECK(reload && Matches(reload + kClearInReloadAt, kClearInReload));
    CHECK(reload && Matches(reload + kLoopInReloadAt, kLoopInReload));
    // one model cache pointer, the same in the clear and in the loop
    const unsigned cacheGlobal = U32At(reload + kClearInReloadAt + kCacheInClearAt);
    CHECK(cacheGlobal == U32At(reload + kLoopInReloadAt + 37) && cacheGlobal == U32At(reload + kLoopInReloadAt + 53));
    // the engine's own remedy (engine + 0x14DF4E): mov ecx, [cache]; movzx eax, word [edi+138h]; push -1; push eax;
    // mov edx, [ecx]; call [edx+70h]; mov ecx, [cache]; movzx eax, word [edi+138h]; push eax; mov edx, [ecx]; call [edx+CCh]
    const unsigned char *remedy = engine.At(0x14DF4E);
    static const int kRemedy[] = { 0x8B, 0x0D, kAny, kAny, kAny, kAny, 0x0F, 0xB7, 0x87, 0x38, 0x01, 0x00, 0x00, 0x6A, 0xFF, 0x50,
        0x8B, 0x11, 0xFF, 0x52, 0x70, 0x8B, 0x0D, kAny, kAny, kAny, kAny, 0x0F, 0xB7, 0x87, 0x38, 0x01, 0x00, 0x00, 0x50, 0x8B,
        0x11, 0xFF, 0x92, 0xCC, 0x00, 0x00, 0x00 };
    CHECK(remedy && Matches(remedy, kRemedy));
    CHECK(remedy && U32At(remedy + 2) == cacheGlobal);
    printf("   %s: r_flushlod, the reload loop and the engine's own remedy are as read (model loader %08X, model cache kept at %08X)\n",
        path, loader, cacheGlobal);
}

static void RealCache(const char *path)
{
    File cache;
    if (!cache.Load(path))
    {
        printf("   %s: not there, skipped\n", path);
        return;
    }
    const unsigned table = 0x4410C; // the model cache's table
    const unsigned unmarkRva = cache.Pointer(table + kUnmarkSlot) - cache.base;
    const unsigned char *unmark = cache.At(unmarkRva);
    CHECK(unmark && Matches(unmark, kUnmark));
    const unsigned throwOutRva = cache.Pointer(table + kThrowOutOneSlot) - cache.base;
    CHECK(cache.At(throwOutRva) != nullptr);
    // "get the header" (+0x38) is where the mark is set when the file cannot be read:
    // movzx eax, word [ecx+40h]; test al, 4; jne; or eax, 4; mov [ecx+40h], ax; then the ERROR model's name
    const unsigned getHeaderRva = cache.Pointer(table + 0x38) - cache.base;
    const unsigned char *getHeader = cache.At(getHeaderRva);
    static const unsigned char kSetMark[] = { 0x0F, 0xB7, 0x41, 0x40, 0xA8, 0x04, 0x75, 0x1D, 0x83, 0xC8, 0x04, 0x66, 0x89, 0x41, 0x40 };
    bool setsMark = false;
    unsigned errorName = 0;
    for (unsigned i = 0; getHeader && i < 0x300; ++i)
    {
        if (memcmp(getHeader + i, kSetMark, sizeof(kSetMark)) == 0)
        {
            setsMark = true;
            // lea eax, [esp+18h]; push eax; push <name>
            errorName = U32At(getHeader + i + sizeof(kSetMark) + 6);
        }
    }
    CHECK(setsMark);
    const unsigned char *name = errorName ? cache.At(errorName - cache.base) : nullptr;
    CHECK(name && strcmp(reinterpret_cast<const char *>(name), "models/error.mdl") == 0);
    printf("   %s: unmark at + 0x%X, throw out one at + 0x%X, the mark is set in + 0x%X with \"%s\"\n", path, unmarkRva, throwOutRva,
        getHeaderRva, name ? reinterpret_cast<const char *>(name) : "?");
}

// ---- part 2: the repair on stand-ins ----

struct FakeModel
{
    unsigned char bytes[0x140] = {};
    bool loaded = true;
    void Set(uint32_t type, uint16_t number)
    {
        memcpy(bytes + kModelTypeAt, &type, 4);
        memcpy(bytes + kModelNumberAt, &number, 2);
    }
};
struct FakeData
{
    unsigned char bytes[0x48] = {};
    void SetFlags(uint16_t flags) { memcpy(bytes + kDataFlagsAt, &flags, 2); }
    uint16_t GetFlags() const
    {
        uint16_t flags;
        memcpy(&flags, bytes + kDataFlagsAt, 2);
        return flags;
    }
};

static std::vector<unsigned> s_thrownOut;
static unsigned s_thrownOutWhat;
static int s_isLoadedCalls;
static bool __fastcall FakeIsLoaded(void *, void *, void *model)
{
    ++s_isLoadedCalls;
    return reinterpret_cast<FakeModel *>(model)->loaded; // bytes is first, so the model pointer is the FakeModel
}
static void __fastcall FakeThrowOutOne(void *, void *, unsigned number, unsigned what)
{
    s_thrownOut.push_back(number);
    s_thrownOutWhat = what;
}

struct World
{
    std::vector<FakeModel> models;
    std::vector<FakeData> data;
    std::vector<unsigned char> loaderList, cacheList;
    void *loaderTable[0x40] = {};
    void *cacheTable[0x40] = {};
    unsigned char loader[0x20] = {};
    unsigned char cache[0x30] = {};

    void Build(void *realUnmark)
    {
        loaderList.assign(models.size() * kListStep, 0);
        for (size_t i = 0; i < models.size(); ++i)
        {
            void *model = &models[i];
            memcpy(&loaderList[i * kListStep + kListModelAt], &model, sizeof(model));
        }
        cacheList.assign(data.size() * kCacheStep, 0);
        for (size_t i = 0; i < data.size(); ++i)
        {
            void *one = &data[i];
            memcpy(&cacheList[i * kCacheStep + kCacheDataAt], &one, sizeof(one));
        }
        loaderTable[kIsLoadedSlot / 4] = reinterpret_cast<void *>(&FakeIsLoaded);
        cacheTable[kThrowOutOneSlot / 4] = reinterpret_cast<void *>(&FakeThrowOutOne);
        cacheTable[kUnmarkSlot / 4] = realUnmark;
        void *table = loaderTable;
        memcpy(loader, &table, sizeof(table));
        void *list = loaderList.data();
        memcpy(loader + kLoaderListAt, &list, sizeof(list));
        const uint16_t count = static_cast<uint16_t>(models.size());
        memcpy(loader + kLoaderCountAt, &count, 2);
        table = cacheTable;
        memcpy(cache, &table, sizeof(table));
        list = cacheList.data();
        memcpy(cache + kCacheListAt, &list, sizeof(list));
        s_thrownOut.clear();
        s_thrownOutWhat = 0;
        s_isLoadedCalls = 0;
    }
};

static void OnStandIns(void *realUnmark)
{
    World world;
    world.data.resize(8);
    world.data[0].SetFlags(0x0301); // fine
    world.data[1].SetFlags(0x0305); // marked: broken, showing the ERROR model
    world.data[2].SetFlags(0x0009); // the other mark
    world.data[3].SetFlags(0x0004); // marked, but its model is not loaded
    world.data[4].SetFlags(0x0004); // marked, but its model is not a studio model
    world.data[5].SetFlags(0x030D); // both marks
    world.data[6].SetFlags(0x0000);
    world.data[7].SetFlags(0x0004); // marked, and no model in the list points at it
    world.models.resize(8);
    world.models[0].Set(3, 0);
    world.models[1].Set(3, 1);
    world.models[2].Set(3, 2);
    world.models[3].Set(3, 3);
    world.models[3].loaded = false;
    world.models[4].Set(1, 4); // a map, not a studio model
    world.models[5].Set(3, 5);
    world.models[6].Set(3, 6);
    world.models[7].Set(3, kNoModel); // a studio model with no number in the cache
    world.Build(realUnmark);

    CHECK(!Marked(world.cache, 0) && Marked(world.cache, 1) && Marked(world.cache, 2) && Marked(world.cache, 5));
    CHECK(!Marked(world.cache, kNoModel));
    const Counts counts = Run(world.loader, world.cache);
    CHECK(counts.models == 8 && counts.studio == 6 && counts.marked == 3 && counts.repaired == 3);
    CHECK(s_isLoadedCalls == 8);
    // thrown out: only the three marked ones, each once, with "everything" as the engine passes it
    CHECK(s_thrownOut.size() == 3 && s_thrownOut[0] == 1 && s_thrownOut[1] == 2 && s_thrownOut[2] == 5);
    CHECK(s_thrownOutWhat == 0xFFFFFFFFu);
    // the real unmark took the marks off and left every other bit
    CHECK(world.data[1].GetFlags() == 0x0301);
    CHECK(world.data[2].GetFlags() == 0x0001);
    CHECK(world.data[5].GetFlags() == 0x0301);
    // nothing else was touched
    CHECK(world.data[0].GetFlags() == 0x0301 && world.data[6].GetFlags() == 0x0000);
    CHECK(world.data[3].GetFlags() == 0x0004 && world.data[4].GetFlags() == 0x0004 && world.data[7].GetFlags() == 0x0004);
    // a second go finds nothing left to do
    world.Build(realUnmark);
    const Counts again = Run(world.loader, world.cache);
    CHECK(again.marked == 0 && again.repaired == 0 && s_thrownOut.empty());

    // an empty list
    World empty;
    empty.Build(realUnmark);
    const Counts none = Run(empty.loader, empty.cache);
    CHECK(none.models == 0 && none.marked == 0 && s_thrownOut.empty());
}

static void MadeUpDust2(void *realUnmark)
{
    // 1,500 models; 700 live only in the map file and were marked by the clear
    World world;
    world.data.resize(1500);
    world.models.resize(1500);
    for (unsigned i = 0; i < 1500; ++i)
    {
        const bool inMapFile = i % 15 < 7;
        world.data[i].SetFlags(inMapFile ? 0x0105 : 0x0101);
        world.models[i].Set(3, static_cast<uint16_t>(i));
    }
    world.Build(realUnmark);
    LARGE_INTEGER frequency, start, end;
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&start);
    const Counts counts = Run(world.loader, world.cache);
    QueryPerformanceCounter(&end);
    unsigned stillMarked = 0, changedWrongly = 0;
    for (unsigned i = 0; i < 1500; ++i)
    {
        stillMarked += Marked(world.cache, static_cast<uint16_t>(i));
        changedWrongly += world.data[i].GetFlags() != 0x0101;
    }
    printf("   made-up Dust 2: %u models, %u marked by the clear, %u put right, %u still marked; took %.3f ms\n", counts.studio,
        counts.marked, counts.repaired, stillMarked,
        static_cast<double>(end.QuadPart - start.QuadPart) * 1000.0 / static_cast<double>(frequency.QuadPart));
    CHECK(counts.studio == 1500 && counts.marked == 700 && counts.repaired == 700);
    CHECK(stillMarked == 0 && changedWrongly == 0 && s_thrownOut.size() == 700);
}

int main()
{
    printf("the real engine.dll and datacache.dll, read as files:\n");
    RealEngine("C:\\CSGO Project\\bin\\engine.dll");
    RealEngine("C:\\Program Files (x86)\\CSGO Project\\bin\\engine.dll");
    RealCache("C:\\CSGO Project\\bin\\datacache.dll");
    RealCache("C:\\Program Files (x86)\\CSGO Project\\bin\\datacache.dll");

    // The real datacache.dll mapped in as code only: nothing of it starts up.
    HMODULE module = LoadLibraryExA("C:\\CSGO Project\\bin\\datacache.dll", nullptr, DONT_RESOLVE_DLL_REFERENCES);
    void *realUnmark = nullptr;
    if (module)
    {
        const unsigned char *base = reinterpret_cast<const unsigned char *>(module);
        realUnmark = *reinterpret_cast<void *const *>(base + 0x4410C + kUnmarkSlot);
        CHECK(Matches(static_cast<const unsigned char *>(realUnmark), kUnmark));
    }
    CHECK(realUnmark != nullptr);
    if (realUnmark)
    {
        printf("the repair, with the real unmark function from datacache.dll:\n");
        OnStandIns(realUnmark);
        MadeUpDust2(realUnmark);
    }
    printf("%d checks, %d failed\n", s_checks, s_failed);
    return s_failed ? 1 : 0;
}
