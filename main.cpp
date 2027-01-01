// Where our dll starts (InstallGC). Checks the launcher started the game,
// warms up Windows crypto, starts the pieces that must be there before the
// engine.

#include "stdafx.h"
#include "platform.h"
#include "steam_hook.h"
#include "cs2_items.h"
#include "client_memory_map.h"
#include "client_queued_buffers.h"
#include "client_error_note.h" // 22 Dec 2026: the fatal error listener from start-up
#include "crypto_warmup.h" // Windows crypto made ready before another thread and Steam can deadlock

#if defined(_MSC_VER)
#define DLL_EXPORT extern "C" __declspec(dllexport)
#elif defined(__GNUC__)
#define DLL_EXPORT extern "C" __attribute__((visibility("default")))
#else
#error
#endif

#include "test_build_marks.h"

#ifndef CS_GC_BUILD_STAMP
#define CS_GC_BUILD_STAMP "unversioned"
#endif

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#endif

DLL_EXPORT void InstallGC(bool dedicated)
{
    // FIRST, before anything can load a file. This runs from the game's
    // WinMain, so the main thread holds no Windows lock here.
    // Never move this into a DllMain or a static constructor: under the
    // file-loading lock it would be the very hang it fixes. See crypto_warmup.h.
    CryptoWarmup::Run();

    Platform::Initialize();
#if defined(_WIN32)
    {
        const CryptoWarmup::Result &warm = CryptoWarmup::Last();
        Platform::Print("crypto warm-up: ran in %.1f ms, %u of %u steps failed, helper file %s\n",
            warm.milliseconds, warm.failedSteps, CryptoWarmup::kSteps,
            warm.helperLoaded ? "loaded" : "NOT loaded");
    }
#endif

    if (!dedicated)
    {
        // 22 Dec 2026: the game's own fatal error message is kept from here
        // on, not only from the first frame (client_error_note.cpp, FROM THE
        // START). launcher.dll is loaded, so tier0.dll is too; this is
        // WinMain, so no Windows lock is held.
        ClientErrorNote::StartEarly();
        ClientMemoryMap::StartEarly(); // test only, "memory_map" "1": hooks in before the engine starts
        ClientQueuedBuffers::StartEarly(); // 20 Dec 2026: smaller drawing buffers, set as materialsystem.dll loads
    }
    Cs2Items::Install(); // before the game loads client.dll (cs2_items.h)
    TestBuildMarks::Print(); // nothing in an ordinary build (29 Dec 2026)
    Platform::Print("csgo_gc build %s (%s)\n", CS_GC_BUILD_STAMP, dedicated ? "server" : "client");
    SteamHookInstall(dedicated);
}
