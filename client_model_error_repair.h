#pragma once

// ERROR boxes after the memory clear at the menu: the repair (20 Dec 2026).
//
// WHAT WENT WRONG. The clear at the main menu runs the engine's r_flushlod.
// That throws all model data out and then, straight away, reads the header
// of every model of the last map in again (engine.dll + 0x150610). At the
// menu the last map's own file is already closed, so for a model that lives
// only inside the map file (Dust 2, Nuke, Ancient, Anubis, Cache, Canals,
// Tuscan and Agency have 100 to 700 of them) the read fails. The model
// cache then marks the model as broken, gives it the ERROR model's header
// (datacache.dll + 0xAFFD) and never looks at the real file again. Playing
// the same map next showed those props as ERROR boxes.
//
// THE REPAIR. Right after the clear the GC goes through the same list of
// models the engine just went through, and for each one that now carries
// the mark it does what the engine itself does when it finds a model in
// that state (engine.dll + 0x14DF4E): throw out what the cache holds for
// that one model (the ERROR header) and take the mark off. The model is
// then in the same state as every other model after the clear, nothing
// loaded and nothing wrong, and is read from the map file when the map is
// next loaded. Models without the mark are not touched, so the clear saves
// exactly what it saved before.
//
// Only layout and sums here, no Windows and no engine addresses: the same
// code is built into a test program (tools/model_error_repair_tests), which
// runs it against a stand-in list and the real unmark function from the
// real datacache.dll, and checks every byte pattern below against the real
// engine.dll and datacache.dll.

#include <cstddef>
#include <cstdint>

