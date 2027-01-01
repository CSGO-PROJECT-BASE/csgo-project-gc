// Test only (22 Dec 2026): plays steamclient.dll's part in the hung start.
// Its start code runs under Windows' file-loading lock, tells the test's
// "guard" thread to begin its first SHA-256 open, gives that thread time to
// take bcrypt's lock and ask for bcryptprimitives.dll, then asks bcrypt for
// random numbers, exactly as steamclient's start code did in the snapshot.
// Built and used only by tools\run_crypto_warmup_tests.cmd.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#include <cstdio>

BOOL WINAPI DllMain(HINSTANCE, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        char name[64];
        std::snprintf(name, sizeof(name), "csgc_warmup_test_go_%lu", GetCurrentProcessId());
        HANDLE go = OpenEventA(EVENT_MODIFY_STATE, FALSE, name);
        if (go)
        {
            SetEvent(go);
            CloseHandle(go);
        }
        Sleep(60);
        unsigned char bytes[16];
        BCryptGenRandom(nullptr, bytes, sizeof(bytes), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
        BCRYPT_ALG_HANDLE rng = nullptr;
        if (BCryptOpenAlgorithmProvider(&rng, BCRYPT_RNG_ALGORITHM, nullptr, 0) >= 0)
        {
            BCryptCloseAlgorithmProvider(rng, 0);
        }
    }
    return TRUE;
}
