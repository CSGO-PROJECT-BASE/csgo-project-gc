// The random numbers behind every roll, started from Windows' or Linux's own
// secure source.

#include "stdafx.h"
#include "random.h"

#include <cstring>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#ifndef STATUS_SUCCESS
#define STATUS_SUCCESS ((NTSTATUS)0x00000000L)
#endif
#else
#include <cerrno>
#include <cstdio>
#include <unistd.h>
#if defined(__linux__)
#include <sys/syscall.h>
#endif
#endif

// ---------------------------------------------------------------------------
// OS entropy.
//
// This is the ONE place a secret enters the process, and it has no fallback to
// a clock, a pid or a std::random_device: a generator that silently degrades
// to something guessable is the exact failure this file exists to remove, so a
// failure here is fatal and says so.
// ---------------------------------------------------------------------------
void Random::SystemBytes(void *buffer, size_t size)
{
    if (!size)
    {
        return;
    }

#if defined(_WIN32)
    const NTSTATUS status = BCryptGenRandom(nullptr,
        static_cast<PUCHAR>(buffer),
        static_cast<ULONG>(size),
        BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    if (status != STATUS_SUCCESS)
    {
        Platform::Error("Random: BCryptGenRandom failed (0x%08x). Refusing to roll anything "
                        "with a generator the operating system did not seed.",
            static_cast<unsigned>(status));
    }
#else
    uint8_t *out = static_cast<uint8_t *>(buffer);
    size_t remaining = size;

#if defined(__linux__) && defined(SYS_getrandom)
    while (remaining)
    {
        const long taken = syscall(SYS_getrandom, out, remaining, 0);
        if (taken > 0)
        {
            out += taken;
            remaining -= static_cast<size_t>(taken);
            continue;
        }
        if (taken < 0 && errno == EINTR)
        {
            continue;
        }
        break; // ENOSYS on an old kernel, or anything else: fall through
    }
#endif

    if (remaining)
    {
        FILE *urandom = fopen("/dev/urandom", "rb");
        if (!urandom)
        {
            Platform::Error("Random: /dev/urandom could not be opened. Refusing to roll anything "
                            "with a generator the operating system did not seed.");
        }
        const size_t taken = fread(out, 1, remaining, urandom);
        fclose(urandom);
        if (taken != remaining)
        {
            Platform::Error("Random: /dev/urandom returned %u of %u bytes.",
                static_cast<unsigned>(taken), static_cast<unsigned>(remaining));
        }
    }
#endif
}

namespace
{

inline uint32_t RotateLeft(uint32_t value, int bits)
{
    return (value << bits) | (value >> (32 - bits));
}

#define CHACHA_QUARTERROUND(a, b, c, d)          \
    a += b; d ^= a; d = RotateLeft(d, 16);       \
    c += d; b ^= c; b = RotateLeft(b, 12);       \
    a += b; d ^= a; d = RotateLeft(d, 8);        \
    c += d; b ^= c; b = RotateLeft(b, 7)

// One ChaCha20 block: 20 rounds (10 double rounds) over the 16-word state,
// then the feed-forward add. RFC 8439 section 2.3; verified against the
// section 2.3.2 test vector by tools/seed_prediction_tests.cpp.
void ChaChaBlock(const uint32_t state[16], uint32_t out[16])
{
    uint32_t x[16];
    for (int i = 0; i < 16; i++)
    {
        x[i] = state[i];
    }

    for (int round = 0; round < 10; round++)
    {
        // columns
        CHACHA_QUARTERROUND(x[0], x[4], x[8], x[12]);
        CHACHA_QUARTERROUND(x[1], x[5], x[9], x[13]);
        CHACHA_QUARTERROUND(x[2], x[6], x[10], x[14]);
        CHACHA_QUARTERROUND(x[3], x[7], x[11], x[15]);
        // diagonals
        CHACHA_QUARTERROUND(x[0], x[5], x[10], x[15]);
        CHACHA_QUARTERROUND(x[1], x[6], x[11], x[12]);
        CHACHA_QUARTERROUND(x[2], x[7], x[8], x[13]);
        CHACHA_QUARTERROUND(x[3], x[4], x[9], x[14]);
    }

    for (int i = 0; i < 16; i++)
    {
        out[i] = x[i] + state[i];
    }
}

#undef CHACHA_QUARTERROUND

} // namespace

Random::Engine::Engine()
{
    // "expand 32-byte k"
    m_state[0] = 0x61707865u;
    m_state[1] = 0x3320646eu;
    m_state[2] = 0x79622d32u;
    m_state[3] = 0x6b206574u;

    // 256-bit key (words 4..11) and 64-bit nonce (words 14..15) from the OS.
    // Words 12..13 are the 64-bit block counter and start at zero.
    uint8_t keyAndNonce[40];
    Random::SystemBytes(keyAndNonce, sizeof(keyAndNonce));

    for (int i = 0; i < 8; i++)
    {
        uint32_t word = 0;
        std::memcpy(&word, keyAndNonce + (i * 4), sizeof(word));
        m_state[4 + i] = word;
    }

    m_state[12] = 0;
    m_state[13] = 0;

    for (int i = 0; i < 2; i++)
    {
        uint32_t word = 0;
        std::memcpy(&word, keyAndNonce + 32 + (i * 4), sizeof(word));
        m_state[14 + i] = word;
    }

    std::memset(keyAndNonce, 0, sizeof(keyAndNonce));
}

void Random::Engine::Refill()
{
    ChaChaBlock(m_state, m_block);
    m_offset = 0;

    // 64-bit little-endian counter increment
    if (++m_state[12] == 0)
    {
        ++m_state[13];
    }
}

Random::Engine::result_type Random::Engine::operator()()
{
    if (m_offset >= 16)
    {
        Refill();
    }

    return m_block[m_offset++];
}

Random::Random() = default;
