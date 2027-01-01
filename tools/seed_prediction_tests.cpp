// Seed-prediction regression test.
//
// The player report said the case RNG "can be cracked". This file is the proof
// that it could be, and the proof that it now cannot.
//
// THE OLD GENERATOR (random.h before 2026-08-30):
//
//     std::mt19937 m_engine{ std::random_device{}() };
//
// One Mersenne Twister per Inventory, seeded from ONE 32-bit random_device
// draw, driving every roll of the session in a fixed order. That is a 2^32
// seed space. An attacker who observes a couple of unboxed floats enumerates
// seeds until the sequence matches, and from that moment knows every future
// roll -- which case to open, which contract to run, when to stop.
//
// Recovering the Twister's 19937-bit state directly is NOT the attack here and
// this test does not attempt it: an unbox exposes far too few raw outputs for
// that. The seed is the realistic attack, and the seed is what this measures.
//
// THE NEW GENERATOR: ChaCha20 keyed and nonced with 320 bits from the OS
// CSPRNG. The same script is run against it and finds nothing, because there
// is no seed to find.
//
// Everything here is a harness. No live player, no live server, no network.
//
//   csgo_gc/tools/run_seed_prediction_tests.sh
//
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

static int failures = 0;

static void check(bool ok, const std::string &what)
{
    std::printf(ok ? "  ok    %s\n" : "  FAIL  %s\n", what.c_str());
    if (!ok) {
        ++failures;
    }
}

// --- the shipping ChaCha20 core, extracted verbatim from random.cpp ---------
#include "chacha_block.inc"

// The rest of Random::Engine is ten lines of counter bookkeeping; reproduced
// here because a class member cannot be textually extracted the way a free
// function can. The CRYPTOGRAPHIC part above is the shipping code.
struct NewEngine {
    using result_type = uint32_t;
    static constexpr result_type min() { return 0; }
    static constexpr result_type max() { return 0xffffffffu; }

    uint32_t state[16]{};
    uint32_t block[16]{};
    unsigned offset = 16;

    explicit NewEngine(const uint8_t keyAndNonce[40])
    {
        state[0] = 0x61707865u; state[1] = 0x3320646eu;
        state[2] = 0x79622d32u; state[3] = 0x6b206574u;
        for (int i = 0; i < 8; i++) {
            std::memcpy(&state[4 + i], keyAndNonce + i * 4, 4);
        }
        state[12] = 0; state[13] = 0;
        for (int i = 0; i < 2; i++) {
            std::memcpy(&state[14 + i], keyAndNonce + 32 + i * 4, 4);
        }
    }

    result_type operator()()
    {
        if (offset >= 16) {
            ChaChaBlock(state, block);
            offset = 0;
            if (++state[12] == 0) { ++state[13]; }
        }
        return block[offset++];
    }
};

// --- the observable: three unbox wear floats in a row ----------------------
//
// CreateItemFromLootListItem draws the pattern seed and then the wear, and the
// wear is the value the player can read off the item to the sixth decimal.
// Three consecutive unboxes of the same finish is a completely ordinary thing
// for an attacker to produce and observe.
template <typename Engine>
static std::vector<float> ObserveWears(Engine &engine, int count, float lo, float hi)
{
    std::vector<float> wears;
    wears.reserve(count);
    for (int i = 0; i < count; i++) {
        // Same call shape as the shipping roll: a pattern seed, then a wear.
        (void)std::uniform_int_distribution<uint32_t>{ 0, 1000 }(engine);
        wears.push_back(std::uniform_real_distribution<float>{ lo, hi }(engine));
    }
    return wears;
}

