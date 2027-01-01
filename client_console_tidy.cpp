#include "stdafx.h"
#include "client_console_tidy.h"
#include "platform.h"

// See client_console_tidy.h (14 Nov 2026).
//
// HOW. The engine's ICvar (vstdlib.dll, VEngineCvar007) FindVar finds each
// cvar by name, hidden ones included (only the console refuses those). The
// 32-bit CS:GO ConCommandBase has its name at +12 and its flags at +20, the
// same layout client_progress.cpp and refund.cpp use; the name is read back
// before anything is written. ConVar::m_pParent is at +28: a cvar made in two
// DLLs (client and server) has one parent, which is the one the config writer
// asks, so the mark comes off the parent too.
//
// tr_best_course_time and tr_completed_training live in server.dll, which the
// game loads at start-up too. Each name is tried every quarter second for up
// to a minute; a cvar never found is simply left alone.

#if defined(_WIN32) && !defined(_WIN64) && defined(_MSC_VER)

#include <chrono>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <windows.h>

namespace ClientConsoleTidy
{

namespace
{

using Clock = std::chrono::steady_clock;

constexpr uint32_t kFindVarSlot = 16 * 4; // ICvar::FindVar
constexpr int kNameOffset = 12;
constexpr int kFlagsOffset = 20;
constexpr int kParentOffset = 28;
constexpr int kFcvarArchive = 1 << 7;

const char *const kNames[] = {
    "cl_thirdperson",
    "tr_best_course_time",
    "tr_completed_training",
    "weapon_accuracy_logging",
    "viewmodel_presetpos",
};
constexpr int kCount = static_cast<int>(sizeof(kNames) / sizeof(kNames[0]));

bool s_handled[kCount];
int s_left = kCount;
void *s_cvars;
bool s_started;
Clock::time_point s_giveUpAt;
Clock::time_point s_nextTry;

bool Readable(const void *p, size_t size)
{
    return p && !IsBadReadPtr(p, size);
}

bool NameIs(void *var, const char *name)
{
    if (!Readable(var, kParentOffset + 4))
    {
        return false;
    }
    const char *found = *reinterpret_cast<const char **>(static_cast<uint8_t *>(var) + kNameOffset);
    const size_t length = std::strlen(name) + 1;
    return Readable(found, length) && std::memcmp(found, name, length) == 0;
}

// Takes the mark off one cvar. True when the cvar was found (whether or not
// it still had the mark).
bool Unmark(const char *name)
{
    using FindVarFn = void *(__thiscall *)(void *, const char *);
    FindVarFn findVar = *reinterpret_cast<FindVarFn *>(*reinterpret_cast<uint8_t **>(s_cvars) + kFindVarSlot);
    void *var = findVar(s_cvars, name);
    if (!NameIs(var, name))
    {
        return false;
    }
    void *parent = *reinterpret_cast<void **>(static_cast<uint8_t *>(var) + kParentOffset);
    bool changed = false;
    for (void *target : { var, parent })
    {
        if (target != var && (target == nullptr || !NameIs(target, name)))
        {
            continue;
        }
        int &flags = *reinterpret_cast<int *>(static_cast<uint8_t *>(target) + kFlagsOffset);
        if (flags & kFcvarArchive)
        {
            flags &= ~kFcvarArchive;
            changed = true;
        }
    }
    Platform::Print("console tidy: %s %s\n", name,
                    changed ? "is no longer saved to config.cfg" : "was already not saved to config.cfg");
    return true;
}

} // namespace

// Hides a few console commands and settings that only made noise in the console.
void Update()
{
    if (s_left == 0)
    {
        return;
    }
    const auto now = Clock::now();
    if (!s_started)
    {
        s_started = true;
        s_giveUpAt = now + std::chrono::seconds{ 60 };
    }
    if (now < s_nextTry)
    {
        return;
    }
    s_nextTry = now + std::chrono::milliseconds{ 250 };
    if (now > s_giveUpAt)
    {
        for (int i = 0; i < kCount; ++i)
        {
            if (!s_handled[i])
            {
                Platform::Print("console tidy: %s not found in a minute; left alone\n", kNames[i]);
            }
        }
        s_left = 0;
        return;
    }
    if (!s_cvars)
    {
        HMODULE vstdlib = GetModuleHandleA("vstdlib.dll");
        using CreateInterfaceFn = void *(*)(const char *, int *);
        auto factory = vstdlib
                           ? reinterpret_cast<CreateInterfaceFn>(reinterpret_cast<void *>(GetProcAddress(vstdlib, "CreateInterface")))
                           : nullptr;
        s_cvars = factory ? factory("VEngineCvar007", nullptr) : nullptr;
        if (!s_cvars)
        {
            return;
        }
    }
    for (int i = 0; i < kCount; ++i)
    {
        if (!s_handled[i] && Unmark(kNames[i]))
        {
            s_handled[i] = true;
            --s_left;
        }
    }
}

} // namespace ClientConsoleTidy

#else

namespace ClientConsoleTidy
{
void Update()
{
}
} // namespace ClientConsoleTidy

#endif
