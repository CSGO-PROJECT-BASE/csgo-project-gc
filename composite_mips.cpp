#include "composite_mips.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <thread>
#include <utility>
#include <vector>

// HOW IT WORKS
//
// Each level is made by one separable pass of a Kaiser-windowed sinc over
// its source: first along x into a float RGBA row buffer (sRGB decoded to
// linear on the way in, through a 256-entry table), then along y into the
// output bytes (linear encoded back to sRGB through a 4096-entry table with
// interpolation). The weights depend only on the shrink factor, so they are
// worked out once per level and reused for every texel.
//
// Levels 1..kFromSourceMips are made from mip 0 with a factor of 2, 4, 8 ...
// (a wider kernel each time); every level after that is made from the one
// before it with a factor of 2. Measured with tools/composite_mips_test.cpp
// on a 2048 chain (one core, no SIMD, a cloud vCPU): making only mip 1 from
// the source and the rest step by step costs 120 ms and lands within 44 dB
// PSNR of making every level from the source (850 ms) -- about 1.6 of 255
// RMS, below what the game can show -- while the game's box chain sits at
// 22 dB from either. So kFromSourceMips = 1.
//
// Kaiser alpha 4 and three lobes each side are vtex's "nice" filter.
//
// SPREAD OVER CORES (5 Dec 2026). The game makes every composite on one
// thread and its main thread can wait for it: the freeze dump of 5 Dec 2026
// caught that thread in this filter while the game had stopped drawing. Each
// level is now cut into bands of output rows, and a small pool of worker
// threads (low priority in the game) shares the bands with the calling
// thread. Every output row is still the same sums in the same order, and
// each sharpening band copies the untouched rows at its edges before any band
// writes, so the bytes are exactly what one thread made (the test checks it).
// A piece of work runs through the task guard the game sets (a structured
// exception guard), so a texture freed under a worker cannot take the game
// down: Generate returns false and the game's own filter is used instead.

namespace CompositeMips
{

namespace
{

#ifndef COMPOSITE_MIPS_FROM_SOURCE_MIPS
#define COMPOSITE_MIPS_FROM_SOURCE_MIPS 1 // the test build overrides this to measure the trade-off
#endif
constexpr int kFromSourceMips = COMPOSITE_MIPS_FROM_SOURCE_MIPS; // mip 1 from mip 0; later ones from the previous mip
constexpr float kKaiserAlpha = 4.0f;
constexpr int kLobes = 3;        // half-width of the sinc, in destination texels
constexpr int kToSrgbEntries = 4096;

// --- colour tables ---------------------------------------------------------

struct Tables
{
    float srgbToLinear[256];
    float linearToSrgb[kToSrgbEntries + 2]; // index = linear * kToSrgbEntries, interpolated

