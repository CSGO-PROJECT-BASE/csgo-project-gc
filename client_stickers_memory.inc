// Part of client_stickers.cpp: Safe memory reads and writes, finding code in client.dll and redirecting its
// calls. Shared by every part below
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// --- memory ------------------------------------------------------------------

// Every byte of the range is committed, readable memory. The range may run
// over more than one region (VirtualQuery splits memory wherever an allocation
// or its protection changes): each one it touches is checked. Requiring a
// single region made a sticker patch whose vertices happened to straddle two
// neighbouring allocations "unreadable", and that slot fell back to the game's
// spot every time (rif_ak47_decal_b, 14 Oct 2026).
// Ranges found readable or writable lately. VirtualQuery costs about a
// millisecond in this game (14 Oct 2026: a dozen of them were 5 ms, and the
// few made every frame cost a third of the frame rate), so a range checked
// in the last ten seconds is not asked about again.
struct CheckedRange
{
    uintptr_t begin, end;
    bool writable;
    Clock::time_point when;
};
CheckedRange s_checkedRanges[32];
unsigned s_checkedNext;

bool CheckedLately(uintptr_t begin, uintptr_t end, bool writable)
{
    const Clock::time_point now = Clock::now();
    for (const CheckedRange &range : s_checkedRanges)
    {
        if (range.end && begin >= range.begin && end <= range.end && (range.writable || !writable)
            && now - range.when < std::chrono::seconds{ 10 })
        {
            return true;
        }
    }
    return false;
}

void NoteChecked(uintptr_t begin, uintptr_t end, bool writable)
{
    CheckedRange &range = s_checkedRanges[s_checkedNext++ % 32];
    range.begin = begin;
    range.end = end;
    range.writable = writable;
    range.when = Clock::now();
}

