#include "stdafx.h"
#include "cs2_items.h"
#include "platform.h"

// See cs2_items.h. Windows game (client.dll / listen server.dll), and since
// 7 Nov 2026 the buy fixes on the Linux dedicated servers (server.so).

#if defined(__linux__) && defined(__i386__)
#include <dlfcn.h>
#include <link.h>
#include <sys/mman.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>
#endif

#if defined(_WIN32) && !defined(_WIN64)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winternl.h>

#include <algorithm>
#include <map>
#include <memory>
#include <set>

namespace
{
// --- what is read out of a module's CEconItemSchema::BInit -------------------
//
//   push 0 / push 0 (client) or push ecx / push 0 (server) /
//   push offset "CEconItemSchema" / mov ecx,eax / call KeyValues::KeyValues
//   mov eax,[g_pFullFileSystem] / test eax,eax / jz +5 / add eax,4  (IBaseFileSystem)
//   push 0 / push [ebp+0Ch] / push edi | push [ebp+8] / push eax / call KeyValues::LoadFromFile
//   call [KeyValuesSystem] / push 2Ch / mov ecx,eax / mov edx,[eax] / call [edx+8]  (AllocKeyValuesMemory)
//   mov eax,[eax+0FCh] / (mov ecx,esi) / call eax                                  (BInitSchema)
using KvCtorFn = void *(__thiscall *)(void *self, const char *name, void *customSystem, int ownsCustomSystem);
using KvLoadFromFileFn = bool(__thiscall *)(void *self, void *fileSystem, const char *file, const char *pathId,
    int refreshCache);
using KeyValuesSystemFn = void *(__cdecl *)();
using BInitSchemaFn = bool(__fastcall *)(void *schema, void *edx, void *keyValues, void *errors);

constexpr uint32_t kKvPeer = 0x1C; // KeyValues::m_pPeer
constexpr uint32_t kKvSub = 0x20;  // KeyValues::m_pSub

struct VtableHook
{
    void **vtable = nullptr;
    BInitSchemaFn original = nullptr;
};

struct ModuleHook
{
    const char *name = nullptr;
    bool done = false;
    KvCtorFn ctor = nullptr;
    KvLoadFromFileFn loadFromFile = nullptr;
    KeyValuesSystemFn *keyValuesSystem = nullptr; // the import slot
    void **fileSystem = nullptr;                  // &g_pFullFileSystem
    uint32_t slot = 0;                            // BInitSchema's byte offset in the vtable
    VtableHook vtables[4];
    int vtableCount = 0;
};

ModuleHook s_modules[2] = { { "client.dll" }, { "server.dll" } };

bool Section(HMODULE module, bool code, uint8_t *&start, uint8_t *&end, int which = 0)
{
    uint8_t *base = reinterpret_cast<uint8_t *>(module);
    auto *dos = reinterpret_cast<IMAGE_DOS_HEADER *>(base);
    auto *nt = reinterpret_cast<IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
    IMAGE_SECTION_HEADER *section = IMAGE_FIRST_SECTION(nt);
    int seen = 0;
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; i++)
    {
        const bool isCode = (section[i].Characteristics & IMAGE_SCN_CNT_CODE) != 0;
        if (isCode == code && seen++ == which)
        {
            start = base + section[i].VirtualAddress;
            end = start + section[i].Misc.VirtualSize;
            return true;
        }
    }
    return false;
}

uint8_t *Find(uint8_t *start, uint8_t *end, const void *bytes, size_t size)
{
    for (uint8_t *p = start; p + size <= end; p++)
    {
        if (*p == *static_cast<const uint8_t *>(bytes) && memcmp(p, bytes, size) == 0)
        {
            return p;
        }
    }
    return nullptr;
}

// pattern: 0x100 = any byte
uint8_t *Match(uint8_t *start, uint8_t *end, const uint16_t *pattern, size_t size)
{
    for (uint8_t *p = start; p + size <= end; p++)
    {
        size_t i = 0;
        while (i < size && (pattern[i] == 0x100 || p[i] == pattern[i]))
        {
            i++;
        }
        if (i == size)
        {
            return p;
        }
    }
    return nullptr;
}

