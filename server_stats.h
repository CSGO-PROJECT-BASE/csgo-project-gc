#pragma once

#include <atomic>
#include <cstdint>

// ---------------------------------------------------------------------------
// S4 -- the numbers an operator running a dedicated server needs, in one place.
//
// Every symptom the E-series fixes were written for is invisible from the
// outside: a handshake that exhausted its retries is skipped SILENTLY, a
// truncated cache logs once and is never counted again, a validation reject
// looks identical to a client that simply has no skins, and the noisiest line
// in the log ("HandleNetMessage: <steamid>, <n> bytes", every message from
// every client) drowns all three. "My skins do not show up" was therefore
// undiagnosable from a server log, which is why Appendix A of the work order
// could not be triaged before this existed.
//
// These are plain counters written from three threads (the game thread, the GC
// worker and the GNS worker) and read from one, so they are atomic and
// relaxed: a count that is momentarily one behind is not a problem; a torn
// 64-bit read on a 32-bit build would be.
// ---------------------------------------------------------------------------
struct ServerStats
{
    // Gauges -- current state, overwritten by whoever owns the data.
    std::atomic<uint32_t> gcClients{ 0 };        // clients that pushed a cache
    std::atomic<uint32_t> sessionClients{ 0 };   // clients with a live auth session
    std::atomic<uint32_t> pendingHandshakes{ 0 };// connect retries still in flight
    std::atomic<uint32_t> queueDepth{ 0 };       // messages waiting for the game

    // Counters -- monotonic since load.
    std::atomic<uint64_t> handshakesExhausted{ 0 }; // gave up after ~2 minutes
    std::atomic<uint64_t> cachesTruncated{ 0 };     // hit the 256 equipped-item cap
    std::atomic<uint64_t> validationRejects{ 0 };   // messages that failed validation
    std::atomic<uint64_t> budgetDrops{ 0 };         // dropped by the S2 rate limits
    std::atomic<uint64_t> giftDrops{ 0 };           // dropped by the gift cooldown
    std::atomic<uint64_t> queueDrops{ 0 };          // dropped while not logged on / over cap
    std::atomic<uint64_t> ghostsSwept{ 0 };         // stale client entries reclaimed
    std::atomic<uint64_t> voucherFailures{ 0 };     // inventory voucher checks failed (voucher.h)
};

// C++17 inline variable: one instance across every translation unit, with no
// extra .cpp file to add to CMakeLists.txt (which lists sources explicitly).
inline ServerStats g_serverStats;
