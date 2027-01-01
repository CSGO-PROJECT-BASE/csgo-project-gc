#include "stdafx.h"
#include "client_error_note.h"
#include "composite_fix.h"
#include "platform.h"
#include "config.h"

// See client_error_note.h (19 Nov 2026).
//
// HOW. tier0.dll exports LoggingSystem_RegisterLoggingListener (a plain C
// export). A listener is an object with one virtual function,
//
//     void Log(const LoggingContext_t *context, const char *message);
//
// which the game calls for every line it logs, on whichever thread logged
// it. LoggingContext_t is four 32-bit values: channel, flags, severity,
// colour. Severity 3 (LS_ERROR) is the one Error() uses, and Error() ends
// the program straight after the listeners have been told.
//
// Every other line returns after one compare. The read of the context is
// inside a __try so a layout that is not what this file expects can only
// make the note stay unwritten, never take the game down.
//
// The note is written with its own fopen and not through Platform::Print:
// Print holds a lock while it writes to the game console, the console is
// the same log this listener sits in, and a fatal error arriving on one
// thread while another is inside Print must not be able to wait on it.
//
// MEMORY (added the same day). The crash this was written for turned out
// to be the game running out of memory, and that one message never reaches
// the log: tier0's allocator formats "***** OUT OF MEMORY! attempted
// allocation size: N ****", hands it to the debugger output only, and ends
// the program (tier0.dll + 0xABB0, which is where the crash files' tier0.dll
// + 0x29314 comes from). So the listener alone would have stayed silent.
//
// The game is a 32-bit program: 4 GB of address space at the very most.
// Every five seconds this asks Windows how much of it is left (one cheap
// call), writes the figure to gc_log.txt once a minute, and when less than
// kLowFreeMb is left writes it to the same cs_engine_error.txt as "low on
// memory: ...". A game that then dies within three minutes is reported by
// the launcher with that line as its reason.
//
// THE SAFETY NET (9 Dec 2026). After the memory fixes the "low on memory"
// note all but stopped (5 of 3,249 game exits in the 14 days to 9 Dec, none
// on launcher 2.9.x), but the tier0.dll + 0x29314 crash did not: 182 of them
// in those 14 days. With plenty free in total, what runs out is one free
// gap big enough for the next picture or model (9 MB and 22 MB in the crash
// files, a full-screen picture is 14 MB at 2560x1440), and players on
// 2560x1440 screens crashed about three times as often as those on 1080p.
// So the GC sets aside memory_safety_net_mb in one piece as soon as the
// game starts, while the address space is still in big gaps. Only set
// aside (MEM_RESERVE, no access): nothing is used and nothing else can be
// put there. A thread of its own watches the biggest free gap (every
// second, every quarter second once memory is tight) and the moment it is
// under kNetReleaseGapMb, or free memory is under kNetReleaseFreeMb, the net
// is handed back to Windows in one piece, so the next big ask has room. It
// is taken again only when there is plenty free (normally at the main menu
// after the models are thrown out), never in a way that could leave the
// game short. In gc_log.txt: "memory: safety net ...".
//
// THE BREAKDOWN (20 Dec 2026). The crash went on (118 of 3,691 game runs on
// later launchers, all that gave a reason saying the 4 GB was
// full), and nothing said who held the memory on the PCs it happens on. So
// when the net is handed over the same thread writes one "memory:
// breakdown: ..." line to gc_log.txt (client_memory_breakdown.h): the map,
// blocks of the game's own memory by size, what the model cache, sound
// cache and kept skins hold, and the program files from outside the game
// folder. It writes it again each time free memory has fallen another
// 48 MB, 12 times at most each time the game runs short (the count starts
// again when the net is taken back). The launcher sends the last one with the
// game-closed report. One more walk over the address space each time, on
// this thread, never the game's.

