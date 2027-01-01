// Everything that is different on Linux, for the match servers: the log file,
// loading libraries and finding files.

#include "stdafx.h"
#include "platform.h"
#include "config.h" // yuck
#include <time.h>
#include <dlfcn.h>
#include <unistd.h>
#include <stdio.h>
#include <stdarg.h>
#include <sys/mman.h>

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#include <CoreFoundation/CoreFoundation.h>
#else
#include <link.h>
#endif

namespace Platform
{

using ConColorMsg_t = void (*)(const uint8_t *, const char *, ...);
static ConColorMsg_t s_ConColorMsg;

void Initialize()
{
    // Rotate, do not delete -- see the note in platform_windows.cpp: deleting
    // the log at load destroys the record of the session that went wrong, and
    // a player who hits a bug restarts before reporting it.
    unlink("gc_log.1.txt");
    rename("gc_log.txt", "gc_log.1.txt");

#if defined(__APPLE__)
    void *tier0 = dlopen("libtier0.dylib", RTLD_LAZY);
#else
    // try client first
    void *tier0 = dlopen("libtier0_client.so", RTLD_LAZY);
    if (!tier0)
    {
        // try dedicated
        tier0 = dlopen("libtier0.so", RTLD_LAZY);
    }
#endif

    if (tier0)
    {
        s_ConColorMsg = (ConColorMsg_t)dlsym(tier0, "_Z11ConColorMsgRK5ColorPKcz");
        dlclose(tier0);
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

    va_list ap;
    char buffer[4096];

    va_start(ap, format);
    vsnprintf(buffer, sizeof(buffer), format, ap);
    va_end(ap);

    // The lock covers the console write too, so a line from the GC worker
    // cannot land in the middle of one from the networking thread.
    std::lock_guard lock{ s_printMutex };

    if (s_ConColorMsg)
    {
        uint8_t color[4] = { 0, 255, 128, 255 };
        s_ConColorMsg(color, "[GC] %s", buffer);
    }

    // optionally also log to file
    if (logOutput >= LogOutputFile)
    {
        WriteToLogFile(buffer);
    }
}

// 14 Nov 2026: a line meant for the player. A game server has no player at
// its console, so this is the same as Print here.
void Tell(const char *format, ...)
{
    va_list ap;
    char buffer[2048];

    va_start(ap, format);
    vsnprintf(buffer, sizeof(buffer), format, ap);
    va_end(ap);

    Print("%s", buffer);
}

// fatal error, show a message box if possible and exit the program.
void Error(const char *format, ...)
{
    va_list ap;
    char message[4096];

    va_start(ap, format);
    vsnprintf(message, sizeof(message), format, ap);
    va_end(ap);

    fprintf(stderr, "csgo_gc: %s\n", message);

#if defined(__APPLE__)
    CFStringRef messageString = CFStringCreateWithCString(kCFAllocatorDefault, message, kCFStringEncodingUTF8);

    CFOptionFlags responseFlags;

    CFUserNotificationDisplayAlert(0, // timeout
        kCFUserNotificationStopAlertLevel, // docs: "The notification is very serious."
        nullptr, // iconURL
        nullptr, // soundURL
        nullptr, // localizationURL
        CFSTR("csgo_gc"), // alertHeader
        messageString, // alertMessage
        nullptr, // defaultButtonTitle
        nullptr, // alternateButtonTitle
        nullptr, // otherButtonTitle
        &responseFlags); // not used but idk if it can be null

    CFRelease(messageString);
#else
    // display a message box if we can
    // i don't want to link to sdl2 directly nor do i want it as a build dependency
    void *libSDL2 = dlopen("libSDL2.so", RTLD_LAZY);
    if (libSDL2)
    {
        using SDL_ShowSimpleMessageBox_t = int (*)(unsigned, const char *, const char *, void *);
        SDL_ShowSimpleMessageBox_t fuction = reinterpret_cast<SDL_ShowSimpleMessageBox_t>(dlsym(libSDL2, "SDL_ShowSimpleMessageBox"));
        if (fuction)
        {
            fuction(0, "csgo_gc", message, nullptr);
        }

        dlclose(libSDL2);
    }
#endif

    exit(1);
}

struct ModuleInfo
{
    std::string fullPath;
    void *baseAddress;
    size_t size;
};

#if defined(__APPLE__)
static size_t ImageSize64(mach_header_64 *header)
{
    size_t size = sizeof(*header) + header->sizeofcmds;

    load_command *loadCommand = (load_command *)(header + 1);

    for (uint32_t i = 0; i < header->ncmds; i++)
    {
        if (loadCommand->cmd == LC_SEGMENT_64)
        {
            size += ((segment_command_64 *)loadCommand)->vmsize;
        }

        loadCommand = (load_command *)((uint8_t *)loadCommand + loadCommand->cmdsize);
    }

    return size;
}

// Finds a loaded library and where it sits in memory.
static bool GetModuleInfo(std::string_view moduleName, ModuleInfo &info)
{
    std::string search;
    search.assign("/"); // so that client won't return results for steamclient for example
    search.append(moduleName);

    uint32_t imageCount = _dyld_image_count();

    for (uint32_t i = 0; i < imageCount; i++)
    {
        const char *fullName = _dyld_get_image_name(i);
        if (fullName && strstr(fullName, search.c_str()))
        {
            // assume 64 bit, don't even check
            mach_header_64 *header = (mach_header_64 *)_dyld_get_image_header(i);
            if (!header)
            {
                assert(false);
                return false;
            }

            info.fullPath = fullName;
            info.baseAddress = header;
            info.size = ImageSize64(header);
            return true;
        }
    }

    return false;
}
#else
static bool GetModuleInfo(std::string_view moduleName, ModuleInfo &info)
{
    // abuse the fullPath field for searching
    info.fullPath.assign("/"); // so that client won't return results for steamclient for example
    info.fullPath.append(moduleName);

    auto callback = [](dl_phdr_info *info, size_t, void *data)
    {
        ModuleInfo *moduleInfo = static_cast<ModuleInfo *>(data);

        if (strstr(info->dlpi_name, moduleInfo->fullPath.c_str()))
        {
            moduleInfo->fullPath.assign(info->dlpi_name);
            moduleInfo->baseAddress = reinterpret_cast<void *>(info->dlpi_addr + info->dlpi_phdr[0].p_vaddr);
            moduleInfo->size = info->dlpi_phdr[0].p_memsz;
            return 1;
        }

        return 0;
    };

    return dl_iterate_phdr(callback, &info) ? true : false;
}
#endif

// get steamclient's path without incrementing its refcount buffer is only
// accessed by the platform code, on windows we stick utf16 to it and utf8 on
// other platforms.
bool SteamClientPath(void *buffer, size_t bufferSize)
{
    ModuleInfo moduleInfo;
#if defined(__APPLE__)
    if (!GetModuleInfo("steamclient.dylib", moduleInfo))
#else
    if (!GetModuleInfo("steamclient.so", moduleInfo))
#endif
    {
        return false;
    }

    if (moduleInfo.fullPath.size() >= bufferSize)
    {
        return false;
    }

    memcpy(buffer, moduleInfo.fullPath.data(), moduleInfo.fullPath.size() + 1);
    return true;
}

void *SteamClientFactory(const void *pathBuffer)
{
    void *steamclient = dlopen(reinterpret_cast<const char *>(pathBuffer), RTLD_NOW);
    if (!steamclient)
    {
        return nullptr;
    }

    return dlsym(steamclient, "CreateInterface");
}

void SetEnvVar(const char *name, const char *value)
{
    setenv(name, value, 1);
}

static void CopyToReadOnly(void *dest, const void *src, size_t size, int oldFlags)
{
    size_t pageSize = sysconf(_SC_PAGESIZE);
    void *alignedAddress = (void *)((size_t)dest & ~(pageSize - 1));

    size_t alignedSize = ((size_t)dest + size) - (size_t)alignedAddress;

    assert(alignedAddress <= dest);
    assert(alignedSize >= size);

    int result = mprotect(alignedAddress, alignedSize, oldFlags | PROT_WRITE);
    assert(result == 0);

    memcpy(dest, src, size);

    result = mprotect(alignedAddress, alignedSize, oldFlags);
    assert(result == 0);
}

// patch the graffiti public key in the specified module to get sprays working
// the module name is given in a platform-agnostic format (e.g. on linux pass
// server as moduleName, and it'll operate on server_client.so)
bool PatchGraffitiPublicKey(std::string_view moduleName, const void *original, const void *replacement, size_t size)
{
    std::string actualModuleName;

#if defined(__APPLE__)
    actualModuleName.assign(moduleName);
    actualModuleName.append(".dylib");

    ModuleInfo moduleInfo;
    if (!GetModuleInfo(actualModuleName, moduleInfo))
    {
        return false;
    }
#else
    // try client library first
    actualModuleName.assign(moduleName);
    actualModuleName.append("_client.so");

    ModuleInfo moduleInfo;
    if (!GetModuleInfo(actualModuleName, moduleInfo))
    {
        // try server library
        actualModuleName.assign(moduleName);
        actualModuleName.append(".so");

        if (!GetModuleInfo(actualModuleName, moduleInfo))
        {
            return false;
        }
    }
#endif

    void *address = memmem(moduleInfo.baseAddress, moduleInfo.size, original, size);
    if (!address)
    {
        return false;
    }

    CopyToReadOnly(address, replacement, size, PROT_READ);
    return true;
}

// FIXME: generalize and use for graffiti public key as well
#if defined(__APPLE__)
// Finds the code part of a library (Mac).
static bool GetModuleCodeSection(mach_header_64 *header, intptr_t slide, uint8_t **pstart, uint8_t **pend)
{
    uint8_t *cmd = (uint8_t *)(header + 1);

    for (uint32_t i = 0; i < header->ncmds; i++)
    {
        load_command *lc = (load_command *)cmd;
        if (lc->cmd == LC_SEGMENT_64)
        {
            segment_command_64 *seg = (segment_command_64 *)lc;
            if (!strcmp(seg->segname, "__TEXT"))
            {
                section_64 *sect = (section_64 *)(seg + 1);
                for (uint32_t j = 0; j < seg->nsects; j++)
                {
                    if (!strcmp(sect[j].sectname, "__text"))
                    {
                        *pstart = reinterpret_cast<uint8_t *>(sect[j].addr + slide);
                        *pend = *pstart + sect[j].size;
                        return true;
                    }
                }
            }
        }

        cmd += lc->cmdsize;
    }

    return false;
}

static bool GetCodeSection(const char *name, uint8_t **pstart, uint8_t **pend)
{
    uint32_t imageCount = _dyld_image_count();

    for (uint32_t i = 0; i < imageCount; i++)
    {
        const char *fullName = _dyld_get_image_name(i);
        if (fullName && strstr(fullName, name))
        {
            // assume 64 bit, don't even check
            mach_header_64 *header = (mach_header_64 *)_dyld_get_image_header(i);
            intptr_t slide = _dyld_get_image_vmaddr_slide(i);
            return GetModuleCodeSection(header, slide, pstart, pend);
        }
    }

    return false;
}
#else
// Finds the code part of a library (Linux).
static bool GetCodeSection(const char *name, uint8_t **pstart, uint8_t **pend)
{
    struct SectionInfo
    {
        const char *searchName;
        uint8_t *start, *end;
    };

    SectionInfo info{};
    info.searchName = name;

    auto callback = [](dl_phdr_info *info, size_t, void *data)
    {
        SectionInfo *sectionInfo = static_cast<SectionInfo *>(data);

        if (strstr(info->dlpi_name, sectionInfo->searchName))
        {
            for (int i = 0; i < info->dlpi_phnum; i++)
            {
                if (info->dlpi_phdr[i].p_type == PT_LOAD && (info->dlpi_phdr[i].p_flags & PF_X))
                {
                    sectionInfo->start = reinterpret_cast<uint8_t *>(info->dlpi_addr + info->dlpi_phdr[i].p_vaddr);
                    sectionInfo->end = sectionInfo->start + info->dlpi_phdr[i].p_memsz;
                    return 1;
                }
            }
        }

        return 0;
    };

    if (dl_iterate_phdr(callback, &info))
    {
        *pstart = info.start;
        *pend = info.end;
        return true;
    }

    return false;
}
#endif

static uint8_t *FindUint32FromCode(uint8_t *start, uint8_t *end, uint32_t value)
{
    void *result = memmem(start, end - start, &value, sizeof(value));
    return static_cast<uint8_t *>(result);
}

// the server browser filters out servers with appid < 200 or > 900 unless it's garry's mod,
// so replace gmod appid (4000) with the requested one
bool PatchServerBrowserAppId(uint32_t appId)
{
    uint8_t *codeStart, *codeEnd;

#if defined(__APPLE__)
    bool success = GetCodeSection("serverbrowser.dylib", &codeStart, &codeEnd);
#else
    bool success = GetCodeSection("serverbrowser_client.so", &codeStart, &codeEnd);
    if (!success)
    {
        success = GetCodeSection("serverbrowser.so", &codeStart, &codeEnd);
    }
#endif

    if (!success)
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
            CopyToReadOnly(ptr4000, &appId, sizeof(uint32_t), PROT_READ | PROT_EXEC);

            // might want to do this since we're patching so late
            __builtin___clear_cache((char *)ptr4000, (char *)ptr4000 + sizeof(uint32_t));

            return true;
        }

        searchStart = ptr4000 + 1;
    }

    return false;
}

} // namespace Platform
