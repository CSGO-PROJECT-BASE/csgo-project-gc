#include "stdafx.h"
#include "client_quit_timer.h"
#include "quit_timer_rules.h"
#include "client_clean_exit.h"
#include "client_freeze_watch.h"
#include "config.h"
#include "platform.h"

// See client_quit_timer.h.
//
// filesystem_stdio.dll (sha256 5e08bb548c05..., image base 0x10000000), read
// 29 Dec 2026. The engine hands config.cfg to IFileSystem::AsyncWrite at the
// very start of its shut down and nothing after that waits for it before the
// file system's own Shutdown, one of the last steps.
//
// "Finish all writes" is entry 47 (+BCh) of the VFileSystem017 table,
// 0x10013420. It starts:
//   56                    push esi
//   8B F1                 mov esi,ecx
//   83 BE C8 00 00 00 00  cmp [esi+C8h],0     the pool of the writer thread
//   74 32                 je out
//   83 3D [count] 00      cmp [count],0       writes and appends not finished
//   74 29                 je out
//   B9 [mutex] FF 15 ...  lock, then the pool's "run everything" (+44h)
// The count goes up as a write is made (0x100126A1, 0x10012A85) and down when
// it is thrown away after the file was closed (0x10012848, 0x100128C8,
// 0x10012BF3).
//
// With writes waiting, that function stops the writer thread first and waits
// for its answer WITHOUT a time limit (vstdlib 0x1000A69B), so on a stuck disk
// it would be a freeze of its own. So the count is watched here, with a limit,
// and the function is called once the count is 0, when it returns from its own
// second check without locking or waiting. Should another thread hand over a
// write in that very moment, it is finished too.

#if defined(_WIN32) && !defined(_WIN64)

#include <atomic>
#include <cstring>
#include <windows.h>