    Tables()
    {
        for (int i = 0; i < 256; i++)
        {
            const float c = i / 255.0f;
            srgbToLinear[i] = c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
        }
        for (int i = 0; i <= kToSrgbEntries + 1; i++)
        {
            const float l = std::min(1.0f, i / float(kToSrgbEntries));
            linearToSrgb[i] = 255.0f * (l <= 0.0031308f ? l * 12.92f : 1.055f * std::pow(l, 1.0f / 2.4f) - 0.055f);
        }
    }
};

const Tables &GetTables()
{
    static const Tables tables; // built once; thread-safe since C++11
    return tables;
}

inline uint8_t ToByte(float v)
{
    const int i = int(v + 0.5f);
    return uint8_t(i < 0 ? 0 : (i > 255 ? 255 : i));
}

inline uint8_t LinearToSrgbByte(const Tables &t, float linear)
{
    if (!(linear > 0.0f))
    {
        return 0;
    }
    if (linear >= 1.0f)
    {
        return 255;
    }
    const float f = linear * kToSrgbEntries;
    const int i = int(f);
    const float frac = f - i;
    return ToByte(t.linearToSrgb[i] + (t.linearToSrgb[i + 1] - t.linearToSrgb[i]) * frac);
}

// --- the kernel ------------------------------------------------------------

float BesselI0(float x)
{
    // power series, converges fast for the arguments used here (0..4)
    float sum = 1.0f, term = 1.0f;
    const float q = x * x * 0.25f;
    for (int k = 1; k < 32; k++)
    {
        term *= q / float(k * k);
        sum += term;
        if (term < sum * 1e-7f)
        {
            break;
        }
    }
    return sum;
}

inline float Sinc(float x)
{
    if (std::fabs(x) < 1e-5f)
    {
        return 1.0f;
    }
    const float px = 3.14159265f * x;
    return std::sin(px) / px;
}

// The taps for shrinking one axis by an integer `factor`: destination texel j
// is centred on source coordinate j*factor + (factor-1)/2, and tap k (an
// integer offset from j*factor) has weight sinc((k - centre)/factor) under a
// Kaiser window of half-width kLobes*factor. Weights sum to one.
struct Kernel
{
    int first = 0; // first tap's offset from j*factor (may be negative)
    int count = 0;
    std::unique_ptr<float[]> weights;

    bool Build(int factor)
    {
        if (factor < 1)
        {
            return false;
        }
        if (factor == 1)
        {
            first = 0;
            count = 1;
            weights.reset(new (std::nothrow) float[1]);
            if (!weights)
            {
                return false;
            }
            weights[0] = 1.0f;
            return true;
        }
        const float centre = (factor - 1) * 0.5f;
        const float radius = float(kLobes * factor);
        first = int(std::ceil(centre - radius + 1e-4f));
        const int last = int(std::floor(centre + radius - 1e-4f));
        count = last - first + 1;
        weights.reset(new (std::nothrow) float[count]);
        if (!weights)
        {
            return false;
        }
        const float i0 = BesselI0(kKaiserAlpha);
        float sum = 0.0f;
        for (int i = 0; i < count; i++)
        {
            const float d = (first + i) - centre; // source texels from the centre
            const float t = d / radius;            // -1..1 across the window
            const float window = BesselI0(kKaiserAlpha * std::sqrt(std::max(0.0f, 1.0f - t * t))) / i0;
            weights[i] = Sinc(d / factor) * window;
            sum += weights[i];
        }
        for (int i = 0; i < count; i++)
        {
            weights[i] /= sum;
        }
        return true;
    }
};

inline int Clamp(int v, int lo, int hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

// --- the worker pool (5 Dec 2026) --------------------------------------------

std::atomic<int> s_wantedWorkers{ -1 }; // -1 = automatic
void (*s_onWorkerStart)() = nullptr;
TaskGuard s_taskGuard = nullptr;

bool RunTask(TaskFn fn, void *context, int index)
{
    if (s_taskGuard)
    {
        return s_taskGuard(fn, context, index);
    }
    fn(context, index);
    return true;
}

int AutomaticWorkers()
{
    // half the processor's threads, less one for the game, at most 3 extra
    const int threads = int(std::thread::hardware_concurrency());
    return Clamp(threads / 2 - 1, 0, 3);
}

// One job at a time (the game has one composite thread); a second caller
// while a job runs simply does its work alone. Never destroyed: the threads
// are detached and live as long as the process.
class Pool
{
public:
    // Runs fn(context, 0..count-1), the calling thread taking pieces too.
    // False if any piece faulted (the guard said so).
    bool Run(int count, TaskFn fn, void *context)
    {
        if (count <= 0)
        {
            return true;
        }
        std::unique_lock<std::mutex> busy(m_runMutex, std::try_to_lock);
        const int workers = busy.owns_lock() && count > 1 ? EnsureWorkers() : 0;
        if (workers == 0)
        {
            bool ok = true;
            for (int i = 0; i < count; i++)
            {
                ok = RunTask(fn, context, i) && ok;
            }
            return ok;
        }
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_fn = fn;
            m_context = context;
            m_count = count;
            m_next.store(0);
            m_failed.store(false);
            m_pending = workers;
            m_generation++;
        }
        m_wake.notify_all();
        Work();
        std::unique_lock<std::mutex> lock(m_mutex);
        m_done.wait(lock, [this] { return m_pending == 0; });
        return !m_failed.load();
    }

private:
    void Work()
    {
        for (;;)
        {
            const int i = m_next.fetch_add(1);
            if (i >= m_count)
            {
                return;
            }
            if (!RunTask(m_fn, m_context, i))
            {
                m_failed.store(true);
            }
        }
    }

    // Starts workers up to the wanted number (never stops any). Returns how
    // many there are; called with m_runMutex held.
    int EnsureWorkers()
    {
        int wanted = s_wantedWorkers.load();
        if (wanted < 0)
        {
            wanted = AutomaticWorkers();
        }
        wanted = Clamp(wanted, 0, 7);
        if (wanted == 0)
        {
            return 0;
        }
        while (m_started < wanted)
        {
            // The worker is told which job is the last one it has seen NOW,
            // before it runs: a worker that read m_generation itself after the
            // first job was posted thought it had seen that job and never ran
            // it, and the caller waited for it for ever.
            unsigned long long seen;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                seen = m_generation;
            }
            try
            {
                std::thread(&Pool::Loop, this, seen).detach();
            }
            catch (...)
            {
                break;
            }
            m_started++;
        }
        // a job waits for every started worker, so a smaller setting later
        // still counts them all
        return m_started;
    }

