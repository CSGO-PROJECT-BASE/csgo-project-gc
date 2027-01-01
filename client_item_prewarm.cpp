#include "stdafx.h"
#include "client_item_prewarm.h"
#include "client_winchance.h"
#include "config.h"
#include "platform.h"

// WHAT THE GAME DOES (client.dll, 2023 build; offsets from the image base;
// 2017 source: econ_entity.cpp, econ_item_view.cpp)
//
// CEconEntity::InitializeAttributes (fn 0x6D5EF0), for a gun whose owner's
// items the client does not hold (every other player's), gives the gun's
// C_EconItemView (entity + 2DD0h) the paint kit, seed and wear the server
// sent, then
//
//     6D60EF  6A 09 / 68 FFFF0000 / 6A 00 / 8B CF
//     6D60FA  E8 ...    C_EconItemView::UpdateGeneratedMaterial(0, 0xFFFF, 9)  ; fn 0x719630, ret 0Ch
//     6D60FF  A1 / B9   the inventory manager (an object at a fixed address)
//     6D610A  FF 50 40  ->InsertMaterialGenerationJob(view)                    ; vtable +40h
//     6D610F  E8 ...    C_EconItemView::GenerateStickerMaterials()             ; fn 0x719030
//
// (only the first two when the item has a paint kit), and the attributes go
// in through
//
//     6D5FBE  8D 8F 44 02 00 00  lea ecx, [edi+244h]   ; the view's m_AttributeList
//     6D5FC4  0F 5B D2           cvtdq2ps xmm2, xmm2    ; the value, in xmm2
//     6D5FC7  68 "set item texture prefab"
//     6D5FCC  E8 ...             CAttributeList::SetOrAddAttributeValueByName ; fn 0x71EDF0, ret 4
//
// -- a thiscall whose float argument is in xmm2, not on the stack (the
// compiler's own convention for it), hence the small thunk below. After each
// one the code drops the view's cached description ([view+228h]).
//
// The skin is made by name and by what it is made from (the custom
// material manager's GetOrCreateCustomMaterial: paint kit, seed, wear,
// weapon), a sticker's two materials by a name made of the sticker and its
// wear, scale and rotation (FindProceduralMaterial) -- so a view of our own
// with the same definition and attributes makes the very materials the gun
// is given later, and the gun then finds them made.
//
// C_EconItemView (RTTI ".?AVC_EconItemView@@") is 3F0h bytes (allocated as
// such at 0x6E4932, then constructed); its constructor (fn 0x714870)
// writes its four vtables at +5Bh; its destructor (fn 0x714D20, which also
// takes it off the material generation queue) writes them back first.
// Init(definition, quality, level, account) (fn 0x7150C0, ret 10h) is called
// with 9999 (AE_USE_SCRIPT_VALUE) for quality and level, as at 0x72C476, and
// sets m_bInitialized ([view+214h]) only when the definition exists.

#if defined(_WIN32) && !defined(_WIN64) && defined(_MSC_VER)

#include <chrono>
#include <cstring>
#include <deque>
#include <malloc.h>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <windows.h>