#if defined(_MSC_VER) && !defined(__clang__)
// Probes instead of VirtualQuery (which took about a millisecond a call in
// this game, 15 Oct 2026): a guarded read, or a guarded write of the byte
// back to itself, on each page of the range. Plain functions, as structured
// exception handling allows nothing with a destructor in the same function.
#define STICKERS_PROBES 1
bool ProbeReadPage(const volatile uint8_t *at)
{
    __try
    {
        (void)*at;
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

bool ProbeWritePage(volatile uint8_t *at)
{
    __try
    {
        *at = *at;
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

bool ProbeRange(uintptr_t at, uintptr_t end, bool write)
{
    const uintptr_t last = end - 1;
    for (uintptr_t page = at & ~uintptr_t{ 0xFFF }; page <= last; page += 0x1000)
    {
        const uintptr_t probe = page < at ? at : page;
        if (write ? !ProbeWritePage(reinterpret_cast<volatile uint8_t *>(probe))
                  : !ProbeReadPage(reinterpret_cast<const volatile uint8_t *>(probe)))
        {
            return false;
        }
        if (page > last - 0x1000) // the last page (no wrap)
        {
            break;
        }
    }
    return true;
}
#endif

#if defined(CSGC_TRACY)
// Profiling build only: how often the hot helpers run, plotted once a frame
// from Update (a zone each would cost more than they do).
std::atomic<unsigned> s_tracyReadable;
std::atomic<unsigned> s_tracyDraws;
#endif

void ReportDecalDrawSkips(); // the 32768 index guard (GuardDecalDraws), said every 5 s at most
// True when that piece of memory can be read without crashing. Answers are kept
// for a moment, because this is asked very often.
bool Readable(const void *address, size_t size)
{
#if defined(CSGC_TRACY)
    s_tracyReadable.fetch_add(1, std::memory_order_relaxed);
#endif
    if (!address)
    {
        return false;
    }
    uintptr_t at = reinterpret_cast<uintptr_t>(address);
    const uintptr_t end = at + size;
    if (end < at || size == 0)
    {
        return end >= at && size == 0;
    }
#ifdef STICKERS_PROBES
    return ProbeRange(at, end, false);
#else
    if (CheckedLately(at, end, false))
    {
        return true;
    }
    const uintptr_t begin = at;
    do
    {
        MEMORY_BASIC_INFORMATION info;
        if (!VirtualQuery(reinterpret_cast<const void *>(at), &info, sizeof(info)))
        {
            return false;
        }
        if (info.State != MEM_COMMIT || !info.Protect || (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
        {
            return false;
        }
        at = reinterpret_cast<uintptr_t>(info.BaseAddress) + info.RegionSize;
    } while (at < end);
    NoteChecked(begin, end, false);
    return true;
#endif
}

// Every byte of the range is committed memory this process may write to.
bool Writable(const void *address, size_t size)
{
    if (!address)
    {
        return false;
    }
    uintptr_t at = reinterpret_cast<uintptr_t>(address);
    const uintptr_t end = at + size;
    if (end < at || size == 0)
    {
        return end >= at && size == 0;
    }
#ifdef STICKERS_PROBES
    return ProbeRange(at, end, true);
#else
    if (CheckedLately(at, end, true))
    {
        return true;
    }
    const uintptr_t begin = at;
    do
    {
        MEMORY_BASIC_INFORMATION info;
        if (!VirtualQuery(reinterpret_cast<const void *>(at), &info, sizeof(info)))
        {
            return false;
        }
        constexpr DWORD kWritable = PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
        if (info.State != MEM_COMMIT || !(info.Protect & kWritable) || (info.Protect & PAGE_GUARD))
        {
            return false;
        }
        at = reinterpret_cast<uintptr_t>(info.BaseAddress) + info.RegionSize;
    } while (at < end);
    NoteChecked(begin, end, true);
    return true;
#endif
}

template<typename T>
T Read(const void *base, size_t offset)
{
    T value;
    memcpy(&value, static_cast<const uint8_t *>(base) + offset, sizeof(T));
    return value;
}

uint8_t *s_codeBegin;
uint8_t *s_codeEnd;

// read-only data sections (.rdata): where string literals live. Only these are
// searched; .data is mostly untouched zero pages that reading would commit.
struct Range
{
    uint8_t *begin;
    uint8_t *end;
};
Range s_constData[8];
int s_constDataCount;

// Finds the parts of a loaded DLL, so an address can be checked to be inside it.
bool ResolveImage(HMODULE module)
{
    uint8_t *base = reinterpret_cast<uint8_t *>(module);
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

    const IMAGE_SECTION_HEADER *section = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; i++, section++)
    {
        uint8_t *begin = base + section->VirtualAddress;
        uint8_t *end = begin + section->Misc.VirtualSize;
        if (section->Characteristics & IMAGE_SCN_MEM_EXECUTE)
        {
            if (!s_codeBegin)
            {
                s_codeBegin = begin;
                s_codeEnd = end;
            }
        }
        else if ((section->Characteristics & IMAGE_SCN_MEM_READ) && !(section->Characteristics & IMAGE_SCN_MEM_WRITE)
            && !(section->Characteristics & IMAGE_SCN_MEM_DISCARDABLE) && s_constDataCount < 8)
        {
            s_constData[s_constDataCount++] = { begin, end };
        }
    }

    return s_codeBegin && s_constDataCount > 0;
}


// The bytes of a loaded module's code as they are in its file on disk: what
// a scan for instructions should read. In memory, absolute addresses inside
// instructions are rewritten for wherever the module was loaded (ASLR), and
// those four bytes can spell any opcode -- a "mov edi" that is not there was
// seen once in a hundred starts (14 Oct 2026). Empty when the file could not
// be read.
std::vector<uint8_t> ModuleFileBytes(HMODULE module, const uint8_t *at, size_t length)
{
    std::vector<uint8_t> bytes;
    char path[MAX_PATH] = {};
    if (!module || !GetModuleFileNameA(module, path, sizeof(path)))
    {
        return bytes;
    }
    const uint8_t *base = reinterpret_cast<const uint8_t *>(module);
    const IMAGE_DOS_HEADER *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    const IMAGE_NT_HEADERS *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
    const IMAGE_SECTION_HEADER *section = IMAGE_FIRST_SECTION(nt);
    const uintptr_t rva = static_cast<uintptr_t>(at - base);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; i++, section++)
    {
        if (rva < section->VirtualAddress || rva + length > section->VirtualAddress + section->SizeOfRawData)
        {
            continue;
        }
        const uintptr_t fileOffset = rva - section->VirtualAddress + section->PointerToRawData;
        FILE *file = fopen(path, "rb");
        if (!file)
        {
            return bytes;
        }
        bytes.resize(length);
        if (fseek(file, static_cast<long>(fileOffset), SEEK_SET) != 0 || fread(bytes.data(), 1, length, file) != length)
        {
            bytes.clear();
        }
        fclose(file);
        return bytes;
    }
    return bytes;
}

bool InCode(const uint8_t *address)
{
    return address >= s_codeBegin && address < s_codeEnd;
}

constexpr uint16_t W = 0x100; // wildcard byte

// The only match, or null when there is none or more than one (an unknown
// build is left alone, never guessed at).
uint8_t *FindUnique(const uint16_t *pattern, size_t length, uint8_t *begin, uint8_t *end)
{
    uint8_t *found = nullptr;
    for (uint8_t *at = begin; at + length <= end; at++)
    {
        size_t i = 0;
        for (; i < length; i++)
        {
            if (pattern[i] < 0x100 && at[i] != pattern[i])
            {
                break;
            }
        }

        if (i != length)
        {
            continue;
        }

        if (found)
        {
            return nullptr;
        }
        found = at;
    }

    return found;
}

template<size_t N>
uint8_t *FindUnique(const uint16_t (&pattern)[N], uint8_t *begin, uint8_t *end)
{
    return FindUnique(pattern, N, begin, end);
}

uint8_t *FindBytes(const uint8_t *bytes, size_t length, uint8_t *begin, uint8_t *end)
{
    for (uint8_t *at = begin; at + length <= end; at++)
    {
        if (!memcmp(at, bytes, length))
        {
            return at;
        }
    }
    return nullptr;
}

uint8_t *CallTarget(uint8_t *call)
{
    int32_t relative;
    memcpy(&relative, call + 1, sizeof(relative));
    return call + 5 + relative;
}

bool RedirectCall(uint8_t *call, const void *to)
{
    DWORD oldProtect;
    if (!VirtualProtect(call + 1, 4, PAGE_EXECUTE_READWRITE, &oldProtect))
    {
        return false;
    }

    int32_t relative = static_cast<int32_t>(static_cast<const uint8_t *>(to) - (call + 5));
    memcpy(call + 1, &relative, sizeof(relative));
    VirtualProtect(call + 1, 4, oldProtect, &oldProtect);
    FlushInstructionCache(GetCurrentProcess(), call, 5);
    return true;
}