    void Loop(unsigned long long seen)
    {
        if (s_onWorkerStart)
        {
            s_onWorkerStart();
        }
        for (;;)
        {
            {
                std::unique_lock<std::mutex> lock(m_mutex);
                m_wake.wait(lock, [&] { return m_generation != seen; });
                seen = m_generation;
            }
            Work();
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                if (--m_pending == 0)
                {
                    m_done.notify_one();
                }
            }
        }
    }

    std::mutex m_runMutex;
    std::mutex m_mutex;
    std::condition_variable m_wake, m_done;
    int m_started = 0;
    unsigned long long m_generation = 0;
    int m_pending = 0;
    TaskFn m_fn = nullptr;
    void *m_context = nullptr;
    int m_count = 0;
    std::atomic<int> m_next{ 0 };
    std::atomic<bool> m_failed{ false };
};

Pool &GetPool()
{
    static Pool *pool = new Pool; // never destroyed (see above)
    return *pool;
}

// How many bands a level of `rows` output rows is cut into.
int BandsFor(int rows)
{
    constexpr int kMinRowsPerBand = 32;
    int workers = s_wantedWorkers.load();
    if (workers < 0)
    {
        workers = AutomaticWorkers();
    }
    return Clamp(std::min(workers + 1, rows / kMinRowsPerBand), 1, 8);
}

// The parts of one level every band shares.
struct Level
{
    const uint8_t *src = nullptr;
    int sw = 0, sh = 0;
    uint8_t *dst = nullptr;
    int dw = 0, dh = 0;
    int fx = 1, fy = 1;
    bool srgb = false;
    Kernel kx, ky;
    float decode[256];
    int bands = 1;
    std::atomic<bool> ok{ true };
};

