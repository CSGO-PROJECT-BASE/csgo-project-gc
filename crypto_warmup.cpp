// Kept free of stdafx.h and Platform so the unit test (tools\crypto_warmup_tests.cpp)
// can build this exact file on its own.
#include "crypto_warmup.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>
#endif

namespace CryptoWarmup
{
namespace
{
Result s_result;

#if defined(_WIN32)
// Never closed on purpose: an open handle keeps bcrypt's provider entry, and
// with it the loaded helper file, in use for the life of the game.
BCRYPT_ALG_HANDLE s_sha256 = nullptr;
BCRYPT_ALG_HANDLE s_sha256Hmac = nullptr;
BCRYPT_ALG_HANDLE s_rng = nullptr;

bool Succeeded(NTSTATUS status)
{
    return status >= 0;
}
#endif
} // namespace

// Makes Windows' random number code start early, on its own thread. It could
// hang the game for seconds when Steam asked for it first.
void Run()
{
    if (s_result.ran)
    {
        return;
    }
#if defined(_WIN32)
    LARGE_INTEGER frequency{}, start{}, end{};
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&start);

    unsigned failed = 0;

    // 1. The same call steamclient.dll makes during its start code (seen in
    //    the hang: BCryptGenRandom, no handle, which opens the random number
    //    provider on first use) and the same call GC\random.cpp makes.
    unsigned char bytes[16];
    if (!Succeeded(BCryptGenRandom(nullptr, bytes, sizeof(bytes), BCRYPT_USE_SYSTEM_PREFERRED_RNG)))
    {
        ++failed;
    }
    SecureZeroMemory(bytes, sizeof(bytes));

    // 2 and 3. The two SHA-256 providers other threads may open (plain and HMAC).
    if (!Succeeded(BCryptOpenAlgorithmProvider(&s_sha256, BCRYPT_SHA256_ALGORITHM, nullptr, 0)))
    {
        s_sha256 = nullptr;
        ++failed;
    }
    if (!Succeeded(BCryptOpenAlgorithmProvider(&s_sha256Hmac, BCRYPT_SHA256_ALGORITHM, nullptr,
            BCRYPT_ALG_HANDLE_HMAC_FLAG)))
    {
        s_sha256Hmac = nullptr;
        ++failed;
    }

    // 4. The random number provider by name.
    if (!Succeeded(BCryptOpenAlgorithmProvider(&s_rng, BCRYPT_RNG_ALGORITHM, nullptr, 0)))
    {
        s_rng = nullptr;
        ++failed;
    }

    QueryPerformanceCounter(&end);
    s_result.failedSteps = failed;
    s_result.milliseconds = frequency.QuadPart > 0
        ? static_cast<double>(end.QuadPart - start.QuadPart) * 1000.0 / static_cast<double>(frequency.QuadPart)
        : 0.0;
    s_result.helperLoaded = GetModuleHandleW(L"bcryptprimitives.dll") != nullptr;
#endif
    s_result.ran = true;
}

const Result &Last()
{
    return s_result;
}
} // namespace CryptoWarmup
