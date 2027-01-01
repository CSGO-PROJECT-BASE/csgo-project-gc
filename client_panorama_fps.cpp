#include "stdafx.h"
#include "client_panorama_fps.h"
#include "config.h"
#include "platform.h"

// See client_panorama_fps.h (3 Dec 2026).

#if defined(_WIN32) && !defined(_WIN64) && defined(_MSC_VER)

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <windows.h>

namespace ClientPanoramaFps
{

namespace
{

using CreateInterfaceFn = void *(*)(const char *, int *);
constexpr uint32_t kFindVarSlot = 16 * 4;  // ICvar::FindVar
constexpr uint32_t kSetValueSlot = 14 * 4; // ConVar::SetValue(const char *)
constexpr int kFcvarDevelopmentOnly = 1 << 1;
constexpr int kFcvarHidden = 1 << 4;

// The 32-bit CS:GO ConVar: name at 12, help at 16, flags at 20, m_pParent at
// 28, default text at 32, the parent's value text at 36.
// 3 Dec 2026, second try: the engine's own threading and Panorama settings
// that are development-only in this build ("Unknown command" in the console).
// Each one found is logged with its value and made usable in the console, so
// the FPS benchmark can try them one at a time.
const char *const kNames[] = { "@panorama_max_fps", "@panorama_max_overlay_fps", "@panorama_max_oof_overlay_up_fps",
    "@panorama_experimental_overdraw_prevention", "@panorama_use_backbuffer_directly",
    "@panorama_cache_command_list_repaint_threshold", "@panorama_cache_command_list_size_threshold",
    "@panorama_min_comp_layer_cache_cost", "@panorama_disable_layer_cache", "@panorama_suspend_paint", "pan_asynctext",
    "panorama_max_fps", "r_threaded_particles", "r_threadeddetailprops", "r_queued_ropes", "r_queued_post_processing",
    "r_threaded_shadow_clip", "r_brush_queue_mode", "studio_queue_mode", "host_thread_mode", "occlusion_test_async",
    "host_threaded_sound", "cl_threaded_init", "mat_queue_priority", "mat_queue_mode_force_allow", "cl_threaded_bone_setup",
    "snd_mix_async", "mat_queue_mode", "r_drawtracers_firstperson", "cl_csm_enabled", "r_dynamic" };
constexpr int kCount = static_cast<int>(sizeof(kNames) / sizeof(kNames[0]));
bool s_reported[kCount];
bool s_set;
void *s_cvars;
DWORD s_firstCall;
DWORD s_lastLook;

bool ReadWord(uintptr_t at, uint32_t &out)
{
    __try
    {
        out = *reinterpret_cast<const volatile uint32_t *>(at);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

std::string ReadText(uintptr_t at)
{
    std::string out;
    for (int i = 0; i < 300; i++)
    {
        uint32_t word = 0;
        if (!ReadWord((at + i) & ~uintptr_t{ 3 }, word))
        {
            break;
        }
        const char c = static_cast<char>((word >> (8 * ((at + i) & 3))) & 0xFF);
        if (c == '\0')
        {
            break;
        }
        out.push_back(c);
    }
    return out;
}

void WriteFlags(int *at, int flags)
{
    __try
    {
        *at = flags;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
}

uintptr_t Field(void *object, uint32_t offset)
{
    uint32_t word = 0;
    return ReadWord(reinterpret_cast<uintptr_t>(object) + offset, word) ? word : 0;
}

// Finds the menu's own frame limit setting and makes it usable from the console.
void Look()
{
    if (!s_cvars)
    {
        HMODULE vstdlib = GetModuleHandleA("vstdlib.dll");
        auto factory = vstdlib ? reinterpret_cast<CreateInterfaceFn>(reinterpret_cast<void *>(GetProcAddress(vstdlib, "CreateInterface")))
                               : nullptr;
        s_cvars = factory ? factory("VEngineCvar007", nullptr) : nullptr;
        if (!s_cvars)
        {
            return;
        }
    }
    using FindVarFn = void *(__thiscall *)(void *, const char *);
    using SetValueFn = void(__thiscall *)(void *, const char *);
    FindVarFn findVar = *reinterpret_cast<FindVarFn *>(*reinterpret_cast<uint8_t **>(s_cvars) + kFindVarSlot);
    for (int i = 0; i < kCount; i++)
    {
        if (s_reported[i])
        {
            continue;
        }
        void *var = findVar(s_cvars, kNames[i]);
        if (!var || ReadText(Field(var, 12)) != kNames[i])
        {
            continue; // not registered yet
        }
        s_reported[i] = true;
        void *parent = reinterpret_cast<void *>(Field(var, 28));
        const int flags = static_cast<int>(Field(var, 20));
        Platform::Print("panorama fps: %s is \"%s\" (default \"%s\", flags 0x%X): %s\n", kNames[i],
            parent ? ReadText(Field(parent, 36)).c_str() : "?", ReadText(Field(var, 32)).c_str(), static_cast<unsigned>(flags),
            ReadText(Field(var, 16)).c_str());

        // Visible in the console from now on, so it can be tried by hand.
        WriteFlags(reinterpret_cast<int *>(static_cast<uint8_t *>(var) + 20), flags & ~(kFcvarDevelopmentOnly | kFcvarHidden));

        const int wanted = GetConfig().PanoramaMaxFps();
        if (i == 0 && wanted > 0 && !s_set && false)
        {
            char value[16];
            _snprintf_s(value, sizeof(value), _TRUNCATE, "%d", wanted);
            SetValueFn setValue = *reinterpret_cast<SetValueFn *>(*reinterpret_cast<uint8_t **>(var) + kSetValueSlot);
            setValue(var, value);
            s_set = true;
            Platform::Print("panorama fps: panorama_max_fps set to %s (\"panorama_max_fps\" in config.txt)\n", value);
        }
    }
}

} // namespace

// Called every tick until that setting is found, then sets it from config.txt.
void Update()
{
    const DWORD now = GetTickCount();
    if (s_firstCall == 0)
    {
        s_firstCall = now ? now : 1;
    }
    static bool s_missingSaid = false;
    if (now - s_firstCall > 120000 && !s_missingSaid)
    {
        s_missingSaid = true;
        for (int i = 0; i < kCount; i++)
        {
            if (!s_reported[i])
            {
                Platform::Print("panorama fps: %s not found\n", kNames[i]);
            }
        }
    }
    if (now - s_firstCall > 120000 || now - s_lastLook < 1000)
    {
        return;
    }
    s_lastLook = now;
    bool all = true;
    for (bool reported : s_reported)
    {
        all = all && reported;
    }
    if (!all)
    {
        Look();
    }
}

} // namespace ClientPanoramaFps

#else

namespace ClientPanoramaFps
{
void Update()
{
}
} // namespace ClientPanoramaFps

#endif