// FROM THE START (22 Dec 2026). 20 crashes at tier0.dll + 0x92B1 in the
// Numbers export, all 6 to 25 seconds after start, before the menu: tier0's
// own "Exiting due to logging LR_ABORT request", which runs after the
// listeners of the CURRENT logging state have been told of a fatal message
// and nothing has ended the game first. The listener only went in at the
// first frame, so the message was never kept. Two facts from the 2023 build:
//   - launcher.dll (LauncherMain, +0x444C) registers its listener in tier0's
//     first logging state, and the engine at Sys_Init time (engine.dll
//     +0x2949DD) pushes a NEW, EMPTY state (Push(false, true)) and registers
//     its own two listeners there; the engine's listener turns an error into
//     its own Sys_Error box. A fatal message that ends at tier0's abort is
//     therefore one from before that push (launcher stage: file system,
//     material system, video mode) or one seen in the first state.
//   - LoggingSystem_UnregisterLoggingListener is an empty function (a bare
//     ret at tier0 +0x72F0), and Register does not look for doubles.
// So StartEarly, from InstallGC (the game's WinMain, no Windows lock held,
// tier0 already loaded by launcher.dll), registers the listener in that first
// state, and the first-frame registration stays, landing in the engine's own
// state. The same message cannot be noted twice even if both end up in one
// state: a note that repeats the last one (same thread, same text) is skipped.
// Each note also goes to gc_log.txt (Platform::PrintFromFatalListener, which
// never waits long for the log's lock). "early_error_note" "0" turns the
// early start off.

#if defined(_WIN32) && !defined(_WIN64) && defined(_MSC_VER)

#include "error_note_rules.h"
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <windows.h>
#include "client_memory_breakdown.h"
#include <psapi.h> // K32GetMappedFileNameA, which is in kernel32 itself

