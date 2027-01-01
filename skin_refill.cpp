#include "stdafx.h"
#include "skin_refill.h"
#include "skin_refill_rules.h"
#include "config.h"
#include "platform.h"

// See skin_refill.h (22 Dec 2026).

#if defined(_WIN32) && !defined(_WIN64) && defined(_MSC_VER)

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <windows.h>

namespace SkinRefill
{

namespace
{

using namespace SkinRefillRules;

// CCompositeTexture (skin_quality.cpp has the full list)
constexpr size_t kTexSizeLog2 = 0x214;
constexpr size_t kTexKind = 0x218;
constexpr size_t kTexResultVtf = 0x258;
constexpr uint32_t kTexGetName = 3 * 4; // ICompositeTexture::GetName

// IVTFTexture
constexpr uint32_t kVtfWidth = 14 * 4;
constexpr uint32_t kVtfHeight = 15 * 4;
constexpr uint32_t kVtfMipCount = 17 * 4;
constexpr uint32_t kVtfFormat = 20 * 4;
constexpr uint32_t kVtfImageData = 38 * 4; // ImageData(frame, face, mip)

constexpr int kSmallestLog2 = 10;                    // 1024: the player's own
constexpr int kBiggestLog2 = 12;
constexpr uint32_t kChainMost = 24u * 1024 * 1024;   // one copy (a lossless 2048 with mips is 21.4 MB)
constexpr LONG kPendingMost = 24 * 1024 * 1024 + 4096; // bytes waiting to be written, all copies together: room for
                                                       // the biggest single copy and its head, no more (32-bit game)
constexpr uint64_t kDiskMost = 256ull * 1024 * 1024; // all files together
constexpr int kEntries = 96;
constexpr int kJobs = 16;
const char kFolder[] = "csgo_gc/skin_copies";

template <typename Fn>
Fn VFunc(void *object, uint32_t offset)
{
    return reinterpret_cast<Fn>((*reinterpret_cast<void ***>(object))[offset / 4]);
}

// True when that piece of memory can be read or written without crashing.
bool Readable(const void *address, size_t size, bool write = false)
{
    const uint8_t *at = static_cast<const uint8_t *>(address), *end = at + size;
    if (!address || end < at)
    {
        return false;
    }
    while (at < end)
    {
        MEMORY_BASIC_INFORMATION info;
        if (!VirtualQuery(at, &info, sizeof(info)) || info.State != MEM_COMMIT || (info.Protect & (PAGE_GUARD | PAGE_NOACCESS)))
        {
            return false;
        }
        const DWORD protect = info.Protect & 0xFF;
        if (write ? !(protect == PAGE_READWRITE || protect == PAGE_EXECUTE_READWRITE || protect == PAGE_WRITECOPY)
                  : !(protect == PAGE_READONLY || protect == PAGE_READWRITE || protect == PAGE_EXECUTE_READ
                        || protect == PAGE_EXECUTE_READWRITE || protect == PAGE_WRITECOPY || protect == PAGE_EXECUTE_WRITECOPY))
        {
            return false;
        }
        at = static_cast<const uint8_t *>(info.BaseAddress) + info.RegionSize;
    }
    return true;
}

// --- the copies ------------------------------------------------------------------

enum : LONG
{
    kFree = 0,
    kWriting = 1, // the worker has its bytes
    kReady = 2,
    kReading = 3, // a refill is reading the file
};

struct Entry
{
    uint64_t key;
    HANDLE file;
    uint32_t format, width, height, mips, bytes, sum;
    LONG state;
    DWORD used; // tick of the last save or refill
    uint32_t generation;
};

struct Job
{
    int entry;
    uint8_t *buffer; // FileHead + the chain, VirtualAlloc'd
    uint32_t size;
};

CRITICAL_SECTION s_lock; // the entries and the job list
Entry s_entries[kEntries];
Job s_jobs[kJobs];
int s_jobCount;
HANDLE s_jobEvent;
uint64_t s_diskBytes;
uint32_t s_generation;
volatile LONG s_pendingBytes;
bool s_on;

// counted by the hooks, written to the log by Update
volatile LONG s_saved, s_saveSkipped, s_saveFailed;
volatile LONG s_refilled, s_refillNoCopy, s_refillNoFit, s_refillFailed, s_refillMicros;
volatile LONG s_refillBytesKb;
volatile LONG s_diskLow; // a copy was not written because the disk is nearly full

// Free room on the disk the copies are on. false = Windows did not say.
bool DiskFree(uint64_t &freeBytes)
{
    ULARGE_INTEGER forUs;
    if (!GetDiskFreeSpaceExA(kFolder, &forUs, nullptr, nullptr))
    {
        return false;
    }
    freeBytes = forUs.QuadPart;
    return true;
}

void DropEntryLocked(Entry &entry)
{
    if (entry.file && entry.file != INVALID_HANDLE_VALUE)
    {
        CloseHandle(entry.file); // delete-on-close: the file goes with it
        s_diskBytes -= entry.bytes + sizeof(FileHead) <= s_diskBytes ? entry.bytes + sizeof(FileHead) : s_diskBytes;
    }
    memset(&entry, 0, sizeof(entry));
}

// The entry for this key, or a free one, or the least recently used ready
// one emptied. -1 = none can be had right now.
int EntryForLocked(uint64_t key)
{
    int freeOne = -1, oldest = -1;
    for (int i = 0; i < kEntries; i++)
    {
        Entry &entry = s_entries[i];
        if (entry.state != kFree && entry.key == key)
        {
            return i;
        }
        if (entry.state == kFree)
        {
            if (freeOne < 0)
            {
                freeOne = i;
            }
        }
        else if (entry.state == kReady && (oldest < 0 || static_cast<LONG>(entry.used - s_entries[oldest].used) < 0))
        {
            oldest = i;
        }
    }
    if (freeOne >= 0)
    {
        return freeOne;
    }
    if (oldest >= 0)
    {
        DropEntryLocked(s_entries[oldest]);
    }
    return oldest;
}

// Removes the oldest kept skins from the disk until there is room.
void MakeRoomOnDiskLocked(int keep)
{
    while (s_diskBytes > kDiskMost)
    {
        int oldest = -1;
        for (int i = 0; i < kEntries; i++)
        {
            if (i != keep && s_entries[i].state == kReady
                && (oldest < 0 || static_cast<LONG>(s_entries[i].used - s_entries[oldest].used) < 0))
            {
                oldest = i;
            }
        }
        if (oldest < 0)
        {
            return;
        }
        DropEntryLocked(s_entries[oldest]);
    }
}

// The worker: writes one copy to its file and hands the open file to the entry.
DWORD WINAPI Worker(LPVOID)
{
    for (;;)
    {
        WaitForSingleObject(s_jobEvent, INFINITE);
        for (;;)
        {
            Job job;
            EnterCriticalSection(&s_lock);
            if (s_jobCount == 0)
            {
                LeaveCriticalSection(&s_lock);
                break;
            }
            job = s_jobs[0];
            memmove(s_jobs, s_jobs + 1, sizeof(Job) * (--s_jobCount));
            const uint64_t key = s_entries[job.entry].key;
            const uint32_t generation = s_entries[job.entry].generation;
            LeaveCriticalSection(&s_lock);

            FileHead *head = reinterpret_cast<FileHead *>(job.buffer);
            head->sum = Sum(job.buffer + sizeof(FileHead), head->bytes);
            char path[160];
            snprintf(path, sizeof(path), "%s/%016llx_%u.bin", kFolder, static_cast<unsigned long long>(key), generation);
            uint64_t freeBytes = 0;
            const bool freeKnown = DiskFree(freeBytes);
            HANDLE file = INVALID_HANDLE_VALUE;
            if (DiskRoom(freeKnown, freeBytes, job.size))
            {
                file = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                    FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
            }
            else
            {
                InterlockedExchange(&s_diskLow, 1);
            }
            bool written = false;
            if (file != INVALID_HANDLE_VALUE)
            {
                DWORD done = 0;
                written = WriteFile(file, job.buffer, job.size, &done, nullptr) && done == job.size;
            }
            const FileHead kept = *head;
            VirtualFree(job.buffer, 0, MEM_RELEASE);
            InterlockedExchangeAdd(&s_pendingBytes, -static_cast<LONG>(job.size));

            EnterCriticalSection(&s_lock);
            Entry &entry = s_entries[job.entry];
            if (written && entry.state == kWriting && entry.key == key && entry.generation == generation)
            {
                entry.file = file;
                entry.format = kept.format;
                entry.width = kept.width;
                entry.height = kept.height;
                entry.mips = kept.mips;
                entry.bytes = kept.bytes;
                entry.sum = kept.sum;
                entry.used = GetTickCount();
                entry.state = kReady;
                s_diskBytes += kept.bytes + sizeof(FileHead);
                MakeRoomOnDiskLocked(job.entry);
                InterlockedIncrement(&s_saved);
            }
            else
            {
                if (file != INVALID_HANDLE_VALUE)
                {
                    CloseHandle(file);
                }
                if (entry.state == kWriting && entry.key == key && entry.generation == generation)
                {
                    memset(&entry, 0, sizeof(entry));
                }
                InterlockedIncrement(&s_saveFailed);
            }
            LeaveCriticalSection(&s_lock);
        }
    }
}

// --- the two hooks -----------------------------------------------------------------

// Site S, the game's thread that finishes a composite (its texture has just
// been made from the stored picture, which is about to be destroyed).
// No objects with destructors here: the frame holds the SEH try.
void __cdecl Capture(uint8_t *texture)
{
    if (!s_on)
    {
        return;
    }
    uint8_t *buffer = nullptr;
    uint32_t size = 0;
    uint64_t key = 0;
    __try
    {
        if (!Readable(texture, 0x280))
        {
            return;
        }
        const int sizeLog2 = *reinterpret_cast<const int *>(texture + kTexSizeLog2);
        const int kind = *reinterpret_cast<const int *>(texture + kTexKind);
        void *vtf = *reinterpret_cast<void **>(texture + kTexResultVtf);
        if (sizeLog2 < kSmallestLog2 || sizeLog2 > kBiggestLog2 || !vtf || !Readable(vtf, 4))
        {
            return;
        }
        const char *name = VFunc<const char *(__thiscall *)(void *)>(texture, kTexGetName)(texture);
        if (!name || !Readable(name, 1))
        {
            return;
        }
        const int width = VFunc<int(__thiscall *)(void *)>(vtf, kVtfWidth)(vtf);
        const int height = VFunc<int(__thiscall *)(void *)>(vtf, kVtfHeight)(vtf);
        const int mips = VFunc<int(__thiscall *)(void *)>(vtf, kVtfMipCount)(vtf);
        const int format = VFunc<int(__thiscall *)(void *)>(vtf, kVtfFormat)(vtf);
        const uint32_t bytes = ChainBytes(format, width, height, mips);
        if (!bytes || bytes > kChainMost)
        {
            InterlockedIncrement(&s_saveSkipped);
            return;
        }
        size = bytes + sizeof(FileHead);
        if (s_pendingBytes + static_cast<LONG>(size) > kPendingMost)
        {
            InterlockedIncrement(&s_saveSkipped);
            return;
        }
        buffer = static_cast<uint8_t *>(VirtualAlloc(nullptr, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        if (!buffer)
        {
            InterlockedIncrement(&s_saveSkipped);
            return;
        }
        uint32_t at = sizeof(FileHead);
        for (int i = 0; i < mips; i++)
        {
            const uint32_t one = MipBytes(format, MipSize(width, i), MipSize(height, i));
            const uint8_t *from = VFunc<const uint8_t *(__thiscall *)(void *, int, int, int)>(vtf, kVtfImageData)(vtf, 0, 0, i);
            if (!from)
            {
                VirtualFree(buffer, 0, MEM_RELEASE);
                InterlockedIncrement(&s_saveSkipped);
                return;
            }
            memcpy(buffer + at, from, one); // a bad pointer lands in the handler below
            at += one;
        }
        key = Key(name, kind, sizeLog2);
        FileHead *head = reinterpret_cast<FileHead *>(buffer);
        head->magic = kMagic;
        head->format = static_cast<uint32_t>(format);
        head->width = static_cast<uint32_t>(width);
        head->height = static_cast<uint32_t>(height);
        head->mips = static_cast<uint32_t>(mips);
        head->bytes = bytes;
        head->key = key;
        head->sum = 0;
        head->spare = 0;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        if (buffer)
        {
            VirtualFree(buffer, 0, MEM_RELEASE);
        }
        InterlockedIncrement(&s_saveFailed);
        return;
    }

    bool queued = false;
    EnterCriticalSection(&s_lock);
    const int index = s_jobCount < kJobs ? EntryForLocked(key) : -1;
    if (index >= 0 && (s_entries[index].state == kFree || s_entries[index].state == kReady))
    {
        Entry &entry = s_entries[index];
        DropEntryLocked(entry); // an older copy of the same skin goes
        entry.key = key;
        entry.state = kWriting;
        entry.generation = ++s_generation;
        s_jobs[s_jobCount++] = { index, buffer, size };
        InterlockedExchangeAdd(&s_pendingBytes, static_cast<LONG>(size));
        queued = true;
    }
    LeaveCriticalSection(&s_lock);
    if (queued)
    {
        SetEvent(s_jobEvent);
    }
    else
    {
        VirtualFree(buffer, 0, MEM_RELEASE);
        InterlockedIncrement(&s_saveSkipped);
    }
}

// Site R: the regenerator has no picture for this composite. true = the
// picture the game wants filled now holds the skin, do not repaint.
bool __cdecl Refill(uint8_t *texture, void *vtf)
{
    if (!s_on)
    {
        return false;
    }
    LARGE_INTEGER began, frequency;
    QueryPerformanceCounter(&began);
    int index = -1;
    Entry copy = {};
    bool filled = false;
    __try
    {
        if (!Readable(texture, 0x280) || !vtf || !Readable(vtf, 4))
        {
            return false;
        }
        const int sizeLog2 = *reinterpret_cast<const int *>(texture + kTexSizeLog2);
        const int kind = *reinterpret_cast<const int *>(texture + kTexKind);
        if (sizeLog2 < kSmallestLog2 || sizeLog2 > kBiggestLog2)
        {
            return false; // other players' skins: the game's own way
        }
        const char *name = VFunc<const char *(__thiscall *)(void *)>(texture, kTexGetName)(texture);
        if (!name || !Readable(name, 1))
        {
            return false;
        }
        const uint64_t key = Key(name, kind, sizeLog2);
        EnterCriticalSection(&s_lock);
        for (int i = 0; i < kEntries; i++)
        {
            if (s_entries[i].state == kReady && s_entries[i].key == key)
            {
                index = i;
                s_entries[i].state = kReading;
                copy = s_entries[i];
                break;
            }
        }
        LeaveCriticalSection(&s_lock);
        if (index < 0)
        {
            InterlockedIncrement(&s_refillNoCopy);
            return false;
        }
        const int width = VFunc<int(__thiscall *)(void *)>(vtf, kVtfWidth)(vtf);
        const int height = VFunc<int(__thiscall *)(void *)>(vtf, kVtfHeight)(vtf);
        const int mips = VFunc<int(__thiscall *)(void *)>(vtf, kVtfMipCount)(vtf);
        const int format = VFunc<int(__thiscall *)(void *)>(vtf, kVtfFormat)(vtf);
        const int first = Family(format) != 0 && Family(format) == Family(static_cast<int>(copy.format))
            ? SourceMip(static_cast<int>(copy.width), static_cast<int>(copy.height), static_cast<int>(copy.mips), width, height, mips)
            : -1;
        FileHead head = {};
        DWORD got = 0;
        if (first < 0)
        {
            InterlockedIncrement(&s_refillNoFit);
        }
        else if (SetFilePointer(copy.file, 0, nullptr, FILE_BEGIN) == INVALID_SET_FILE_POINTER
                 || !ReadFile(copy.file, &head, sizeof(head), &got, nullptr) || got != sizeof(head) || head.magic != kMagic
                 || head.key != key || head.bytes != copy.bytes || head.width != copy.width || head.format != copy.format)
        {
            InterlockedIncrement(&s_refillFailed);
        }
        else
        {
            uint32_t sum = 2166136261u, total = 0;
            bool ok = true;
            for (int i = 0; i < mips && ok; i++)
            {
                const int from = first + i;
                const uint32_t one = MipBytes(static_cast<int>(copy.format), MipSize(static_cast<int>(copy.width), from),
                    MipSize(static_cast<int>(copy.height), from));
                uint8_t *to = VFunc<uint8_t *(__thiscall *)(void *, int, int, int)>(vtf, kVtfImageData)(vtf, 0, 0, i);
                const uint32_t start = sizeof(FileHead)
                    + MipStart(static_cast<int>(copy.format), static_cast<int>(copy.width), static_cast<int>(copy.height), from);
                // the game's picture must really have room for what we read into it
                ok = one != 0 && one == MipBytes(format, MipSize(width, i), MipSize(height, i)) && to && Readable(to, one, true)
                    && SetFilePointer(copy.file, static_cast<LONG>(start), nullptr, FILE_BEGIN) != INVALID_SET_FILE_POINTER
                    && ReadFile(copy.file, to, one, &got, nullptr) && got == one;
                if (ok)
                {
                    sum = Sum(to, one, sum);
                    total += one;
                }
            }
            // a whole chain read back is checked against what was written
            if (ok && first == 0 && static_cast<uint32_t>(mips) == copy.mips && (total != copy.bytes || sum != copy.sum))
            {
                ok = false;
            }
            if (ok)
            {
                filled = true;
                InterlockedExchangeAdd(&s_refillBytesKb, static_cast<LONG>(total / 1024));
            }
            else
            {
                InterlockedIncrement(&s_refillFailed); // whatever was written is painted over by the game's repaint
            }
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        filled = false;
        InterlockedIncrement(&s_refillFailed);
    }
    if (index >= 0)
    {
        EnterCriticalSection(&s_lock);
        if (s_entries[index].state == kReading)
        {
            s_entries[index].state = kReady;
            s_entries[index].used = GetTickCount();
        }
        LeaveCriticalSection(&s_lock);
    }
    if (filled)
    {
        LARGE_INTEGER ended;
        QueryPerformanceCounter(&ended);
        QueryPerformanceFrequency(&frequency);
        InterlockedExchangeAdd(&s_refillMicros, static_cast<LONG>((ended.QuadPart - began.QuadPart) * 1000000 / frequency.QuadPart));
        InterlockedIncrement(&s_refilled);
    }
    return filled;
}

void *s_capture = reinterpret_cast<void *>(&Capture);
void *s_refill = reinterpret_cast<void *>(&Refill);
void *s_forceRegenerate; // the game's own function the call at R went to

// S: the composite in edi. We stand in for "mov ecx, [edi+258h]"; the game
// sets the flags it needs itself afterwards (test ecx, ecx).
__declspec(naked) void Stub_Save()
{
    __asm
    {
        push eax
        push edx
        push edi
        call dword ptr [s_capture]
        add esp, 4
        pop edx
        pop eax
        mov ecx, dword ptr [edi + 258h]
        ret
    }
}

// R: we stand in for ForceRegenerate (the composite in ecx, no arguments).
// ebp is still the regenerator's frame, whose second argument is the picture
// to fill. Filled: return as ForceRegenerate would have. Not filled: go on to
// the game's function, which returns to the game by itself.
__declspec(naked) void Stub_Refill()
{
    __asm
    {
        push ecx
        push dword ptr [ebp + 0Ch]
        push ecx
        call dword ptr [s_refill]
        add esp, 8
        pop ecx
        test al, al
        jnz filled
        jmp dword ptr [s_forceRegenerate]
    filled:
        ret
    }
}

// --- install -----------------------------------------------------------------------

bool s_tried;
bool s_installed;

bool WriteBytes(uint8_t *site, const uint8_t *bytes, size_t length)
{
    DWORD oldProtect;
    if (!VirtualProtect(site, length, PAGE_EXECUTE_READWRITE, &oldProtect))
    {
        return false;
    }
    memcpy(site, bytes, length);
    VirtualProtect(site, length, oldProtect, &oldProtect);
    FlushInstructionCache(GetCurrentProcess(), site, length);
    return true;
}

// Deletes copies left by a game that was stopped from outside or by a power
// cut. Also done with the switch off (then without making the folder), so
// turning the fix off never leaves old files behind.
void EmptyFolder(bool make)
{
    if (make)
    {
        CreateDirectoryA(kFolder, nullptr);
    }
    char pattern[160];
    snprintf(pattern, sizeof(pattern), "%s/*.bin", kFolder);
    WIN32_FIND_DATAA found;
    HANDLE find = FindFirstFileA(pattern, &found);
    if (find == INVALID_HANDLE_VALUE)
    {
        return;
    }
    do
    {
        char path[420];
        snprintf(path, sizeof(path), "%s/%s", kFolder, found.cFileName);
        DeleteFileA(path);
    } while (FindNextFileA(find, &found));
    FindClose(find);
}

// Puts the hooks in that keep finished skins on disk, so they are not painted
// again.
void Install(HMODULE module)
{
    if (!GetConfig().SkinRefill())
    {
        EmptyFolder(false);
        Platform::Print("skin refill: off (\"skin_refill\" \"0\"): after a texture reload your skins are painted again by the game\n");
        return;
    }
    // the code section
    const uint8_t *base = reinterpret_cast<const uint8_t *>(module);
    const IMAGE_DOS_HEADER *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    const IMAGE_NT_HEADERS *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
    const IMAGE_SECTION_HEADER *section = IMAGE_FIRST_SECTION(nt);
    uint8_t *codeBegin = nullptr, *codeEnd = nullptr;
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; i++, section++)
    {
        if (memcmp(section->Name, ".text\0\0\0", 8) == 0)
        {
            codeBegin = const_cast<uint8_t *>(base) + section->VirtualAddress;
            codeEnd = codeBegin + section->Misc.VirtualSize;
        }
    }
    if (!codeBegin || !Readable(codeBegin, static_cast<size_t>(codeEnd - codeBegin)))
    {
        Platform::Print("skin refill: materialsystem.dll has no readable code section; left as it is\n");
        return;
    }
    const ptrdiff_t r = FindOnce(codeBegin, codeEnd, kSiteR, kSiteRLength);
    const ptrdiff_t s = FindOnce(codeBegin, codeEnd, kSiteS, kSiteSLength);
    if (r < 0 || s < 0)
    {
        Platform::Print("skin refill: the game's code is not as read (%s%s not found once); left as it is\n",
            r < 0 ? "the regenerator's give-up" : "", s < 0 ? (r < 0 ? " and the end of Finalize" : "the end of Finalize") : "");
        return;
    }
    uint8_t *siteR = codeBegin + r, *siteS = codeBegin + s;
    uint32_t words;
    memcpy(&words, siteR + kSiteRText, 4);
    int32_t relative;
    memcpy(&relative, siteR + kSiteRCall + 1, 4);
    uint8_t *target = siteR + kSiteRCall + 5 + relative;
    if (!Readable(reinterpret_cast<const void *>(words), sizeof(kSiteRWords))
        || memcmp(reinterpret_cast<const void *>(words), kSiteRWords, sizeof(kSiteRWords) - 1) != 0 || target < codeBegin
        || target >= codeEnd)
    {
        Platform::Print("skin refill: the regenerator's give-up is not the one read; left as it is\n");
        return;
    }
    const PatchJumpCheck::Addresses addresses = PatchJumpCheck::FindAddresses(base);
    if (!NothingJumpsInto(codeBegin, codeEnd, siteR + kSiteRCall, 5, addresses)
        || !NothingJumpsInto(codeBegin, codeEnd, siteS, kSiteSPatchLength, addresses))
    {
        Platform::Print("skin refill: a jump lands inside a place to change; left as it is\n");
        return;
    }

    EmptyFolder(true);
    uint64_t freeBytes = 0;
    const bool freeKnown = DiskFree(freeBytes);
    if (!DiskRoom(freeKnown, freeBytes, kDiskMost))
    {
        Platform::Print("skin refill: off for this run, the disk the game is on has only %.0f MB free; after a texture reload your "
                        "skins are painted again by the game\n", freeBytes / 1048576.0);
        return;
    }

    InitializeCriticalSection(&s_lock);
    s_jobEvent = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    HANDLE worker = s_jobEvent ? CreateThread(nullptr, 128 * 1024, &Worker, nullptr, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr) : nullptr;
    if (!worker)
    {
        Platform::Print("skin refill: could not start its writing thread; left as it is\n");
        return;
    }
    SetThreadPriority(worker, THREAD_PRIORITY_BELOW_NORMAL);
    CloseHandle(worker);

    s_forceRegenerate = target;
    uint8_t save[6] = { 0xE8, 0, 0, 0, 0, 0x90 };
    int32_t to = static_cast<int32_t>(reinterpret_cast<uint8_t *>(&Stub_Save) - (siteS + 5));
    memcpy(save + 1, &to, 4);
    uint8_t refill[5] = { 0xE8, 0, 0, 0, 0 };
    to = static_cast<int32_t>(reinterpret_cast<uint8_t *>(&Stub_Refill) - (siteR + kSiteRCall + 5));
    memcpy(refill + 1, &to, 4);
    uint8_t before[6];
    memcpy(before, siteS, sizeof(before));
    s_on = true; // before the code changes: a hook may run the instant it is written
    if (!WriteBytes(siteS, save, sizeof(save)))
    {
        s_on = false;
        Platform::Print("skin refill: the game's code could not be changed; left as it is\n");
        return;
    }
    if (!WriteBytes(siteR + kSiteRCall, refill, sizeof(refill)))
    {
        s_on = false;
        WriteBytes(siteS, before, sizeof(before));
        Platform::Print("skin refill: the game's code could not be changed; left as it is\n");
        return;
    }
    PatchJumpCheck::Remember(siteS, sizeof(save));
    PatchJumpCheck::Remember(siteR + kSiteRCall, sizeof(refill));
    s_installed = true;
    Platform::Print("skin refill: on. Your own skins (1024 and up) are copied to %s as they are painted and put back from there "
                    "after a texture reload (materialsystem.dll +%X and +%X)\n",
        kFolder, static_cast<unsigned>(siteS - base), static_cast<unsigned>(siteR + kSiteRCall - base));
}

} // namespace

// Called every tick: puts it in once the DLL is loaded and writes to the log
// what it did.
void Update()
{
    if (!s_tried)
    {
        HMODULE module = GetModuleHandleA("materialsystem.dll");
        if (!module)
        {
            return;
        }
        s_tried = true;
        Install(module);
        if (const char *line = PatchJumpCheck::PartDone(module))
        {
            Platform::Print("%s", line);
        }
        return;
    }
    if (!s_installed)
    {
        return;
    }
    static bool s_saidDiskLow;
    if (s_diskLow && !s_saidDiskLow)
    {
        s_saidDiskLow = true;
        Platform::Print("skin refill: the disk the game is on is nearly full, so no more skin copies are written; those skins are "
                        "painted again by the game after a texture reload\n");
    }
    // the log: what the hooks did, at most one line of each kind every two seconds
    static DWORD s_saidAt;
    static LONG s_saidSaved, s_saidRefilled, s_saidNoCopy, s_saidNoFit, s_saidFailed, s_saidSkipped, s_saidSaveFailed;
    const DWORD now = GetTickCount();
    if (now - s_saidAt < 2000)
    {
        return;
    }
    const LONG refilled = s_refilled, noCopy = s_refillNoCopy, noFit = s_refillNoFit, failed = s_refillFailed;
    if (refilled != s_saidRefilled || noCopy != s_saidNoCopy || noFit != s_saidNoFit || failed != s_saidFailed)
    {
        const LONG micros = InterlockedExchange(&s_refillMicros, 0);
        const LONG kb = InterlockedExchange(&s_refillBytesKb, 0);
        Platform::Print("skin refill: after a texture reload %ld of your skin textures were put back from their copies "
                        "(%.1f MB read in %.1f ms); painted again by the game: %ld with no copy, %ld whose copy did not fit, %ld after a fault\n",
            refilled - s_saidRefilled, kb / 1024.0, micros / 1000.0, noCopy - s_saidNoCopy, noFit - s_saidNoFit, failed - s_saidFailed);
        s_saidRefilled = refilled;
        s_saidNoCopy = noCopy;
        s_saidNoFit = noFit;
        s_saidFailed = failed;
        s_saidAt = now;
    }
    const LONG saved = s_saved, skipped = s_saveSkipped, saveFailed = s_saveFailed;
    if (saved != s_saidSaved || skipped != s_saidSkipped || saveFailed != s_saidSaveFailed)
    {
        EnterCriticalSection(&s_lock);
        int count = 0;
        for (int i = 0; i < kEntries; i++)
        {
            count += s_entries[i].state == kReady || s_entries[i].state == kReading;
        }
        const uint64_t disk = s_diskBytes;
        LeaveCriticalSection(&s_lock);
        Platform::Print("skin refill: %ld more skin textures copied (%ld skipped, %ld failed); %d copies on disk, %.1f MB\n",
            saved - s_saidSaved, skipped - s_saidSkipped, saveFailed - s_saidSaveFailed, count, disk / 1048576.0);
        s_saidSaved = saved;
        s_saidSkipped = skipped;
        s_saidSaveFailed = saveFailed;
        s_saidAt = now;
    }
}

} // namespace SkinRefill

#else

namespace SkinRefill
{
void Update()
{
}
} // namespace SkinRefill

#endif
