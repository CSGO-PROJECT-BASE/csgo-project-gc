// quick_memory_check.h against Windows' own answer (24 Dec 2026).
#include "../../quick_memory_check.h"
#include <chrono>
#include <cstdio>
static int s_ran, s_bad;
static void Check(bool ok, const char *what) { ++s_ran; s_bad += !ok; printf("%s  %s\n", ok ? "ok  " : "FAIL", what); }
int main()
{
    using QuickMemory::TouchReadable;
    uint8_t *at = static_cast<uint8_t *>(VirtualAlloc(nullptr, 0x5000, MEM_RESERVE, PAGE_NOACCESS));
    DWORD old = 0;
    VirtualAlloc(at, 0x3000, MEM_COMMIT, PAGE_READWRITE); // pages 0 to 2; 3 and 4 only set aside
    VirtualProtect(at + 0x1000, 0x1000, PAGE_READONLY, &old);
    Check(!TouchReadable(nullptr, 4) && !TouchReadable(reinterpret_cast<void *>(0x1234), 4), "nothing, and a tiny number: no");
    Check(TouchReadable(at, 1) && TouchReadable(at, 0x1000) && TouchReadable(at + 0x1000, 0x1000), "one byte, a whole page, a read-only page: yes");
    Check(TouchReadable(at + 0xFFC, 8), "across two pages of different kinds: yes");
    Check(TouchReadable(at, 0x3000) && !TouchReadable(at, 0x3001), "all of it: yes; one byte past the end: no");
    Check(!TouchReadable(at + 0x3000, 4) && !TouchReadable(at + 0x2FFE, 4), "memory only set aside: no, also when just the last bytes are");
    VirtualProtect(at + 0x1000, 0x1000, PAGE_NOACCESS, &old);
    Check(!TouchReadable(at + 0x1000, 4) && !TouchReadable(at, 0x3000), "a forbidden page, alone and in the middle: no");
    VirtualProtect(at + 0x1000, 0x1000, PAGE_EXECUTE_READ, &old);
    Check(TouchReadable(at + 0x1000, 4), "code: yes");
    VirtualProtect(at + 0x2000, 0x1000, PAGE_READWRITE | PAGE_GUARD, &old);
    Check(!TouchReadable(at + 0x2000, 4), "a guard page: no");
    Check(TouchReadable(at + 0x2000, 4), "...and it is used up by that (why guesses go to Windows: IsReadableGuess)");
    Check(!TouchReadable(reinterpret_cast<void *>(~uintptr_t{ 0 } - 1), 8), "past the end of all memory: no");
    VirtualFree(at, 0, MEM_RELEASE);
    Check(!TouchReadable(at, 4), "given back to Windows: no");
    int here = 0; volatile bool sink = false;
    auto time = [&](auto &&ask) { const auto from = std::chrono::steady_clock::now(); for (int i = 0; i < 1000000; i++) sink = ask(); return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - from).count() / 1e6; };
    const double quick = time([&] { return TouchReadable(&here, 4); });
    const double windows = time([&] { MEMORY_BASIC_INFORMATION info; return VirtualQuery(&here, &info, sizeof(info)) != 0; });
    printf("      one question: %.0f ns here, %.0f ns through Windows (nothing else going on)\n", quick, windows);
    MEMORYSTATUSEX memory = { sizeof(memory) };
    printf("      GlobalMemoryStatusEx: %.0f ns\n", time([&] { return GlobalMemoryStatusEx(&memory) != 0; }));
    printf("%d of %d passed\n", s_ran - s_bad, s_ran);
    return s_bad != 0;
}
