#pragma once

// MAY THIS MEMORY BE READ, WITHOUT ASKING WINDOWS (24 Dec 2026, FPS project).
//
// One byte is read from each page inside a guard that catches a bad address. VirtualQuery gives the
// same answer, but it waits for the whole process's list of memory, which the drawing threads change
// all the time: about 4% of the game's main thread in a match the game hosts itself (checks made on the
// server side), and up to 5 ms for one question about a big block (a one-second stall).
//
// Used by refund_memory.inc (IsReadable), client_progress_scoreboard_ratings.inc (Readable), and the
// TableReadable of client_winchance and silent_reload (their looks through the
// network tables, and what they ask for every round, sound or picture), all behind the
// switch quick_memory_check in csgo_gc\config.txt; 0 asks Windows again.
//
// The answer is only good for the moment it is given, as with VirtualQuery. It says nothing about
// writing. Do not use it to search unknown memory: every bad address costs a caught error, and touching
// another thread's stack guard page would use that page up. Give it pointers the game handed us; for a
// guess, refund_memory.inc has IsReadableGuess, which asks Windows.
//
// Windows only. No other file of ours is needed, so a test program can include it alone.

#if defined(_WIN32)

#include <cstddef>
#include <cstdint>
#include <windows.h>

namespace QuickMemory
{

// No C++ object may live in here: __try does not allow it.
__declspec(noinline) inline bool TouchReadable(const void *address, size_t size)
{
    constexpr uintptr_t kPage = 0x1000;
    const uintptr_t first = reinterpret_cast<uintptr_t>(address);
    const uintptr_t last = first + (size ? size - 1 : 0);
    if (last < first || first < 0x10000)
    {
        return false;
    }
    __try
    {
        // kept in a variable, so the reads are really made
        volatile uint8_t seen = *reinterpret_cast<const volatile uint8_t *>(first);
        for (uintptr_t page = (first & ~(kPage - 1)) + kPage; page <= last && page > first; page += kPage)
        {
            seen = *reinterpret_cast<const volatile uint8_t *>(page);
        }
        (void)seen;
        return true;
    }
    __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION || GetExceptionCode() == EXCEPTION_IN_PAGE_ERROR
                  || GetExceptionCode() == STATUS_GUARD_PAGE_VIOLATION
              ? EXCEPTION_EXECUTE_HANDLER
              : EXCEPTION_CONTINUE_SEARCH)
    {
        return false;
    }
}

} // namespace QuickMemory

#endif // _WIN32
