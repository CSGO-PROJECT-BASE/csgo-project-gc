#pragma once

// How a match ran on the player's PC (22 Dec 2026): the counting and its
// rules. Plain logic only, no game or Windows calls, so
// tools/fps_measure_tests can try every case. client_fps_measure.h has the
// why and the game side.
//
// HOW IT COUNTS. Every drawn picture the game side hands over one clock
// reading; the time since the picture before goes into a small list
// (Recorder::Picture: a subtraction and a store). Four times a second it
// takes a Look: is the player in a game, is the game in front, is it loading,
// is a recording playing, is a round live? Only a look that says "all fine"
// keeps the pictures since the look before.
//
// Kept pictures wait one more second before they count, so the last second
// before the player tabs out is left out too. After coming back a second is
// left out, and after a load ten seconds.
//
// Two sets are kept apart. LIVE is the time rounds were live (freeze time
// over, round not ended, not warm-up): the figures for a match. OTHER is all
// the rest of the time in the game: warm-up, freeze time, and modes with no
// rounds such as deathmatch and most practice. Which one to use is for the
// launcher, which knows what the player started.

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace FpsMeasure
{

// Picture times sorted into steps of about 3%, from a quarter of a
// thousandth of a second to two seconds. Longer ones are "frozen": counted,
// but not in the average, which one screen size change would otherwise ruin.
struct Counts
{
    static constexpr uint32_t kLowestBit = 8;   // 256 us
    static constexpr uint32_t kOctaves = 13;    // up to 2^21 us, just over 2 s
    static constexpr uint32_t kSteps = 32;      // in each doubling
    static constexpr uint32_t kBuckets = kOctaves * kSteps;
    static constexpr uint32_t kFrozenUs = 2000000;

    uint32_t bucket[kBuckets] = {};
    uint32_t pictures = 0;
    uint64_t totalUs = 0;
    uint32_t over33 = 0;  // longer than 33 ms (those over 100 as well)
    uint32_t over100 = 0;
    uint32_t frozen = 0;

    static uint32_t BucketOf(uint32_t us)
    {
        if (us < (1u << kLowestBit))
        {
            return 0;
        }
        uint32_t top = kLowestBit;
        while (top < 31 && (us >> (top + 1)) != 0)
        {
            top++;
        }
        const uint32_t index = (top - kLowestBit) * kSteps + ((us >> (top - 5)) & (kSteps - 1));
        return index < kBuckets ? index : kBuckets - 1;
    }

    static double LowEdge(uint32_t index)
    {
        const uint32_t octave = index / kSteps;
        return static_cast<double>((kSteps + index % kSteps)) * static_cast<double>(1u << (octave + kLowestBit - 5));
    }

    void Add(uint32_t us)
    {
        if (us > kFrozenUs)
        {
            frozen++;
            return;
        }
        bucket[BucketOf(us)]++;
        pictures++;
        totalUs += us;
        over33 += us > 33000 ? 1 : 0;
        over100 += us > 100000 ? 1 : 0;
    }

    // Pictures a second, times ten (so 152.3 is 1523), 0 when nothing was counted.
    uint32_t AverageTenths() const
    {
        return totalUs ? static_cast<uint32_t>(static_cast<double>(pictures) * 1e7 / static_cast<double>(totalUs) + 0.5) : 0;
    }

    // The FPS that `share` (0.99) of the pictures were at least as fast as,
    // times ten. 0.5 is the middle picture, 0.99 the "slowest 1%" figure.
    uint32_t FpsTenthsAt(double share) const
    {
        if (!pictures)
        {
            return 0;
        }
        const double wanted = share * static_cast<double>(pictures);
        double before = 0;
        for (uint32_t i = 0; i < kBuckets; i++)
        {
            const double here = bucket[i];
            if (here > 0 && before + here >= wanted)
            {
                const double low = LowEdge(i);
                const double us = low + (LowEdge(i + 1) - low) * ((wanted - before) / here);
                return static_cast<uint32_t>(1e7 / us + 0.5);
            }
            before += here;
        }
        return 0;
    }
};

// What the game side sees at a look.
struct State
{
    bool inGame = false;    // on a map, fully loaded
    bool recording = false; // a recording is playing
    bool inFront = false;   // the game is the window in front
    bool roundLive = false;
};

enum Set
{
    kLive = 0,
    kOther = 1,
    kSets = 2
};

class Recorder
{
public:
    static constexpr uint32_t kLookMs = 250;
    static constexpr uint32_t kSettleMs = 1000;      // each side of a tab-out
    static constexpr uint32_t kAfterLoadMs = 10000;  // after a map has loaded
    static constexpr uint32_t kBatches = 5;          // a second of looks, and the one being filled
    static constexpr uint32_t kBatchPictures = 512;  // over 2,000 FPS a batch is left out

    // ticksPerSecond: of the clock Picture is given.
    explicit Recorder(double ticksPerSecond = 1000000.0) : m_usPerTick(1000000.0 / ticksPerSecond) {}

    // Every drawn picture. The clock may start anywhere.
    void Picture(int64_t ticks)
    {
        const int64_t took = ticks - m_last;
        m_last = ticks;
        if (!m_collecting)
        {
            return;
        }
        Batch &batch = m_batches[m_now];
        if (batch.count < kBatchPictures)
        {
            batch.took[batch.count] = took < 0 ? 0 : took > 0xFFFFFFFFll ? 0xFFFFFFFFu : static_cast<uint32_t>(took);
        }
        batch.count++;
    }

    static bool LookDue(uint32_t nowMs, uint32_t lastLookMs) { return nowMs - lastLookMs >= kLookMs; }

    // Four times a second, straight after a Picture. nowMs may wrap round.
    void Look(uint32_t nowMs, const State &state)
    {
        if (!state.inGame || state.recording)
        {
            Drop();
            Hold(nowMs, kAfterLoadMs);
            return;
        }
        if (!state.inFront)
        {
            Drop();
            const uint32_t waited = nowMs - m_holdFrom;
            if (!m_holding || waited >= m_holdMs || m_holdMs - waited < kSettleMs)
            {
                Hold(nowMs, kSettleMs); // never shortens the wait after a load
            }
            return;
        }
        if (m_holding)
        {
            if (nowMs - m_holdFrom < m_holdMs)
            {
                return;
            }
            m_holding = false;
        }
        CountOld(nowMs);
        if (m_collecting)
        {
            // The pictures since the last look are live only if the round was
            // live at both ends of them.
            Batch &done = m_batches[m_now];
            done.set = state.roundLive && m_wasLive ? kLive : kOther;
            done.closedMs = nowMs;
            done.closed = true;
            m_now = (m_now + 1) % kBatches;
            if (m_batches[m_now].closed)
            {
                Count(m_batches[m_now]); // looks came quicker than they should; the oldest one goes in
            }
        }
        m_batches[m_now].Clear();
        m_collecting = true;
        m_wasLive = state.roundLive;
    }

    // A new map: everything counted so far is forgotten.
    void Reset()
    {
        Drop();
        m_counts[kLive] = Counts{};
        m_counts[kOther] = Counts{};
    }

    const Counts &Get(Set set) const { return m_counts[set]; }

private:
    struct Batch
    {
        uint32_t took[kBatchPictures];
        uint32_t count = 0;
        uint32_t closedMs = 0;
        Set set = kOther;
        bool closed = false;

        void Clear()
        {
            count = 0;
            closed = false;
        }
    };

    void Count(Batch &batch)
    {
        if (batch.count <= kBatchPictures)
        {
            for (uint32_t i = 0; i < batch.count; i++)
            {
                const double us = static_cast<double>(batch.took[i]) * m_usPerTick;
                m_counts[batch.set].Add(us >= 4e9 ? 4000000000u : static_cast<uint32_t>(us + 0.5));
            }
        }
        batch.Clear();
    }

    void CountOld(uint32_t nowMs)
    {
        for (uint32_t i = 1; i < kBatches; i++) // oldest first; the one being filled is never closed
        {
            Batch &batch = m_batches[(m_now + i) % kBatches];
            if (batch.closed && nowMs - batch.closedMs >= kSettleMs)
            {
                Count(batch);
            }
        }
    }

    void Drop()
    {
        for (Batch &batch : m_batches)
        {
            batch.Clear();
        }
        m_collecting = false;
        m_wasLive = false;
    }

    void Hold(uint32_t nowMs, uint32_t forMs)
    {
        m_holding = true;
        m_holdFrom = nowMs;
        m_holdMs = forMs;
    }

    double m_usPerTick;
    int64_t m_last = 0;
    bool m_collecting = false;
    bool m_wasLive = false;
    bool m_holding = false;
    uint32_t m_holdFrom = 0;
    uint32_t m_holdMs = 0;
    uint32_t m_now = 0;
    Batch m_batches[kBatches];
    Counts m_counts[kSets];
};

// When the result is handed to the helper thread to be written: on leaving
// the map, and in between only while no round is live, at most every three
// minutes. A mode with no rounds counts as "not live", so it is written too.
struct WriteGate
{
    static constexpr uint32_t kEveryMs = 180000;
    uint32_t lastMs = 0;

    void Started(uint32_t nowMs) { lastMs = nowMs; }
    bool Due(uint32_t nowMs, bool roundLive)
    {
        if (roundLive || nowMs - lastMs < kEveryMs)
        {
            return false;
        }
        lastMs = nowMs;
        return true;
    }
};

// The launcher's word (CS_FPS_SHARE in the game's environment) and
// config.txt's "fps_report". Nothing is measured unless the launcher says the
// player shares it, so a launcher that knows nothing of this measures nothing.
inline bool Wanted(int configValue, const char *share, const char *filming)
{
    return configValue != 0 && share && !strcmp(share, "1") && !(filming && !strcmp(filming, "1"));
}

// Text that is safe in the result line: letters, digits and . _ - / only,
// "?" for nothing.
inline void CleanWord(const char *from, char *to, size_t room)
{
    size_t length = 0;
    for (; from && *from && length + 1 < room; from++)
    {
        const char c = *from;
        const bool fine = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' ||
                          c == '_' || c == '-' || c == '/';
        to[length++] = fine ? c : '_';
    }
    if (!length && room > 1)
    {
        to[length++] = '?';
    }
    to[length] = '\0';
}

struct Result
{
    long long started = 0; // unix time the map was joined; the line's id
    bool done = false;     // the map was left
    bool changed = false;  // a setting or the size changed on the way
    const char *map = "?";
    int width = 0;
    int height = 0;
    unsigned leastFreeMb = 0; // 0 = not known
    const char *settings = ""; // "fps_max=300 mat_vsync=0 ..."
};

// One line, words with a space between, "name=value" each. FPS figures are
// tenths. Returns the length, 0 if it did not fit.
inline size_t WriteLine(char *out, size_t room, const Result &result, const Counts &live, const Counts &other)
{
    int length = snprintf(out, room, "v=1 id=%lld done=%d map=%s w=%d h=%d changed=%d free_mb=%u", result.started,
        result.done ? 1 : 0, result.map, result.width, result.height, result.changed ? 1 : 0, result.leastFreeMb);
    const Counts *sets[kSets] = { &live, &other };
    const char *names[kSets] = { "live", "other" };
    for (int i = 0; i < kSets && length > 0 && static_cast<size_t>(length) < room; i++)
    {
        const Counts &c = *sets[i];
        length += snprintf(out + length, room - length,
            " %s_s=%u %s_avg=%u %s_mid=%u %s_low1=%u %s_over33=%u %s_over100=%u %s_frozen=%u", names[i],
            static_cast<unsigned>(c.totalUs / 1000000), names[i], c.AverageTenths(), names[i], c.FpsTenthsAt(0.5),
            names[i], c.FpsTenthsAt(0.99), names[i], c.over33, names[i], c.over100, names[i], c.frozen);
    }
    if (length > 0 && static_cast<size_t>(length) < room)
    {
        length += snprintf(out + length, room - length, " %s", result.settings);
    }
    return length > 0 && static_cast<size_t>(length) < room ? static_cast<size_t>(length) : 0;
}

} // namespace FpsMeasure