// Output rows [y0, y1) of one level.
void DownsampleRows(const Level &lv, int y0, int y1, std::atomic<bool> &ok)
{
    const Tables &t = GetTables();
    const uint8_t *src = lv.src;
    const int sw = lv.sw, sh = lv.sh, dw = lv.dw, fx = lv.fx, fy = lv.fy;
    const bool srgb = lv.srgb;
    // Local copies: read through the shared Level, the compiler had to load
    // them again after every store to the float row buffers (they might have
    // been the same memory), which made one thread 20% slower than before.
    float decode[256];
    std::memcpy(decode, lv.decode, sizeof(decode));
    const float *const kxWeights = lv.kx.weights.get();
    const float *const kyWeights = lv.ky.weights.get();
    const int kxFirst = lv.kx.first, kxCount = lv.kx.count, kyFirst = lv.ky.first, kyCount = lv.ky.count;

    // Pass 1 and 2 together (1 Dec 2026). Each source row is shrunk along x
    // into linear floats, and each output row is the weighted sum of the
    // ky.count rows under its kernel. Only those rows are kept, in a ring of
    // ky.count rows, instead of every source row at once: for the 2048 to
    // 1024 level that is 12 rows (192 KB) instead of 2048 rows (32 MB in one
    // piece). The game is a 32-bit program near the end of its 4 GB, and a
    // 32 MB block asked for there is what failed on 30 Nov 2026 ("our mip
    // chain failed"). The sums are the same sums in the same order, so the
    // bytes that come out are exactly what the whole-image buffer gave.
    //
    // A row's slot is its unclamped index modulo ky.count: the rows under one
    // output row are ky.count consecutive indices, so they never share a
    // slot, and the next output row reuses every row it shares with this one.
    // Each band (5 Dec 2026) has a ring of its own and starts it empty.
    const int ringRows = kyCount;
    std::unique_ptr<float[]> ring(new (std::nothrow) float[size_t(dw) * ringRows * 4]);
    std::unique_ptr<int[]> ringHolds(new (std::nothrow) int[size_t(ringRows)]);
    std::unique_ptr<float[]> line(new (std::nothrow) float[size_t(dw) * 4]);
    if (!ring || !ringHolds || !line)
    {
        ok.store(false);
        return;
    }
    for (int i = 0; i < ringRows; i++)
    {
        ringHolds[i] = -1; // the source row in each slot; -1 = none yet
    }
    auto shrinkRow = [&](int y, float *r) {
        const uint8_t *s = src + size_t(y) * sw * 4;
        for (int x = 0; x < dw; x++)
        {
            float acc[4] = { 0, 0, 0, 0 };
            const int base = x * fx + kxFirst;
            for (int k = 0; k < kxCount; k++)
            {
                const int sx = Clamp(base + k, 0, sw - 1);
                const uint8_t *p = s + sx * 4;
                const float w = kxWeights[k];
                acc[0] += decode[p[0]] * w;
                acc[1] += decode[p[1]] * w;
                acc[2] += decode[p[2]] * w;
                acc[3] += (p[3] / 255.0f) * w;
            }
            r[x * 4 + 0] = acc[0];
            r[x * 4 + 1] = acc[1];
            r[x * 4 + 2] = acc[2];
            r[x * 4 + 3] = acc[3];
        }
    };

    for (int y = y0; y < y1; y++)
    {
        std::memset(line.get(), 0, size_t(dw) * 4 * sizeof(float));
        const int base = y * fy + kyFirst;
        for (int k = 0; k < kyCount; k++)
        {
            const int unclamped = base + k;
            const int sy = Clamp(unclamped, 0, sh - 1);
            const int slot = ((unclamped % ringRows) + ringRows) % ringRows;
            float *r = ring.get() + size_t(slot) * dw * 4;
            if (ringHolds[slot] != sy)
            {
                shrinkRow(sy, r);
                ringHolds[slot] = sy;
            }
            const float w = kyWeights[k];
            float *l = line.get();
            for (int i = 0, n = dw * 4; i < n; i++)
            {
                l[i] += r[i] * w;
            }
        }
        uint8_t *d = lv.dst + size_t(y) * dw * 4;
        for (int x = 0; x < dw; x++)
        {
            const float *l = line.get() + x * 4;
            if (srgb)
            {
                d[x * 4 + 0] = LinearToSrgbByte(t, l[0]);
                d[x * 4 + 1] = LinearToSrgbByte(t, l[1]);
                d[x * 4 + 2] = LinearToSrgbByte(t, l[2]);
            }
            else
            {
                d[x * 4 + 0] = ToByte(l[0] * 255.0f);
                d[x * 4 + 1] = ToByte(l[1] * 255.0f);
                d[x * 4 + 2] = ToByte(l[2] * 255.0f);
            }
            d[x * 4 + 3] = ToByte(l[3] * 255.0f);
        }
    }
}