namespace ModelErrorRepair
{

constexpr int kAny = -1; // a byte that differs from load to load (an address)

// r_flushlod itself: call x; cmp byte ptr [y], 0; jne end;
// mov eax, [loader]; mov ecx, loader; push 1; call [eax+54h]; ret
constexpr int kFlushCommand[] = { 0xE8, kAny, kAny, kAny, kAny, 0x80, 0x3D, kAny, kAny, kAny, kAny, 0x00, 0x75, 0x0F,
    0xA1, kAny, kAny, kAny, kAny, 0xB9, kAny, kAny, kAny, kAny, 0x6A, 0x01, 0xFF, 0x50, 0x54, 0xC3 };
constexpr size_t kLoaderInCommandAt = 15;  // the model loader's address, and again at
constexpr size_t kLoaderInCommandAgainAt = 20;
constexpr size_t kReloadSlot = 0x54;       // the reload function in the model loader's table

// In the reload function: the clear itself, then the start of the loop.
// mov ecx, [cache]; push 7FFFFFFBh; mov eax, [ecx]; call [eax+74h];
// movzx eax, word ptr [esi+16h]
constexpr size_t kClearInReloadAt = 0x4D;
constexpr int kClearInReload[] = { 0x8B, 0x0D, kAny, kAny, kAny, kAny, 0x68, 0xFB, 0xFF, 0xFF, 0x7F, 0x8B, 0x01, 0xFF, 0x50,
    0x74, 0x0F, 0xB7, 0x46, 0x16 };
constexpr size_t kCacheInClearAt = 2; // where the model cache's pointer is kept
// The loop: one model from the list, "is it loaded", "is it a studio
// model", and its number in the model cache.
constexpr size_t kLoopInReloadAt = 0x70;
constexpr int kLoopInReload[] = { 0x8B, 0x46, 0x08, 0x0F, 0xB7, 0xCF, 0x03, 0xC9, 0x8B, 0x5C, 0xC8, 0x0C, 0x8B, 0xCE, 0x8B,
    0x06, 0x53, 0x8B, 0x40, 0x58, 0xFF, 0xD0, 0x84, 0xC0, 0x74, 0x4C, 0x83, 0xBB, 0x10, 0x01, 0x00, 0x00, 0x03, 0x75, 0x43,
    0x8B, 0x35, kAny, kAny, kAny, kAny, 0x8B, 0xCE, 0x8B, 0x06, 0xFF, 0x90, 0x84, 0x00, 0x00, 0x00, 0x8B, 0x0D, kAny, kAny,
    kAny, kAny, 0x0F, 0xB7, 0x83, 0x38, 0x01, 0x00, 0x00, 0x50, 0x8B, 0x11, 0xFF, 0x52, 0x38 };

// The model cache's own "take the mark off" (its table, + 0xCC), whole:
// it shows where the mark is kept, which is what Marked below reads.
constexpr int kUnmark[] = { 0x55, 0x8B, 0xEC, 0x66, 0x8B, 0x45, 0x08, 0xBA, 0xFF, 0xFF, 0x00, 0x00, 0x66, 0x3B, 0xC2, 0x74,
    0x15, 0x0F, 0xB7, 0xD0, 0x8B, 0x41, 0x28, 0x03, 0xD2, 0xB9, 0xF3, 0xFF, 0x00, 0x00, 0x8B, 0x44, 0xD0, 0x0C, 0x66, 0x21,
    0x48, 0x40, 0x5D, 0xC2, 0x04, 0x00 };

template <size_t N>
inline bool Matches(const unsigned char *bytes, const int (&want)[N])
{
    for (size_t i = 0; i < N; ++i)
    {
        if (want[i] != kAny && bytes[i] != static_cast<unsigned char>(want[i]))
        {
            return false;
        }
    }
    return true;
}

// The model loader (engine.dll), as the loop above reads it.
constexpr size_t kLoaderListAt = 0x08;     // the list of models
constexpr size_t kLoaderCountAt = 0x16;    // how many (16 bits)
constexpr size_t kListStep = 16;           // one entry
constexpr size_t kListModelAt = 0x0C;      // the model in an entry
constexpr size_t kIsLoadedSlot = 0x58;     // "is it loaded" in the model loader's table
constexpr size_t kModelTypeAt = 0x110;     // 3 = a studio model
constexpr size_t kModelNumberAt = 0x138;   // its number in the model cache (16 bits)
constexpr uint32_t kStudioModel = 3;
// The model cache (datacache.dll), as its own unmark function reads it.
constexpr size_t kCacheListAt = 0x28;
constexpr size_t kCacheStep = 16;
constexpr size_t kCacheDataAt = 0x0C;
constexpr size_t kDataFlagsAt = 0x40;      // 16 bits
constexpr uint16_t kMarks = 0x000C;        // the two marks unmark takes off; 4 is "broken, showing the ERROR model"
constexpr uint16_t kNoModel = 0xFFFF;
constexpr size_t kThrowOutOneSlot = 0x70;  // throw out what the cache holds for one model (number, what)
constexpr size_t kUnmarkSlot = 0xCC;       // take the mark off one model (number)
constexpr uint32_t kEverything = 0xFFFFFFFFu; // what the engine passes at engine.dll + 0x14DF5B

template <typename T>
inline T Read(const void *at, size_t offset)
{
    return *reinterpret_cast<const T *>(static_cast<const unsigned char *>(at) + offset);
}

inline uint16_t Flags(const void *cache, uint16_t number)
{
    const unsigned char *list = Read<const unsigned char *>(cache, kCacheListAt);
    const void *data = Read<const void *>(list, static_cast<size_t>(number) * kCacheStep + kCacheDataAt);
    return data ? Read<uint16_t>(data, kDataFlagsAt) : 0;
}

inline bool Marked(const void *cache, uint16_t number)
{
    return number != kNoModel && (Flags(cache, number) & kMarks) != 0;
}

struct Counts
{
    unsigned models = 0;   // in the engine's list
    unsigned studio = 0;   // of them loaded studio models
    unsigned marked = 0;   // of them carrying the mark
    unsigned repaired = 0; // of them without it afterwards
};

#if defined(_MSC_VER) && defined(_M_IX86)
// Goes through the engine's list exactly as the engine's own loop does.
inline Counts Run(void *loader, void *cache)
{
    using IsLoadedFn = bool(__thiscall *)(void *, void *);
    using ThrowOutOneFn = void(__thiscall *)(void *, unsigned, unsigned);
    using UnmarkFn = void(__thiscall *)(void *, unsigned);
    Counts counts;
    const unsigned count = Read<uint16_t>(loader, kLoaderCountAt);
    for (unsigned i = 0; i < count; ++i)
    {
        ++counts.models;
        const unsigned char *list = Read<const unsigned char *>(loader, kLoaderListAt);
        void *model = Read<void *>(list, static_cast<size_t>(i) * kListStep + kListModelAt);
        const IsLoadedFn isLoaded = Read<IsLoadedFn>(Read<const void *>(loader, 0), kIsLoadedSlot);
        if (!isLoaded(loader, model) || Read<uint32_t>(model, kModelTypeAt) != kStudioModel)
        {
            continue;
        }
        ++counts.studio;
        const uint16_t number = Read<uint16_t>(model, kModelNumberAt);
        if (!Marked(cache, number))
        {
            continue;
        }
        ++counts.marked;
        const void *table = Read<const void *>(cache, 0);
        Read<ThrowOutOneFn>(table, kThrowOutOneSlot)(cache, number, kEverything);
        Read<UnmarkFn>(table, kUnmarkSlot)(cache, number);
        if (!Marked(cache, number))
        {
            ++counts.repaired;
        }
    }
    return counts;
}
#endif

} // namespace ModelErrorRepair
