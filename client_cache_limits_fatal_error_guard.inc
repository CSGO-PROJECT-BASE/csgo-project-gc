// Part of client_cache_limits.cpp: pulled into that file by #include, in the order written there.
// Not built on its own and not in CMakeLists.txt.
//
// THE FATAL ERROR GUARD.
// Not a cache: lives here because it is put in from the same every-five-seconds check.
// A fatal error raised on the drawing thread or a worker used to freeze the game for good.
// Now it is written to gc_log.txt and the game closes. GameFatalError,
// ApplyFatalErrorGuard, and the test-only csgo_gc/fatal_test.txt.

// A FATAL ERROR FROM THE DRAWING THREAD FROZE THE GAME FOR GOOD (6 Dec 2026).
// The engine's logging listener turns any error-level message into
// Sys_Error (engine.dll+2948A8 -> engine.dll+293B70), which minimises the
// game window (ShowWindow) before showing the error box. From the material
// system's drawing thread that needs the main thread, which is waiting for
// the drawing thread: nothing ever moves again and the game has to be ended
// in Task Manager, with no error shown and nothing in any log. That is how
// the decal limit bug (client_stickers.cpp, RaiseDecalBudget) looked to
// players. So the call goes into the GC first: the error's text is written
// to gc_log.txt, and off the main thread the game is closed straight away
// (the launcher then writes its crash report with the end of gc_log.txt),
// instead of freezing. On the main thread the engine's own Sys_Error runs
// as before.
//   2948A2  57                push edi            ; the message
//   2948A3  68 xx xx xx xx    push offset "%s"
//   2948A8  E8 xx xx xx xx    call Sys_Error
//   2948AD  83 C4 08          add esp, 8
// The 10 bytes from 2948A3 become a call into csgc.dll and 5 NOPs; the
// thunk leaves one extra stack slot so the add esp, 8 still balances.
constexpr uint32_t kSysErrorPushRva = 0x2948A3;
constexpr uint32_t kSysErrorRva = 0x293B70;
constexpr uint32_t kPercentSRva = 0x46FE0C;
uintptr_t s_sysError;
uintptr_t s_percentS;
bool s_fatalTried;
using InMainThreadFn = bool (*)();
InMainThreadFn s_inMainThread;

void __cdecl GameFatalError(const char *text)
{
    const bool onMain = s_inMainThread ? s_inMainThread() : true;
    const char *message = text ? text : "(no text)";
    const size_t length = strlen(message);
    Platform::Print("FATAL: the game hit a fatal error on its %s thread: %s%s", onMain ? "main" : "drawing or worker", message,
        (length && message[length - 1] == '\n') ? "" : "\n");
    if (!onMain)
    {
        Platform::Print("FATAL: closing the game now; showing this error from that thread would freeze the game for good\n");
        Sleep(300);
        TerminateProcess(GetCurrentProcess(), 0xC0000409); // a "fast fail" code, so the launcher writes its GAME CRASH report with the end of gc_log.txt
    }
    using SysErrorFn = void(__cdecl *)(const char *, ...);
    reinterpret_cast<SysErrorFn>(s_sysError)(reinterpret_cast<const char *>(s_percentS), message);
}

__declspec(naked) void GameFatalErrorThunk()
{
    __asm
    {
        pop eax
        push 0
        push eax
        push dword ptr [esp + 8]
        call GameFatalError
        add esp, 4
        ret
    }
}

// TEST ONLY: csgo_gc/fatal_test.txt makes a worker thread raise a fatal
// error 90 seconds after start-up, to check that the game closes with the
// message in gc_log.txt instead of freezing.
DWORD WINAPI FatalTestThread(void *)
{
    Sleep(90000);
    using ErrorFn = void(__cdecl *)(const char *, ...);
    ErrorFn error = reinterpret_cast<ErrorFn>(reinterpret_cast<void *>(GetProcAddress(GetModuleHandleA("tier0.dll"), "Error")));
    if (error)
    {
        error("Fatal error guard test from a worker thread (csgo_gc/fatal_test.txt)\n");
    }
    return 0;
}

// Puts a guard on the engine's fatal error call, so a full cache is written down
// before the game stops.
void ApplyFatalErrorGuard()
{
    if (s_fatalTried)
    {
        return;
    }
    HMODULE engine = GetModuleHandleA("engine.dll");
    HMODULE tier0 = GetModuleHandleA("tier0.dll");
    if (!engine || !tier0)
    {
        return;
    }
    s_fatalTried = true;
    s_inMainThread = reinterpret_cast<InMainThreadFn>(reinterpret_cast<void *>(GetProcAddress(tier0, "ThreadInMainThread")));
    uint8_t *base = reinterpret_cast<uint8_t *>(engine);
    uint8_t *site = base + kSysErrorPushRva;
    const uint32_t percentS = reinterpret_cast<uint32_t>(base + kPercentSRva);
    const int32_t sysRel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(base + kSysErrorRva) - (reinterpret_cast<uintptr_t>(site) + 10));
    if (!ReadableBytes(site - 7, 20) || memcmp(site - 7, "\x83\x7E\x08\x03\x75\x0E\x57\x68", 8) != 0 ||
        memcmp(site + 1, &percentS, 4) != 0 || site[5] != 0xE8 || memcmp(site + 6, &sysRel, 4) != 0 ||
        memcmp(site + 10, "\x83\xC4\x08", 3) != 0 || memcmp(base + kPercentSRva, "%s", 3) != 0 || !s_inMainThread)
    {
        Platform::Print("caches: the engine's fatal error call is not as expected; a fatal error on the drawing thread can still freeze the game\n");
        return;
    }
    s_sysError = reinterpret_cast<uintptr_t>(base + kSysErrorRva);
    s_percentS = percentS;
    DWORD old = 0;
    if (!VirtualProtect(site, 10, PAGE_EXECUTE_READWRITE, &old))
    {
        return;
    }
    const int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&GameFatalErrorThunk) - (reinterpret_cast<uintptr_t>(site) + 5));
    uint8_t patch[10] = { 0xE8, 0, 0, 0, 0, 0x90, 0x90, 0x90, 0x90, 0x90 };
    memcpy(patch + 1, &rel, 4);
    memcpy(site, patch, sizeof(patch));
    VirtualProtect(site, 10, old, &old);
    FlushInstructionCache(GetCurrentProcess(), site, 10);
    Platform::Print("caches: a fatal error on the drawing thread now closes the game with the error in gc_log.txt, instead of freezing it (engine + 0x%X)\n",
        kSysErrorPushRva);
    if (GetFileAttributesA("csgo_gc/fatal_test.txt") != INVALID_FILE_ATTRIBUTES)
    {
        Platform::Print("caches: TEST: a fatal error will be raised from a worker thread in 90 seconds (csgo_gc/fatal_test.txt)\n");
        HANDLE thread = CreateThread(nullptr, 0, &FatalTestThread, nullptr, 0, nullptr);
        if (thread)
        {
            CloseHandle(thread);
        }
    }
}
