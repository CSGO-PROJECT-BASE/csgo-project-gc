#pragma once

// ---------------------------------------------------------------------------
// The generator every roll in this tree draws from.
//
// WHAT IT USED TO BE (and why that mattered):
//
//     std::mt19937 m_engine{ std::random_device{}() };
//
// One Mersenne Twister per Inventory, seeded from a SINGLE 32-bit
// random_device draw. That is a 2^32 seed space: an observer who sees one or
// two unbox floats can enumerate every seed, replay the same fixed draw order
// (rarity, item, seed, wear, ...) and predict the third. Minutes of CPU, no
// special access. Recovering the MT state directly is not even necessary --
// the seed attack is the cheap one, and it is the one
// tools/seed_prediction_tests.cpp demonstrates against the old code and fails
// to reproduce against this one.
//
// WHAT IT IS NOW: ChaCha20 in counter mode, keyed and nonced from the
// operating system's CSPRNG (BCryptGenRandom on Windows, getrandom(2) with a
// /dev/urandom fallback elsewhere). 256 bits of key plus 64 bits of nonce, so
// there is no seed small enough to enumerate, and ChaCha's output stream is
// not invertible from its outputs the way a Twister's is.
//
// WHY NOT CryptoPP, which csgo_gc already links: this header is also compiled
// into the host's mint library (csgo_gc/mint_roll.cpp -> the launcher's
// CsgoProjectAdminLauncher), and that build has no CryptoPP. The OS
// CSPRNG is one of the two options the work order named, it is the same source
// AutoSeededRandomPool ultimately draws from, and using it keeps ONE code path
// in both binaries -- which matters, because an odds test can only pin one.
//
// THE INTERFACE IS DELIBERATELY UNCHANGED. Integer/Float still go through
// std::uniform_int_distribution / std::uniform_real_distribution over a
// UniformRandomBitGenerator, so the DISTRIBUTIONS are the same mathematics as
// before; only the bit source moved. That is what lets the odds tests say the
// relocation changed nothing.
//
// A better generator on the CLIENT defeats PREDICTION only. It does nothing
// about TAMPER (hook the roll) or FORGE (write the item). Those are closed by
// moving the roll to the host (mint_roll.cpp / the launcher's mint_* actions)
// and by the host refusing client-minted items -- not by this file.
// ---------------------------------------------------------------------------

class Random
{
public:
    Random();

    template<typename T>
    T Integer(T min, T max)
    {
        return std::uniform_int_distribution<T>{ min, max }(m_engine);
    }

    template<typename T>
    T Integer()
    {
        return std::uniform_int_distribution<T>{}(m_engine);
    }

    float Float(float min = 0.0f, float max = 1.0f)
    {
        return std::uniform_real_distribution<float>{ min, max }(m_engine);
    }

    // Fills a buffer with CSPRNG output straight from the OS. Used for the
    // things that are keys rather than draws (the mint bridge's per-launch
    // shared secret); never for item rolls, which go through the engine below
    // so their distributions stay the standard-library ones.
    static void SystemBytes(void *buffer, size_t size);

private:
    // ChaCha20 keystream exposed as a UniformRandomBitGenerator, so every
    // std::uniform_*_distribution keeps working exactly as it did over
    // std::mt19937.
    class Engine
    {
    public:
        using result_type = uint32_t;

        static constexpr result_type min() { return 0; }
        static constexpr result_type max() { return 0xffffffffu; }

        Engine();

        result_type operator()();

    private:
        void Refill();

        uint32_t m_state[16]{};   // constant | key | counter | nonce
        uint32_t m_block[16]{};   // current keystream block
        unsigned m_offset{ 16 };  // 16 = exhausted, refill on next draw
    };

    Engine m_engine;
};
