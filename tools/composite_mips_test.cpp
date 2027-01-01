// Offline check of composite_mips.cpp: makes the game's box chain and ours
// from the same RGBA8888 image, times both, writes mips 1..3 of each as PPM
// for tools/composite_mips_compare.py, and prints PSNR against a reference
// chain (every mip Kaiser-filtered from mip 0, no sharpen) so the
// kFromSourceMips trade-off is a number, not a feeling.
//
//   composite_mips_test <image.rgba> <width> <height> <outdir> [sharpen=0.3]
//
// Build (Linux / WSL):
//   g++ -O2 -std=c++17 -I.. -o composite_mips_test composite_mips_test.cpp ../composite_mips.cpp
//   g++ -O2 -std=c++17 -I.. -DCOMPOSITE_MIPS_FROM_SOURCE_MIPS=16 -o composite_mips_ref composite_mips_test.cpp ../composite_mips.cpp
// (the second binary is the reference; run it with sharpen 0 into another
// folder and composite_mips_compare.py reads both.)

#include "composite_mips.h"

#ifndef COMPOSITE_MIPS_FROM_SOURCE_MIPS
#define COMPOSITE_MIPS_FROM_SOURCE_MIPS 1 // keep in step with composite_mips.cpp
#endif

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace
{

bool WritePPM(const std::string &path, const uint8_t *rgba, int w, int h)
{
    FILE *f = std::fopen(path.c_str(), "wb");
    if (!f)
    {
        return false;
    }
    std::fprintf(f, "P6\n%d %d\n255\n", w, h);
    std::vector<uint8_t> row(size_t(w) * 3);
    for (int y = 0; y < h; y++)
    {
        for (int x = 0; x < w; x++)
        {
            const uint8_t *p = rgba + (size_t(y) * w + x) * 4;
            row[x * 3 + 0] = p[0];
            row[x * 3 + 1] = p[1];
            row[x * 3 + 2] = p[2];
        }
        std::fwrite(row.data(), 1, row.size(), f);
    }
    std::fclose(f);
    return true;
}

double Psnr(const uint8_t *a, const uint8_t *b, size_t texels)
{
    double se = 0;
    for (size_t i = 0; i < texels * 4; i++)
    {
        if (i % 4 == 3)
        {
            continue; // colour only
        }
        const double d = double(a[i]) - double(b[i]);
        se += d * d;
    }
    const double mse = se / double(texels * 3);
    return mse <= 0 ? 99.0 : 10.0 * std::log10(255.0 * 255.0 / mse);
}

struct Chain
{
    std::vector<std::vector<uint8_t>> levels;
    std::vector<uint8_t *> pointers;
    Chain(int w, int h, int count)
    {
        levels.resize(count);
        pointers.resize(count);
        for (int i = 0; i < count; i++)
        {
            const int lw = std::max(1, w >> i), lh = std::max(1, h >> i);
            levels[i].resize(size_t(lw) * lh * 4);
            pointers[i] = levels[i].data();
        }
    }
};

} // namespace

int main(int argc, char **argv)
{
    if (argc < 5)
    {
        std::fprintf(stderr, "usage: %s <image.rgba> <width> <height> <outdir> [sharpen]\n", argv[0]);
        return 2;
    }
    const int w = std::atoi(argv[2]), h = std::atoi(argv[3]);
    const std::string out = argv[4];
    const float sharpen = argc > 5 ? float(std::atof(argv[5])) : 0.3f;

    std::vector<uint8_t> image(size_t(w) * h * 4);
    FILE *f = std::fopen(argv[1], "rb");
    if (!f || std::fread(image.data(), 1, image.size(), f) != image.size())
    {
        std::fprintf(stderr, "could not read %s as %dx%d RGBA\n", argv[1], w, h);
        return 1;
    }
    std::fclose(f);

    const int count = CompositeMips::MipCountFor(w, h);
    Chain box(w, h, count), ours(w, h, count);

    auto t0 = std::chrono::steady_clock::now();
    if (!CompositeMips::GenerateBox(image.data(), w, h, box.pointers.data(), count))
    {
        std::fprintf(stderr, "box failed\n");
        return 1;
    }
    auto t1 = std::chrono::steady_clock::now();
    CompositeMips::Options options;
    options.srgb = true;
    options.sharpen = sharpen;
    options.sharpenMips = 3;
    if (!CompositeMips::Generate(image.data(), w, h, ours.pointers.data(), count, options))
    {
        std::fprintf(stderr, "ours failed\n");
        return 1;
    }
    auto t2 = std::chrono::steady_clock::now();

    const double boxMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
    const double oursMs = std::chrono::duration<double, std::milli>(t2 - t1).count();
    std::printf("%dx%d, %d levels: box %.1f ms, ours %.1f ms (sharpen %.2f, from-source mips %d)\n", w, h, count, boxMs,
        oursMs, sharpen, COMPOSITE_MIPS_FROM_SOURCE_MIPS);

    for (int i = 1; i <= 3 && i < count; i++)
    {
        const int lw = std::max(1, w >> i), lh = std::max(1, h >> i);
        WritePPM(out + "/box_mip" + std::to_string(i) + ".ppm", box.pointers[i], lw, lh);
        WritePPM(out + "/ours_mip" + std::to_string(i) + ".ppm", ours.pointers[i], lw, lh);
        std::printf("mip %d: box vs ours PSNR %.1f dB (how different they are, not who is right)\n", i,
            Psnr(box.pointers[i], ours.pointers[i], size_t(lw) * lh));
    }

    // Mean brightness per level: the box chain in sRGB space drifts darker.
    for (int i = 0; i <= 3 && i < count; i++)
    {
        const int lw = std::max(1, w >> i), lh = std::max(1, h >> i);
        double sb = 0, so = 0;
        const uint8_t *pb = i == 0 ? image.data() : box.pointers[i];
        const uint8_t *po = i == 0 ? image.data() : ours.pointers[i];
        for (size_t t = 0; t < size_t(lw) * lh; t++)
        {
            sb += pb[t * 4] + pb[t * 4 + 1] + pb[t * 4 + 2];
            so += po[t * 4] + po[t * 4 + 1] + po[t * 4 + 2];
        }
        std::printf("mip %d mean: box %.2f ours %.2f\n", i, sb / (3.0 * lw * lh), so / (3.0 * lw * lh));
    }
    return 0;
}