uint32_t U32(const uint8_t *p)
{
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

uint8_t *Rel32(uint8_t *at) // at = the rel32 itself
{
    return at + 4 + static_cast<int32_t>(U32(at));
}

uint8_t *&Sub(uint8_t *kv) { return *reinterpret_cast<uint8_t **>(kv + kKvSub); }
uint8_t *&Peer(uint8_t *kv) { return *reinterpret_cast<uint8_t **>(kv + kKvPeer); }
uint32_t Symbol(const uint8_t *kv) { return U32(kv) & 0xFFFFFF; } // KeyValues::m_iKeyName (interned, case-blind)

bool AllChildrenAreBlocks(uint8_t *kv)
{
    uint8_t *child = Sub(kv);
    if (!child)
    {
        return false;
    }
    for (; child; child = Peer(child))
    {
        if (!Sub(child))
        {
            return false;
        }
    }
    return true;
}

void Append(uint8_t *parent, uint8_t *node)
{
    Peer(node) = nullptr;
    uint8_t **link = &Sub(parent);
    while (*link)
    {
        link = &Peer(*link);
    }
    *link = node;
}

// Moves the extra file's keys into the main tree. A top-level block joins the
// main tree's first block of that name, and a block of blocks inside it
// ("alternate_icons2" > "weapon_icons") joins the main one of that name: the
// schema collects every "items" / "paint_kits" block, but looks only at the
// FIRST "alternate_icons2", so a second one would be ignored (the icons were
// missed that way at first and the game drew its own, 26 Oct 2026). Anything
// else (an item, a paint kit...) is added as it is -- unless the main tree
// already has a block of that name there (a paint kit of the same id, an
// icon of the same key): then the extra file's block REPLACES it (28 Oct
// 2026, for the CS2 looks of the stock Dopplers: their paint kits live in
// items_game.txt, which the host gates on, so they are overridden here).
//
// "seasonaloperations" (3 Nov 2026, the custom operation, client_operation.h)
// is the exception: a season in the extra file REPLACES the game's season of
// that number, whole. The game keeps each season in a "seasonaloperations"
// block of its own (items_game.txt has three, for seasons 8, 9 and 10), so
// the plain rule above would put the extra season into the FIRST of them and
// leave the game's in place -- and a season defined twice fails the client's
// whole schema ("Duplicate Seasonal Operation definition id %d", client
// 0x708440) -- while a season whose entries are all blocks (a shop of
// operational_point_redeemable entries) would be MERGED into the game's,
// mixing the two seasons' rewards. So every season of the same number is
// first unlinked from every "seasonaloperations" block of the main tree
// (DropReplacedSeasons), and MergeInto never merges into a season.
int s_replaced;
constexpr uint32_t kNoSymbol = 0xFFFFFFFF; // never a Symbol() (24 bits)
uint32_t s_seasonsSymbol = kNoSymbol;      // "seasonaloperations", per module (MergeExtra)
// Adds our extra items to the game's item list as it is read.
int MergeInto(uint8_t *destination, uint8_t *first, int depth)
{
    int added = 0;
    for (uint8_t *node = first; node;)
    {
        uint8_t *next = Peer(node);
        uint8_t *match = nullptr;
        const bool season = depth == 1 && Symbol(destination) == s_seasonsSymbol; // replaced, never merged
        if (depth < 2 && Sub(node) && !season && (depth == 0 || AllChildrenAreBlocks(node)))
        {
            for (uint8_t *existing = Sub(destination); existing; existing = Peer(existing))
            {
                if (Symbol(existing) == Symbol(node) && Sub(existing))
                {
                    match = existing;
                    break;
                }
            }
        }
        if (match)
        {
            uint8_t *children = Sub(node);
            Sub(node) = nullptr; // (the emptied node itself is left: a few bytes, once)
            added += MergeInto(match, children, depth + 1);
        }
        else
        {
            if (depth >= 1 && Sub(node))
            {
                for (uint8_t **link = &Sub(destination); *link; link = &Peer(*link))
                {
                    if (Symbol(*link) == Symbol(node) && Sub(*link))
                    {
                        *link = Peer(*link); // the main tree's block is unlinked (its bytes stay: a few, once)
                        s_replaced++;
                        break;
                    }
                }
            }
            Append(destination, node);
            added++;
        }
        node = next;
    }
    return added;
}

// Unlinks from every "seasonaloperations" block of the main tree each season
// the extra file's "seasonaloperations" blocks define (see above MergeInto).
int DropReplacedSeasons(uint8_t *mainRoot, uint8_t *extraFirst)
{
    int dropped = 0;
    for (uint8_t *extraBlock = extraFirst; extraBlock; extraBlock = Peer(extraBlock))
    {
        if (Symbol(extraBlock) != s_seasonsSymbol || !Sub(extraBlock))
        {
            continue;
        }
        for (uint8_t *season = Sub(extraBlock); season; season = Peer(season))
        {
            if (!Sub(season))
            {
                continue;
            }
            for (uint8_t *block = Sub(mainRoot); block; block = Peer(block))
            {
                if (Symbol(block) != s_seasonsSymbol)
                {
                    continue;
                }
                for (uint8_t **link = &Sub(block); *link;)
                {
                    if (Symbol(*link) == Symbol(season))
                    {
                        *link = Peer(*link); // unlinked (its bytes stay: a few, once)
                        dropped++;
                    }
                    else
                    {
                        link = &Peer(*link);
                    }
                }
            }
        }
    }
    return dropped;
}

// The extra file's keys merged into the main tree before the schema reads it.
void MergeExtra(ModuleHook &m, void *keyValues)
{
    if (!keyValues)
    {
        return;
    }
    void *system = (*m.keyValuesSystem)();
    void *memory = system ? (*reinterpret_cast<void *(__thiscall ***)(void *, int)>(system))[2](system, 0x2C)
                          : nullptr;
    if (!memory)
    {
        Platform::Print("cs2 items: %s: no KeyValues memory, %s not merged\n", m.name, Cs2Items::kExtraSchemaGamePath);
        return;
    }
    void *extra = m.ctor(memory, "CEconItemSchema", nullptr, 0);
    uint8_t *fs = static_cast<uint8_t *>(*m.fileSystem);
    if (!m.loadFromFile(extra, fs ? fs + 4 : nullptr, Cs2Items::kExtraSchemaGamePath, "MOD", 0))
    {
        Platform::Print("cs2 items: %s: no %s (nothing to merge)\n", m.name, Cs2Items::kExtraSchemaGamePath);
        return; // (the empty root is left: 44 bytes, once)
    }
    uint8_t *first = Sub(static_cast<uint8_t *>(extra));
    Sub(static_cast<uint8_t *>(extra)) = nullptr; // the main tree owns them from now on
    // The symbol of "seasonaloperations": key names are interned, so a
    // KeyValues made with that name carries it (44 bytes, once).
    s_seasonsSymbol = kNoSymbol;
    if (void *probe = (*reinterpret_cast<void *(__thiscall ***)(void *, int)>(system))[2](system, 0x2C))
    {
        m.ctor(probe, "seasonaloperations", nullptr, 0);
        s_seasonsSymbol = Symbol(static_cast<uint8_t *>(probe));
    }
    const int seasonsDropped =
        s_seasonsSymbol == kNoSymbol ? 0 : DropReplacedSeasons(static_cast<uint8_t *>(keyValues), first);
    s_replaced = 0;
    const int added = MergeInto(static_cast<uint8_t *>(keyValues), first, 0);
    Platform::Print("cs2 items: %s: %d entr%s of %s merged into the item schema (%d of them replacing the game's own)\n",
        m.name, added, added == 1 ? "y" : "ies", Cs2Items::kExtraSchemaGamePath, s_replaced);
    if (seasonsDropped)
    {
        Platform::Print("cs2 items: %s: %d of the game's \"seasonaloperations\" season(s) replaced by %s's\n", m.name,
            seasonsDropped, Cs2Items::kExtraSchemaGamePath);
    }
}

// Runs while the game reads its item list: adds our items to it.
template <int N>
bool __fastcall BInitSchemaHook(void *schema, void *, void *keyValues, void *errors)
{
    ModuleHook &m = s_modules[N];
    void **vtable = *static_cast<void ***>(schema);
    BInitSchemaFn original = nullptr;
    for (int i = 0; i < m.vtableCount; i++)
    {
        if (m.vtables[i].vtable == vtable)
        {
            original = m.vtables[i].original;
        }
    }
    if (!original)
    {
        original = m.vtables[0].original; // (cannot happen: only these vtables point here)
    }
    __try
    {
        MergeExtra(m, keyValues);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        Platform::Print("cs2 items: %s: merging %s faulted, the schema is the game's own\n", m.name,
            Cs2Items::kExtraSchemaGamePath);
    }
    return original(schema, nullptr, keyValues, errors);
}

BInitSchemaFn HookFor(int index)
{
    return index == 0 ? &BInitSchemaHook<0> : &BInitSchemaHook<1>;
}

// Finds the places in one DLL that read the item list and points them at ours.
void PatchModule(int index, HMODULE module)
{
    ModuleHook &m = s_modules[index];
    if (m.done || !module)
    {
        return;
    }
    m.done = true;
    uint8_t *codeStart, *codeEnd;
    if (!Section(module, true, codeStart, codeEnd))
    {
        return;
    }
    // the name string, then the push of it that builds the schema's KeyValues
    static const char kName[] = "\0CEconItemSchema"; // with the NUL before and after
    uint8_t *name = nullptr;
    for (int s = 0; s < 4 && !name; s++)
    {
        uint8_t *dataStart, *dataEnd;
        if (Section(module, false, dataStart, dataEnd, s))
        {
            uint8_t *found = Find(dataStart, dataEnd, kName, sizeof(kName)); // sizeof includes the final NUL
            name = found ? found + 1 : nullptr;
        }
    }
    if (!name)
    {
        Platform::Print("cs2 items: %s: schema name not found, not patched\n", m.name);
        return;
    }
    uint8_t push[8] = { 0x68, 0, 0, 0, 0, 0x8B, 0xC8, 0xE8 };
    const uint32_t nameAddress = reinterpret_cast<uint32_t>(name);
    memcpy(push + 1, &nameAddress, 4);
    uint8_t *ctorCall = Find(codeStart, codeEnd, push, sizeof(push));
    if (!ctorCall)
    {
        Platform::Print("cs2 items: %s: CEconItemSchema::BInit not found, not patched\n", m.name);
        return;
    }
    uint8_t *function = nullptr;
    for (uint8_t *p = ctorCall; p > ctorCall - 0x100; p--)
    {
        if (p[0] == 0x55 && p[1] == 0x8B && p[2] == 0xEC && (p[-1] == 0xCC || p[-1] == 0xC3 || p[-1] == 0x90))
        {
            function = p;
            break;
        }
    }
    if (!function)
    {
        Platform::Print("cs2 items: %s: start of BInit not found, not patched\n", m.name);
        return;
    }
    uint8_t *const end = function + 0x300 < codeEnd ? function + 0x300 : codeEnd;
    const uint16_t kLoad1[] = { 0x6A, 0x00, 0xFF, 0x75, 0x0C, 0x57, 0x50, 0xE8 };
    const uint16_t kLoad2[] = { 0x6A, 0x00, 0xFF, 0x75, 0x0C, 0xFF, 0x75, 0x08, 0x50, 0xE8 };
    const uint16_t kFs[] = { 0xA1, 0x100, 0x100, 0x100, 0x100, 0x85, 0xC0, 0x74, 0x05, 0x83, 0xC0, 0x04 };
    const uint16_t kKvs[] = { 0xFF, 0x15, 0x100, 0x100, 0x100, 0x100, 0x6A, 0x2C, 0x8B, 0xC8, 0x8B, 0x10, 0xFF,
        0x52, 0x08 };
    const uint16_t kSlot1[] = { 0x8B, 0x80, 0x100, 0x100, 0x00, 0x00, 0xFF, 0xD0 };
    const uint16_t kSlot2[] = { 0x8B, 0x80, 0x100, 0x100, 0x00, 0x00, 0x8B, 0xCE, 0xFF, 0xD0 };
    uint8_t *load = Match(function, end, kLoad1, 8);
    uint8_t *loadTarget = load ? Rel32(load + 8) : nullptr;
    if (!load && (load = Match(function, end, kLoad2, 10)) != nullptr)
    {
        loadTarget = Rel32(load + 10);
    }
    uint8_t *fs = Match(function, end, kFs, 12);
    uint8_t *kvs = Match(function, end, kKvs, 15);
    uint8_t *slot = Match(function, end, kSlot1, 8);
    if (!slot)
    {
        slot = Match(function, end, kSlot2, 10);
    }
    if (!loadTarget || !fs || !kvs || !slot)
    {
        Platform::Print("cs2 items: %s: BInit does not look as expected (%d%d%d%d), not patched\n", m.name,
            loadTarget != nullptr, fs != nullptr, kvs != nullptr, slot != nullptr);
        return;
    }
    m.ctor = reinterpret_cast<KvCtorFn>(Rel32(ctorCall + 8));
    m.loadFromFile = reinterpret_cast<KvLoadFromFileFn>(loadTarget);
    m.fileSystem = reinterpret_cast<void **>(U32(fs + 1));
    m.keyValuesSystem = reinterpret_cast<KeyValuesSystemFn *>(U32(kvs + 2));
    m.slot = U32(slot + 2);
    if (m.slot > 0x400 || (m.slot & 3))
    {
        Platform::Print("cs2 items: %s: odd BInitSchema slot %x, not patched\n", m.name, m.slot);
        return;
    }
    // every vtable whose first entry is BInit (CEconItemSchema, CCStrike15ItemSchema)
    const uint32_t functionAddress = reinterpret_cast<uint32_t>(function);
    for (int s = 0; s < 4 && m.vtableCount < 4; s++)
    {
        uint8_t *dataStart, *dataEnd;
        if (!Section(module, false, dataStart, dataEnd, s))
        {
            continue;
        }
        for (uint8_t *p = dataStart; p + 4 <= dataEnd && m.vtableCount < 4; p += 4)
        {
            if (U32(p) != functionAddress)
            {
                continue;
            }
            void **vtable = reinterpret_cast<void **>(p);
            void *entry = vtable[m.slot / 4];
            if (static_cast<uint8_t *>(entry) < codeStart || static_cast<uint8_t *>(entry) >= codeEnd)
            {
                continue;
            }
            DWORD oldProtect;
            if (!VirtualProtect(&vtable[m.slot / 4], sizeof(void *), PAGE_READWRITE, &oldProtect))
            {
                continue;
            }
            m.vtables[m.vtableCount].vtable = vtable;
            m.vtables[m.vtableCount].original = reinterpret_cast<BInitSchemaFn>(entry);
            m.vtableCount++;
            vtable[m.slot / 4] = reinterpret_cast<void *>(HookFor(index));
            VirtualProtect(&vtable[m.slot / 4], sizeof(void *), oldProtect, &oldProtect);
        }
    }
    Platform::Print("cs2 items: %s: item schema patched (%d vtable(s)); %s is merged at load\n", m.name,
        m.vtableCount, Cs2Items::kExtraSchemaGamePath);
}

// --- weapon data for the CS2-mesh items (28 Oct 2026) ---------------------------
//
// The buy wheel buys "buy unused <slot>": the server takes the item equipped in
// that slot (a CS2-mesh variant, def 9000+N) and asks CCSWeaponSystem for its
// weapon data BY DEFINITION INDEX (vtable +8 of the system's second base, the
// lazily built CCSWeaponInfo cache). A purchase of a CS2-mesh item did nothing
// at all, so that lookup is wrapped: when it comes back empty for a def above
// 9000, the stock weapon's data (def N) is handed back -- a CS2-mesh AK is the
// same gun as the stock AK. Each def's first answer is logged once, either way,
// so the log says whether the variant had data of its own.
using GetWeaponInfoFn = void *(__fastcall *)(void *self, void *edx, int def);
GetWeaponInfoFn s_ogWeaponInfo[2];
uint8_t s_weaponInfoSaid[2][1000];

// Runs when the game asks for a weapon's numbers: gives the new guns the numbers
// of the gun they stand in for.
template <int N>
void *__fastcall GetWeaponInfoHook(void *self, void *edx, int def)
{
    void *info = s_ogWeaponInfo[N](self, edx, def);
    if (def > 9000 && def < 10000)
    {
        uint8_t &said = s_weaponInfoSaid[N][def - 9000];
        if (!info)
        {
            void *stock = s_ogWeaponInfo[N](self, edx, def - 9000);
            if (!(said & 1))
            {
                said |= 1;
                Platform::Print("cs2 items: %s: no weapon data for def %d; the stock def %d's is used (%s)\n",
                    s_modules[N].name, def, def - 9000, stock ? "found" : "missing too");
            }
            return stock;
        }
        if (!(said & 2))
        {
            said |= 2;
            Platform::Print("cs2 items: %s: def %d has weapon data of its own\n", s_modules[N].name, def);
        }
    }
    return info;
}

// CCSWeaponSystem's vtable for its base at +0Ch, found from the MSVC RTTI:
// ".?AVCCSWeaponSystem@@" (type descriptor = name - 8) <- complete object
// locator {0, 0Ch, cd, &td} <- the vtable's meta slot (vtable - 4).
void PatchWeaponSystem(int index, HMODULE module)
{
    static bool done[2];
    if (done[index] || !module)
    {
        return;
    }
    done[index] = true;
    uint8_t *codeStart, *codeEnd;
    if (!Section(module, true, codeStart, codeEnd))
    {
        return;
    }
    static const char kName[] = ".?AVCCSWeaponSystem@@";
    uint8_t *name = nullptr;
    for (int s = 0; s < 6 && !name; s++)
    {
        uint8_t *a, *b;
        if (Section(module, false, a, b, s))
        {
            name = Find(a, b, kName, sizeof(kName)); // with the NUL
        }
    }
    if (!name)
    {
        Platform::Print("cs2 items: %s: CCSWeaponSystem not found; CS2-mesh items keep their own weapon data\n",
            s_modules[index].name);
        return;
    }
    const uint32_t td = reinterpret_cast<uint32_t>(name - 8);
    uint32_t col = 0;
    for (int s = 0; s < 6 && !col; s++)
    {
        uint8_t *a, *b;
        if (!Section(module, false, a, b, s))
        {
            continue;
        }
        for (uint8_t *p = a + 12; p + 4 <= b; p += 4)
        {
            if (U32(p) == td && U32(p - 12) == 0 && U32(p - 8) == 0x0C)
            {
                col = reinterpret_cast<uint32_t>(p - 12);
                break;
            }
        }
    }
    void **vtable = nullptr;
    for (int s = 0; s < 6 && col && !vtable; s++)
    {
        uint8_t *a, *b;
        if (!Section(module, false, a, b, s))
        {
            continue;
        }
        for (uint8_t *p = a; p + 16 <= b; p += 4)
        {
            if (U32(p) == col)
            {
                void **candidate = reinterpret_cast<void **>(p + 4);
                uint8_t *entry = static_cast<uint8_t *>(candidate[2]);
                // GetWeaponInfo(def) starts: push ebp / mov ebp,esp / sub esp,0Ch / push ebx / mov ebx,[ebp+8]
                if (entry >= codeStart && entry + 16 < codeEnd && entry[0] == 0x55 && entry[1] == 0x8B
                    && entry[2] == 0xEC && entry[3] == 0x83 && entry[4] == 0xEC)
                {
                    vtable = candidate;
                    break;
                }
            }
        }
    }
    if (!vtable)
    {
        Platform::Print("cs2 items: %s: CCSWeaponSystem's weapon-data lookup not found (locator %x); CS2-mesh items "
                        "keep their own weapon data\n", s_modules[index].name, col);
        return;
    }
    DWORD oldProtect;
    if (!VirtualProtect(&vtable[2], sizeof(void *), PAGE_READWRITE, &oldProtect))
    {
        return;
    }
    s_ogWeaponInfo[index] = reinterpret_cast<GetWeaponInfoFn>(vtable[2]);
    vtable[2] = index == 0 ? reinterpret_cast<void *>(&GetWeaponInfoHook<0>) : reinterpret_cast<void *>(&GetWeaponInfoHook<1>);
    VirtualProtect(&vtable[2], sizeof(void *), oldProtect, &oldProtect);
    Platform::Print("cs2 items: %s: weapon data for CS2-mesh items falls back to the stock weapon's\n",
        s_modules[index].name);
}

// --- per-kit composite inputs (29 Oct 2026) --------------------------------
//
// The compositor reads a finish's inputs from the item definition's paintable
// material: models/weapons/customization/<FolderName>/<Name>_masks / _ao /
// _surface / _pos.vtf (and v_models/<FolderName>/<OrigMat>.vmt, _exponent for
// the base) -- one set per gun. A CS2 kit's material mask (which parts are
// metal) and its AO belong to the KIT, so a second CS2 kit on the same gun was
// drawn with the first kit's (AK-47 | AUTOEXEC with The Oligarch's mask). A
// paint kit whose items_game entry names a "cs2_composite_name" now hands the
// compositor a copy of the paintable material with that Name; FolderName and
// OrigMat stay, so the model's material and the base texture are found as
// before, and only that kit's _masks/_ao/_surface/_pos are its own.
//
// The copy goes in where CreateCustomWeaponMaterials builds the
// CCSWeaponVisualsDataProcessor -- the constructor's one call:
//   mov ecx,[esi] / add ecx,ebx / push ecx / push ecx / lea ecx,[esp+58h] /
//   push ecx / mov ecx,eax / call CCSWeaponVisualsDataProcessor::ctor
// ctor(this, CCSWeaponVisualsDataCompare &&compare, const WeaponPaintableMaterial_t
// *material, material): compare+4 = the paint kit. WeaponPaintableMaterial_t is
// { char name[128]; char origMat[128]; char folder[128]; ... }, 0x194 bytes
// (the stride of the definition's array); the processor keeps the pointer, so
// each copy lives for good.
using ProcessorCtorFn = void *(__thiscall *)(void *self, void *compare, const void *material, const void *material2);
ProcessorCtorFn s_processorCtor = nullptr;
constexpr size_t kPaintableSize = 0x194;
constexpr size_t kPaintableName = 0x00;
constexpr size_t kPaintableOrigMat = 0x80;
constexpr size_t kPaintableFolder = 0x100;
constexpr size_t kPaintableText = 0x80;
std::mutex s_compositeLock;
std::unordered_map<uint32_t, std::string> s_compositeNames;                               // guarded
std::map<std::pair<const void *, uint32_t>, std::unique_ptr<uint8_t[]>> s_compositeCopies; // guarded

// Finds or makes the painting material for one finish.
__declspec(noinline) const void *CompositeMaterialFor(const void *compare, const void *material)
{
    if (!compare || !material)
    {
        return material;
    }
    const uint32_t kit = U32(static_cast<const uint8_t *>(compare) + 4);
    std::lock_guard<std::mutex> lock(s_compositeLock);
    auto name = s_compositeNames.find(kit);
    if (name == s_compositeNames.end() || name->second.empty() || name->second.size() >= kPaintableText)
    {
        return material;
    }
    std::unique_ptr<uint8_t[]> &copy = s_compositeCopies[{ material, kit }];
    if (!copy)
    {
        const uint8_t *from = static_cast<const uint8_t *>(material);
        copy.reset(new uint8_t[kPaintableSize]);
        memcpy(copy.get(), from, kPaintableSize);
        if (!copy[kPaintableOrigMat]) // the model's material is found by OrigMat, or by Name when that is empty
        {
            memcpy(copy.get() + kPaintableOrigMat, from + kPaintableName, kPaintableText);
            copy[kPaintableOrigMat + kPaintableText - 1] = 0;
        }
        memset(copy.get() + kPaintableName, 0, kPaintableText);
        memcpy(copy.get() + kPaintableName, name->second.data(), name->second.size());
        char folder[kPaintableText + 1] = {};
        memcpy(folder, from + kPaintableFolder, kPaintableText);
        Platform::Print("cs2 items: paint kit %u composites with customization/%s/%s_masks / _ao\n", kit, folder,
            name->second.c_str());
    }
    return copy.get();
}

// --- per-seed colour variants (6 Nov 2026, see Cs2Items::SetSeedVariants) ----
//
// The same constructor reads the paint kit (compare+4) and the seed (compare+8)
// out of the compare object it copies: the setup that follows
// (client.dll 10408770 in the owner's IDA database) calls GetPaintKitDefinition with
// the processor's copy of compare+4 and CUniformRandomStream::SetSeed with its
// copy of compare+8, then rolls offset x / y, rotation and the wear and grunge
// placement. CS2 rolls the same draws, then its kit's extra values. So for a
// kit with variants the seed's stream is rolled up to CS2's draw, the variant
// whose range holds the value is written into compare+4 for the constructor's
// copy, and the caller's compare object is put back as it was afterwards.

// Valve's CUniformRandomStream (vstdlib/random.cpp). Checked against the
// launcher-side port (sportfield/seeds/vrand.py) for seeds 0-1000, 13 draws.
class ValveStream
{
public:
    explicit ValveStream(int seed) : m_idum(seed < 0 ? seed : -seed), m_iy(0) {}

    int Next()
    {
        int j, k;
        if (m_idum <= 0 || !m_iy)
        {
            m_idum = (-m_idum < 1) ? 1 : -m_idum;
            for (j = kTab + 7; j >= 0; j--)
            {
                k = m_idum / kQ;
                m_idum = kA * (m_idum - k * kQ) - kR * k;
                if (m_idum < 0)
                {
                    m_idum += kM;
                }
                if (j < kTab)
                {
                    m_iv[j] = m_idum;
                }
            }
            m_iy = m_iv[0];
        }
        k = m_idum / kQ;
        m_idum = kA * (m_idum - k * kQ) - kR * k;
        if (m_idum < 0)
        {
            m_idum += kM;
        }
        j = m_iy / kDiv;
        if (j >= kTab || j < 0)
        {
            j &= kTab - 1;
        }
        m_iy = m_iv[j];
        m_iv[j] = m_idum;
        return m_iy;
    }

    float RandomFloat(float low, float high)
    {
        float fl = static_cast<float>((1.0 / kM) * Next());
        if (fl > 1.0 - 1.2e-7)
        {
            fl = static_cast<float>(1.0 - 1.2e-7);
        }
        return (fl * (high - low)) + low;
    }

private:
    static constexpr int kA = 16807, kM = 2147483647, kQ = 127773, kR = 2836, kTab = 32;
    static constexpr int kDiv = 1 + (kM - 1) / kTab;
    int m_idum, m_iy;
    int m_iv[kTab] = {};
};

std::unordered_map<uint32_t, std::vector<Cs2Items::SeedVariant>> s_seedVariants; // parent -> its variants; guarded by s_compositeLock
std::set<std::pair<uint32_t, uint32_t>> s_seedVariantLogged;                       // (parent, seed) printed once; guarded

// The paint kit the compositor should use for an item of kit `kit` with paint
// seed `seed`, or 0 to leave it alone.
__declspec(noinline) uint32_t SeedVariantFor(uint32_t kit, uint32_t seed)
{
    std::lock_guard<std::mutex> lock(s_compositeLock);
    auto found = s_seedVariants.find(kit);
    if (found == s_seedVariants.end() || found->second.empty())
    {
        return 0;
    }
    const std::vector<Cs2Items::SeedVariant> &variants = found->second;
    const Cs2Items::SeedVariant &first = variants.front();
    ValveStream stream(static_cast<int>(seed));
    for (uint32_t i = 0; i < first.draw; i++)
    {
        stream.Next();
    }
    const float rolled = stream.RandomFloat(first.rollMin, first.rollMax);
    uint32_t use = 0;
    for (const Cs2Items::SeedVariant &variant : variants)
    {
        if (rolled >= variant.lo && (rolled < variant.hi || (variant.hi >= first.rollMax && rolled <= variant.hi)))
        {
            use = variant.variant;
            break;
        }
    }
    if (s_seedVariantLogged.size() < 256 && s_seedVariantLogged.insert({ kit, seed }).second)
    {
        Platform::Print("cs2 items: paint kit %u seed %u rolls %.4f in CS2 -> drawn as paint kit %u\n", kit, seed,
            rolled, use ? use : kit);
    }
    return use;
}

#include "test_small_picture_paint.inc" // empty except in its own test build (29 Dec 2026)

// Runs when a skin painter is made: gives newer finishes the inputs they need.
void *__fastcall ProcessorCtorHook(void *self, void *, void *compare, const void *material, const void *material2)
{
    uint32_t *kitField = nullptr;
    uint32_t kitWas = 0;
    __try
    {
        if (compare)
        {
            uint8_t *object = static_cast<uint8_t *>(compare);
            const uint32_t variant = SeedVariantFor(U32(object + 4), U32(object + 8));
            if (variant)
            {
                kitField = reinterpret_cast<uint32_t *>(object + 4);
                kitWas = *kitField;
                *kitField = variant;
            }
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        kitField = nullptr;
    }
    const void *use = material;
    __try
    {
        use = CompositeMaterialFor(compare, material);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        use = material;
    }
#ifdef CSGC_TEST_SMALL_PICTURE
    TestLogPaint(compare, material, use);
#endif
    void *made = s_processorCtor(self, compare, use, material2 == material ? use : material2);
    if (kitField)
    {
        *kitField = kitWas; // the processor has its own copy; the caller's object is as it was
    }
    return made;
}

// Lets the skin painter take more pictures than it was made for, which newer
// finishes need.
void PatchCompositeInputs(HMODULE module)
{
    static bool done;
    if (done || !module)
    {
        return;
    }
    done = true;
    uint8_t *codeStart, *codeEnd;
    if (!Section(module, true, codeStart, codeEnd))
    {
        return;
    }
    static const uint16_t kCall[] = { 0x8B, 0x0E, 0x03, 0xCB, 0x51, 0x51, 0x8D, 0x4C, 0x24, 0x58, 0x51, 0x8B, 0xC8, 0xE8 };
    static const uint8_t kCtor[] = { 0x55, 0x8B, 0xEC, 0x53, 0x8B, 0xD9, 0x56, 0x57, 0x8D, 0x4B, 0x08, 0xC7, 0x43, 0x04,
        0x01, 0x00, 0x00, 0x00 }; // push ebp / mov ebp,esp / push ebx / mov ebx,ecx / push esi / push edi /
                                  // lea ecx,[ebx+8] / mov dword ptr [ebx+4],1
    const size_t callSize = sizeof(kCall) / sizeof(kCall[0]);
    uint8_t *site = Match(codeStart, codeEnd, kCall, callSize);
    if (!site || Match(site + 1, codeEnd, kCall, callSize))
    {
        Platform::Print("cs2 items: client.dll: the finish compositor's setup %s; every CS2 kit uses its gun's composite "
                        "inputs\n", site ? "is ambiguous" : "was not found");
        return;
    }
    uint8_t *rel = site + callSize;
    uint8_t *ctor = Rel32(rel);
    if (ctor < codeStart || ctor + sizeof(kCtor) > codeEnd || memcmp(ctor, kCtor, sizeof(kCtor)) != 0)
    {
        Platform::Print("cs2 items: client.dll: the finish compositor's setup is not the expected one; every CS2 kit uses "
                        "its gun's composite inputs\n");
        return;
    }
    s_processorCtor = reinterpret_cast<ProcessorCtorFn>(ctor);
    DWORD oldProtect;
    if (!VirtualProtect(rel, 4, PAGE_EXECUTE_READWRITE, &oldProtect))
    {
        return;
    }
    const int32_t to = static_cast<int32_t>(reinterpret_cast<uint8_t *>(&ProcessorCtorHook) - (rel + 4));
    memcpy(rel, &to, 4);
    VirtualProtect(rel, 4, oldProtect, &oldProtect);
    FlushInstructionCache(GetCurrentProcess(), rel, 4);
    Platform::Print("cs2 items: client.dll: paint kits with a cs2_composite_name get their own composite inputs\n");
}

// false when there is no items_game_cs2.txt (the CS2 ports folded into
// items_game.txt, or none at all): only the purchase-count fix is installed
bool s_mergeSchema = true;

// --- purchase counts for the CS2-mesh items (1 Nov 2026) ---------------------
//
// CCSPlayer::m_iWeaponPurchasesThisRound and m_iWeaponPurchasesThisMatch are
// int[256], indexed by item definition. CanAcquire's mp_weapons_allow_typecount
// check reads this round's count with the FULL definition index, so for a
// CS2-mesh variant (def 9000+N) it read an int some 35 KB past the array:
// whatever that memory held decided, and anything at or over the limit (5 in
// competitive, 2 in casual) answered "bought too many already", which
// HandleCommand_Buy_Internal turns into BUY_NOT_ALLOWED with no message. The
// wheel's "buy unused <slot>" for a CS2-mesh gun did nothing, silently (seen
// 1 Nov 2026: AK-47 9007, mp_weapons_allow_typecount 5). Deathmatch-style
// modes (-1, no limit) never read it, and the stray int is sometimes small,
// which is how an AWP 9009 had once bought fine.
// mp_weapons_max_gun_purchases_per_weapon_per_match's check (when it is 0 or
// more) reads this match's count the same way. The purchase itself counts with
// the LOW BYTE of the definition (movzx esi,al), so a CS2-mesh AK (9007 =
// 0x232F) was counted as a decoy (47), a Five-SeveN 9003 as a flashbang, a
// Glock 9004 as an HE and an AUG 9008 as an incendiary -- and the grenade
// checks read those counts. All three now use the stock weapon's definition N
// for 9000..9255 (a CS2-mesh AK counts as an AK; anything else above 255 keeps
// the low byte, as the count always did), so the reads and the count agree:
//   A  CanAcquire (server.dll, and client.dll's copy the buy menu predicts with):
//        call [edx] (GetDefinitionIndex) / mov esi,[typecount.m_pParent] /
//        movzx edi,ax / cmp esi,offset typecount      -> call thunk + 4 nops
//      ... later cmp [ebx+edi*4+m_iWeaponPurchasesThisRound],eax
//   C  CanAcquire, the per-match limit (both modules):
//        call [edx] / mov ecx,[maxpermatch.m_pParent] / movzx eax,ax /
//        mov [ebp-10h],eax / cmp ecx,offset maxpermatch -> call thunk + nop
//      ... later cmp [ebx+esi*4+m_iWeaponPurchasesThisMatch],eax (esi = [ebp-10h])
//   B  HandleCommand_Buy_Internal's gun purchase (server.dll):
//        call [edx] / movzx esi,al / lea ecx,[edi+m_iWeaponPurchasesThisRound] /
//        push esi / call GetForModify               -> call thunk + 4 nops
// Each site is found by its bytes, checked (the ConVar's m_pParent sits 1Ch
// into the same ConVar; the array read follows), and left alone otherwise.
// The thunks keep every register and flag the replaced instructions set.
uint32_t s_typecountConVar[2];       // the immediate of each module's "cmp esi, offset mp_weapons_allow_typecount"
uint32_t s_roundPurchasesOffset = 0; // server.dll: the lea's displacement (m_iWeaponPurchasesThisRound)

// Makes the purchase counter work for the new item numbers. Assembler, first
// place.
__declspec(naked) void TypecountIndexThunk0() // site A, client.dll
{
    __asm
    {
        movzx edi, ax
        cmp edi, 256
        jb a0_done
        cmp edi, 9000
        jb a0_low
        cmp edi, 9256
        jae a0_low
        sub edi, 9000
        jmp a0_done
    a0_low:
        and edi, 0FFh
    a0_done:
        cmp esi, dword ptr [s_typecountConVar]
        ret
    }
}

// The same, second place.
__declspec(naked) void TypecountIndexThunk1() // site A, server.dll
{
    __asm
    {
        movzx edi, ax
        cmp edi, 256
        jb a1_done
        cmp edi, 9000
        jb a1_low
        cmp edi, 9256
        jae a1_low
        sub edi, 9000
        jmp a1_done
    a1_low:
        and edi, 0FFh
    a1_done:
        cmp esi, dword ptr [s_typecountConVar + 4]
        ret
    }
}

// The same for what was bought in a match.
__declspec(naked) void MatchPurchaseIndexThunk() // site C, both modules
{
    __asm
    {
        movzx eax, ax
        cmp eax, 256
        jb c_done
        cmp eax, 9000
        jb c_low
        cmp eax, 9256
        jae c_low
        sub eax, 9000
        jmp c_done
    c_low:
        and eax, 0FFh
    c_done:
        mov dword ptr [ebp - 10h], eax
        ret
    }
}

// The same for what was bought in a round.
__declspec(naked) void RoundPurchaseIndexThunk() // site B, server.dll
{
    __asm
    {
        movzx esi, ax
        cmp esi, 256
        jb b_done
        cmp esi, 9000
        jb b_low
        cmp esi, 9256
        jae b_low
        sub esi, 9000
        jmp b_done
    b_low:
        and esi, 0FFh
    b_done:
        mov ecx, dword ptr [s_roundPurchasesOffset]
        lea ecx, [edi + ecx]
        ret
    }
}

// one unique match, or nothing
uint8_t *MatchOnce(uint8_t *start, uint8_t *end, const uint16_t *pattern, size_t size)
{
    uint8_t *site = Match(start, end, pattern, size);
    return site && !Match(site + 1, end, pattern, size) ? site : nullptr;
}

// a 3-byte array read [ebx+reg*4+disp32] (39 84 xx) within 120h bytes after
// the site; the disp32 (0 when there is none)
uint32_t LaterArrayRead(uint8_t *site, uint8_t *codeEnd, uint8_t sib)
{
    for (uint8_t *p = site; p < site + 0x120 && p + 7 <= codeEnd; p++)
    {
        if (p[0] == 0x39 && p[1] == 0x84 && p[2] == sib)
        {
            return U32(p + 3);
        }
    }
    return 0;
}

bool CallThunk(uint8_t *at, size_t length, void *thunk)
{
    DWORD oldProtect;
    if (!VirtualProtect(at, length, PAGE_EXECUTE_READWRITE, &oldProtect))
    {
        return false;
    }
    const int32_t rel = static_cast<int32_t>(static_cast<uint8_t *>(thunk) - (at + 5));
    at[0] = 0xE8;
    memcpy(at + 1, &rel, 4);
    for (size_t i = 5; i < length; i++)
    {
        at[i] = 0x90;
    }
    VirtualProtect(at, length, oldProtect, &oldProtect);
    FlushInstructionCache(GetCurrentProcess(), at, length);
    return true;
}

// Finds the four places that count purchases by item number and points them at
// the ones above.
void PatchPurchaseCounts(int index, HMODULE module)
{
    static bool done[2];
    if (done[index] || !module)
    {
        return;
    }
    done[index] = true;
    uint8_t *codeStart, *codeEnd;
    if (!Section(module, true, codeStart, codeEnd))
    {
        return;
    }
    constexpr uint16_t W = 0x100;
    const char *name = s_modules[index].name;
    int patched = 0;

    // A: call [edx] / mov esi,[parent] / movzx edi,ax / cmp esi,imm32
    static const uint16_t kA[] = { 0xFF, 0x12, 0x8B, 0x35, W, W, W, W, 0x0F, 0xB7, 0xF8, 0x81, 0xFE, W, W, W, W };
    uint8_t *a = MatchOnce(codeStart, codeEnd, kA, sizeof(kA) / sizeof(kA[0]));
    const uint32_t roundArray = a ? LaterArrayRead(a, codeEnd, 0xBB) : 0; // cmp [ebx+edi*4+disp],eax
    if (a && U32(a + 4) == U32(a + 13) + 0x1C && roundArray > 0x1000 && roundArray < 0x20000)
    {
        s_typecountConVar[index] = U32(a + 13);
        if (CallThunk(a + 8, 9, index == 0 ? reinterpret_cast<void *>(&TypecountIndexThunk0)
                                           : reinterpret_cast<void *>(&TypecountIndexThunk1)))
        {
            patched++;
        }
    }
    else
    {
        Platform::Print("cs2 items: %s: CanAcquire's per-round purchase check %s; a CS2-mesh gun's buy may be "
                        "refused\n", name, a ? "is not the expected one" : "was not found");
    }

    // C: call [edx] / mov ecx,[parent] / movzx eax,ax / mov [ebp-10h],eax / cmp ecx,imm32
    static const uint16_t kC[] = { 0xFF, 0x12, 0x8B, 0x0D, W, W, W, W, 0x0F, 0xB7, 0xC0, 0x89, 0x45, 0xF0, 0x81, 0xF9,
        W, W, W, W };
    uint8_t *c = MatchOnce(codeStart, codeEnd, kC, sizeof(kC) / sizeof(kC[0]));
    const uint32_t matchArray = c ? LaterArrayRead(c, codeEnd, 0xB3) : 0; // cmp [ebx+esi*4+disp],eax
    if (c && U32(c + 4) == U32(c + 16) + 0x1C && matchArray > 0x1000 && matchArray < 0x20000)
    {
        if (CallThunk(c + 8, 6, reinterpret_cast<void *>(&MatchPurchaseIndexThunk)))
        {
            patched++;
        }
    }
    else
    {
        Platform::Print("cs2 items: %s: CanAcquire's per-match purchase check %s\n", name,
            c ? "is not the expected one" : "was not found");
    }

    // B (server.dll): call [edx] / movzx esi,al / lea ecx,[edi+disp32] / push esi / call
    if (index == 1)
    {
        static const uint16_t kB[] = { 0xFF, 0x12, 0x0F, 0xB6, 0xF0, 0x8D, 0x8F, W, W, W, W, 0x56, 0xE8 };
        uint8_t *b = MatchOnce(codeStart, codeEnd, kB, sizeof(kB) / sizeof(kB[0]));
        if (b && U32(b + 7) == roundArray && roundArray)
        {
            s_roundPurchasesOffset = U32(b + 7);
            if (CallThunk(b + 2, 9, reinterpret_cast<void *>(&RoundPurchaseIndexThunk)))
            {
                patched++;
            }
        }
        else
        {
            Platform::Print("cs2 items: server.dll: the gun purchase's count %s; a CS2-mesh gun still counts as the "
                            "definition's low byte\n", b ? "is not the expected one" : "was not found");
        }
    }

    Platform::Print("cs2 items: %s: purchase counts of CS2-mesh guns use the stock gun's (%d of %d places)\n", name,
        patched, index == 1 ? 3 : 2);
}

// Runs for each DLL as it is loaded and does the changes that belong to it.
void Check(const wchar_t *baseName, void *base)
{
    for (int i = 0; i < 2; i++)
    {
        wchar_t wide[32];
        MultiByteToWideChar(CP_ACP, 0, s_modules[i].name, -1, wide, 32);
        if (_wcsicmp(baseName, wide) == 0)
        {
            if (s_mergeSchema)
            {
                PatchModule(i, static_cast<HMODULE>(base));
            }
            // CS2-mesh weapons' weapon data and the finish compositor's per-kit inputs / seed variants are needed
            // whether the ports are merged from items_game_cs2.txt or folded into items_game.txt (6 Nov 2026)
            PatchWeaponSystem(i, static_cast<HMODULE>(base));
            if (i == 0)
            {
                PatchCompositeInputs(static_cast<HMODULE>(base));
            }
            PatchPurchaseCounts(i, static_cast<HMODULE>(base));
        }
    }
}

// --- loader notifications (ntdll), so the schema is patched as the module
// arrives, well before the game initialises its item system ---------------
struct LdrNotificationData
{
    ULONG flags;
    const UNICODE_STRING *fullDllName;
    const UNICODE_STRING *baseDllName;
    void *dllBase;
    ULONG sizeOfImage;
};
using LdrRegisterFn = LONG(NTAPI *)(ULONG, void(CALLBACK *)(ULONG, const LdrNotificationData *, void *), void *,
    void **);

void CALLBACK OnDll(ULONG reason, const LdrNotificationData *data, void *)
{
    if (reason != 1 || !data || !data->baseDllName || !data->baseDllName->Buffer) // 1 = loaded
    {
        return;
    }
    wchar_t name[64];
    const size_t length = data->baseDllName->Length / sizeof(wchar_t);
    if (length == 0 || length >= 64)
    {
        return;
    }
    memcpy(name, data->baseDllName->Buffer, length * sizeof(wchar_t));
    name[length] = 0;
    Check(name, data->dllBase);
}
} // namespace

void Cs2Items::Install()
{
    // Nothing to merge: the schema is left alone, but the purchase counts are
    // still fixed (1 Nov 2026) -- CS2-mesh guns folded into items_game.txt
    // (def 9000+N) need that as much as merged ones. So do the weapon data
    // fallback and the compositor hook (per-kit composite inputs, seed
    // variants): installed either way since the fold (6 Nov 2026).
    s_mergeSchema = GetFileAttributesA(kExtraSchemaPath) != INVALID_FILE_ATTRIBUTES;
    for (int i = 0; i < 2; i++)
    {
        HMODULE loaded = GetModuleHandleA(s_modules[i].name);
        if (loaded)
        {
            if (s_mergeSchema)
            {
                Platform::Print("cs2 items: %s was already loaded; its schema may be read already\n", s_modules[i].name);
                PatchModule(i, loaded);
            }
            PatchWeaponSystem(i, loaded);
            if (i == 0)
            {
                PatchCompositeInputs(loaded);
            }
            PatchPurchaseCounts(i, loaded);
        }
    }
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    auto registerFn = ntdll ? reinterpret_cast<LdrRegisterFn>(GetProcAddress(ntdll, "LdrRegisterDllNotification"))
                            : nullptr;
    static void *cookie = nullptr;
    if (!registerFn || registerFn(0, &OnDll, nullptr, &cookie) != 0)
    {
        Platform::Print("cs2 items: no loader notifications, %s not merged into the game's schema\n",
            kExtraSchemaGamePath);
    }
}

void Cs2Items::SetCompositeNames(const std::vector<std::pair<uint32_t, std::string>> &names)
{
    std::lock_guard<std::mutex> lock(s_compositeLock);
    s_compositeNames.clear();
    for (const auto &entry : names)
    {
        s_compositeNames[entry.first] = entry.second;
    }
    Platform::Print("cs2 items: %d paint kit(s) with composite inputs of their own\n", static_cast<int>(names.size()));
}

void Cs2Items::SetSeedVariants(const std::vector<SeedVariant> &variants)
{
    std::lock_guard<std::mutex> lock(s_compositeLock);
    s_seedVariants.clear();
    for (const SeedVariant &variant : variants)
    {
        s_seedVariants[variant.parent].push_back(variant);
    }
    for (auto &entry : s_seedVariants)
    {
        std::sort(entry.second.begin(), entry.second.end(),
            [](const SeedVariant &a, const SeedVariant &b) { return a.lo < b.lo; });
        Platform::Print("cs2 items: paint kit %u is drawn as one of %d colour variants by its CS2 seed roll (draw %u)\n",
            entry.first, static_cast<int>(entry.second.size()), entry.second.front().draw);
    }
}

// Windows: done as each module loads (OnDll), nothing to do here.
void Cs2Items::UpdateServer()
{
}

#elif defined(__linux__) && defined(__i386__)

// --- the Linux dedicated servers (7 Nov 2026) ---------------------------------
//
// Our match servers run the Linux server.so, which had neither buy fix above:
// a player with a CS2 port equipped could not buy that gun on them (the
// client hands the game the CS2-mesh item, def 9000+N, so that is what the
// server sees in the loadout). Both fixes are made here the same way, from
// what server.so's own code looks like (read out of the servers' copy):
//
//   * weapon data: CCSWeaponSystem's lookup by definition index (slot 2 of
//     its IWeaponSystem vtable, the one at +0Ch, found from the GCC RTTI
//     "15CCSWeaponSystem") gets the stock gun's data when a def 9001..9999
//     has none of its own -- as PatchWeaponSystem does on Windows.
//   * purchase counts: m_iWeaponPurchasesThisRound (+2754h) and
//     m_iWeaponPurchasesThisMatch (+2354h) are int[256] read and counted with
//     the full definition index, so def 9007 read and WROTE some 36 KB past
//     the arrays. Every place in CCSPlayer::CanAcquire and
//     HandleCommand_Buy_Internal that does so now uses the stock gun's
//     definition N for 9000..9255 (anything else above 255 keeps its low
//     byte, as the gun count always did):
//       CanAcquire:  call [edx] / mov edx,[ebp+8] / (add esp,10h) /
//                    movzx eax,ax / <read of either array at [edx+eax*4]>
//       Buy:         call [edx] / pop ecx / movzx esi,ax / pop edi /
//                    lea edx,[esi*4]       (counts, and the stats at +0B70h)
//                    call [ecx] / pop ecx / movzx eax,al / pop edi /
//                    mov [ebp-44h],eax     (the gun purchase)
//     Each site is replaced by a call to a small piece of code of our own
//     (the movzx, the remap, then the site's own next instruction, which has
//     no relative addresses) and NOPs. Every site is found by its bytes and
//     the count of each is checked; a site that does not look exactly right
//     is left alone and the log says so.
namespace
{
struct ServerImage
{
    uint8_t *start = nullptr; // server.so's code and read-only data (its first PT_LOAD)
    uint8_t *end = nullptr;
};

// Finds server.so in the memory of a Linux server.
bool FindServerImage(ServerImage &out)
{
    struct Search
    {
        ServerImage *out;
        bool found;
    } search{ &out, false };
    dl_iterate_phdr(
        [](dl_phdr_info *info, size_t, void *data) -> int
        {
            Search *search = static_cast<Search *>(data);
            const char *path = info->dlpi_name;
            if (!path || !*path)
            {
                return 0;
            }
            const char *file = strrchr(path, '/');
            file = file ? file + 1 : path;
            if (strcmp(file, "server.so") != 0 && strcmp(file, "server_srv.so") != 0)
            {
                return 0;
            }
            for (int i = 0; i < info->dlpi_phnum; i++)
            {
                const ElfW(Phdr) &ph = info->dlpi_phdr[i];
                if (ph.p_type == PT_LOAD && (ph.p_flags & PF_X))
                {
                    search->out->start = reinterpret_cast<uint8_t *>(info->dlpi_addr + ph.p_vaddr);
                    search->out->end = search->out->start + ph.p_filesz;
                    search->found = true;
                    return 1;
                }
            }
            return 0;
        },
        &search);
    return search.found;
}

uint32_t ReadU32(const uint8_t *p)
{
    uint32_t value;
    memcpy(&value, p, sizeof(value));
    return value;
}

// the protection of the mapping that holds the address, from /proc/self/maps
// (-1 when it is not found)
int ProtectionOf(uintptr_t address)
{
    FILE *maps = fopen("/proc/self/maps", "r");
    if (!maps)
    {
        return -1;
    }
    int prot = -1;
    char line[512];
    while (fgets(line, sizeof(line), maps))
    {
        unsigned long lo, hi;
        char perms[8] = {};
        if (sscanf(line, "%lx-%lx %7s", &lo, &hi, perms) == 3 && address >= lo && address < hi)
        {
            prot = (perms[0] == 'r' ? PROT_READ : 0) | (perms[1] == 'w' ? PROT_WRITE : 0) |
                (perms[2] == 'x' ? PROT_EXEC : 0);
            break;
        }
    }
    fclose(maps);
    return prot;
}

// copy over code or read-only data, putting the pages back as they were
bool WriteOver(uint8_t *at, const void *bytes, size_t size)
{
    const uintptr_t pageSize = static_cast<uintptr_t>(sysconf(_SC_PAGESIZE));
    const uintptr_t first = reinterpret_cast<uintptr_t>(at) & ~(pageSize - 1);
    const uintptr_t last = (reinterpret_cast<uintptr_t>(at) + size - 1) & ~(pageSize - 1);
    const int prot = ProtectionOf(first);
    if (prot < 0 || ProtectionOf(last) != prot)
    {
        return false;
    }
    void *page = reinterpret_cast<void *>(first);
    const size_t length = last + pageSize - first;
    if (!(prot & PROT_WRITE) && mprotect(page, length, prot | PROT_WRITE) != 0)
    {
        return false;
    }
    memcpy(at, bytes, size);
    if (!(prot & PROT_WRITE))
    {
        mprotect(page, length, prot);
    }
    __builtin___clear_cache(reinterpret_cast<char *>(at), reinterpret_cast<char *>(at + size));
    return true;
}

uint8_t *FindBytes(uint8_t *start, uint8_t *end, const uint8_t *bytes, size_t size)
{
    for (uint8_t *p = start; p + size <= end; p++)
    {
        if (p[0] == bytes[0] && memcmp(p, bytes, size) == 0)
        {
            return p;
        }
    }
    return nullptr;
}

// --- weapon data -----------------------------------------------------------------
using ServerWeaponInfoFn = void *(*)(void *self, int def);
ServerWeaponInfoFn s_ogServerWeaponInfo = nullptr;
uint8_t s_serverWeaponInfoSaid[1000];

// The Linux server's version: gives the new guns the numbers of the gun they
// stand in for.
void *ServerWeaponInfoHook(void *self, int def)
{
    void *info = s_ogServerWeaponInfo(self, def);
    if (def > 9000 && def < 10000)
    {
        uint8_t &said = s_serverWeaponInfoSaid[def - 9000];
        if (!info)
        {
            void *stock = s_ogServerWeaponInfo(self, def - 9000);
            if (!(said & 1))
            {
                said |= 1;
                Platform::Print("cs2 items: server.so: no weapon data for def %d; the stock def %d's is used (%s)\n",
                    def, def - 9000, stock ? "found" : "missing too");
            }
            return stock;
        }
        if (!(said & 2))
        {
            said |= 2;
            Platform::Print("cs2 items: server.so: def %d has weapon data of its own\n", def);
        }
    }
    return info;
}

// The IWeaponSystem vtable of CCSWeaponSystem (offset to top -0Ch) from the
// GCC RTTI: the type name "15CCSWeaponSystem" <- its typeinfo (name pointer at
// +4) <- the vtable's typeinfo slot (address point - 4). Slot 2 must be the
// this-adjusting thunk "sub dword [esp+4],0Ch / jmp" into the lookup, which
// starts "cmp esi,0FFFEh" on the definition index.
void PatchServerWeaponInfo(const ServerImage &image)
{
    static const char kName[] = "15CCSWeaponSystem"; // with its NUL
    uint8_t *name = FindBytes(image.start, image.end, reinterpret_cast<const uint8_t *>(kName), sizeof(kName));
    if (!name)
    {
        Platform::Print("cs2 items: server.so: CCSWeaponSystem not found; CS2-mesh guns keep their own weapon data\n");
        return;
    }
    uint8_t *typeinfo = nullptr;
    const uint32_t nameAddress = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(name));
    for (uint8_t *p = image.start + 4; p + 4 <= image.end && !typeinfo; p += 4)
    {
        if (ReadU32(p) == nameAddress)
        {
            typeinfo = p - 4;
        }
    }
    uint8_t *slot = nullptr;
    if (typeinfo)
    {
        const uint32_t typeinfoAddress = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(typeinfo));
        for (uint8_t *p = image.start + 4; p + 16 <= image.end && !slot; p += 4)
        {
            if (ReadU32(p) == typeinfoAddress && ReadU32(p - 4) == 0xFFFFFFF4u)
            {
                slot = p + 4 + 8;
            }
        }
    }
    static const uint8_t kThunk[] = { 0x83, 0x6C, 0x24, 0x04, 0x0C, 0xE9 };
    static const uint8_t kLookup[] = { 0x55, 0x89, 0xE5, 0x57, 0x56, 0x53, 0x83, 0xEC, 0x2C, 0x8B, 0x75, 0x0C, 0x8B,
        0x5D, 0x08, 0x81, 0xFE, 0xFE, 0xFF, 0x00, 0x00 };
    uint8_t *thunk = slot ? reinterpret_cast<uint8_t *>(static_cast<uintptr_t>(ReadU32(slot))) : nullptr;
    bool looksRight = thunk && thunk >= image.start && thunk + sizeof(kThunk) + 4 <= image.end &&
        memcmp(thunk, kThunk, sizeof(kThunk)) == 0;
    if (looksRight)
    {
        uint8_t *lookup = thunk + sizeof(kThunk) + 4 + static_cast<int32_t>(ReadU32(thunk + sizeof(kThunk)));
        looksRight = lookup >= image.start && lookup + sizeof(kLookup) <= image.end &&
            memcmp(lookup, kLookup, sizeof(kLookup)) == 0;
    }
    if (!looksRight)
    {
        Platform::Print("cs2 items: server.so: the weapon data lookup is not where expected; CS2-mesh guns keep "
                        "their own weapon data\n");
        return;
    }
    s_ogServerWeaponInfo = reinterpret_cast<ServerWeaponInfoFn>(thunk);
    void *replacement = reinterpret_cast<void *>(&ServerWeaponInfoHook);
    if (!WriteOver(slot, &replacement, sizeof(replacement)))
    {
        Platform::Print("cs2 items: server.so: could not change the weapon data lookup\n");
        return;
    }
    Platform::Print("cs2 items: server.so: a CS2-mesh gun with no weapon data of its own gets the stock gun's\n");
}