void DownsampleBand(void *context, int band)
{
    Level &lv = *static_cast<Level *>(context);
    const int y0 = int(static_cast<long long>(lv.dh) * band / lv.bands);
    const int y1 = int(static_cast<long long>(lv.dh) * (band + 1) / lv.bands);
    DownsampleRows(lv, y0, y1, lv.ok);
}

// One level: src (sw x sh RGBA8888) -> dst (dw x dh RGBA8888), with
// sw/dw and sh/dh integer factors. Colour through linear light when srgb.
bool Downsample(const uint8_t *src, int sw, int sh, uint8_t *dst, int dw, int dh, bool srgb)
{
    if (sw < dw || sh < dh || sw % dw || sh % dh)
    {
        return false;
    }
    Level lv;
    lv.src = src;
    lv.sw = sw;
    lv.sh = sh;
    lv.dst = dst;
    lv.dw = dw;
    lv.dh = dh;
    lv.fx = sw / dw;
    lv.fy = sh / dh;
    lv.srgb = srgb;
    if (!lv.kx.Build(lv.fx) || !lv.ky.Build(lv.fy))
    {
        return false;
    }
    const Tables &t = GetTables();
    for (int i = 0; i < 256; i++)
    {
        lv.decode[i] = srgb ? t.srgbToLinear[i] : i / 255.0f;
    }
    lv.bands = BandsFor(dh);
    const bool ran = GetPool().Run(lv.bands, &DownsampleBand, &lv);
    return ran && lv.ok.load();
}

// Unsharp mask in place: p + amount * (p - mean of the 3x3 around p), on the
// bytes as they are (sRGB for the diffuse: a sharpening in display space is
// what every image tool does, and it never pushes a texel outside 0..255).
//
// Rows [y0, y1) of it. `aboveOriginal` is row y0-1 as it was before anything
// was sharpened (row 0 when y0 is 0), `belowOriginal` row y1 as it was (only
// read when y1 < h). The bands copy those before any band writes (5 Dec 2026).
bool SharpenRows(uint8_t *image, int w, int h, float amount, bool alphaToo, int y0, int y1,
    const uint8_t *aboveOriginal, const uint8_t *belowOriginal)
{
    // Only three rows of the unsharpened image are ever needed: the row being
    // written and the ones above and below it. The row above has already
    // been written over, so it and the current row are kept as copies; the
    // row below is still untouched in the image. Two rows instead of a copy
    // of the whole image (4 MB in one piece at 1024; 1 Dec 2026). Same bytes
    // out as before.
    const size_t rowBytes = size_t(w) * 4;
    std::unique_ptr<uint8_t[]> rows(new (std::nothrow) uint8_t[rowBytes * 2]);
    if (!rows)
    {
        return false;
    }
    uint8_t *above = rows.get();              // row y-1 as it was (row 0 for y = 0)
    uint8_t *current = rows.get() + rowBytes; // row y as it was
    std::memcpy(current, image + size_t(y0) * rowBytes, rowBytes);
    std::memcpy(above, aboveOriginal, rowBytes);
    const int channels = alphaToo ? 4 : 3;
    for (int y = y0; y < y1; y++)
    {
        // the row below, still unsharpened: in the image inside the band, the
        // copy at the band's edge, the row itself at the bottom of the image
        const uint8_t *below = y < h - 1 ? (y + 1 < y1 ? image + size_t(y + 1) * rowBytes : belowOriginal) : current;
        const uint8_t *rowsAt[3] = { above, current, below };
        uint8_t *out = image + size_t(y) * rowBytes;
        for (int x = 0; x < w; x++)
        {
            const int x0 = x > 0 ? x - 1 : 0, x1 = x < w - 1 ? x + 1 : w - 1;
            const int xs[3] = { x0, x, x1 };
            uint8_t *dpx = out + size_t(x) * 4;
            for (int c = 0; c < channels; c++)
            {
                int sum = 0;
                for (int j = 0; j < 3; j++)
                {
                    const uint8_t *row = rowsAt[j];
                    sum += row[xs[0] * 4 + c] + row[xs[1] * 4 + c] + row[xs[2] * 4 + c];
                }
                const float mean = sum / 9.0f;
                const float pv = current[size_t(x) * 4 + c];
                dpx[c] = ToByte(pv + amount * (pv - mean));
            }
        }
        if (y + 1 < y1)
        {
            // move down a row: this row's original becomes "above", the next
            // row (not yet written) is copied as the new "current"
            std::swap(above, current);
            std::memcpy(current, image + size_t(y + 1) * rowBytes, rowBytes);
        }
    }
    return true;
}

