#pragma once

// Smaller drawing buffers for the multi-core renderer (20 Dec 2026): the
// part with no Windows in it, so the same code is built into a test program
// (tools/queued_buffers_tests) and run against the real materialsystem.dll.
//
// materialsystem.dll sets aside 16 MB of the game's 4 GB for each of four
// buffers the moment it loads (two drawing queues, each with one buffer for
// corner points and one for the order they are joined in; Valve's names are
// CMatQueuedRenderContext::m_Vertices and m_Indices). The memory maps of 2
// and 6 Dec 2026 showed 0.2 to 0.7 MB of each ever used, in bot matches on
// Dust 2, Mirage and Inferno. The size is one number written into the code,
// twice, in the function that sets a queue up:
//
//     mov  esi, 1000000h          ; 16 MB for the corner points
//     ... "-dev" on the command line makes it 2000000h, left alone ...
//     push 20000h / push esi / push name / call Init
//     push 20000h / push 1000000h / push name / call Init   ; the joins
//
// The GC changes those two numbers as the file is loaded, before the code
// has run. Nothing else is touched: the buffers work exactly as before,
// they only have a lower ceiling.

#include <cstddef>

namespace QueuedBuffersPlace
{

constexpr int kAny = -1; // a byte that differs from load to load (an address)

// The whole set-up of both buffers, so a different materialsystem.dll is
// never changed: it must be found exactly once.
constexpr int kPlace[] = {
    0xBE, 0x00, 0x00, 0x00, 0x01,             // mov esi, 1000000h
    0xFF, 0x15, kAny, kAny, kAny, kAny,       // call CommandLine
    0x68, kAny, kAny, kAny, kAny,             // push "-dev"
    0x8B, 0xC8, 0x8B, 0x10, 0xFF, 0x52, 0x2C, // CheckParm
    0x6A, 0x10, 0x6A, 0x00, 0x85, 0xC0,       // push 16 / push 0 / test eax, eax
    0xB9, 0x00, 0x00, 0x00, 0x02,             // mov ecx, 2000000h
    0x68, 0x00, 0x00, 0x02, 0x00,             // push 20000h
    0x0F, 0x45, 0xF1,                         // cmovne esi, ecx
    0x8D, 0x8F, kAny, kAny, 0x00, 0x00,       // lea ecx, [edi + m_Vertices]
    0x56,                                     // push esi
    0x68, kAny, kAny, kAny, kAny,             // push its name
    0xE8, kAny, kAny, kAny, kAny,             // call Init
    0x6A, 0x10, 0x6A, 0x00,                   // push 16 / push 0
    0x68, 0x00, 0x00, 0x02, 0x00,             // push 20000h
    0x68, 0x00, 0x00, 0x00, 0x01,             // push 1000000h
    0x68, kAny, kAny, kAny, kAny,             // push its name
    0x8D, 0x8F, kAny, kAny, 0x00, 0x00,       // lea ecx, [edi + m_Indices]
    0xE8,                                     // call Init
};
constexpr size_t kPlaceSize = sizeof(kPlace) / sizeof(kPlace[0]);
constexpr size_t kVerticesNumberAt = 1;  // from the start of the place: the 16 MB for the corner points
constexpr size_t kIndicesNumberAt = 69;  // and the 16 MB for the joins

constexpr unsigned kMb = 1024u * 1024u;
constexpr unsigned kEngineMb = 16; // what the engine sets aside by itself
constexpr unsigned kLeastMb = 2;   // never under this, whatever config.txt says

inline bool MatchesAt(const unsigned char *bytes)
{
    for (size_t i = 0; i < kPlaceSize; ++i)
    {
        if (kPlace[i] != kAny && bytes[i] != static_cast<unsigned char>(kPlace[i]))
        {
            return false;
        }
    }
    return true;
}

// How many times the place is in [image, image + size), and where the last
// one starts. Anything but exactly one means: leave the file alone.
inline int Find(const unsigned char *image, size_t size, size_t &at)
{
    int found = 0;
    if (size < kPlaceSize)
    {
        return 0;
    }
    for (size_t i = 0; i + kPlaceSize <= size; ++i)
    {
        if (image[i] == 0xBE && MatchesAt(image + i))
        {
            at = i;
            ++found;
        }
    }
    return found;
}

// The size to write for "queued_buffers_mb", in bytes. 0 = change nothing:
// switched off (0 or less), or the engine's own 16 MB or more.
inline unsigned BytesFor(int configMb)
{
    if (configMb <= 0 || static_cast<unsigned>(configMb) >= kEngineMb)
    {
        return 0;
    }
    const unsigned mb = static_cast<unsigned>(configMb) < kLeastMb ? kLeastMb : static_cast<unsigned>(configMb);
    return mb * kMb;
}

} // namespace QueuedBuffersPlace