// --- purchase counts ---------------------------------------------------------------
struct PurchaseSite
{
    const char *what;
    std::vector<uint8_t> pattern; // the bytes before the site, then the site
    size_t at;                    // where in the pattern the replaced bytes start
    size_t length;                // how many bytes are replaced
    int reg;                      // the register the movzx fills (0 eax, 6 esi)
    size_t tail;                  // where in the pattern the instruction after the movzx starts
    size_t tailLength;
    bool popFirst; // a "pop edi" sits between the movzx and that instruction: done first, outside
    int expected;  // how many times the pattern is in server.so
};

const PurchaseSite kPurchaseSites[] = {
    { "CanAcquire's per-round count check", // (and the same read for a fixed item, untouched by the remap)
        { 0xFF, 0x12, 0x8B, 0x55, 0x08, 0x0F, 0xB7, 0xC0, 0x8B, 0xBC, 0x82, 0x54, 0x27, 0x00, 0x00 }, 5, 10, 0, 8, 7,
        false, 2 },
    { "CanAcquire's per-match count check",
        { 0xFF, 0x12, 0x8B, 0x55, 0x08, 0x0F, 0xB7, 0xC0, 0x8B, 0x84, 0x82, 0x54, 0x23, 0x00, 0x00 }, 5, 10, 0, 8, 7,
        false, 1 },
    { "CanAcquire's per-weapon limit",
        { 0xFF, 0x12, 0x8B, 0x55, 0x08, 0x83, 0xC4, 0x10, 0x0F, 0xB7, 0xC0, 0x3B, 0xBC, 0x82, 0x54, 0x27, 0x00, 0x00 },
        8, 10, 0, 11, 7, false, 1 },
    { "CanAcquire's already-bought check",
        { 0xFF, 0x12, 0x8B, 0x55, 0x08, 0x83, 0xC4, 0x10, 0x0F, 0xB7, 0xC0, 0x83, 0xBC, 0x82, 0x54, 0x27, 0x00, 0x00,
            0x00 },
        8, 11, 0, 11, 8, false, 1 },
    { "the buy's counts and stats",
        { 0xFF, 0x12, 0x59, 0x0F, 0xB7, 0xF0, 0x5F, 0x8D, 0x14, 0xB5, 0x00, 0x00, 0x00, 0x00 }, 3, 11, 6, 7, 7, true,
        1 },
    { "the gun purchase's count", { 0xFF, 0x11, 0x59, 0x0F, 0xB6, 0xC0, 0x5F, 0x89, 0x45, 0xBC }, 3, 7, 0, 7, 3, true,
        1 },
};

