// Tests for crypto_warmup.cpp (22 Dec 2026). Built by tools\run_crypto_warmup_tests.cmd
// as a 32-bit program, like the game. Each case runs in a child process with a
// time limit, so a hang is counted, not waited on for ever.
//
//   nowarm  the hung start itself, made certain: a "guard" thread does its first
//           SHA-256 open while the main thread is loading a dll whose start code
//           asks bcrypt for random numbers. EXPECTED TO HANG: proves the test
//           really rebuilds the deadlock.
//   warm    the same, with CryptoWarmup::Run() first. Must never hang.
//   race    Run() at the same moment as the guard thread's first open (the guard
//           already inside bcrypt's lock when we warm up, or we inside it when the
//           guard starts), with a different small delay each time, then the dll
//           load. Must never hang.
//   result  Run() reports 0 failed steps, the helper file loaded, a sensible time,
//           and a second Run() changes nothing.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "../crypto_warmup.h"

static HANDLE s_go = nullptr;
static HANDLE s_ready = nullptr;
static volatile LONG s_guardDone = 0;
static volatile LONG s_spin = 0;

static DWORD WINAPI GuardThread(LPVOID)
{
    // Running for real (past Windows' thread start) before the dll load begins,
    // as the real guard thread was; a brand new thread would only queue behind the load.
    SetEvent(s_ready);
    WaitForSingleObject(s_go, INFINITE);
    for (volatile LONG i = 0; i < s_spin; i = i + 1)
    {
    }
    BCRYPT_ALG_HANDLE sha = nullptr;
    if (BCryptOpenAlgorithmProvider(&sha, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0)
    {
        BCryptCloseAlgorithmProvider(sha, 0);
    }
    InterlockedExchange(&s_guardDone, 1);
    return 0;
}

static int Child(const char *mode, long spin)
{
    if (GetModuleHandleW(L"bcryptprimitives.dll") != nullptr)
    {
        std::printf("helper file already loaded at start: case cannot be tested\n");
        return 3;
    }
    char name[64];
    std::snprintf(name, sizeof(name), "csgc_warmup_test_go_%lu", GetCurrentProcessId());
    s_go = CreateEventA(nullptr, TRUE, FALSE, name);
    s_spin = spin;
    s_ready = CreateEventA(nullptr, TRUE, FALSE, nullptr);
    HANDLE guard = CreateThread(nullptr, 0, GuardThread, nullptr, 0, nullptr);
    WaitForSingleObject(s_ready, INFINITE);

    if (std::strcmp(mode, "warm") == 0)
    {
        CryptoWarmup::Run();
    }
    else if (std::strcmp(mode, "race") == 0)
    {
        SetEvent(s_go); // the guard starts its first open now...
        CryptoWarmup::Run(); // ...while we warm up
    }

    // steamclient.dll's part: its start code runs under the file-loading lock.
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    wchar_t *slash = wcsrchr(path, L'\\');
    lstrcpyW(slash + 1, L"crypto_warmup_test_dll.dll");
    HMODULE dll = LoadLibraryW(path);
    if (!dll)
    {
        std::printf("test dll not found\n");
        return 4;
    }
    WaitForSingleObject(guard, INFINITE);
    return s_guardDone ? 0 : 5;
}

static int RunChild(const char *self, const char *mode, long spin, DWORD limitMs)
{
    char command[MAX_PATH + 64];
    std::snprintf(command, sizeof(command), "\"%s\" %s %ld", self, mode, spin);
    STARTUPINFOA si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessA(nullptr, command, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi))
    {
        return -2;
    }
    int code;
    if (WaitForSingleObject(pi.hProcess, limitMs) == WAIT_TIMEOUT)
    {
        TerminateProcess(pi.hProcess, 99);
        WaitForSingleObject(pi.hProcess, INFINITE);
        code = -1; // hung
    }
    else
    {
        DWORD exitCode = 0;
        GetExitCodeProcess(pi.hProcess, &exitCode);
        code = static_cast<int>(exitCode);
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code;
}

static int s_failures = 0;
static void Check(bool ok, const char *what)
{
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok)
    {
        ++s_failures;
    }
}

int main(int argc, char **argv)
{
    if (argc >= 2)
    {
        if (std::strcmp(argv[1], "result") == 0)
        {
            CryptoWarmup::Run();
            const CryptoWarmup::Result first = CryptoWarmup::Last();
            CryptoWarmup::Run();
            const CryptoWarmup::Result &second = CryptoWarmup::Last();
            std::printf("ran %d failed %u ms %.3f helper %d\n", first.ran, first.failedSteps,
                first.milliseconds, first.helperLoaded);
            const bool ok = first.ran && first.failedSteps == 0 && first.helperLoaded &&
                first.milliseconds >= 0.0 && first.milliseconds < 2000.0 &&
                second.milliseconds == first.milliseconds && second.failedSteps == first.failedSteps;
            return ok ? 0 : 6;
        }
        return Child(argv[1], argc >= 3 ? std::atol(argv[2]) : 0);
    }

    char self[MAX_PATH];
    GetModuleFileNameA(nullptr, self, MAX_PATH);
    const int nowarmRuns = 5, warmRuns = 200, raceRuns = 300;

    Check(RunChild(self, "result", 0, 10000) == 0, "Run(): 0 failed steps, helper file loaded, time sensible, second call changes nothing");

    int hung = 0, other = 0;
    for (int i = 0; i < nowarmRuns; ++i)
    {
        const int code = RunChild(self, "nowarm", 0, 3000);
        hung += code == -1;
        other += code != -1;
    }
    std::printf("      nowarm: %d of %d hung (%d finished or could not be tested)\n", hung, nowarmRuns, other);
    Check(hung == nowarmRuns, "without the warm-up the test rebuilds the hung start every time");

    hung = 0, other = 0;
    for (int i = 0; i < warmRuns; ++i)
    {
        const int code = RunChild(self, "warm", 0, 5000);
        hung += code == -1;
        other += code != 0 && code != -1;
    }
    std::printf("      warm: %d of %d hung, %d other errors\n", hung, warmRuns, other);
    Check(hung == 0 && other == 0, "with the warm-up first, the same start never hangs");

    hung = 0, other = 0;
    for (int i = 0; i < raceRuns; ++i)
    {
        const int code = RunChild(self, "race", (i % 30) * 2000L, 5000);
        hung += code == -1;
        other += code != 0 && code != -1;
    }
    std::printf("      race: %d of %d hung, %d other errors\n", hung, raceRuns, other);
    Check(hung == 0 && other == 0, "warm-up at the same moment as the guard's first open never hangs");

    std::printf("%s: %d failure(s)\n", s_failures ? "FAILED" : "ALL PASS", s_failures);
    return s_failures ? 1 : 0;
}
