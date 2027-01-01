#pragma once

// A LOOK THROUGH THE GAME'S NETWORK TABLES WITHOUT ASKING WINDOWS, WITH THE OLD WAY AS THE WAY BACK
// (26 Dec 2026).
//
// HOW A PART USES IT, so that it can never find less than before:
//     QuickTableLook::Begin();
//     ... the look, with &QuickTableLook::Check as its check ...
//     if (QuickTableLook::Refused()) { ... the same look again with the part's own old Readable; only that
//                                          answer is used ... }
// "Refused" counts every address the quick check said no to, other than the ones the old way refuses without
// asking (nothing at all, or the first 64 KB of memory, where nothing ever lives). In a healthy game that is
// never: the tables hold good pointers. If it ever happens, something is odd, and the old way decides.
//
// The count is kept per thread, so two parts looking at the same moment on different threads do not mix.
// Windows only. Give it pointers the game handed us, never a guess (see quick_memory_check.h).

#if defined(_WIN32)

#include "quick_memory_check.h"

namespace QuickTableLook
{

using ReadableFn = bool (*)(const void *address, size_t size);

inline thread_local int t_refused;

inline void Begin()
{
    t_refused = 0;
}

inline int Refused()
{
    return t_refused;
}

inline bool Check(const void *address, size_t size)
{
    if (reinterpret_cast<uintptr_t>(address) < 0x10000)
    {
        return false; // the old way says no to these as well
    }
    if (QuickMemory::TouchReadable(address, size))
    {
        return true;
    }
    t_refused++;
    return false;
}

} // namespace QuickTableLook

#endif // _WIN32