// movzx reg,ax, then: below 256 as it is; 9000..9255 -> the stock def (minus
// 9000); anything else -> its low byte
void EmitRemap(std::vector<uint8_t> &code, int reg)
{
    auto op = [&](uint8_t a, uint8_t b, uint32_t imm)
    {
        code.push_back(a);
        code.push_back(b);
        for (int i = 0; i < 4; i++)
        {
            code.push_back(static_cast<uint8_t>(imm >> (8 * i)));
        }
    };
    const uint8_t r = static_cast<uint8_t>(reg);
    code.insert(code.end(), { 0x0F, 0xB7, static_cast<uint8_t>(0xC0 | (r << 3)) }); // movzx reg,ax
    op(0x81, 0xF8 | r, 256);                                                            // cmp reg,256
    code.insert(code.end(), { 0x72, 30 });                                              // jb done
    op(0x81, 0xF8 | r, 9000);                                                           // cmp reg,9000
    code.insert(code.end(), { 0x72, 16 });                                              // jb low
    op(0x81, 0xF8 | r, 9256);                                                           // cmp reg,9256
    code.insert(code.end(), { 0x73, 8 });                                               // jae low
    op(0x81, 0xE8 | r, 9000);                                                           // sub reg,9000
    code.insert(code.end(), { 0xEB, 6 });                                               // jmp done
    op(0x81, 0xE0 | r, 0xFF);                                                           // low: and reg,0FFh
}                                                                                       // done:

