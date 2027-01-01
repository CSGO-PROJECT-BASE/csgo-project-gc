// Part of client_cache_limits.cpp: pulled into that file by #include, in the order written there.
// Not built on its own and not in CMakeLists.txt.
//
// CACHES: FINDING THEM, AND THE MODEL LIMIT.
// The shared state, finding datacache.dll's model cache and engine.dll's sound cache
// (checked byte for byte), reading what the model cache holds, and SetModelLimit.

struct DataCacheStatus
{
    unsigned bytes;
    unsigned items;
    unsigned bytesLocked;
    unsigned itemsLocked;
    unsigned findRequests;
    unsigned findHits;
};

struct DataCacheLimits
{
    unsigned maxBytes;
    unsigned maxItems;
    unsigned minBytes;
    unsigned minItems;
};

using CreateInterfaceFn = void *(__cdecl *)(const char *, int *);
using SetSizeFn = void(__thiscall *)(void *, int);
using GetStatusFn = void(__thiscall *)(void *, DataCacheStatus *, DataCacheLimits *);

constexpr int kSetSizeSlot = 9;
constexpr int kGetStatusSlot = 12;
constexpr DWORD kCheckMs = 5000;
constexpr DWORD kLogMs = 60000;
constexpr unsigned kMb = 1024u * 1024u;

// CDataCache::SetSize and CDataCache::GetStatus as the shipped datacache.dll
// has them (the first bytes of each).
const unsigned char kSetSizeBytes[] = { 0x55, 0x8B, 0xEC, 0x8B, 0x45, 0x08, 0x89, 0x41, 0x08, 0xC7, 0x45, 0x08,
    0x00, 0x00, 0x00, 0x00, 0x83, 0xC1, 0x04, 0x5D, 0xE9 };
const unsigned char kGetStatusBytes[] = { 0x55, 0x8B, 0xEC, 0x8B, 0x45, 0x08, 0x8B, 0xD1, 0x85, 0xC0, 0x74, 0x11,
    0x0F, 0x10, 0x42, 0x58 };
// The sound cache's Init, up to the limit's address (see the top).
const unsigned char kSoundInitBytes[] = { 0xB9, 0x00, 0x00, 0x40, 0x01, 0x39, 0x4D, 0x08, 0x0F, 0x43, 0x4D, 0x08,
    0x89, 0x0D };

bool s_started;
bool s_modelOff, s_soundOff;
DWORD s_checkedAt, s_loggedAt;
void *s_dataCache;
SetSizeFn s_setSize;
GetStatusFn s_getStatus;
volatile unsigned *s_soundLimit;
volatile unsigned *s_soundHeld;
unsigned s_modelLimitWas, s_soundLimitWas;

bool SameBytes(const void *at, const unsigned char *want, size_t size)
{
    __try
    {
        return memcmp(at, want, size) == 0;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

// datacache.dll's cache, its SetSize and GetStatus. False until datacache.dll
// is loaded; sets s_modelOff when it is there but not the one expected.
bool FindModelCache()
{
    if (s_dataCache)
    {
        return true;
    }
    HMODULE module = GetModuleHandleA("datacache.dll");
    if (!module)
    {
        return false;
    }
    CreateInterfaceFn create =
        reinterpret_cast<CreateInterfaceFn>(reinterpret_cast<void *>(GetProcAddress(module, "CreateInterface")));
    void *cache = create ? create("VDataCache003", nullptr) : nullptr;
    if (!cache)
    {
        s_modelOff = true;
        Platform::Print("caches: datacache.dll has no model cache to set a limit on; the model cache is left alone\n");
        return false;
    }
    void **table = *static_cast<void ***>(cache);
    if (!SameBytes(table[kSetSizeSlot], kSetSizeBytes, sizeof(kSetSizeBytes)) ||
        !SameBytes(table[kGetStatusSlot], kGetStatusBytes, sizeof(kGetStatusBytes)))
    {
        s_modelOff = true;
        Platform::Print("caches: this datacache.dll is not the one CS:GO Project ships; the model cache is left alone\n");
        return false;
    }
    s_setSize = reinterpret_cast<SetSizeFn>(table[kSetSizeSlot]);
    s_getStatus = reinterpret_cast<GetStatusFn>(table[kGetStatusSlot]);
    s_dataCache = cache;
    return true;
}

// The sound cache's limit in engine.dll. False until engine.dll is loaded;
// sets s_soundOff when the bytes are not there exactly once.
bool FindSoundCache()
{
    if (s_soundLimit)
    {
        return true;
    }
    HMODULE module = GetModuleHandleA("engine.dll");
    if (!module)
    {
        return false;
    }
    const unsigned char *base = reinterpret_cast<const unsigned char *>(module);
    const IMAGE_DOS_HEADER *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    const IMAGE_NT_HEADERS32 *nt = reinterpret_cast<const IMAGE_NT_HEADERS32 *>(base + dos->e_lfanew);
    const IMAGE_SECTION_HEADER *section = IMAGE_FIRST_SECTION(nt);
    const unsigned char *found = nullptr;
    int matches = 0;
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section)
    {
        if (!(section->Characteristics & IMAGE_SCN_MEM_EXECUTE))
        {
            continue;
        }
        const unsigned char *at = base + section->VirtualAddress;
        const size_t size = section->Misc.VirtualSize;
        for (size_t offset = 0; offset + sizeof(kSoundInitBytes) + 4 <= size; ++offset)
        {
            if (at[offset] == kSoundInitBytes[0] && memcmp(at + offset, kSoundInitBytes, sizeof(kSoundInitBytes)) == 0)
            {
                found = at + offset;
                ++matches;
            }
        }
    }
    if (matches != 1)
    {
        s_soundOff = true;
        Platform::Print("caches: this engine.dll is not the one CS:GO Project ships (%d matches); the sound cache is "
                        "left alone\n",
            matches);
        return false;
    }
    uint32_t address;
    memcpy(&address, found + sizeof(kSoundInitBytes), sizeof(address));
    s_soundLimit = reinterpret_cast<volatile unsigned *>(static_cast<uintptr_t>(address));
    s_soundHeld = s_soundLimit - 1;
    return true;
}

bool ModelStatus(DataCacheStatus &status, DataCacheLimits &limits)
{
    memset(&status, 0, sizeof(status));
    memset(&limits, 0, sizeof(limits));
    __try
    {
        s_getStatus(s_dataCache, &status, &limits);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

// Raises the size of the engine's model cache to the wanted number of megabytes.
void SetModelLimit(unsigned wantMb)
{
    DataCacheStatus status;
    DataCacheLimits limits;
    if (!ModelStatus(status, limits) || limits.maxBytes == 0)
    {
        return; // not sized by the engine yet
    }
    const unsigned want = wantMb * kMb;
    if (limits.maxBytes == want)
    {
        return;
    }
    if (!s_modelLimitWas)
    {
        s_modelLimitWas = limits.maxBytes;
    }
    __try
    {
        s_setSize(s_dataCache, static_cast<int>(want));
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        s_modelOff = true;
        Platform::Print("caches: setting the model cache limit failed; the model cache is left alone\n");
        return;
    }
    DataCacheStatus after;
    ModelStatus(after, limits);
    Platform::Print("caches: model cache limit %u MB (the game's own was %u MB); it held %u MB, now %u MB\n", wantMb,
        s_modelLimitWas / kMb, status.bytes / kMb, after.bytes / kMb);
}
