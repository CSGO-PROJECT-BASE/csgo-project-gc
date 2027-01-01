// ---------------------------------------------------------------------------
// Platform::Print / Platform::Error for the HOST's copy of the roll.
//
// case_opening.cpp, item_schema.cpp, keyvalue.cpp, config.cpp and random.cpp
// all log through Platform, and in the game DLL that means the CS:GO console
// and csgo_gc/gc_log.txt -- both of which are meaningless inside the launcher,
// and the second of which would be written relative to the LAUNCHER's working
// directory, i.e. into a file nobody reads.
//
// So the host links this instead of platform_windows.cpp / platform_unix.cpp:
// a sink the launcher installs once at startup, pointing at its own debug log.
// Everything the schema parser says about a malformed items_game.txt then ends
// up in the same place as every other host diagnostic.
//
// Platform::Error is FATAL in the DLL (message box, exit). Here it must not be:
// the host serves other players, and a schema problem has to fail the mint,
// not the process. It logs and throws; the mint entry points let it out to
// InventoryManager, which turns it into an error response.
// ---------------------------------------------------------------------------
#include "stdafx.h"
#include "mint_platform_host.h"

#include <cstdarg>
#include <cstdio>
#include <stdexcept>

namespace
{

GcMintHost::LogSink g_sink;

// The one line (no line end). Always ends properly inside outSize; a line that
// would not fit is cut at the end. Returns its length.
std::string Format(const char *format, va_list args)
{
    va_list copy;
    va_copy(copy, args);
    const int needed = std::vsnprintf(nullptr, 0, format, copy);
    va_end(copy);

    if (needed <= 0)
    {
        return {};
    }

    std::string text(static_cast<size_t>(needed) + 1, '\0');
    std::vsnprintf(text.data(), text.size(), format, args);
    text.resize(static_cast<size_t>(needed));

    while (!text.empty() && (text.back() == '\n' || text.back() == '\r'))
    {
        text.pop_back();
    }

    return text;
}

} // namespace

namespace GcMintHost
{

void SetLogSink(LogSink sink)
{
    g_sink = std::move(sink);
}

} // namespace GcMintHost

namespace Platform
{

void Print(const char *format, ...)
{
    if (!g_sink)
    {
        return;
    }

    va_list args;
    va_start(args, format);
    const std::string text = Format(format, args);
    va_end(args);

    if (!text.empty())
    {
        g_sink("mint: " + text);
    }
}

void Error(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    const std::string text = Format(format, args);
    va_end(args);

    if (g_sink)
    {
        g_sink("mint FATAL: " + text);
    }

    // Not exit(). See the header comment: a host does not take itself down
    // because one player's schema lookup went wrong.
    throw std::runtime_error(text);
}

} // namespace Platform