namespace ClientQuitTimer
{

namespace
{

constexpr int kFinishWritesSlot = 47;

using CreateInterfaceFn = void *(__cdecl *)(const char *name, int *returnCode);
using FinishWritesFn = void(__thiscall *)(void *self);

void *s_fileSystem;           // set last, once the two below are
FinishWritesFn s_finishWrites;
volatile const int *s_count;  // writes not finished
bool s_looked;
uint64_t s_budgetMs = QuitTimer::kSavingLimitMs; // shared by both waits
std::atomic<uint64_t> s_startedAt; // 0 = no timer
bool s_ended;                 // the watch thread only

bool Readable(const void *address, size_t size)
{
    MEMORY_BASIC_INFORMATION info;
    if (!address || !VirtualQuery(address, &info, sizeof(info)) || info.State != MEM_COMMIT
        || (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
    {
        return false;
    }
    const uintptr_t end = reinterpret_cast<uintptr_t>(info.BaseAddress) + info.RegionSize;
    return reinterpret_cast<uintptr_t>(address) + size <= end;
}

// Main thread, once. False if anything differs from the file described above.
bool FindSaving()
{
    if (s_looked)
    {
        return s_fileSystem != nullptr;
    }
    s_looked = true;
    HMODULE module = GetModuleHandleA("filesystem_stdio.dll");
    auto factory = module
        ? reinterpret_cast<CreateInterfaceFn>(reinterpret_cast<void *>(GetProcAddress(module, "CreateInterface")))
        : nullptr;
    void *object = factory ? factory("VFileSystem017", nullptr) : nullptr;
    void **table = Readable(object, sizeof(void *)) ? *reinterpret_cast<void ***>(object) : nullptr;
    if (!Readable(table, (kFinishWritesSlot + 1) * sizeof(void *)))
    {
        return false;
    }
    static const uint8_t kStart[] = { 0x56, 0x8B, 0xF1, 0x83, 0xBE, 0xC8, 0x00, 0x00, 0x00, 0x00, 0x74, 0x32, 0x83, 0x3D };
    static const uint8_t kAfterCount[] = { 0x00, 0x74, 0x29, 0xB9 };
    const uint8_t *code = static_cast<const uint8_t *>(table[kFinishWritesSlot]);
    if (!Readable(code, 22) || memcmp(code, kStart, sizeof(kStart)) != 0
        || memcmp(code + 18, kAfterCount, sizeof(kAfterCount)) != 0)
    {
        return false;
    }
    uintptr_t count;
    memcpy(&count, code + 14, 4);
    // the count and the function are both the file's own
    const uintptr_t base = reinterpret_cast<uintptr_t>(module);
    const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
    const uintptr_t end = base + nt->OptionalHeader.SizeOfImage;
    const uintptr_t at = reinterpret_cast<uintptr_t>(code);
    if (at < base || at >= end || count < base || count + 4 > end || !Readable(reinterpret_cast<const void *>(count), 4))
    {
        return false;
    }
    // The watch thread reads the count while the game closes: the file stays
    // loaded until the process ends.
    HMODULE pinned = nullptr;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_PIN, "filesystem_stdio.dll", &pinned) || pinned != module)
    {
        return false;
    }
    s_count = reinterpret_cast<volatile const int *>(count);
    s_finishWrites = reinterpret_cast<FinishWritesFn>(table[kFinishWritesSlot]);
    s_fileSystem = object;
    return true;
}

// Main thread, after FindSaving said yes. Written: every file is written, as
// far as the game's own count can tell.
QuitTimer::Saving FinishSaving(int &firstCount)
{
    const QuitTimer::Saving saving = QuitTimer::WaitForSaving([] { return *s_count; }, [] { return GetTickCount64(); },
        [] { Sleep(1); }, s_budgetMs, firstCount);
    if (saving == QuitTimer::Saving::Written)
    {
        s_finishWrites(s_fileSystem);
    }
    return saving;
}

} // namespace

// Main thread, straight after ClientCleanExit::GcClosed().
void GcClosed()
{
    QuitTimer::Facts facts;
    facts.switchedOn = GetConfig().QuitTimer();
    facts.realQuit = ClientCleanExit::QuittingToDesktop();
    facts.onMainThread = ClientFreezeWatch::OnMainThread();
    facts.watchRunning = ClientFreezeWatch::Running();
    if (facts.switchedOn && facts.realQuit)
    {
        facts.canReadSaving = FindSaving();
    }
    if (const char *whyNot = QuitTimer::WhyNot(facts))
    {
        Platform::Print("quit timer: not used: %s\n", whyNot);
        return;
    }
    const uint64_t before = GetTickCount64();
    int firstCount = 0;
    const QuitTimer::Saving saving = FinishSaving(firstCount);
    if (saving == QuitTimer::Saving::CountNotUsable)
    {
        Platform::Print("quit timer: not used: the game's count of unfinished files is below 0 (first count %d); the game closes as before\n",
            firstCount);
        return;
    }
    if (saving == QuitTimer::Saving::StillWriting)
    {
        Platform::Print("quit timer: not used: %d files still being written after %llu ms (first count %d); the game closes as before\n",
            *s_count, static_cast<unsigned long long>(GetTickCount64() - before), firstCount);
        return;
    }
    const uint64_t now = GetTickCount64();
    Platform::Print("quit timer: everything saved (waited %llu ms, first count %d); the game is ended if closing takes over %llu s more\n",
        static_cast<unsigned long long>(now - before), firstCount, static_cast<unsigned long long>(QuitTimer::kEndAfterMs / 1000));
    s_startedAt.store(now ? now : 1);
}

bool SavedBeforeCleanExit()
{
    // Switched off, or a file system that is not the one expected: as before.
    if (!GetConfig().QuitTimer() || !ClientFreezeWatch::OnMainThread() || !FindSaving())
    {
        return true;
    }
    int firstCount = 0;
    const QuitTimer::Saving saving = FinishSaving(firstCount);
    if (saving == QuitTimer::Saving::CountNotUsable)
    {
        // The count says nothing, so this wait is not used: as before.
        Platform::Print("quit timer: the wait before the clean exit is not used: the count of unfinished files is below 0 (first count %d)\n",
            firstCount);
    }
    return saving != QuitTimer::Saving::StillWriting;
}

// The freeze watch's thread, every look (10 ms).
void Tick()
{
    const uint64_t startedAt = s_startedAt.load();
    if (!startedAt || s_ended)
    {
        return;
    }
    const uint64_t now = GetTickCount64();
    if (!QuitTimer::TimeToEnd(startedAt, now, *s_count))
    {
        return;
    }
    s_ended = true;
    // gc_log.txt is flushed after every line (platform_windows.cpp).
    Platform::Print("quit timer: USED: the game was still closing %.1f s after everything was saved, so it ends here\n",
        static_cast<double>(now - startedAt) / 1000.0);
    TerminateProcess(GetCurrentProcess(), 0);
}

} // namespace ClientQuitTimer

#else

namespace ClientQuitTimer
{
void GcClosed()
{
}
bool SavedBeforeCleanExit()
{
    return true;
}
void Tick()
{
}
} // namespace ClientQuitTimer

#endif
