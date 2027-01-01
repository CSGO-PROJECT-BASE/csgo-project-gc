#include "stdafx.h"
#include "client_queued_buffers.h"
#include "config.h"
#include "platform.h"

// See client_queued_buffers.h and client_queued_buffers_place.h (20 Dec 2026).
//
// WHEN. Windows calls OnDllLoaded for every program file once it is mapped
// into the game and before any of its code has run. materialsystem.dll makes
// its two drawing queues while it starts (they are part of one fixed object
// in the file), so the first frame, where the GC's other changes go in,
// would be too late: the 16 MB blocks are already set aside by then.
//
// UNDER THE LOADER'S LOCK. OnDllLoaded runs with Windows' loader lock held.
// It compares a name, looks through the file's own memory and writes eight
// bytes. It never allocates, never prints and never asks the loader for
// anything; what happened is kept in a few numbers and printed later by
// Report from the game's main thread.

#if defined(_WIN32) && !defined(_WIN64) && defined(_MSC_VER)

#include "client_queued_buffers_place.h"

#include <cstring>
#include <windows.h>

namespace ClientQueuedBuffers
{

namespace
{

struct LoaderString
{
    USHORT length;
    USHORT maximumLength;
    const wchar_t *buffer;
};
struct LoadedNotice
{
    ULONG flags;
    const LoaderString *fullName;
    const LoaderString *baseName;
    void *base;
    ULONG size;
};
using DllNotificationFn = VOID(CALLBACK *)(ULONG, const LoadedNotice *, PVOID);
using RegisterDllNotificationFn = LONG(NTAPI *)(ULONG, DllNotificationFn, PVOID, PVOID *);

enum Outcome : LONG
{
    kNothingYet = 0,
    kOff,             // config.txt says leave the engine's size
    kTooLate,         // materialsystem.dll was loaded before the GC
    kNoNotification,  // Windows would not tell the GC about loads
    kWaiting,         // asked, materialsystem.dll not loaded yet
    kNotFound,        // loaded, but the code is not the code expected (found s_found times)
    kNoWrite,         // found, but the bytes could not be changed
    kDone,
};

volatile LONG s_outcome = kNothingYet;
unsigned s_wantBytes;
int s_found;
bool s_reported;
void *s_cookie;

// True when the DLL being loaded is the material system.
bool IsMaterialSystem(const LoaderString *name)
{
    static const char kName[] = "materialsystem.dll";
    const size_t chars = sizeof(kName) - 1;
    if (!name || !name->buffer || name->length != chars * sizeof(wchar_t))
    {
        return false;
    }
    for (size_t i = 0; i < chars; ++i)
    {
        wchar_t c = name->buffer[i];
        if (c >= L'A' && c <= L'Z')
        {
            c = static_cast<wchar_t>(c - L'A' + L'a');
        }
        if (c != static_cast<wchar_t>(kName[i]))
        {
            return false;
        }
    }
    return true;
}

// The place, looked for in the part of the file that holds code.
int FindInCode(const unsigned char *base, size_t imageSize, size_t &at)
{
    __try
    {
        const IMAGE_DOS_HEADER *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
        if (imageSize < 0x1000 || dos->e_magic != IMAGE_DOS_SIGNATURE || static_cast<size_t>(dos->e_lfanew) > 0x800)
        {
            return 0;
        }
        const IMAGE_NT_HEADERS32 *nt = reinterpret_cast<const IMAGE_NT_HEADERS32 *>(base + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE)
        {
            return 0;
        }
        const IMAGE_SECTION_HEADER *section = IMAGE_FIRST_SECTION(nt);
        int found = 0;
        for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section)
        {
            if (!(section->Characteristics & IMAGE_SCN_MEM_EXECUTE))
            {
                continue;
            }
            const size_t begin = section->VirtualAddress;
            const size_t size = section->Misc.VirtualSize;
            if (begin >= imageSize || size > imageSize - begin)
            {
                continue;
            }
            size_t here = 0;
            const int n = QueuedBuffersPlace::Find(base + begin, size, here);
            if (n > 0)
            {
                at = begin + here;
                found += n;
            }
        }
        return found;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return 0;
    }
}

bool WriteNumber(unsigned char *at, unsigned value)
{
    DWORD old = 0;
    if (!VirtualProtect(at, sizeof(value), PAGE_EXECUTE_READWRITE, &old))
    {
        return false;
    }
    memcpy(at, &value, sizeof(value));
    DWORD ignored = 0;
    VirtualProtect(at, sizeof(value), old, &ignored);
    return true;
}

// Runs as each DLL loads: changes the size of the drawing buffers before the
// material system uses them.
VOID CALLBACK OnDllLoaded(ULONG reason, const LoadedNotice *notice, PVOID)
{
    if (reason != 1 || !notice || !notice->base || s_outcome != kWaiting) // 1: loaded
    {
        return;
    }
    if (!IsMaterialSystem(notice->baseName))
    {
        return;
    }
    unsigned char *base = static_cast<unsigned char *>(notice->base);
    size_t at = 0;
    s_found = FindInCode(base, notice->size, at);
    if (s_found != 1)
    {
        s_outcome = kNotFound;
        return;
    }
    // Both numbers or neither: the second is tried only if the first went
    // in, and the first is put back if the second did not.
    unsigned char *vertices = base + at + QueuedBuffersPlace::kVerticesNumberAt;
    unsigned char *indices = base + at + QueuedBuffersPlace::kIndicesNumberAt;
    if (!WriteNumber(vertices, s_wantBytes))
    {
        s_outcome = kNoWrite;
        return;
    }
    if (!WriteNumber(indices, s_wantBytes))
    {
        WriteNumber(vertices, QueuedBuffersPlace::kEngineMb * QueuedBuffersPlace::kMb);
        s_outcome = kNoWrite;
        return;
    }
    FlushInstructionCache(GetCurrentProcess(), base + at, QueuedBuffersPlace::kPlaceSize);
    s_outcome = kDone;
}

} // namespace

