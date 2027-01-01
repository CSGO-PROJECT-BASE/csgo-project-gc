// Everything that is different on Windows: gc_log.txt, the console, error
// boxes and finding Steam.

#include "stdafx.h"
#include "platform.h"
#include "config.h" // yuck
#include <time.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>

namespace Platform
{

using ConColorMsg_t = void (*)(const uint8_t *, const char *, ...);
static ConColorMsg_t s_ConColorMsg;

void Initialize()
{
    // Rotate, do not delete.
    //
    // This used to delete gc_log.txt at load, which means the log of a session
    // that went wrong is destroyed by the very next launch - and a player who
    // hits a bug restarts the game before saying anything. On 2026-08-26 a case
    // opening hung on an empty reveal panel; by the time it was reported the
    // only record of it had been erased by the restart, and the diagnosis had
    // to be reconstructed from the LAUNCHER's log instead. One generation back
    // is enough to make that never happen again.
    DeleteFileA("gc_log.1.txt");
    MoveFileA("gc_log.txt", "gc_log.1.txt");

    HMODULE tier0 = GetModuleHandleW(L"tier0.dll");
    if (tier0)
    {
        s_ConColorMsg = (ConColorMsg_t)GetProcAddress(tier0, "?ConColorMsg@@YAXABVColor@@PBDZZ");
    }
}

// S4 / Phase 0 finding: Print is called from FOUR threads (the game thread, the
// GC worker, the GNS worker and Steam callback dispatch) and had no lock at
// all, so lines interleaved mid-string -- and it re-opened gc_log.txt with an
// UNCHECKED fopen for every single line, which is both a syscall per line on a
// busy server and a null-deref crash the moment the file cannot be opened
// (read-only install, file held open by an editor, out of handles).
//
// It also never rotated: the file was deleted once at load and then grew for
// the entire life of the process. A server left up for a week filled a disk.
//
// One mutex, one persistent handle, one size cap with a single previous
// generation kept. gc_log.txt is the current log; gc_log.1.txt is the one
// before it. Nothing older survives, deliberately: the value on a game server
// is the recent tail, and unbounded history is what caused the problem.
namespace
{

std::mutex s_printMutex;
FILE *s_logFile;
long s_logBytes;

// Big enough to hold a busy evening at debug level, small enough that two of
// them are nothing on any disk that runs a game server.
constexpr long MaxLogBytes = 32 * 1024 * 1024;

// Appendix A: the file gets a wall-clock stamp per line.
//
// A player report is "my skins were missing at about ten past nine". Matching
// that against "sending socache to <id>" / "server <id> acked our socache"
// needs the log to say WHEN, and Print had no notion of time at all. The
// console keeps its bare format (the game stamps its own console); only the
// file is stamped, and only at the start of a line, so a call that emits a
// fragment cannot end up with a timestamp in the middle of it.
//
// localtime's static buffer is safe here: every caller holds s_printMutex.
void WriteLogTimestamp()
{
    time_t now = time(nullptr);
    struct tm *local = localtime(&now);
    if (!local)
    {
        return;
    }

    char stamp[32];
    size_t length = strftime(stamp, sizeof(stamp), "[%Y-%m-%d %H:%M:%S] ", local);
    if (length > 0)
    {
        fwrite(stamp, 1, length, s_logFile);
        s_logBytes += static_cast<long>(length);
    }
}

// caller must hold s_printMutex
void WriteToLogFile(const char *text)
{
    if (!s_logFile)
    {
        s_logFile = fopen("gc_log.txt", "a");
        if (!s_logFile)
        {
            // Nothing to do and nowhere to say it. Console output already
            // happened; the file simply does not exist this run.
            return;
        }

        fseek(s_logFile, 0, SEEK_END);
        long existing = ftell(s_logFile);
        s_logBytes = (existing > 0) ? existing : 0;
    }

    size_t length = strlen(text);
    if (length == 0)
    {
        return;
    }

    static bool s_atLineStart = true;
    if (s_atLineStart)
    {
        WriteLogTimestamp();
    }
    s_atLineStart = (text[length - 1] == '\n');

    fwrite(text, 1, length, s_logFile);

    // Flushed per line on purpose: the last lines before a crash are the only
    // ones anybody reads, and a buffered log loses exactly those.
    fflush(s_logFile);
    s_logBytes += static_cast<long>(length);

    if (s_logBytes >= MaxLogBytes)
    {
        fclose(s_logFile);
        s_logFile = nullptr;
        s_logBytes = 0;

        remove("gc_log.1.txt");
        rename("gc_log.txt", "gc_log.1.txt");
        // The next line reopens gc_log.txt from scratch.
    }
}

} // namespace

// A line for gc_log.txt. On the Windows game it no longer goes to the game
// console as well (14 Nov 2026: the console was full of GC lines no player
// needs); "log_console" "1" in config.txt puts them back there.
void Print(const char *format, ...)
{
    LogOutput logOutput = GetConfig().GetLogOutput();
    if (logOutput <= LogOutputNone)
    {
        // no logging
        return;
    }

    // Profiling build only: the time a line costs its caller, lock wait and
    // file flush included (gc_log.txt is flushed per line at log_output 2).
    GC_ZONE("gc.log.Print");

    va_list ap;
    char buffer[4096];

    va_start(ap, format);
    vsnprintf(buffer, sizeof(buffer), format, ap);
    va_end(ap);

    // The lock covers the console write too, so a line from the GC worker
    // cannot land in the middle of one from the networking thread.
    std::lock_guard lock{ s_printMutex };

    // 14 Nov 2026: the game console only when "log_console" "1" is set. The
    // console used to get every GC line (several hundred at every start and a
    // steady stream after), none of which a player needs. They all still go
    // to gc_log.txt below; lines meant for the player go through Tell.
    if (s_ConColorMsg && GetConfig().LogConsole())
    {
        uint8_t color[4] = { 0, 255, 128, 255 };
        s_ConColorMsg(color, "[GC] %s", buffer);
    }

    // "log_output" "1" used to mean "the console only". With the console
    // quiet that would write nowhere, so 1 and 2 both write the file now.
    if (logOutput >= LogOutputConsole)
    {
        WriteToLogFile(buffer);
    }
}

// 22 Dec 2026, Windows game only (client_error_note.cpp): one line for
// gc_log.txt from the game's fatal error listener, which can run on any thread
// at any moment, also before the engine has started.
bool PrintFromFatalListener(const char *line)
{
    if (!line || GetConfig().GetLogOutput() < LogOutputConsole)
    {
        return false;
    }
    // try_lock only: a plain lock could wait for ever (see platform.h)
    for (int attempt = 0; attempt < 40; ++attempt)
    {
        if (s_printMutex.try_lock())
        {
            std::lock_guard lock{ s_printMutex, std::adopt_lock };
            WriteToLogFile(line);
            return true;
        }
        Sleep(5);
    }
    return false;
}

// A line meant for the PLAYER (14 Nov 2026): shown in the game console as
// "[CS:GO Project] ...", and written to gc_log.txt like any other line.
void Tell(const char *format, ...)
{
    va_list ap;
    char buffer[2048];

    va_start(ap, format);
    vsnprintf(buffer, sizeof(buffer), format, ap);
    va_end(ap);

    std::lock_guard lock{ s_printMutex };

    if (s_ConColorMsg)
    {
        // CS:GO Project blue.
        uint8_t color[4] = { 80, 160, 255, 255 };
        s_ConColorMsg(color, "[CS:GO Project] %s", buffer);
    }

    if (GetConfig().GetLogOutput() >= LogOutputConsole)
    {
        WriteToLogFile(buffer);
    }
}

// fatal error, show a message box if possible and exit the program.
void Error(const char *format, ...)
{
    va_list ap;
    char buffer[4096];

    va_start(ap, format);
    vsnprintf(buffer, sizeof(buffer), format, ap);
    va_end(ap);

    // 21 Dec 2026: the message goes into gc_log.txt first (flushed per line),
    // so the launcher's crash report and the log say why the game closed.
    {
        std::lock_guard lock{ s_printMutex };
        WriteToLogFile("FATAL (csgo_gc): ");
        WriteToLogFile(buffer);
        const size_t length = strlen(buffer);
        if (length == 0 || buffer[length - 1] != '\n')
        {
            WriteToLogFile("\n");
        }
    }

    MessageBoxA(nullptr, buffer, "csgo_gc", MB_OK | MB_ICONERROR);

    // 21 Dec 2026: TerminateProcess, not ExitProcess. ExitProcess unloads the
    // game's dlls in Windows' own order, and the stock game crashes in that
    // tidy-up (the same family as the closing crashes of 21 Dec), turning a
    // clear error into a confusing crash report. Exit code 1 as before.
    TerminateProcess(GetCurrentProcess(), 1);
    for (;;)
    {
        Sleep(INFINITE); // TerminateProcess on this process does not return
    }
}

bool SteamClientPath(void *buffer, size_t bufferSize)
{
    HMODULE steamclient = GetModuleHandleW(L"steamclient.dll");
    // 7 Oct 2026 (round 2): the answer is a count of letters and was compared
    // with the buffer's size in bytes, so a path that had been cut short
    // still counted as read.
    const DWORD capacity = static_cast<DWORD>(bufferSize / sizeof(wchar_t));
    DWORD result = GetModuleFileNameW(steamclient, reinterpret_cast<wchar_t *>(buffer), capacity);
    return (result > 0 && result < capacity);
}

// load steamclient from the provided path, increment its refcount and get a
// pointer to the factory function (exported symbol CreateInterface)
void *SteamClientFactory(const void *pathBuffer)
{
    HMODULE steamclient = LoadLibraryExW(
        reinterpret_cast<const wchar_t *>(pathBuffer),
        nullptr,
        LOAD_WITH_ALTERED_SEARCH_PATH);

    if (!steamclient)
    {
        return nullptr;
    }

    return GetProcAddress(steamclient, "CreateInterface");
}

void SetEnvVar(const char *name, const char *value)
{
    SetEnvironmentVariableA(name, value);
}

// Looks for one piece of memory inside another.
static void *Q_memmem(const void *_haystack, size_t haystack_len, const void *_needle, size_t needle_len)
{
    uint8_t *haystack = (uint8_t *)_haystack;
    uint8_t *needle = (uint8_t *)_needle;

    uint8_t *ptr = haystack;
    uint8_t *end = haystack + haystack_len;

    while ((size_t)(end - ptr) >= needle_len)
    {
        ptr = (uint8_t *)memchr(ptr, *needle, end - ptr);
        if (!ptr)
        {
            return NULL;
        }

        // 7 Oct 2026: the first byte can turn up closer to the end than the
        // whole thing being looked for is long, and the compare below then
        // read past the end of the area. Nothing can match there, so stop.
        if ((size_t)(end - ptr) < needle_len)
        {
            return NULL;
        }

        if (!memcmp(ptr, needle, needle_len))
        {
            return ptr;
        }

        ptr++;
    }

    return NULL;
}

// patch the graffiti public key in the specified module to get sprays working
// the module name is given in a platform-agnostic format (e.g. on linux pass
// server as moduleName, and it'll operate on server_client.so)
bool PatchGraffitiPublicKey(std::string_view moduleName, const void *original, const void *replacement, size_t size)
{
    std::string actualModuleName;
    actualModuleName.assign(moduleName);
    actualModuleName.append(".dll");

    HMODULE module = GetModuleHandleA(actualModuleName.c_str());
    if (!module)
    {
        return false;
    }

    LPBYTE moduleBase = reinterpret_cast<LPBYTE>(module);
    PIMAGE_DOS_HEADER dosHeader = reinterpret_cast<PIMAGE_DOS_HEADER>(moduleBase);
    PIMAGE_NT_HEADERS ntHeaders = reinterpret_cast<PIMAGE_NT_HEADERS>(moduleBase + dosHeader->e_lfanew);
    DWORD moduleSize = ntHeaders->OptionalHeader.SizeOfImage;

    void *address = Q_memmem(moduleBase, moduleSize, original, size);
    if (!address)
    {
        return false;
    }

    DWORD oldProtect;
    if (VirtualProtect(address, size, PAGE_READWRITE, &oldProtect))
    {
        memcpy(address, replacement, size);
        VirtualProtect(address, size, oldProtect, &oldProtect);
        return true;
    }

    return false;
}

// FIXME: generalize and use for graffiti public key as well
static bool GetCodeSection(HMODULE module, uint8_t **pstart, uint8_t **pend)
{
    uint8_t *base = reinterpret_cast<uint8_t *>(module);

    PIMAGE_DOS_HEADER dosHeader = reinterpret_cast<PIMAGE_DOS_HEADER>(base);
    PIMAGE_NT_HEADERS ntHeaders = reinterpret_cast<PIMAGE_NT_HEADERS>(base + dosHeader->e_lfanew);

    PIMAGE_SECTION_HEADER sectionHeader = IMAGE_FIRST_SECTION(ntHeaders);

    for (WORD i = 0; i < ntHeaders->FileHeader.NumberOfSections; i++)
    {
        if (sectionHeader[i].Characteristics & IMAGE_SCN_CNT_CODE)
        {
            DWORD sectionStart = sectionHeader[i].VirtualAddress;
            DWORD sectionSize = sectionHeader[i].Misc.VirtualSize;
            *pstart = base + sectionStart;
            *pend = *pstart + sectionSize;
            return true;
        }
    }

    return false;
}

static uint8_t *FindUint32FromCode(uint8_t *start, uint8_t *end, uint32_t value)
{
    void *result = Q_memmem(start, end - start, &value, sizeof(value));
    return static_cast<uint8_t *>(result);
}

// the server browser filters out servers with appid < 200 or > 900 unless it's garry's mod,
// so replace gmod appid (4000) with the requested one
bool PatchServerBrowserAppId(uint32_t appId)
{
    HMODULE module = GetModuleHandleA("serverbrowser.dll");
    if (!module)
    {
        // shouldn't happen
        return false;
    }

    uint8_t *codeStart, *codeEnd;
    if (!GetCodeSection(module, &codeStart, &codeEnd))
    {
        // shouldn't happen
        return false;
    }

    // FIXME: what would be an actually suitable delta? 64 is an overkill
    constexpr size_t MaxDelta = 64;
    uint8_t *searchStart = codeStart;

    while (searchStart < codeEnd)
    {
        // look for gmod first
        uint8_t *ptr4000 = FindUint32FromCode(searchStart, codeEnd, 4000);
        if (!ptr4000)
        {
            break;
        }

        // look up min and max addresses for 200 and 900
        // this is effectively always an overkill, but we want to make sure
        uint8_t *rangeStart = (ptr4000 >= codeStart + MaxDelta) ? (ptr4000 - MaxDelta) : codeStart;
        uint8_t *rangeEnd = (ptr4000 + MaxDelta <= codeEnd) ? (ptr4000 + MaxDelta) : codeEnd;

        // might compile to 199 or 901, so check all 4 and patch if 2 are found (bruh)
        bool foundLow = FindUint32FromCode(rangeStart, rangeEnd, 200);
        if (!foundLow)
        {
            foundLow = FindUint32FromCode(rangeStart, rangeEnd, 199);
        }

        bool foundHigh = FindUint32FromCode(rangeStart, rangeEnd, 900);
        if (!foundHigh)
        {
            foundHigh = FindUint32FromCode(rangeStart, rangeEnd, 901);
        }

        if (foundLow && foundHigh)
        {
            DWORD oldProtect;

            // if we find both, this should be the address we need to patch --> replace gmod appid with the target one
            if (VirtualProtect(ptr4000, sizeof(uint32_t), PAGE_EXECUTE_READWRITE, &oldProtect))
            {
                *reinterpret_cast<uint32_t *>(ptr4000) = appId;
                VirtualProtect(ptr4000, sizeof(uint32_t), oldProtect, &oldProtect);

                // might want to do this since we're patching so late
                FlushInstructionCache(GetCurrentProcess(), ptr4000, sizeof(uint32_t));
            }
            else
            {
                return false;
            }

            return true;
        }

        searchStart = ptr4000 + 1;
    }

    return false;
}

} // namespace Platform