// The Linux server's version: makes the purchase counters work for the new item
// numbers.
void PatchServerPurchaseCounts(const ServerImage &image)
{
    struct Found
    {
        const PurchaseSite *site;
        uint8_t *at;
        size_t thunk; // offset in the code page
    };
    std::vector<Found> found;
    std::vector<uint8_t> code;
    for (const PurchaseSite &site : kPurchaseSites)
    {
        std::vector<uint8_t *> hits;
        for (uint8_t *p = image.start; (p = FindBytes(p, image.end, site.pattern.data(), site.pattern.size()));
             p++)
        {
            hits.push_back(p);
        }
        if (static_cast<int>(hits.size()) != site.expected)
        {
            Platform::Print("cs2 items: server.so: %s found %d time(s), not %d; left alone\n", site.what,
                static_cast<int>(hits.size()), site.expected);
            continue;
        }
        const size_t thunk = code.size();
        EmitRemap(code, site.reg);
        code.insert(code.end(), site.pattern.begin() + site.tail, site.pattern.begin() + site.tail + site.tailLength);
        code.push_back(0xC3); // ret
        for (uint8_t *hit : hits)
        {
            found.push_back({ &site, hit + site.at, thunk });
        }
    }
    if (found.empty())
    {
        Platform::Print("cs2 items: server.so: no purchase count site found; a CS2-mesh gun's buy may be refused\n");
        return;
    }
    void *page = mmap(nullptr, code.size(), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (page == MAP_FAILED)
    {
        Platform::Print("cs2 items: server.so: no memory for the purchase count fix\n");
        return;
    }
    memcpy(page, code.data(), code.size());
    if (mprotect(page, code.size(), PROT_READ | PROT_EXEC) != 0)
    {
        munmap(page, code.size());
        Platform::Print("cs2 items: server.so: could not make the purchase count fix runnable\n");
        return;
    }
    int patched = 0;
    for (const Found &f : found)
    {
        uint8_t bytes[16];
        size_t n = 0;
        if (f.site->popFirst)
        {
            bytes[n++] = 0x5F; // pop edi
        }
        const uint8_t *target = static_cast<uint8_t *>(page) + f.thunk;
        const int32_t rel = static_cast<int32_t>(target - (f.at + n + 5));
        bytes[n++] = 0xE8; // call
        memcpy(bytes + n, &rel, 4);
        n += 4;
        while (n < f.site->length)
        {
            bytes[n++] = 0x90;
        }
        if (WriteOver(f.at, bytes, f.site->length))
        {
            patched++;
        }
        else
        {
            Platform::Print("cs2 items: server.so: %s could not be changed\n", f.site->what);
        }
    }
    Platform::Print("cs2 items: server.so: purchase counts of CS2-mesh guns use the stock gun's (%d of %d places)\n",
        patched, static_cast<int>(found.size()));
}

std::atomic<bool> s_serverPatched{ false };
} // namespace

