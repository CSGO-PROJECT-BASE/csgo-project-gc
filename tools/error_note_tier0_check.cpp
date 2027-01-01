// Desk check for the early fatal error listener (22 Dec 2026), against the
// game's real bin\tier0.dll. 32-bit only. Loads tier0.dll from the folder
// given and checks, with a response policy that answers "carry on" so nothing
// is ended:
//   1. a listener registered first hears an error-level line;
//   2. after Push(false, true), the engine's call at Sys_Init, it does not;
//      one registered again after it does, once;
//   3. after Pop the first state's listener hears lines again.
// Build: cl /nologo /EHsc error_note_tier0_check.cpp   Run: error_note_tier0_check.exe "C:\CSGO Project\bin"
#include <windows.h>
#include <cstdio>
#include <string>

struct Context { int channel, flags, severity; unsigned color; };

class Listener
{
public:
    int errors = 0;
    virtual void Log(const Context *c, const char *) { if (c && c->severity == 3) ++errors; }
};

class CarryOn
{
public:
    virtual int OnLog(const Context *) { return 0; } // LR_CONTINUE
};

static int s_failed;
static void Check(bool ok, const char *what) { std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what); if (!ok) ++s_failed; }

// Small program that checks the memory note against the game's real tier0.dll.
int main(int argc, char **argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 2) { std::printf("give the game's bin folder\n"); return 2; }
    SetDllDirectoryA(argv[1]);
    HMODULE t = LoadLibraryA((std::string(argv[1]) + "\\tier0.dll").c_str());
    if (!t) { std::printf("tier0.dll not loaded (%lu)\n", GetLastError()); return 2; }
    using Reg = void(__cdecl *)(void *);
    using Push = void(__cdecl *)(bool, bool);
    using Pop = void(__cdecl *)(bool);
    using Policy = void(__cdecl *)(void *);
    using Chan = int(__cdecl *)(const char *, void *, int, int, unsigned);
    using Direct = int(__cdecl *)(int, int, unsigned, const char *);
    auto reg = (Reg)GetProcAddress(t, "LoggingSystem_RegisterLoggingListener");
    auto push = (Push)GetProcAddress(t, "LoggingSystem_PushLoggingState");
    auto pop = (Pop)GetProcAddress(t, "LoggingSystem_PopLoggingState");
    auto policy = (Policy)GetProcAddress(t, "LoggingSystem_SetLoggingResponsePolicy");
    auto chan = (Chan)GetProcAddress(t, "LoggingSystem_RegisterLoggingChannel");
    auto direct = (Direct)GetProcAddress(t, "LoggingSystem_LogDirect");
    if (!reg || !push || !pop || !policy || !chan || !direct) { std::printf("exports missing\n"); return 2; }

    static CarryOn carryOn;
    static Listener early, late;
    std::printf("loaded\n");
    policy(&carryOn);
    std::printf("policy set\n");
    const int channel = chan("ErrorNoteCheck", nullptr, 0, 0, 0xFFFFFFFFu);
    std::printf("channel %d\n", channel);
    reg(&early);
    std::printf("registered\n");
    direct(channel, 3, 0xFFFFFFFFu, "first state error\n");
    Check(early.errors == 1, "listener registered at start-up hears an error in the first state");

    push(false, true);
    policy(&carryOn); // the new state has the default policy, which would abort
    direct(channel, 3, 0xFFFFFFFFu, "engine state error\n");
    Check(early.errors == 1, "after the engine's Push(false, true) the start-up listener is not called");
    reg(&late);
    direct(channel, 3, 0xFFFFFFFFu, "engine state error 2\n");
    Check(late.errors == 1 && early.errors == 1, "registered again in the engine's state: heard once, no double");
    direct(channel, 2, 0xFFFFFFFFu, "a warning\n");
    Check(late.errors == 1, "a warning is not an error");
    pop(false);
    direct(channel, 3, 0xFFFFFFFFu, "first state again\n");
    Check(early.errors == 2 && late.errors == 1, "after Pop the first state's listener hears again");
    std::printf(s_failed ? "FAILED: %d\n" : "ALL PASS\n", s_failed);
    return s_failed ? 1 : 0;
}