struct SharpenJob
{
    uint8_t *image = nullptr;
    int w = 0, h = 0;
    float amount = 0.0f;
    bool alphaToo = false;
    int bands = 1;
    // per band: the original row above its first row and below its last
    std::unique_ptr<uint8_t[]> edges;
    std::atomic<bool> ok{ true };

    int First(int band) const { return int(static_cast<long long>(h) * band / bands); }
    const uint8_t *Above(int band) const { return edges.get() + size_t(band) * 2 * w * 4; }
    const uint8_t *Below(int band) const { return edges.get() + (size_t(band) * 2 + 1) * w * 4; }
};

void SharpenBand(void *context, int band)
{
    SharpenJob &job = *static_cast<SharpenJob *>(context);
    if (!SharpenRows(job.image, job.w, job.h, job.amount, job.alphaToo, job.First(band), job.First(band + 1),
            job.Above(band), job.Below(band)))
    {
        job.ok.store(false);
    }
}

// Sharpens a finished skin picture a little, in bands so several threads can
// help.
bool Sharpen(uint8_t *image, int w, int h, float amount, bool alphaToo)
{
    if (amount <= 0.0f || w < 3 || h < 3)
    {
        return true;
    }
    SharpenJob job;
    job.image = image;
    job.w = w;
    job.h = h;
    job.amount = amount;
    job.alphaToo = alphaToo;
    job.bands = BandsFor(h);
    const size_t rowBytes = size_t(w) * 4;
    job.edges.reset(new (std::nothrow) uint8_t[rowBytes * 2 * size_t(job.bands)]);
    if (!job.edges)
    {
        return false;
    }
    // Every band's edge rows, copied before any band writes a byte.
    for (int band = 0; band < job.bands; band++)
    {
        const int y0 = job.First(band), y1 = job.First(band + 1);
        std::memcpy(const_cast<uint8_t *>(job.Above(band)), image + size_t(y0 > 0 ? y0 - 1 : 0) * rowBytes, rowBytes);
        std::memcpy(const_cast<uint8_t *>(job.Below(band)), image + size_t(y1 < h ? y1 : h - 1) * rowBytes, rowBytes);
    }
    const bool ran = GetPool().Run(job.bands, &SharpenBand, &job);
    return ran && job.ok.load();
}

} // namespace

void SetWorkers(int workers)
{
    s_wantedWorkers.store(workers < 0 ? -1 : workers);
}

void SetWorkerStartHook(void (*hook)())
{
    s_onWorkerStart = hook;
}

void SetTaskGuard(TaskGuard guard)
{
    s_taskGuard = guard;
}

bool RunShared(int count, TaskFn fn, void *context)
{
    return GetPool().Run(count, fn, context);
}