void Cs2Items::Install()
{
    UpdateServer();
}

// Linux dedicated server (server.so): the two buy fixes above (weapon data and
// purchase counts for defs 9000+N), made once server.so is loaded.
void Cs2Items::UpdateServer()
{
    if (s_serverPatched.load(std::memory_order_relaxed))
    {
        return;
    }
    // twice a second until the server library is there (it is loaded before
    // the first player can buy anything)
    static std::chrono::steady_clock::time_point nextAttempt;
    const auto now = std::chrono::steady_clock::now();
    if (now < nextAttempt)
    {
        return;
    }
    nextAttempt = now + std::chrono::milliseconds{ 500 };
    ServerImage image;
    if (!FindServerImage(image))
    {
        return;
    }
    s_serverPatched = true;
    PatchServerWeaponInfo(image);
    PatchServerPurchaseCounts(image);
}

void Cs2Items::SetCompositeNames(const std::vector<std::pair<uint32_t, std::string>> &)
{
}

void Cs2Items::SetSeedVariants(const std::vector<SeedVariant> &)
{
}

#else

void Cs2Items::Install()
{
}

void Cs2Items::UpdateServer()
{
}

void Cs2Items::SetCompositeNames(const std::vector<std::pair<uint32_t, std::string>> &)
{
}

void Cs2Items::SetSeedVariants(const std::vector<SeedVariant> &)
{
}

#endif
