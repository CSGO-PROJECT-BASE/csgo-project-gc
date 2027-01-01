#include "stdafx.h"
#include "hitreg_probe.h"
#include "platform.h"
#include "config.h"

// See hitreg_probe.h. BOT HITREG TEST BUILD ONLY.

#if defined(_MSC_VER) && defined(_M_IX86)

#include <chrono>
#include <cstdio>
#include <vector>
#include <windows.h>

namespace
{

struct Vec3
{
    float x, y, z;
};

// IVDebugOverlay, public/engine/ivdebugoverlay.h (2017 source, the same
// interface version the 2023 game exports):
//   slot 0  AddEntityTextOverlay(int, int, float, int, int, int, int, const char *, ...)
//   slot 1  AddBoxOverlay(const Vector &origin, const Vector &mins, const Vector &max,
//                         QAngle const &orientation, int r, int g, int b, int a, float duration)
// thiscall: reached as __fastcall(this, edx, ...), which has the same stack
// and lets the callee clean it up, as csgo_gc's other vtable hooks do.
constexpr int AddBoxSlot = 1;
using AddBoxFn = void(__fastcall *)(void *self, void *edx, const Vec3 &origin, const Vec3 &mins,
    const Vec3 &maxs, const Vec3 &angles, int r, int g, int b, int a, float duration);

AddBoxFn s_original;
bool s_done;      // installed, or decided not to
bool s_installed; // the hook is in

SRWLOCK s_pendingLock = SRWLOCK_INIT;
std::vector<char> s_pending; // lines not yet written, under s_pendingLock
constexpr size_t PendingCap = 1 << 20; // a stalled flush cannot grow without bound

FILE *s_file;
LARGE_INTEGER s_qpcFrequency;
std::chrono::steady_clock::time_point s_nextFlush;
std::chrono::steady_clock::time_point s_nextAttempt;

unsigned long long QpcMicroseconds()
{
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    const unsigned long long ticks = static_cast<unsigned long long>(now.QuadPart);
    const unsigned long long frequency = static_cast<unsigned long long>(s_qpcFrequency.QuadPart);
    // split so the multiply cannot overflow
    return (ticks / frequency) * 1000000ull + (ticks % frequency) * 1000000ull / frequency;
}

void __fastcall HookedAddBox(void *self, void *edx, const Vec3 &origin, const Vec3 &mins, const Vec3 &maxs,
    const Vec3 &angles, int r, int g, int b, int a, float duration)
{
    // Only the client's own bullet impact marker: red, alpha 127, a 4-unit cube.
    if (r == 255 && g == 0 && b == 0 && a == 127 && mins.x == -2.0f && maxs.x == 2.0f)
    {
        char line[96];
        const int length = snprintf(line, sizeof(line), "%llu\t%.3f\t%.3f\t%.3f\n", QpcMicroseconds(),
            static_cast<double>(origin.x), static_cast<double>(origin.y), static_cast<double>(origin.z));
        if (length > 0 && length < static_cast<int>(sizeof(line)))
        {
            AcquireSRWLockExclusive(&s_pendingLock);
            if (s_pending.size() + static_cast<size_t>(length) <= PendingCap)
            {
                s_pending.insert(s_pending.end(), line, line + length);
            }
            ReleaseSRWLockExclusive(&s_pendingLock);
        }
    }
    s_original(self, edx, origin, mins, maxs, angles, r, g, b, a, duration);
}

bool InModule(const void *address, HMODULE module)
{
    MEMORY_BASIC_INFORMATION info;
    return address && VirtualQuery(address, &info, sizeof(info)) == sizeof(info) &&
           info.AllocationBase == reinterpret_cast<void *>(module) && info.State == MEM_COMMIT;
}

void Install()
{
    // not every frame: GetModuleHandle takes the loader lock
    const auto now = std::chrono::steady_clock::now();
    if (now < s_nextAttempt)
    {
        return;
    }
    s_nextAttempt = now + std::chrono::milliseconds{ 500 };

    if (!GetConfig().HitregProbe())
    {
        s_done = true; // the key is off: stay out entirely
        return;
    }

    HMODULE engine = GetModuleHandleA("engine.dll");
    if (!engine || !GetModuleHandleA("client.dll"))
    {
        return; // not loaded yet (or a dedicated server, which never loads client.dll)
    }
    s_done = true;

    using CreateInterfaceFn = void *(*)(const char *, int *);
    auto factory = reinterpret_cast<CreateInterfaceFn>(
        reinterpret_cast<void *>(GetProcAddress(engine, "CreateInterface")));
    void *overlay = factory ? factory("VDebugOverlay004", nullptr) : nullptr;
    if (!overlay)
    {
        Platform::Print("hitreg probe: VDebugOverlay004 not found, staying off\n");
        return;
    }
    void **vtable = *reinterpret_cast<void ***>(overlay);
    if (!InModule(vtable, engine) || !InModule(vtable[AddBoxSlot], engine))
    {
        Platform::Print("hitreg probe: the debug overlay is not the shape expected, staying off\n");
        return;
    }

    s_file = fopen("csgo_gc/hitreg_probe.tsv", "ab");
    if (!s_file)
    {
        Platform::Print("hitreg probe: csgo_gc/hitreg_probe.tsv could not be opened, staying off\n");
        return;
    }
    QueryPerformanceFrequency(&s_qpcFrequency);
    SYSTEMTIME local;
    GetLocalTime(&local);
    fprintf(s_file, "# session %04u-%02u-%02u %02u:%02u:%02u qpc_us %llu\n# qpc_us\tx\ty\tz\n",
        local.wYear, local.wMonth, local.wDay, local.wHour, local.wMinute, local.wSecond, QpcMicroseconds());
    fflush(s_file);

    DWORD oldProtect;
    if (!VirtualProtect(&vtable[AddBoxSlot], sizeof(void *), PAGE_READWRITE, &oldProtect))
    {
        Platform::Print("hitreg probe: the vtable could not be made writable, staying off\n");
        return;
    }
    s_original = reinterpret_cast<AddBoxFn>(vtable[AddBoxSlot]);
    vtable[AddBoxSlot] = reinterpret_cast<void *>(&HookedAddBox);
    VirtualProtect(&vtable[AddBoxSlot], sizeof(void *), oldProtect, &oldProtect);
    s_installed = true;
    Platform::Print("hitreg probe: ON - client impact markers go to csgo_gc/hitreg_probe.tsv (test build)\n");
}

void Flush()
{
    const auto now = std::chrono::steady_clock::now();
    if (now < s_nextFlush)
    {
        return;
    }
    s_nextFlush = now + std::chrono::milliseconds{ 100 };

    std::vector<char> lines;
    AcquireSRWLockExclusive(&s_pendingLock);
    lines.swap(s_pending);
    ReleaseSRWLockExclusive(&s_pendingLock);
    if (!lines.empty())
    {
        fwrite(lines.data(), 1, lines.size(), s_file);
        fflush(s_file);
    }
}

} // namespace

namespace HitregProbe
{

void Update()
{
    if (!s_done)
    {
        Install();
        return;
    }
    if (s_installed)
    {
        Flush();
    }
}

} // namespace HitregProbe

#else // not the 32-bit Windows game

namespace HitregProbe
{

void Update()
{
}

} // namespace HitregProbe

#endif
