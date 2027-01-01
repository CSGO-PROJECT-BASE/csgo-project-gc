#pragma once

// compile-checked printf formats on GCC/Clang (the 32-bit .so build), where a
// specifier/argument mismatch pops bytes that were never pushed
#if defined(__GNUC__)
#define PLATFORM_PRINTF(fmtIndex, argsIndex) __attribute__((format(printf, fmtIndex, argsIndex)))
#else
#define PLATFORM_PRINTF(fmtIndex, argsIndex)
#endif

namespace Platform
{

// called right after we load into the process
void Initialize();

// A line for gc_log.txt. On the Windows game it no longer goes to the game
// console as well (14 Nov 2026: the console was full of GC lines no player
// needs); "log_console" "1" in config.txt puts them back there. Game servers
// print to their console as before.
void Print(const char *format, ...) PLATFORM_PRINTF(1, 2);

// A line meant for the PLAYER (14 Nov 2026): shown in the game console as
// "[CS:GO Project] ...", and written to gc_log.txt like any other line.
// Keep these few and plain: something the player can act on or needs to know.
void Tell(const char *format, ...) PLATFORM_PRINTF(1, 2);

// 22 Dec 2026, Windows game only (client_error_note.cpp): one line for
// gc_log.txt from the game's fatal error listener, which can run on any
// thread at any moment, also before the engine has started. Never waits
// long for the log's lock (another thread may be inside Print and waiting
// on the game's log in turn): if the lock is not free within about 200 ms
// the line is left out and false comes back. The file only, not the console.
bool PrintFromFatalListener(const char *line);

// fatal error, show a message box if possible and exit the program
[[noreturn]] void Error(const char *format, ...) PLATFORM_PRINTF(1, 2);

// get steamclient's path without incrementing its refcount
// buffer is only accessed by the platform code, on
// windows we stick utf16 to it and utf8 on other platforms
bool SteamClientPath(void *buffer, size_t bufferSize);

// load steamclient from the provided path, increment its refcount
// and get a pointer to the factory function (exported symbol CreateInterface)
void *SteamClientFactory(const void *pathBuffer);

// set an envar to the specified value even if it's already set
void SetEnvVar(const char *name, const char *value);

// patch the graffiti public key in the specified module to get sprays working
// the module name is given in a platform-agnostic format
// (e.g. on linux pass server as moduleName, and it'll operate on server_client.so)
bool PatchGraffitiPublicKey(std::string_view moduleName, const void *original, const void *replacement, size_t size);

// returns true if serverbrowser was loaded and we patched it
bool PatchServerBrowserAppId(uint32_t appId);

} // namespace Platform