int PiecesFor(int rows, int minRows)
{
    int workers = s_wantedWorkers.load();
    if (workers < 0)
    {
        workers = AutomaticWorkers();
    }
    return Clamp(std::min(workers + 1, rows / std::max(1, minRows)), 1, 8);
}

namespace
{

bool IsPowerOfTwo(int v)
{
    return v > 0 && (v & (v - 1)) == 0;
}

} // namespace

int MipCountFor(int width, int height)
{
    int count = 1;
    while (width > 1 || height > 1)
    {
        width = std::max(1, width >> 1);
        height = std::max(1, height >> 1);
        count++;
    }
    return count;
}

// Fills mips 1..mipCount-1 from mip 0. mip0 RGBA8888, width x height, row stride
// width*4 mips mips[i] receives mip i (width>>i x height>>i, at least 1x1),
// RGBA8888, tightly packed; mips[0] may be null (it is not written) mipCount how
// many levels there are INCLUDING mip 0 width and height must be powers of two
// (the composites always are).
bool Generate(const uint8_t *mip0, int width, int height, uint8_t *const *mips, int mipCount, const Options &options)
{
    if (!mip0 || !mips || !IsPowerOfTwo(width) || !IsPowerOfTwo(height) || mipCount < 1
        || mipCount > MipCountFor(width, height))
    {
        return false;
    }
    for (int i = 1; i < mipCount; i++)
    {
        if (!mips[i])
        {
            return false;
        }
    }

    for (int i = 1; i < mipCount; i++)
    {
        const int dw = std::max(1, width >> i), dh = std::max(1, height >> i);
        const uint8_t *src;
        int sw, sh;
        if (i <= kFromSourceMips)
        {
            src = mip0;
            sw = width;
            sh = height;
        }
        else
        {
            src = mips[i - 1];
            sw = std::max(1, width >> (i - 1));
            sh = std::max(1, height >> (i - 1));
        }
        if (!Downsample(src, sw, sh, mips[i], dw, dh, options.srgb))
        {
            return false;
        }
        if (i <= options.sharpenMips && !Sharpen(mips[i], dw, dh, options.sharpen, options.sharpenAlpha))
        {
            return false;
        }
    }
    return true;
}

// The game's own filter, for the A/B dump and the tests: 2x2 box in whatever
// space the bytes are in (sRGB for the diffuse), each mip from the previous one.
// Same arguments as Generate.
bool GenerateBox(const uint8_t *mip0, int width, int height, uint8_t *const *mips, int mipCount)
{
    if (!mip0 || !mips || !IsPowerOfTwo(width) || !IsPowerOfTwo(height) || mipCount < 1
        || mipCount > MipCountFor(width, height))
    {
        return false;
    }
    const uint8_t *src = mip0;
    int sw = width, sh = height;
    for (int i = 1; i < mipCount; i++)
    {
        const int dw = std::max(1, sw >> 1), dh = std::max(1, sh >> 1);
        uint8_t *dst = mips[i];
        if (!dst)
        {
            return false;
        }
        for (int y = 0; y < dh; y++)
        {
            const int y0 = std::min(sh - 1, y * 2), y1 = std::min(sh - 1, y * 2 + 1);
            for (int x = 0; x < dw; x++)
            {
                const int x0 = std::min(sw - 1, x * 2), x1 = std::min(sw - 1, x * 2 + 1);
                const uint8_t *a = src + (size_t(y0) * sw + x0) * 4, *b = src + (size_t(y0) * sw + x1) * 4;
                const uint8_t *c = src + (size_t(y1) * sw + x0) * 4, *d = src + (size_t(y1) * sw + x1) * 4;
                uint8_t *o = dst + (size_t(y) * dw + x) * 4;
                for (int ch = 0; ch < 4; ch++)
                {
                    o[ch] = uint8_t((a[ch] + b[ch] + c[ch] + d[ch] + 2) / 4);
                }
            }
        }
        src = dst;
        sw = dw;
        sh = dh;
    }
    return true;
}

} // namespace CompositeMips