namespace ClientItemPrewarm
{

namespace
{

using Clock = std::chrono::steady_clock;

constexpr size_t kViewSize = 0x3F0;
constexpr size_t kAttributeList = 0x244; // C_EconItemView::m_AttributeList
constexpr size_t kDescription = 0x228;   // its cached description (MarkDescriptionDirty deletes it)
constexpr size_t kInitialized = 0x214;   // m_bInitialized
constexpr size_t kViewsMost = 160;       // held at once: one side's items of a full match (about 125) fit
constexpr std::chrono::milliseconds kGap{ 80 };   // between two looks made
constexpr std::chrono::seconds kSettle{ 3 };      // after a map loads, before the first
constexpr int kUseScriptValue = 9999;             // AE_USE_SCRIPT_VALUE
constexpr unsigned kFreeFloorMb = 700;            // 5 Dec 2026: nothing more made under this much free memory
constexpr unsigned kFreeResumeMb = 750;           // ...and made again once back over this
constexpr std::chrono::seconds kCheckEvery{ 1 };  // sides and free memory looked at once a second
constexpr std::chrono::seconds kReportAfter{ 10 }; // the memory line, once the composites have caught up
constexpr int kSideT = 2, kSideCT = 3;

using CtorFn = void *(__thiscall *)(void *);
using DtorFn = void(__thiscall *)(void *);
using InitFn = void(__thiscall *)(void *, int, int, int, uint32_t);
using UpdateMaterialFn = void(__thiscall *)(void *, int, int, int);
using StickerMaterialsFn = void(__thiscall *)(void *);
using InsertJobFn = void(__thiscall *)(void *, void *);
using DeleteFn = void(__thiscall *)(void *, int);
using IsInGameFn = bool(__thiscall *)(void *);
using CreateInterfaceFn = void *(__cdecl *)(const char *, int *);

constexpr int kInsertJobSlot = 0x40 / 4; // InventoryManager()->InsertMaterialGenerationJob
constexpr int kIsInGameSlot = 26;        // IVEngineClient::IsInGame

CtorFn s_ctor;
DtorFn s_dtor;
InitFn s_init;
void *s_setAttribute;
UpdateMaterialFn s_updateMaterial;
StickerMaterialsFn s_stickerMaterials;
void *s_inventoryManager;
void *s_engine; // VEngineClient014

bool s_installed;
bool s_givenUp;
bool s_broken; // a call faulted: nothing more this session
Clock::time_point s_nextTry;

// Handed over from the GC's thread.
std::mutex s_lock;
std::unordered_map<uint64_t, std::vector<Look>> s_byOwner; // guarded by s_lock
uint32_t s_generation;                                      // guarded by s_lock; bumped on every change

// The game's thread only.
uint32_t s_seenGeneration = ~0u;
std::deque<Look> s_queue;
std::unordered_set<std::string> s_queuedKeys;
std::unordered_set<std::string> s_madeKeys; // this map
std::vector<uint8_t *> s_views;            // this side's, each holding its materials
std::unordered_map<uint64_t, int> s_queuedSide; // owner -> the side their items were queued for
bool s_inGame;
Clock::time_point s_nextCheck;
unsigned s_freeMb = ~0u;   // the game's free memory at the last check
bool s_lowMemory;          // under the floor: nothing more made
bool s_saidLowMemory;      // ...said once a map
unsigned s_batchFreeMb;    // free memory when the first item of this side was made (0 = none made yet)
bool s_reportPending;
Clock::time_point s_reportAt;
Clock::time_point s_next;
int s_madeSkins, s_madeStickersOnly, s_unknown;
double s_slowestMs;

// CAttributeList::SetOrAddAttributeValueByName(name, value): thiscall, the
// value in xmm2, the name on the stack, ret 4.
__declspec(naked) void __stdcall CallSetAttribute(void * /*fn*/, void * /*list*/, const char * /*name*/,
    uint32_t /*bits*/)
{
    __asm
    {
        push ebp
        mov ebp, esp
        movd xmm2, dword ptr [ebp + 20]
        mov ecx, dword ptr [ebp + 12]
        push dword ptr [ebp + 16]
        call dword ptr [ebp + 8]
        pop ebp
        ret 16
    }
}

// The game's calls for one look, each guarded: false if any of them faulted
// (then nothing more is made this session). `initialized` says whether the
// game knew the definition; the view is constructed either way and must be
// destroyed if it is not kept.
bool MakeGuarded(uint8_t *view, uint32_t defIndex, const char *const *names, const uint32_t *bits, int count,
    bool painted, bool &constructed, bool &initialized)
{
    __try
    {
        s_ctor(view);
        constructed = true;
        s_init(view, static_cast<int>(defIndex), kUseScriptValue, kUseScriptValue, 0);
        initialized = view[kInitialized] != 0;
        if (!initialized)
        {
            return true;
        }
        for (int i = 0; i < count; i++)
        {
            CallSetAttribute(s_setAttribute, view + kAttributeList, names[i], bits[i]);
            void **description = reinterpret_cast<void **>(view + kDescription);
            if (*description)
            {
                void *object = *description;
                (*reinterpret_cast<DeleteFn **>(object))[0](object, 1);
                *description = nullptr;
            }
        }
        if (painted)
        {
            s_updateMaterial(view, 0, 0xFFFF, 9);
            (*reinterpret_cast<InsertJobFn **>(s_inventoryManager))[kInsertJobSlot](s_inventoryManager, view);
        }
        s_stickerMaterials(view);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

bool DestroyGuarded(uint8_t *view)
{
    __try
    {
        s_dtor(view);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

bool IsInGameGuarded(bool &inGame)
{
    __try
    {
        inGame = (*reinterpret_cast<IsInGameFn **>(s_engine))[kIsInGameSlot](s_engine);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

std::string KeyOf(const Look &look)
{
    std::string key = std::to_string(look.defIndex);
    for (const auto &attribute : look.attributes)
    {
        char part[96];
        snprintf(part, sizeof(part), "|%s=%08x", attribute.first.c_str(), attribute.second);
        key += part;
    }
    return key;
}

double MsSince(Clock::time_point since)
{
    return std::chrono::duration<double, std::milli>(Clock::now() - since).count();
}

// Makes the hidden 3D view of one item ahead of time, so the first look at it
// does not stutter.
void Make(const Look &look)
{
    std::vector<const char *> names;
    std::vector<uint32_t> bits;
    for (const auto &attribute : look.attributes)
    {
        names.push_back(attribute.first.c_str());
        bits.push_back(attribute.second);
    }
    uint8_t *view = static_cast<uint8_t *>(_aligned_malloc(kViewSize, 16));
    if (!view)
    {
        return;
    }
    memset(view, 0, kViewSize);
    const Clock::time_point began = Clock::now();
    bool constructed = false, initialized = false;
    const bool ok = MakeGuarded(view, look.defIndex, names.data(), bits.data(), static_cast<int>(names.size()),
        look.painted, constructed, initialized);
    const double ms = MsSince(began);
    if (!ok)
    {
        // Left as it is (a half-made view could be on the game's queue):
        // never freed, nothing more made.
        s_broken = true;
        Platform::Print("item prewarm: making item %u faulted in the game's code; nothing more made this session\n",
            look.defIndex);
        return;
    }
    if (!initialized)
    {
        s_unknown++;
        if (constructed && !DestroyGuarded(view))
        {
            s_broken = true;
            return;
        }
        _aligned_free(view);
        return;
    }
    s_views.push_back(view);
    (look.painted ? s_madeSkins : s_madeStickersOnly)++;
    s_slowestMs = ms > s_slowestMs ? ms : s_slowestMs;
}

// The game's free memory (its 4 GB of room, less what is in use), in MB.
unsigned FreeMb()
{
    MEMORYSTATUSEX status{};
    status.dwLength = sizeof(status);
    if (!GlobalMemoryStatusEx(&status))
    {
        return ~0u; // not known: taken as plenty
    }
    return static_cast<unsigned>(status.ullAvailVirtual >> 20);
}

// Throws away every item view made ahead of time.
void DestroyAll(const char *why)
{
    size_t destroyed = 0;
    for (uint8_t *view : s_views)
    {
        if (!DestroyGuarded(view))
        {
            s_broken = true;
            Platform::Print("item prewarm: destroying a made item faulted; the rest are left\n");
            break;
        }
        _aligned_free(view);
        destroyed++;
    }
    s_views.clear();
    if (destroyed)
    {
        Platform::Print("item prewarm: %s: %u made items let go (%d skins, %d with stickers only, %d unknown; "
                        "slowest %.1f ms on the game's thread; the player's own items are kept)\n",
            why, static_cast<unsigned>(destroyed), s_madeSkins, s_madeStickersOnly, s_unknown, s_slowestMs);
    }
    s_madeSkins = s_madeStickersOnly = s_unknown = 0;
    s_slowestMs = 0.0;
    s_batchFreeMb = 0;
    s_reportPending = false;
}

// Everything queued or made is forgotten: the next look at the owners queues afresh.
void ForgetQueue()
{
    s_queue.clear();
    s_queuedKeys.clear();
    s_madeKeys.clear();
    s_queuedSide.clear();
    s_seenGeneration = ~0u;
}

// --- finding the game's code ---------------------------------------------------

// Finds one named part (such as the code) of a loaded DLL.
bool Section(HMODULE module, const char *name, uint8_t *&begin, uint8_t *&end)
{
    const uint8_t *base = reinterpret_cast<const uint8_t *>(module);
    const IMAGE_DOS_HEADER *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE)
    {
        return false;
    }
    const IMAGE_NT_HEADERS *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE)
    {
        return false;
    }
    const size_t nameLength = strlen(name);
    const IMAGE_SECTION_HEADER *section = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; i++, section++)
    {
        if (memcmp(section->Name, name, nameLength) == 0 &&
            (nameLength == IMAGE_SIZEOF_SHORT_NAME || section->Name[nameLength] == '\0'))
        {
            begin = const_cast<uint8_t *>(base) + section->VirtualAddress;
            end = begin + section->Misc.VirtualSize;
            return true;
        }
    }
    return false;
}

constexpr int16_t _ = -1;

bool Matches(const uint8_t *at, const int16_t *pattern, size_t length)
{
    for (size_t i = 0; i < length; i++)
    {
        if (pattern[i] >= 0 && at[i] != static_cast<uint8_t>(pattern[i]))
        {
            return false;
        }
    }
    return true;
}

// A byte pattern with wildcards (-1 = any byte), found exactly once.
uint8_t *FindOnce(uint8_t *begin, uint8_t *end, const int16_t *pattern, size_t length)
{
    uint8_t *found = nullptr;
    for (uint8_t *at = begin; at + length <= end; at++)
    {
        if (Matches(at, pattern, length))
        {
            if (found)
            {
                return nullptr; // twice: not the build this was written for
            }
            found = at;
        }
    }
    return found;
}

uint8_t *CallTarget(uint8_t *call) // an E8 rel32 at `call`
{
    int32_t relative;
    memcpy(&relative, call + 1, sizeof(relative));
    return call + 5 + relative;
}

uint32_t Imm32(const uint8_t *at)
{
    uint32_t value;
    memcpy(&value, at, sizeof(value));
    return value;
}

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

// InitializeAttributes, client 0x6D60EF: the end of the fallback path (above).
const int16_t kMaterialsTail[] = {
    0x6A, 0x09, 0x68, 0xFF, 0xFF, 0x00, 0x00, 0x6A, 0x00, 0x8B, 0xCF,
    0xE8, _, _, _, _,             // +11 UpdateGeneratedMaterial
    0xA1, _, _, _, _,             // +16 mov eax, [manager]
    0xB9, _, _, _, _,             // +21 mov ecx, manager
    0x57, 0xFF, 0x50, 0x40,       //     push edi / call [eax+40h]
    0x8B, 0xCF,
    0xE8, _, _, _, _,             // +32 GenerateStickerMaterials
    0x5F, 0x5E, 0x5B,
};
// InitializeAttributes, client 0x6D5FB0: the paint kit set through the attribute list.
const int16_t kPaintKitSet[] = {
    0x8B, 0x86, 0xD8, 0x31, 0x00, 0x00, 0x85, 0xC0, 0x7E, 0x31, 0x66, 0x0F, 0x6E, 0xD0,
    0x8D, 0x8F, 0x44, 0x02, 0x00, 0x00, // lea ecx, [edi+244h]
    0x0F, 0x5B, 0xD2,
    0x68, _, _, _, _,             // +23 "set item texture prefab"
    0xE8, _, _, _, _,             // +28 SetOrAddAttributeValueByName
    0x8B, 0x8F, 0x28, 0x02, 0x00, 0x00, // mov ecx, [edi+228h]
};
// client 0x6E4932: a C_EconItemView allocated (3F0h bytes) and constructed.
const int16_t kViewAlloc[] = {
    0x68, 0xF0, 0x03, 0x00, 0x00, 0x89, 0x5D, 0xF8, 0x8B, 0x01, 0xFF, 0x50, 0x04, 0x85, 0xC0, 0x74, 0x0C, 0x8B, 0xC8,
    0xE8, _, _, _, _, // +19 the constructor
};
// The constructor's vtable writes, at +5Bh into it.
const int16_t kCtorVtables[] = {
    0xC7, 0x07, _, _, _, _, 0xC7, 0x47, 0x04, _, _, _, _, 0xC7, 0x47, 0x0C, _, _, _, _, 0xC7, 0x47, 0x10, _, _, _, _,
    0xC7, 0x47, 0x2C, 0x00, 0x00, 0x00, 0x00,
};
constexpr size_t kCtorVtablesAt = 0x5B;
// The destructor, client 0x714D20: the vtables written back first.
const int16_t kDtorStart[] = {
    0x53, 0x56, 0x8B, 0xF1, 0x57, 0x8D, 0x8E, 0xA4, 0x00, 0x00, 0x00,
    0xC7, 0x06, _, _, _, _, 0xC7, 0x46, 0x04, _, _, _, _, 0xC7, 0x46, 0x0C, _, _, _, _, 0xC7, 0x46, 0x10, _, _, _, _,
    0xE8,
};
// client 0x72C476: Init(definition, 9999, 9999, 1) on a view on the stack.
const int16_t kInitCall[] = {
    0x6A, 0x01, 0x68, 0x0F, 0x27, 0x00, 0x00, 0x68, 0x0F, 0x27, 0x00, 0x00, 0x0F, 0xB7, 0x04, 0x01,
    0x8D, 0x8D, 0xF4, 0xF9, 0xFF, 0xFF, 0x50,
    0xE8, _, _, _, _, // +23 Init
};
const int16_t kInitStart[] = {
    0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF8, 0x51, 0x53, 0x56, 0x8B, 0xF1, 0x57, 0xC7, 0x86, 0x54, 0x02, 0x00, 0x00,
};
const int16_t kUpdateMaterialStart[] = { 0x55, 0x8B, 0xEC, 0x53, 0x56, 0x57, 0x8B, 0x7D, 0x10, 0x8B, 0xF1, 0x83, 0xFF, 0x09 };
const int16_t kStickerMaterialsStart[] = { 0x55, 0x8B, 0xEC, 0x81, 0xEC, _, _, 0x00, 0x00, 0x53, 0x56, 0x8B, 0xD9 };
const int16_t kSetAttributeStart[] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, _, 0x53, 0x56, 0x8B, 0xF1, 0xF3, 0x0F, 0x11, 0x55 };

// Finds the game functions that make and destroy an item view.
void Install()
{
    HMODULE client = GetModuleHandleA("client.dll");
    HMODULE engine = GetModuleHandleA("engine.dll");
    if (!client || !engine)
    {
        return; // not loaded yet (or a dedicated server, which never loads client.dll)
    }
    s_givenUp = true; // one attempt once the modules are there

    if (!GetConfig().ItemPrewarm())
    {
        Platform::Print("item prewarm: off (item_prewarm 0)\n");
        return;
    }

    uint8_t *begin = nullptr, *end = nullptr;
    if (!Section(client, ".text", begin, end))
    {
        Platform::Print("item prewarm: client.dll sections not found; other players' items made as the game does\n");
        return;
    }
    const char *missing = nullptr;
    uint8_t *tail = FindOnce(begin, end, kMaterialsTail, COUNT(kMaterialsTail));
    uint8_t *paint = FindOnce(begin, end, kPaintKitSet, COUNT(kPaintKitSet));
    uint8_t *alloc = FindOnce(begin, end, kViewAlloc, COUNT(kViewAlloc));
    uint8_t *dtor = FindOnce(begin, end, kDtorStart, COUNT(kDtorStart));
    uint8_t *initCall = FindOnce(begin, end, kInitCall, COUNT(kInitCall));
    if (!tail)
        missing = "InitializeAttributes' material calls";
    else if (!paint)
        missing = "InitializeAttributes' paint kit";
    else if (!alloc)
        missing = "the item view's allocation";
    else if (!dtor)
        missing = "the item view's destructor";
    else if (!initCall)
        missing = "the item view's Init";
    uint8_t *updateMaterial = nullptr, *stickerMaterials = nullptr, *setAttribute = nullptr, *ctor = nullptr,
            *init = nullptr;
    if (!missing)
    {
        updateMaterial = CallTarget(tail + 11);
        stickerMaterials = CallTarget(tail + 32);
        setAttribute = CallTarget(paint + 28);
        ctor = CallTarget(alloc + 19);
        init = CallTarget(initCall + 23);
        auto inText = [begin, end](const uint8_t *at, size_t length) { return at >= begin && at + length <= end; };
        if (Imm32(tail + 17) != Imm32(tail + 22))
            missing = "the inventory manager";
        else if (!inText(updateMaterial, 16) || !Matches(updateMaterial, kUpdateMaterialStart, COUNT(kUpdateMaterialStart)))
            missing = "UpdateGeneratedMaterial";
        else if (!inText(stickerMaterials, 16) || !Matches(stickerMaterials, kStickerMaterialsStart, COUNT(kStickerMaterialsStart)))
            missing = "GenerateStickerMaterials";
        else if (!inText(setAttribute, 16) || !Matches(setAttribute, kSetAttributeStart, COUNT(kSetAttributeStart)))
            missing = "SetOrAddAttributeValueByName";
        else if (!inText(init, 24) || !Matches(init, kInitStart, COUNT(kInitStart)))
            missing = "Init";
        else if (!inText(ctor, kCtorVtablesAt + COUNT(kCtorVtables))
                 || !Matches(ctor + kCtorVtablesAt, kCtorVtables, COUNT(kCtorVtables)))
            missing = "the item view's constructor";
        else
        {
            // the constructor and the destructor write the same four vtables
            const size_t ctorAt[] = { 2, 9, 16, 23 }, dtorAt[] = { 13, 20, 27, 34 };
            for (int i = 0; i < 4; i++)
            {
                if (Imm32(ctor + kCtorVtablesAt + ctorAt[i]) != Imm32(dtor + dtorAt[i]))
                {
                    missing = "a constructor and destructor of the same class";
                }
            }
        }
        const char *paintName = reinterpret_cast<const char *>(static_cast<uintptr_t>(Imm32(paint + 24)));
        if (!missing && (IsBadReadPtr(paintName, 24) || strcmp(paintName, "set item texture prefab") != 0))
        {
            missing = "the paint kit's attribute name";
        }
    }
    if (missing)
    {
        Platform::Print("item prewarm: %s was not found as expected (a different client.dll?); other players' items "
                        "made as the game does\n",
            missing);
        return;
    }
    auto createInterface = reinterpret_cast<CreateInterfaceFn>(GetProcAddress(engine, "CreateInterface"));
    s_engine = createInterface ? createInterface("VEngineClient014", nullptr) : nullptr;
    if (!s_engine)
    {
        Platform::Print("item prewarm: the engine interface was not found; other players' items made as the game does\n");
        return;
    }
    s_ctor = reinterpret_cast<CtorFn>(ctor);
    s_dtor = reinterpret_cast<DtorFn>(dtor);
    s_init = reinterpret_cast<InitFn>(init);
    s_setAttribute = setAttribute;
    s_updateMaterial = reinterpret_cast<UpdateMaterialFn>(updateMaterial);
    s_stickerMaterials = reinterpret_cast<StickerMaterialsFn>(stickerMaterials);
    s_inventoryManager = reinterpret_cast<void *>(static_cast<uintptr_t>(Imm32(tail + 22)));
    s_installed = true;
    Platform::Print("item prewarm: on: other players' skins and stickers made in quiet moments, ahead of first sight\n");
}

// The owners' looks for the side each is on now into the queue (what is not
// made or queued yet). `sidesMoved` asks for a look at the sides even when
// no new looks have come in (once a second). Answers true when most players'
// sides have swapped since their items were queued: halftime.
bool TakeLooks(bool sidesMoved)
{
    std::unique_lock<std::mutex> lock(s_lock, std::try_to_lock); // never waits on the GC's thread
    if (!lock.owns_lock() || (s_generation == s_seenGeneration && !sidesMoved))
    {
        return false;
    }
    // A swap first: the owners whose side differs from the one their items were queued for.
    int known = 0, swapped = 0;
    for (const auto &owner : s_byOwner)
    {
        const auto queued = s_queuedSide.find(owner.first);
        const int side = ClientWinChance::TeamOf(owner.first);
        if (queued == s_queuedSide.end() || side == 0)
        {
            continue;
        }
        known++;
        if (side != queued->second)
        {
            swapped++;
        }
    }
    if (swapped >= 2 && swapped * 2 >= known)
    {
        return true; // the caller lets this side's items go and asks again
    }
    s_seenGeneration = s_generation;
    for (const auto &owner : s_byOwner)
    {
        const int side = ClientWinChance::TeamOf(owner.first);
        if (side != kSideT && side != kSideCT)
        {
            continue; // not on a side yet (or a spectator): asked again in a second
        }
        s_queuedSide[owner.first] = side; // one player changing sides alone: their new side's items are added
        for (const Look &look : owner.second)
        {
            if (!(side == kSideT ? look.forT : look.forCT))
            {
                continue; // the other side's gun
            }
            std::string key = KeyOf(look);
            if (!s_madeKeys.count(key) && s_queuedKeys.insert(key).second)
            {
                s_queue.push_back(look);
            }
        }
    }
    return false;
}

} // namespace

// Another player's looks, from the match (the GC's thread). An empty list
// forgets that owner (made materials stay until the map ends).
void SetLooks(uint64_t ownerSteamId, std::vector<Look> looks)
{
    std::lock_guard<std::mutex> lock(s_lock);
    if (looks.empty())
    {
        s_byOwner.erase(ownerSteamId);
    }
    else
    {
        s_byOwner[ownerSteamId] = std::move(looks);
    }
    s_generation++;
}

// Called every tick: makes views for the items of the side being played, and
// lets them go when it is over.
void Update()
{
    const Clock::time_point now = Clock::now();
    if (!s_installed)
    {
        if (!s_givenUp && now >= s_nextTry)
        {
            s_nextTry = now + std::chrono::milliseconds{ 500 }; // GetModuleHandle takes the loader lock
            Install();
        }
        return;
    }
    if (s_broken)
    {
        return;
    }
    bool inGame = false;
    if (!IsInGameGuarded(inGame))
    {
        s_broken = true;
        Platform::Print("item prewarm: asking the engine whether a map is loaded faulted; off from now on\n");
        return;
    }
    if (!inGame)
    {
        if (s_inGame || !s_views.empty())
        {
            DestroyAll("the map ended");
            ForgetQueue(); // everything queued again on the next map
            s_inGame = false;
            s_saidLowMemory = false;
        }
        return;
    }
    if (!s_inGame)
    {
        s_inGame = true;
        s_next = now + kSettle;
    }
    bool sidesMoved = false;
    if (now >= s_nextCheck)
    {
        s_nextCheck = now + kCheckEvery;
        sidesMoved = true;
        s_freeMb = FreeMb();
        if (!s_lowMemory && s_freeMb < kFreeFloorMb)
        {
            s_lowMemory = true;
            if (!s_saidLowMemory)
            {
                s_saidLowMemory = true;
                Platform::Print("item prewarm: paused: the game has %u MB of its memory free, under %u MB; the rest of "
                                "the skins are made the first time they are seen, as the game always did\n",
                    s_freeMb, kFreeFloorMb);
            }
        }
        else if (s_lowMemory && s_freeMb >= kFreeResumeMb)
        {
            s_lowMemory = false;
        }
        if (s_reportPending && now >= s_reportAt)
        {
            s_reportPending = false;
            const int took = static_cast<int>(s_batchFreeMb) - static_cast<int>(s_freeMb);
            Platform::Print("item prewarm: holding %d skins and %d items with stickers only for the side being played; "
                            "the game's free memory went from %u MB to %u MB while they were made (about %d MB)\n",
                s_madeSkins, s_madeStickersOnly, s_batchFreeMb, s_freeMb, took > 0 ? took : 0);
        }
    }
    if (TakeLooks(sidesMoved))
    {
        // Halftime: the sides swapped. This side's items go and the new side's come in.
        DestroyAll("the sides swapped");
        ForgetQueue();
        TakeLooks(true);
        s_next = now + kSettle;
    }
    if (now < s_next || s_queue.empty() || s_views.size() >= kViewsMost || s_lowMemory || ClientWinChance::RoundLive())
    {
        return;
    }
    if (s_batchFreeMb == 0)
    {
        s_batchFreeMb = s_freeMb != ~0u ? s_freeMb : FreeMb();
    }
    Look look = std::move(s_queue.front());
    s_queue.pop_front();
    std::string key = KeyOf(look);
    s_queuedKeys.erase(key);
    s_madeKeys.insert(key);
    Make(look);
    s_next = now + kGap;
    if (s_queue.empty())
    {
        Platform::Print("item prewarm: every look known so far for the side each player is on made (%d skins, %d with "
                        "stickers only, %d unknown; slowest %.1f ms on the game's thread)\n",
            s_madeSkins, s_madeStickersOnly, s_unknown, s_slowestMs);
        s_reportPending = true; // the memory line, once the composite thread has caught up
        s_reportAt = now + kReportAfter;
    }
}

} // namespace ClientItemPrewarm

#else

namespace ClientItemPrewarm
{
void SetLooks(uint64_t, std::vector<Look>)
{
}
void Update()
{
}
} // namespace ClientItemPrewarm

#endif