int main()
{
    // ---------------------------------------------------------------- vector
    std::printf("the ChaCha20 core is the real thing\n");
    {
        // RFC 8439 section 2.3.2.
        uint32_t state[16] = {
            0x61707865, 0x3320646e, 0x79622d32, 0x6b206574,
            0x03020100, 0x07060504, 0x0b0a0908, 0x0f0e0d0c,
            0x13121110, 0x17161514, 0x1b1a1918, 0x1f1e1d1c,
            0x00000001, 0x09000000, 0x4a000000, 0x00000000
        };
        static const uint32_t expected[16] = {
            0xe4e7f110, 0x15593bd1, 0x1fdd0f50, 0xc47120a3,
            0xc7f4d1c7, 0x0368c033, 0x9aaa2204, 0x4e6cd4c3,
            0x466482d2, 0x09aa9f07, 0x05d7c214, 0xa2028bd9,
            0xd19c12b5, 0xb94e16de, 0xe883d0cb, 0x4e3c50a2
        };
        uint32_t out[16];
        ChaChaBlock(state, out);
        bool match = true;
        for (int i = 0; i < 16; i++) {
            match = match && (out[i] == expected[i]);
        }
        check(match, "the extracted block function matches RFC 8439 2.3.2");
    }

    // The wear range of a real finish (AK-47 | Redline is 0.10 - 0.70; the
    // exact numbers do not matter, only that the attack works through them).
    const float lo = 0.10f, hi = 0.70f;

    // A bounded window, so the test finishes. The real search is 2^32; this
    // measures the rate over 2^SEARCH_BITS and extrapolates honestly.
    constexpr int SEARCH_BITS = 22;
    constexpr uint64_t SEARCH_SPACE = 1ull << SEARCH_BITS;

    // ------------------------------------------------------------ the attack
    std::printf("\nthe OLD generator: a 32-bit seed, brute-forced from two floats\n");
    {
        std::random_device trueRandom;
        const uint32_t secretSeed =
            static_cast<uint32_t>(trueRandom() % SEARCH_SPACE);

        std::mt19937 victim{ secretSeed };
        const std::vector<float> observed = ObserveWears(victim, 3, lo, hi);

        const auto started = std::chrono::steady_clock::now();
        std::vector<uint32_t> candidates;
        for (uint64_t seed = 0; seed < SEARCH_SPACE; seed++) {
            std::mt19937 guess{ static_cast<uint32_t>(seed) };
            const std::vector<float> replay = ObserveWears(guess, 2, lo, hi);
            if (replay[0] == observed[0] && replay[1] == observed[1]) {
                candidates.push_back(static_cast<uint32_t>(seed));
            }
        }
        const double seconds =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();

        std::printf("        searched 2^%d seeds in %.2fs (%.0f seeds/s)\n",
                    SEARCH_BITS, seconds, SEARCH_SPACE / (seconds > 0 ? seconds : 1e-9));

        check(!candidates.empty(), "two observed floats identify the seed");

        bool predicted = false;
        for (uint32_t candidate : candidates) {
            std::mt19937 replay{ candidate };
            const std::vector<float> full = ObserveWears(replay, 3, lo, hi);
            if (full[2] == observed[2]) {
                predicted = true;
                break;
            }
        }
        check(predicted, "and the THIRD unbox is then predicted exactly");

        // HONESTY NOTE, and a correction to the work order: the prose said
        // "minutes". On one core of an ordinary machine, with this naive
        // implementation (a fresh std::mt19937 construction per candidate,
        // which is the expensive part), it is HOURS. The search is embarrassingly
        // parallel and the constant factor is easy to cut by an order of
        // magnitude, so "an afternoon on a laptop, minutes on anything serious"
        // is the accurate claim. Either way it is a search a motivated player
        // finishes, which is all the argument needs.
        const double projected = seconds * (4294967296.0 / SEARCH_SPACE);
        std::printf("        projected full 2^32 search: %.0f s (%.1f h) on ONE core,\n"
                    "        ~%.1f h on 8 cores, and that is with a fresh engine per candidate\n",
                    projected, projected / 3600.0, projected / 3600.0 / 8.0);
        check(projected < 24.0 * 3600.0,
              "the full 32-bit space falls inside a day on a single core");
    }

    // ------------------------------------------------------- the same attack
    std::printf("\nthe NEW generator: the same script, nothing to find\n");
    {
        uint8_t keyAndNonce[40];
        std::random_device trueRandom;
        for (size_t i = 0; i < sizeof(keyAndNonce); i += 4) {
            const uint32_t word = trueRandom();
            std::memcpy(keyAndNonce + i, &word, 4);
        }

        NewEngine victim{ keyAndNonce };
        const std::vector<float> observed = ObserveWears(victim, 3, lo, hi);

        // The attacker's only move is to guess the KEY. Try the whole window
        // the old attack needed -- as a 32-bit seed expanded the obvious way --
        // and also try it as a raw 32-bit key, which is the most generous
        // reading of "maybe it is still small".
        size_t hits = 0;
        for (uint64_t guess = 0; guess < SEARCH_SPACE; guess++) {
            uint8_t attempt[40] = {};
            const uint32_t word = static_cast<uint32_t>(guess);
            std::memcpy(attempt, &word, 4);
            NewEngine candidate{ attempt };
            const std::vector<float> replay = ObserveWears(candidate, 2, lo, hi);
            if (replay[0] == observed[0] && replay[1] == observed[1]) {
                hits++;
            }
        }

        check(hits == 0, "2^22 key guesses find nothing (the old attack's whole window)");
        std::printf("        the real space is 2^256 key + 2^64 nonce; there is no seed to search\n");

        // A sanity check that the engine is actually producing usable, spread
        // out floats -- a "secure" generator that returned a constant would
        // pass the test above for the wrong reason.
        NewEngine spread{ keyAndNonce };
        const std::vector<float> sample = ObserveWears(spread, 4096, 0.0f, 1.0f);
        double sum = 0.0;
        float lowest = 2.0f, highest = -1.0f;
        for (float value : sample) {
            sum += value;
            lowest = std::fmin(lowest, value);
            highest = std::fmax(highest, value);
        }
        const double mean = sum / sample.size();
        check(std::fabs(mean - 0.5) < 0.03 && lowest < 0.01f && highest > 0.99f,
              "and it still produces a uniform [0,1) float (mean ~0.5, full range)");
    }

    std::printf("\n%s\n", failures == 0
        ? "PASS: the old seed attack works and the new generator defeats it"
        : "FAIL: see above");
    return failures != 0;
}