namespace ClientErrorNote
{

namespace
{

struct LoggingContext
{
    int channel;
    int flags;
    int severity;
    unsigned int color;
};

constexpr int kSeverityError = 3; // LS_ERROR
constexpr LONG kMostNotes = 3;    // per run of the game
constexpr size_t kMessageRoom = 400;
constexpr unsigned kLowFreeMb = 300;          // less address space left than this is "low"
constexpr DWORD kMemoryCheckMs = 5000;        // how often Windows is asked
constexpr DWORD kMemoryLogMs = 60000;         // how often the figure goes to gc_log.txt
constexpr DWORD kLowNoteMs = 20000;           // how often the "low" note is refreshed while it stays low

volatile LONG s_notes;
bool s_done;
bool s_earlyDone;
// The last note written, to skip the same message seen by a second copy of
// the listener (see FROM THE START). Fatal messages are a handful a run at
// most, so a plain lock is fine here.
SRWLOCK s_lastLock = SRWLOCK_INIT;
ErrorNoteRules::Seen s_last;
bool s_memoryStarted;
DWORD s_memoryCheckedAt, s_memoryLoggedAt, s_lowNotedAt;
bool s_lowNoted;
unsigned s_leastFreeMb = 0xFFFFFFFFu;
unsigned s_leastBiggestFreeMb = 0xFFFFFFFFu; // only the thread that walks touches it (see WalkAndPrint)

// The walk thread (see WalkThread). The first two are the game thread's only.
bool s_walkTried, s_walkRunning;
HANDLE s_walkEvent;
volatile LONG s_walkTotalMb, s_walkFreeMb, s_walkLeastFreeMb; // the figures for the line, game thread to walk thread

// The safety net (see THE SAFETY NET at the top).
constexpr unsigned kNetReleaseGapMb = 96;     // hand it over when no free gap is bigger than this
constexpr unsigned kNetReleaseFreeMb = 350;   // or when less than this is free in all
constexpr unsigned kNetTakeBackFreeMb = 1200; // take it again only with this much free beside it
constexpr unsigned kNetTakeBackGapMb = 256;   // and a free gap this much bigger than the net itself
constexpr DWORD kNetCheckMs = 1000;
constexpr DWORD kNetTightCheckMs = 250;       // while free memory is under kNetTightFreeMb
constexpr unsigned kNetTightFreeMb = 800;
void *volatile s_netBlock;           // the set-aside block, or null
volatile LONG s_netMb;          // its size, for the once-a-minute line
volatile LONG s_netHandedOver;  // times it was handed to the game this run
bool s_netStarted;

// The breakdown (see THE BREAKDOWN at the top). The figures below are
// written by the game thread (NoteMap, NoteCaches) and only read by the
// safety net thread; a figure read half way through a change is at worst a
// minute-old number or a cut map name, and the name is always ended.
volatile LONG s_noteModelMb = MemoryBreakdown::kNotKnown, s_noteModelItems = MemoryBreakdown::kNotKnown;
volatile LONG s_noteSoundMb = MemoryBreakdown::kNotKnown, s_noteSoundLimitMb = MemoryBreakdown::kNotKnown;
char s_noteMap[32];
unsigned s_breakdownsThisSpell; // the safety net thread's only: since the net was last taken back
unsigned s_breakdownsThisRun;   // and since the game started
unsigned s_breakdownLastFreeMb; // free memory at the last one written

// Copies the message when this line is a fatal error. False for every other
// line, and for anything that cannot be read.
bool ReadFatal(const void *context, const char *message, char *out, size_t outSize)
{
    __try
    {
        const LoggingContext *line = static_cast<const LoggingContext *>(context);
        if (!line || line->severity != kSeverityError || !message)
        {
            return false;
        }
        size_t length = 0;
        for (; length + 1 < outSize && message[length]; ++length)
        {
            const char c = message[length];
            // One line, plain characters: the launcher reads it back.
            out[length] = (c == '\r' || c == '\n' || c == '\t') ? ' ' : c;
        }
        out[length] = '\0';
        return length > 0;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

void WriteNote(const char *message, LONG number)
{
    // The first note of a run replaces the last run's file; a second and
    // third (one error setting off another) are added under it.
    FILE *file = fopen("cs_engine_error.txt", number == 1 ? "w" : "a");
    if (!file)
    {
        return;
    }
    fprintf(file, "%lld\n%s\n", static_cast<long long>(time(nullptr)), message);
    fclose(file);
}

class Listener
{
public:
    virtual void Log(const void *context, const char *message)
    {
        char text[kMessageRoom];
        if (!ReadFatal(context, message, text, sizeof(text)))
        {
            return;
        }
        ErrorNoteRules::Seen now{ GetCurrentThreadId(), ErrorNoteRules::TextKey(text) };
        AcquireSRWLockExclusive(&s_lastLock);
        const bool repeat = ErrorNoteRules::IsRepeat(s_last, now);
        s_last = now;
        ReleaseSRWLockExclusive(&s_lastLock);
        if (repeat)
        {
            return;
        }
        const LONG number = InterlockedIncrement(&s_notes);
        if (number > kMostNotes)
        {
            return;
        }
        WriteNote(text, number);
        char line[kMessageRoom + 64];
        _snprintf_s(line, _TRUNCATE, "engine error note: the game's own fatal error: %s\n", text);
        Platform::PrintFromFatalListener(line);
    }
};

Listener s_listener;

} // namespace

// Where the game's address space has gone (1 Dec 2026), for the once-a-minute
// line. "Free" alone hides the real danger: the game asks for big pictures in
// one piece (9 MB and 22 MB in the crash files), so it can die with a few
// hundred MB free in scattered small gaps. The biggest gap is the figure that
// says how close it is. One walk over the regions with VirtualQuery, a few
// thousand calls, once a minute only.
struct AddressSpace
{
    unsigned biggestFreeMb = 0;
    unsigned privateMb = 0;  // committed memory of the game's own (heaps, textures kept in memory)
    unsigned reservedMb = 0; // set aside but not used yet: counts against the 4 GB all the same
    unsigned imageMb = 0;    // the game's DLLs and exe
    unsigned mappedMb = 0;   // files and shared memory mapped in
};

// Walks through the whole memory of the game to count what is free, what is used
// and the biggest free piece.
static AddressSpace WalkAddressSpace()
{
    AddressSpace out;
    SYSTEM_INFO info;
    GetSystemInfo(&info);
    uintptr_t address = reinterpret_cast<uintptr_t>(info.lpMinimumApplicationAddress);
    const uintptr_t end = reinterpret_cast<uintptr_t>(info.lpMaximumApplicationAddress);
    unsigned long long biggest = 0, priv = 0, reserved = 0, image = 0, mapped = 0;
    MEMORY_BASIC_INFORMATION region;
    while (address < end && VirtualQuery(reinterpret_cast<const void *>(address), &region, sizeof(region)) == sizeof(region))
    {
        const unsigned long long size = region.RegionSize;
        if (region.State == MEM_FREE)
        {
            if (size > biggest)
            {
                biggest = size;
            }
        }
        else if (region.State == MEM_RESERVE)
        {
            reserved += size;
        }
        else if (region.Type == MEM_IMAGE)
        {
            image += size;
        }
        else if (region.Type == MEM_MAPPED)
        {
            mapped += size;
        }
        else
        {
            priv += size;
        }
        const uintptr_t next = reinterpret_cast<uintptr_t>(region.BaseAddress) + static_cast<uintptr_t>(size);
        if (next <= address)
        {
            break; // wrapped round the top
        }
        address = next;
    }
    out.biggestFreeMb = static_cast<unsigned>(biggest >> 20);
    out.privateMb = static_cast<unsigned>(priv >> 20);
    out.reservedMb = static_cast<unsigned>(reserved >> 20);
    out.imageMb = static_cast<unsigned>(image >> 20);
    out.mappedMb = static_cast<unsigned>(mapped >> 20);
    return out;
}

// The once-a-minute line: one walk over the address space, then the line.
// Only ever run by one thread at a time (the walk thread below, or the game
// thread if that thread could not be started), so the "smallest so far"
// figure needs no lock.
static void WalkAndPrint(unsigned totalMb, unsigned freeMb, unsigned leastFreeMb)
{
    const AddressSpace space = WalkAddressSpace();
    if (space.biggestFreeMb < s_leastBiggestFreeMb)
    {
        s_leastBiggestFreeMb = space.biggestFreeMb;
    }
    Platform::Print("memory: %u MB of the game's %u MB in use, %u MB free (least free so far %u MB); biggest free block %u MB "
                    "(smallest so far %u MB); in use: %u MB the game's own, %u MB set aside, %u MB program files, %u MB mapped files; "
                    "safety net %ld MB held, handed over %ld times\n",
        totalMb - freeMb, totalMb, freeMb, leastFreeMb, space.biggestFreeMb, s_leastBiggestFreeMb, space.privateMb,
        space.reservedMb, space.imageMb, space.mappedMb, static_cast<long>(s_netBlock ? s_netMb : 0),
        static_cast<long>(s_netHandedOver));
}

// 19 Dec 2026: the walk is a few thousand questions to Windows, so it is done
// on a thread of its own and no longer holds up a frame of the game once a
// minute. The game thread still asks Windows for the free figure itself
// (one quick call every 5 s), keeps "least free so far" and writes the "low
// on memory" note exactly as before; it only hands the three figures for the
// line to this thread and wakes it. The thread reads memory figures and
// writes one log line (Platform::Print has its own lock, the safety net
// thread already uses it); it changes nothing in the game. Like the safety
// net thread it simply ends with the game.
static DWORD WINAPI WalkThread(void *)
{
    for (;;)
    {
        if (WaitForSingleObject(s_walkEvent, INFINITE) != WAIT_OBJECT_0)
        {
            return 0;
        }
        const unsigned totalMb = static_cast<unsigned>(InterlockedCompareExchange(&s_walkTotalMb, 0, 0));
        const unsigned freeMb = static_cast<unsigned>(InterlockedCompareExchange(&s_walkFreeMb, 0, 0));
        const unsigned leastFreeMb = static_cast<unsigned>(InterlockedCompareExchange(&s_walkLeastFreeMb, 0, 0));
        WalkAndPrint(totalMb, freeMb, leastFreeMb);
    }
}

// False when there is no walk thread (it could not be started): the caller
// then walks on the game thread, as it always did before.
static bool AskWalkThread(unsigned totalMb, unsigned freeMb, unsigned leastFreeMb)
{
    if (!s_walkTried)
    {
        s_walkTried = true;
        s_walkEvent = CreateEventA(nullptr, FALSE, FALSE, nullptr); // resets itself; starts not set
        if (s_walkEvent)
        {
            HANDLE thread = CreateThread(nullptr, 64 * 1024, WalkThread, nullptr, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
            if (thread)
            {
                CloseHandle(thread);
                s_walkRunning = true;
            }
        }
    }
    if (!s_walkRunning)
    {
        return false;
    }
    // Asked once a minute and a walk takes a few ms, so the last one has
    // long finished: the three figures below always belong together.
    InterlockedExchange(&s_walkTotalMb, static_cast<LONG>(totalMb));
    InterlockedExchange(&s_walkFreeMb, static_cast<LONG>(freeMb));
    InterlockedExchange(&s_walkLeastFreeMb, static_cast<LONG>(leastFreeMb));
    SetEvent(s_walkEvent);
    return true;
}

// How much of the game's address space is left. See MEMORY at the top.
static void WatchMemory()
{
    const DWORD now = GetTickCount();
    if (s_memoryStarted && now - s_memoryCheckedAt < kMemoryCheckMs)
    {
        return;
    }
    s_memoryCheckedAt = now;
    MEMORYSTATUSEX status;
    memset(&status, 0, sizeof(status));
    status.dwLength = sizeof(status);
    if (!GlobalMemoryStatusEx(&status) || status.ullTotalVirtual == 0)
    {
        return;
    }
    const unsigned totalMb = static_cast<unsigned>(status.ullTotalVirtual >> 20);
    const unsigned freeMb = static_cast<unsigned>(status.ullAvailVirtual >> 20);
    if (freeMb < s_leastFreeMb)
    {
        s_leastFreeMb = freeMb;
    }
    if (!s_memoryStarted || now - s_memoryLoggedAt >= kMemoryLogMs)
    {
        s_memoryLoggedAt = now;
        if (!AskWalkThread(totalMb, freeMb, s_leastFreeMb))
        {
            WalkAndPrint(totalMb, freeMb, s_leastFreeMb);
        }
    }
    s_memoryStarted = true;
    if (freeMb < kLowFreeMb && (!s_lowNoted || now - s_lowNotedAt >= kLowNoteMs))
    {
        if (!s_lowNoted)
        {
            Platform::Print("memory: LOW, %u MB free of %u MB; the game may close itself if it needs more\n", freeMb,
                totalMb);
        }
        s_lowNoted = true;
        s_lowNotedAt = now;
        // Its own file write, replacing the last one: only the newest
        // figure matters, and only if the game then dies.
        FILE *file = fopen("cs_engine_error.txt", "w");
        if (file)
        {
            fprintf(file, "%lld\nlow on memory: %u MB free of the game's %u MB\n", static_cast<long long>(time(nullptr)),
                freeMb, totalMb);
            fclose(file);
        }
    }
}

// The device path of the folder the game's exe is in, with its last slash
// ("" if Windows will not say). K32GetMappedFileNameA and not
// GetModuleFileName: it asks the memory manager, so it never waits for the
// lock Windows holds while a program file is being loaded.
static void GameFolder(char *out, DWORD outSize)
{
    out[0] = '\0';
    const DWORD length = K32GetMappedFileNameA(GetCurrentProcess(), GetModuleHandleA(nullptr), out, outSize);
    if (length == 0 || length >= outSize)
    {
        out[0] = '\0';
        return;
    }
    const char *leaf = MemoryBreakdown::LeafName(out);
    out[leaf - out] = '\0';
}

// One walk over the address space for the breakdown line. Regions of one
// block (one VirtualAlloc, or one program file) follow each other, so a
// block is summed as the walk goes and nothing has to be kept or asked of
// the heap, which matters when this runs because memory is short.
static void WalkForBreakdown(MemoryBreakdown::Figures &figures)
{
    char gameFolder[MAX_PATH];
    GameFolder(gameFolder, sizeof(gameFolder));
    SYSTEM_INFO info;
    GetSystemInfo(&info);
    uintptr_t address = reinterpret_cast<uintptr_t>(info.lpMinimumApplicationAddress);
    const uintptr_t end = reinterpret_cast<uintptr_t>(info.lpMaximumApplicationAddress);
    void *block = nullptr;            // the block being summed
    unsigned long long blockBytes = 0;
    DWORD blockType = 0;
    unsigned long long biggest = 0;
    const auto finishBlock = [&]() {
        if (!block || blockBytes == 0)
        {
            return;
        }
        if (blockType == MEM_PRIVATE)
        {
            MemoryBreakdown::AddBlock(figures, blockBytes);
        }
        else if (blockType == MEM_IMAGE)
        {
            char path[MAX_PATH];
            const DWORD length = K32GetMappedFileNameA(GetCurrentProcess(), block, path, sizeof(path));
            if (length > 0 && length < sizeof(path) && !MemoryBreakdown::InFolder(path, gameFolder))
            {
                MemoryBreakdown::AddOutside(figures, path, blockBytes);
            }
        }
    };
    MEMORY_BASIC_INFORMATION region;
    while (address < end && VirtualQuery(reinterpret_cast<const void *>(address), &region, sizeof(region)) == sizeof(region))
    {
        const unsigned long long size = region.RegionSize;
        if (region.State == MEM_FREE)
        {
            finishBlock();
            block = nullptr;
            blockBytes = 0;
            if (size > biggest)
            {
                biggest = size;
            }
            if (size >= 16 * MemoryBreakdown::kMb)
            {
                ++figures.bigGaps;
            }
        }
        else
        {
            if (region.AllocationBase != block)
            {
                finishBlock();
                block = region.AllocationBase;
                blockBytes = 0;
                blockType = region.Type;
            }
            blockBytes += size;
            if (region.State == MEM_RESERVE)
            {
                figures.setAsideBytes += size;
            }
            else if (region.Type == MEM_IMAGE)
            {
                figures.imageBytes += size;
            }
            else if (region.Type == MEM_MAPPED)
            {
                figures.mappedBytes += size;
            }
            else
            {
                figures.ownBytes += size;
            }
        }
        const uintptr_t next = reinterpret_cast<uintptr_t>(region.BaseAddress) + static_cast<uintptr_t>(size);
        if (next <= address)
        {
            break; // wrapped round the top
        }
        address = next;
    }
    finishBlock();
    figures.biggestFreeMb = static_cast<unsigned>(biggest >> 20);
}

// Writes the breakdown line to gc_log.txt. The safety net thread only.
// freeMb is the figure the caller decided on, kept for deciding the next one.
static void WriteBreakdown(unsigned freeMb)
{
    MemoryBreakdown::Figures figures;
    MEMORYSTATUSEX status;
    memset(&status, 0, sizeof(status));
    status.dwLength = sizeof(status);
    if (GlobalMemoryStatusEx(&status) && status.ullTotalVirtual >= status.ullAvailVirtual)
    {
        figures.inUseMb = static_cast<unsigned>((status.ullTotalVirtual - status.ullAvailVirtual) >> 20);
        // Asked afresh: at a handover freeMb is from before the net was
        // handed back, and the line should add up.
        figures.freeMb = static_cast<unsigned>(status.ullAvailVirtual >> 20);
    }
    else
    {
        figures.freeMb = freeMb;
    }
    __try
    {
        WalkForBreakdown(figures);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        // whatever was summed so far still goes in the line
    }
    figures.modelMb = s_noteModelMb;
    figures.modelItems = s_noteModelItems;
    figures.soundMb = s_noteSoundMb;
    figures.soundLimitMb = s_noteSoundLimitMb;
    unsigned keptSkins = 0, keptSkinsMb = 0;
    if (CompositeFix::KeptSkinsNow(keptSkins, keptSkinsMb))
    {
        figures.keptSkins = static_cast<long>(keptSkins);
        figures.keptSkinsMb = static_cast<long>(keptSkinsMb);
    }
    char map[sizeof(s_noteMap)];
    memcpy(map, s_noteMap, sizeof(map));
    map[sizeof(map) - 1] = '\0';
    MemoryBreakdown::CopyPlain(figures.map, sizeof(figures.map), map);
    char line[900];
    MemoryBreakdown::Format(figures, line, sizeof(line));
    Platform::Print("%s\n", line);
    ++s_breakdownsThisSpell;
    ++s_breakdownsThisRun;
    s_breakdownLastFreeMb = freeMb;
}

// Free address space in all, in MB (the net, being set aside, is not in it).
static bool FreeMb(unsigned &freeMb)
{
    MEMORYSTATUSEX status;
    memset(&status, 0, sizeof(status));
    status.dwLength = sizeof(status);
    if (!GlobalMemoryStatusEx(&status) || status.ullTotalVirtual == 0)
    {
        return false;
    }
    freeMb = static_cast<unsigned>(status.ullAvailVirtual >> 20);
    return true;
}

static bool TakeNet(unsigned mb)
{
    void *block = VirtualAlloc(nullptr, static_cast<SIZE_T>(mb) << 20, MEM_RESERVE, PAGE_NOACCESS);
    if (!block)
    {
        return false;
    }
    s_netMb = static_cast<LONG>(mb);
    s_netBlock = block;
    return true;
}

// Holds a spare block of memory and lets it go when the game runs out, so it can
// carry on or at least write its report.
static DWORD WINAPI SafetyNetThread(void *parameter)
{
    const unsigned netMb = static_cast<unsigned>(reinterpret_cast<uintptr_t>(parameter));
    if (TakeNet(netMb))
    {
        Platform::Print("memory: safety net of %u MB set aside (handed to the game if its free memory gets short)\n", netMb);
    }
    else
    {
        Platform::Print("memory: safety net of %u MB could not be set aside; carrying on without it\n", netMb);
    }
    for (;;)
    {
        unsigned freeMb = 0;
        if (!FreeMb(freeMb))
        {
            Sleep(kNetCheckMs);
            continue;
        }
        Sleep(freeMb < kNetTightFreeMb ? kNetTightCheckMs : kNetCheckMs);
        if (!FreeMb(freeMb))
        {
            continue;
        }
        void *net = s_netBlock;
        if (net)
        {
            unsigned biggestMb = 0xFFFFFFFFu;
            if (freeMb >= kNetReleaseFreeMb)
            {
                biggestMb = WalkAddressSpace().biggestFreeMb;
            }
            if (freeMb >= kNetReleaseFreeMb && biggestMb >= kNetReleaseGapMb)
            {
                continue;
            }
            s_netBlock = nullptr;
            VirtualFree(net, 0, MEM_RELEASE);
            const LONG times = InterlockedIncrement(&s_netHandedOver);
            if (biggestMb == 0xFFFFFFFFu)
            {
                biggestMb = WalkAddressSpace().biggestFreeMb;
            }
            Platform::Print("memory: safety net used: %u MB handed to the game (it had %u MB free, biggest free gap %u MB "
                            "before; time %ld this run)\n",
                netMb, freeMb, biggestMb, static_cast<long>(times));
            // For the crash report, in case the game still runs out.
            FILE *file = fopen("cs_engine_error.txt", "w");
            if (file)
            {
                fprintf(file, "%lld\nlow on memory: safety net used (%u MB free, biggest free gap %u MB)\n",
                    static_cast<long long>(time(nullptr)), freeMb, biggestMb);
                fclose(file);
            }
            // Who holds the memory, for the crash report (THE BREAKDOWN).
            // After the note above, so that is written whatever happens here.
            if (MemoryBreakdown::WriteAnother(freeMb, s_breakdownLastFreeMb, s_breakdownsThisSpell, s_breakdownsThisRun))
            {
                WriteBreakdown(freeMb);
            }
            continue;
        }
        // The net is out (or could not be set aside) and memory is short:
        // the breakdown again each 48 MB lower, so the last one is close to
        // the crash.
        if (freeMb < kNetReleaseFreeMb
            && MemoryBreakdown::WriteAnother(freeMb, s_breakdownLastFreeMb, s_breakdownsThisSpell, s_breakdownsThisRun))
        {
            WriteBreakdown(freeMb);
        }
        // Take it back only when the game is clearly not short: plenty free,
        // and a gap big enough that taking the net leaves a big one behind.
        if (freeMb < netMb + kNetTakeBackFreeMb)
        {
            continue;
        }
        if (WalkAddressSpace().biggestFreeMb < netMb + kNetTakeBackGapMb)
        {
            continue;
        }
        if (TakeNet(netMb))
        {
            Platform::Print("memory: safety net of %u MB set aside again (%u MB free)\n", netMb, freeMb);
            s_breakdownsThisSpell = 0; // plenty free again: the next time it runs short is a new spell, counted afresh
        }
    }
}

// Starts the memory safety net, with the size from config.txt.
static void StartSafetyNet()
{
    if (s_netStarted)
    {
        return;
    }
    s_netStarted = true;
    const int mb = GetConfig().MemorySafetyNetMb();
    if (mb <= 0)
    {
        Platform::Print("memory: safety net off (memory_safety_net_mb 0)\n");
        return;
    }
    HANDLE thread = CreateThread(nullptr, 64 * 1024, SafetyNetThread, reinterpret_cast<void *>(static_cast<uintptr_t>(mb)),
        STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    if (thread)
    {
        CloseHandle(thread);
    }
}

void NoteMap(const char *map)
{
    // Only when it changes: this is called every five seconds.
    if (!map || strncmp(s_noteMap, map, sizeof(s_noteMap) - 1) == 0)
    {
        return;
    }
    strncpy_s(s_noteMap, map, _TRUNCATE);
}

void NoteCaches(long modelMb, long modelItems, long soundMb, long soundLimitMb)
{
    InterlockedExchange(&s_noteModelMb, modelMb);
    InterlockedExchange(&s_noteModelItems, modelItems);
    InterlockedExchange(&s_noteSoundMb, soundMb);
    InterlockedExchange(&s_noteSoundLimitMb, soundLimitMb);
}

// False when tier0.dll is not loaded yet (try again later); true once tried.
static bool RegisterListener(const char *when)
{
    HMODULE tier0 = GetModuleHandleA("tier0.dll");
    if (!tier0)
    {
        return false;
    }
    using RegisterFn = void(__cdecl *)(void *);
    RegisterFn registerListener = reinterpret_cast<RegisterFn>(
        reinterpret_cast<void *>(GetProcAddress(tier0, "LoggingSystem_RegisterLoggingListener")));
    if (!registerListener)
    {
        Platform::Print("engine error note: this tier0.dll has no way to listen to the game's log; off\n");
        return true;
    }
    registerListener(&s_listener);
    Platform::Print("engine error note: listening for the game's own fatal error message (%s)\n", when);
    return true;
}

void StartEarly()
{
    if (s_earlyDone)
    {
        return;
    }
    s_earlyDone = true;
    if (!GetConfig().EarlyErrorNote())
    {
        Platform::Print("engine error note: early start off (early_error_note 0), listening from the first frame only\n");
        return;
    }
    if (!RegisterListener("from start-up, before the engine"))
    {
        Platform::Print("engine error note: tier0.dll not loaded yet at start-up; listening from the first frame only\n");
    }
}

void Update()
{
    StartSafetyNet();
    WatchMemory();
    if (s_done)
    {
        return;
    }
    // Still registered here as well: the engine starts a new, empty logging
    // state of its own before the first frame (see FROM THE START).
    s_done = RegisterListener("from the first frame, in the engine's log");
}

} // namespace ClientErrorNote

#else

namespace ClientErrorNote
{
void StartEarly()
{
}
void Update()
{
}
void NoteMap(const char *)
{
}
void NoteCaches(long, long, long, long)
{
}
} // namespace ClientErrorNote

#endif
