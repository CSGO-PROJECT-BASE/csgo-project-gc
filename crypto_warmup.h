#pragma once

// Windows crypto warmed up on the game's main thread before anything else
// (22 Dec 2026). Fixes a start that hung about 1 time in 25.
//
// The hang: the main thread was inside the first SteamAPI_Init, loading
// steamclient.dll, so it held Windows' file-loading lock; steamclient's start
// code asked bcrypt for random numbers and waited for bcrypt's provider-list
// lock. Another thread held that bcrypt lock during its first SHA-256 open
// and, still holding it, asked Windows to load bcryptprimitives.dll, which
// waits for the main thread's load to finish. Each waited for the other.
//
// bcrypt only loads a file under its lock the FIRST time a provider is used.
// Run() makes that first time happen here, on the main thread, while the main
// thread holds no Windows lock at all, so nothing can wait for ever. The handles are kept
// open for the life of the game so the provider can never be let go and
// loaded again later under the same lock.
//
// Run() is called once, at the very top of InstallGC (from the game's WinMain,
// never from a DllMain). Failures are counted and logged, never fatal.
// Does nothing outside Windows.
namespace CryptoWarmup
{
struct Result
{
    bool ran = false;            // Run() has been called and did its work
    unsigned failedSteps = 0;    // of kSteps; 0 is the normal case
    double milliseconds = 0.0;   // how long the whole warm-up took
    bool helperLoaded = false;   // bcryptprimitives.dll is in the game after it
};

constexpr unsigned kSteps = 4;

void Run();
const Result &Last();
} // namespace CryptoWarmup