// Starts watching for that DLL, early enough to be in time.
void StartEarly()
{
    if (s_outcome != kNothingYet)
    {
        return;
    }
    s_wantBytes = QueuedBuffersPlace::BytesFor(GetConfig().QueuedBuffersMb());
    if (!s_wantBytes)
    {
        s_outcome = kOff;
        return;
    }
    if (GetModuleHandleA("materialsystem.dll"))
    {
        s_outcome = kTooLate;
        return;
    }
    RegisterDllNotificationFn registerNotification = reinterpret_cast<RegisterDllNotificationFn>(
        reinterpret_cast<void *>(GetProcAddress(GetModuleHandleA("ntdll.dll"), "LdrRegisterDllNotification")));
    s_outcome = kWaiting; // before asking: the answer can come on another thread at once
    if (!registerNotification || registerNotification(0, &OnDllLoaded, nullptr, &s_cookie) != 0)
    {
        s_outcome = kNoNotification;
    }
}

// Writes to the log what size the drawing buffers got.
void Report()
{
    if (s_reported)
    {
        return;
    }
    const LONG outcome = s_outcome;
    if (outcome == kNothingYet || outcome == kWaiting)
    {
        return; // nothing to say yet
    }
    s_reported = true;
    const unsigned mb = s_wantBytes / QueuedBuffersPlace::kMb;
    switch (outcome)
    {
    case kDone:
        Platform::Print("drawing buffers: materialsystem.dll sets aside %u MB for each instead of %u (queued_buffers_mb)\n", mb,
            QueuedBuffersPlace::kEngineMb);
        break;
    case kOff:
        Platform::Print("drawing buffers: left at the engine's own %u MB each (queued_buffers_mb)\n", QueuedBuffersPlace::kEngineMb);
        break;
    case kTooLate:
        Platform::Print("drawing buffers: materialsystem.dll was loaded before the GC; left at %u MB each\n",
            QueuedBuffersPlace::kEngineMb);
        break;
    case kNoNotification:
        Platform::Print("drawing buffers: Windows would not say when program files load; left at %u MB each\n",
            QueuedBuffersPlace::kEngineMb);
        break;
    case kNotFound:
        Platform::Print("drawing buffers: materialsystem.dll is not the one expected (the place was found %d times); left at "
                        "%u MB each\n",
            s_found, QueuedBuffersPlace::kEngineMb);
        break;
    default:
        Platform::Print("drawing buffers: the size could not be changed; left at %u MB each\n", QueuedBuffersPlace::kEngineMb);
        break;
    }
}

} // namespace ClientQueuedBuffers

#else

namespace ClientQueuedBuffers
{

void StartEarly()
{
}

void Report()
{
}

} // namespace ClientQueuedBuffers

#endif
