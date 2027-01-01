#pragma once

// The memory breakdown sent with a crash (20 Dec 2026). The players' numbers
// showed the "4 GB was full" crash on 3 game runs in 100, mostly within five
// minutes of the game starting and twice as often on AMD cards, but a crash
// report said only how much was free, never who held the rest. This is the
// one line the GC writes to gc_log.txt when the safety net is handed over
// (client_error_note.cpp), and again each time free memory falls further, so
// the last one written is close to the crash. The launcher finds it in
// gc_log.txt and sends it with the game-closed report.
//
// Only plain sums and text in this file: no Windows calls, so the same code
// is built into a small test program (tools/memory_breakdown_tests.cpp).

#include <cstdio>
#include <cstring>

namespace MemoryBreakdown
{

// Whole blocks of the game's own memory (one VirtualAlloc each, used and set
// aside parts together), by size. The graphics driver's blocks are 13 to
// 16 MB, tier0's fixed small-block heap is one of 224 MB, the engine's and
// panorama's are 64 to 192 KB: the classes tell those apart.
constexpr int kClasses = 5;
constexpr unsigned long long kMb = 1024ull * 1024ull;

// Sorts a memory block into a size group for the report.
inline int SizeClass(unsigned long long bytes)
{
    if (bytes <= 1 * kMb)
    {
        return 0;
    }
    if (bytes <= 4 * kMb)
    {
        return 1;
    }
    if (bytes <= 16 * kMb)
    {
        return 2;
    }
    if (bytes <= 64 * kMb)
    {
        return 3;
    }
    return 4;
}

inline const char *ClassName(int index)
{
    static const char *const kNames[kClasses] = { "up to 1 MB", "1-4 MB", "4-16 MB", "16-64 MB", "over 64 MB" };
    return (index >= 0 && index < kClasses) ? kNames[index] : "?";
}

// A program file loaded from outside the game folder (the graphics driver,
// an overlay, a recorder). Only its file name is kept, never a path.
constexpr int kOutsideKept = 5;
struct Outside
{
    char name[28];
    unsigned long long bytes;
};

constexpr long kNotKnown = -1;

struct Figures
{
    unsigned inUseMb = 0, freeMb = 0, biggestFreeMb = 0;
    unsigned bigGaps = 0; // free gaps of 16 MB or more
    unsigned long long ownBytes = 0, setAsideBytes = 0, imageBytes = 0, mappedBytes = 0;
    unsigned blockCount[kClasses] = {};
    unsigned long long blockBytes[kClasses] = {};
    Outside outside[kOutsideKept] = {};
    unsigned outsideCount = 0;
    unsigned long long outsideBytes = 0;
    // From the game: kNotKnown until the game thread has handed one over.
    long modelMb = kNotKnown, modelItems = kNotKnown, soundMb = kNotKnown, soundLimitMb = kNotKnown;
    long keptSkins = kNotKnown, keptSkinsMb = kNotKnown;
    char map[32] = "";
};

inline void AddBlock(Figures &figures, unsigned long long bytes)
{
    if (bytes == 0)
    {
        return;
    }
    const int index = SizeClass(bytes);
    ++figures.blockCount[index];
    figures.blockBytes[index] += bytes;
}

// The file name at the end of a path, either kind of slash.
inline const char *LeafName(const char *path)
{
    const char *leaf = path;
    for (const char *at = path; *at; ++at)
    {
        if (*at == '\\' || *at == '/')
        {
            leaf = at + 1;
        }
    }
    return leaf;
}

inline char LowerAscii(char c)
{
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

// True when path starts with folder (which ends in a slash), letters compared
// without case. An empty folder matches nothing.
inline bool InFolder(const char *path, const char *folder)
{
    if (!folder[0])
    {
        return false;
    }
    for (; *folder; ++path, ++folder)
    {
        if (LowerAscii(*path) != LowerAscii(*folder))
        {
            return false;
        }
    }
    return true;
}

// Letters, digits, dot, dash and underscore only, so the line stays one
// plain line whatever the name was. Anything else becomes an underscore.
inline void CopyPlain(char *out, size_t outSize, const char *in)
{
    if (outSize == 0)
    {
        return;
    }
    size_t length = 0;
    for (; in && in[length] && length + 1 < outSize; ++length)
    {
        const char c = in[length];
        const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-'
            || c == '_';
        out[length] = plain ? c : '_';
    }
    out[length] = '\0';
}

// Keeps the biggest kOutsideKept, biggest first, and counts them all.
inline void AddOutside(Figures &figures, const char *path, unsigned long long bytes)
{
    ++figures.outsideCount;
    figures.outsideBytes += bytes;
    int at = kOutsideKept;
    while (at > 0 && figures.outside[at - 1].bytes < bytes)
    {
        --at;
    }
    if (at >= kOutsideKept)
    {
        return;
    }
    for (int move = kOutsideKept - 1; move > at; --move)
    {
        figures.outside[move] = figures.outside[move - 1];
    }
    CopyPlain(figures.outside[at].name, sizeof(figures.outside[at].name), LeafName(path));
    figures.outside[at].bytes = bytes;
}

// The one line (no line end). Always ends properly inside outSize; a line
// that would not fit is cut at the end. Returns its length.
inline size_t Format(const Figures &f, char *out, size_t outSize)
{
    if (outSize == 0)
    {
        return 0;
    }
    size_t used = 0;
    out[0] = '\0';
    const auto add = [&](const char *format, auto... values) {
        if (used + 1 >= outSize)
        {
            return;
        }
        const int wrote = snprintf(out + used, outSize - used, format, values...);
        if (wrote < 0)
        {
            out[used] = '\0';
            return;
        }
        used = (static_cast<size_t>(wrote) >= outSize - used) ? outSize - 1 : used + static_cast<size_t>(wrote);
    };
    add("memory: breakdown: map %s; %u MB in use, %u MB free, biggest gap %u MB, %u gaps of 16 MB or more; "
        "own %u, set aside %u, program files %u, mapped %u; blocks",
        f.map[0] ? f.map : "none", f.inUseMb, f.freeMb, f.biggestFreeMb, f.bigGaps, static_cast<unsigned>(f.ownBytes / kMb),
        static_cast<unsigned>(f.setAsideBytes / kMb), static_cast<unsigned>(f.imageBytes / kMb),
        static_cast<unsigned>(f.mappedBytes / kMb));
    for (int index = 0; index < kClasses; ++index)
    {
        add("%s %s %u=%u MB", index ? "," : "", ClassName(index), f.blockCount[index],
            static_cast<unsigned>(f.blockBytes[index] / kMb));
    }
    if (f.modelMb != kNotKnown)
    {
        add("; models %ld MB (%ld)", f.modelMb, f.modelItems);
    }
    else
    {
        add("; models not known");
    }
    if (f.soundMb != kNotKnown)
    {
        add(", sounds %ld of %ld MB", f.soundMb, f.soundLimitMb);
    }
    else
    {
        add(", sounds not known");
    }
    if (f.keptSkins != kNotKnown)
    {
        add(", kept skins %ld=%ld MB", f.keptSkins, f.keptSkinsMb);
    }
    else
    {
        add(", kept skins not known");
    }
    add("; from outside the game folder %u files %u MB", f.outsideCount, static_cast<unsigned>(f.outsideBytes / kMb));
    for (int index = 0; index < kOutsideKept && f.outside[index].bytes; ++index)
    {
        add("%s %s %u", index ? "," : ":", f.outside[index].name, static_cast<unsigned>(f.outside[index].bytes / kMb));
    }
    return used;
}

// When to write the next one. A "spell" is one time of being short: from
// the safety net being handed over until it is taken back (plenty free
// again, normally at the main menu). The first of a spell is always written;
// after that only when free memory has fallen kStepMb below the last one
// written, and never more than kMostPerSpell in one spell.
//
// The count starts again with each spell (after review, 20 Dec 2026): counted
// over the whole run, a long session that ran short a few times used the 12
// up and the real crash hours later got no line. kMostPerRun still bounds
// what one run of the game can add to gc_log.txt, and past it every spell
// keeps its first line and one more once free memory is under
// kLastChanceFreeMb, so the spell that ends in the crash is never silent.
constexpr unsigned kStepMb = 48;
constexpr unsigned kMostPerSpell = 12;
constexpr unsigned kMostPerRun = 60;
constexpr unsigned kLastChanceFreeMb = 150;

inline bool WriteAnother(unsigned freeMb, unsigned lastWrittenFreeMb, unsigned writtenThisSpell, unsigned writtenThisRun)
{
    if (writtenThisSpell >= kMostPerSpell)
    {
        return false;
    }
    if (writtenThisSpell == 0)
    {
        return true;
    }
    if (writtenThisRun >= kMostPerRun)
    {
        return writtenThisSpell == 1 && freeMb < kLastChanceFreeMb;
    }
    return freeMb + kStepMb <= lastWrittenFreeMb;
}

} // namespace MemoryBreakdown
