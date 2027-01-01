#include "stdafx.h"
#include "client_scope_size.h"

// See client_scope_size.h. When the frame may be put right is in scope_size_rules.h.

#if defined(_WIN32) && !defined(_WIN64) && defined(_MSC_VER)

#include "config.h"
#include "platform.h"
#include "scope_size_rules.h"

#include <windows.h>

#include <cstdint>
#include <cstring>

namespace ClientScopeSize
{

namespace
{

// ---- what we know of client.dll (steam.inf 1575), all read from the file itself ----------------------
// + 0x4BDB10  the scope's "load the look" routine. At + 0x4BDB53 it asks the surface for the screen's size
//             and gives the frame place 0,0 and that size, through the window system. Both objects' addresses
//             are taken from this code, so we use the very same two.
// + 0x20AF16  one of 146 places that ask the HUD for a part by name; the HUD object's address is taken here.
// + 0x2D3A40  that search: the HUD's list of parts is at + 0x1C, how many at + 0x28. We walk the list
//             ourselves and know the scope by its function tables, because the search writes an error in the
//             console when it finds nothing.
constexpr uintptr_t kSetSizeCode = 0x4BDB53;
constexpr uintptr_t kSurfaceAt = 0x4BDB55;
constexpr uintptr_t kPanelsAt = 0x4BDB71;
constexpr uintptr_t kHudUse = 0x20AF16;
constexpr uintptr_t kFindPart = 0x2D3A40;
constexpr uintptr_t kScopeTable = 0xC44398;     // the scope's function table as a window
constexpr uintptr_t kScopePartTable = 0xC446E8; // and as a part of the HUD
constexpr uintptr_t kPartInScope = 0x154;       // where the HUD part sits inside the scope
constexpr uintptr_t kHandle = 0x0E6140;         // window function 0: its handle

constexpr int kListAt = 0x1C;
constexpr int kCountAt = 0x28;
constexpr int kMostParts = 512;

// mov ecx,[surface] / lea edx,[ebp+8] / push / lea edx,[ebp-8] / push / mov eax,[ecx] / call [eax+0B0h]
const uint8_t kAsk[16] = { 0x8D, 0x55, 0x08, 0x52, 0x8D, 0x55, 0xF8, 0x52, 0x8B, 0x01, 0xFF, 0x90, 0xB0, 0x00, 0x00, 0x00 };
// push 0 / push 0 / call [eax] / push eax / mov ecx,esi / call [edi+8]
const uint8_t kPlace[12] = { 0x6A, 0x00, 0x6A, 0x00, 0xFF, 0x10, 0x50, 0x8B, 0xCE, 0xFF, 0x57, 0x08 };
// push ebx / push [ebp-0Ch] / mov eax,[ecx] / mov edi,[esi] / call [eax] / push eax / mov ecx,esi / call [edi+10h]
const uint8_t kSize[16] = { 0x53, 0xFF, 0x75, 0xF4, 0x8B, 0x01, 0x8B, 0x3E, 0xFF, 0x10, 0x50, 0x8B, 0xCE, 0xFF, 0x57, 0x10 };
const uint8_t kFindBytes[32] = { 0x55, 0x8B, 0xEC, 0x53, 0x8B, 0x5D, 0x08, 0x56, 0x57, 0x8B, 0xF9, 0x33, 0xF6, 0x39, 0x77, 0x28,
                                 0x7E, 0x1E, 0x8B, 0x47, 0x1C, 0x8B, 0x0C, 0xB0, 0x8B, 0x01, 0xFF, 0x50, 0x30, 0x8B, 0xD3, 0x8B };
const uint8_t kHandleBytes[4] = { 0x8B, 0x41, 0x4C, 0xC3 }; // mov eax,[ecx+4Ch] / ret

// ---- the window system (vgui2.dll) and the surface (vguimatsurface.dll) ------------------------------
constexpr int kSetPos = 2, kGetPos = 3, kSetSize = 4, kGetSize = 5;
constexpr int kScreenSize = 44, kScreenSizeSwapped = 141;
// The surface's answer is the size of what is being drawn into (or a swapped size). The window's own size
// comes from the engine: VEngineClient014 function 5 (engine.dll + 0xB63E0), context function + 0x1C0.
constexpr int kWindowSize = 5;
const uint8_t kWindowStart[5] = { 0x55, 0x8B, 0xEC, 0x8B, 0x0D };
// from + 9: push esi / mov eax,[ecx] / call [eax+1CCh] / ... / push [ebp+0Ch] / mov eax,[esi] / mov ecx,esi /
// push [ebp+8] / call [eax+1C0h]
const uint8_t kWindowRest[38] = { 0x56, 0x8B, 0x01, 0xFF, 0x90, 0xCC, 0x01, 0x00, 0x00, 0x8B, 0xF0, 0x85, 0xF6,
                                  0x74, 0x07, 0x8B, 0x06, 0x8B, 0xCE, 0xFF, 0x50, 0x08, 0xFF, 0x75, 0x0C, 0x8B,
                                  0x06, 0x8B, 0xCE, 0xFF, 0x75, 0x08, 0xFF, 0x90, 0xC0, 0x01, 0x00, 0x00 };
// vgui2: push ebp / mov ebp,esp / mov ecx,[ebp+8] / push / push / mov eax,[ecx] / call [eax + n] / pop / ret 0Ch
const uint8_t kPanelCall[13] = { 0x55, 0x8B, 0xEC, 0x8B, 0x4D, 0x08, 0xFF, 0x75, 0x10, 0xFF, 0x75, 0x0C, 0x8B };
const uint8_t kScreenBytes[8] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x08, 0x80, 0xB9 };
const uint8_t kSwappedBytes[7] = { 0x8A, 0x81, 0x6C, 0x03, 0x01, 0x00, 0xC3 }; // mov al,[ecx+1036Ch] / ret

using TwoInFn = void(__thiscall *)(void *panels, uint32_t handle, int a, int b);
using TwoOutFn = void(__thiscall *)(void *panels, uint32_t handle, int &a, int &b);
using ScreenFn = void(__thiscall *)(void *surfaceOrEngine, int &wide, int &tall);
using YesNoFn = bool(__thiscall *)(void *object);
using HandleFn = uint32_t(__thiscall *)(void *window);

enum class State
{
    NotLooked,
    Ready,
    Off
};

State s_state = State::NotLooked;
const uint8_t *s_client;
void **s_surfaceAt; // the game's own variables: they hold the two objects
void **s_panelsAt;
const uint8_t *s_hud;
void *s_engine;
bool s_callsChecked;

template <typename T>
T Read(const uint8_t *place)
{
    T value;
    memcpy(&value, place, sizeof(value));
    return value;
}

void **TableOf(void *object)
{
    return *static_cast<void ***>(object);
}

// Everything in client.dll we lean on, byte for byte.
bool ClientIsKnown()
{
    const uint8_t *code = s_client + kSetSizeCode;
    if (memcmp(code + 6, kAsk, sizeof(kAsk)) || memcmp(code + 0x2C, kPlace, sizeof(kPlace)) ||
        memcmp(code + 0x41, kSize, sizeof(kSize)) || memcmp(s_client + kFindPart, kFindBytes, sizeof(kFindBytes)) ||
        memcmp(s_client + kHandle, kHandleBytes, sizeof(kHandleBytes)) || s_client[kHudUse] != 0xB9 ||
        s_client[kHudUse + 5] != 0xE8 ||
        Read<int32_t>(s_client + kHudUse + 6) != static_cast<int32_t>(kFindPart - (kHudUse + 10)) ||
        Read<const uint8_t *>(s_client + kScopeTable) != s_client + kHandle)
    {
        return false;
    }
    s_surfaceAt = Read<void **>(s_client + kSurfaceAt);
    s_panelsAt = Read<void **>(s_client + kPanelsAt);
    s_hud = Read<const uint8_t *>(s_client + kHudUse + 1);
    return true;
}

// The functions we call are the ones we have read, in both objects. Asked once, when both are there.
bool CallsAreKnown(void *surface, void *panels)
{
    void **table = TableOf(panels);
    const uint8_t inner[4] = { 0x28, 0x2C, 0x30, 0x34 };
    for (int i = 0; i < 4; i++)
    {
        const uint8_t *call = static_cast<const uint8_t *>(table[kSetPos + i]);
        if (memcmp(call, kPanelCall, sizeof(kPanelCall)) || call[14] != 0xFF || call[15] != 0x50 || call[16] != inner[i])
        {
            return false;
        }
    }
    table = TableOf(surface);
    return !memcmp(table[kScreenSize], kScreenBytes, sizeof(kScreenBytes)) &&
           !memcmp(table[kScreenSizeSwapped], kSwappedBytes, sizeof(kSwappedBytes));
}

// Finds what the sniper scope fix needs in the game.
bool GetReady()
{
    if (s_state != State::NotLooked)
    {
        return s_state == State::Ready;
    }
    if (!GetConfig().ScopeSizeFix())
    {
#if !defined(CSGC_SCOPE_SIZE_TEST)
        s_state = State::Off;
        return false;
#endif
    }
    s_client = reinterpret_cast<const uint8_t *>(GetModuleHandleA("client.dll"));
    HMODULE engine = GetModuleHandleA("engine.dll");
    if (!s_client || !engine)
    {
        return false; // too early, asked again at the next look
    }
    using CreateInterfaceFn = void *(__cdecl *)(const char *, int *);
    auto create = reinterpret_cast<CreateInterfaceFn>(reinterpret_cast<void *>(GetProcAddress(engine, "CreateInterface")));
    s_engine = create ? create("VEngineClient014", nullptr) : nullptr;
    const uint8_t *windowSize = s_engine ? static_cast<const uint8_t *>(TableOf(s_engine)[kWindowSize]) : nullptr;
    if (!windowSize || memcmp(windowSize, kWindowStart, sizeof(kWindowStart)) ||
        memcmp(windowSize + 9, kWindowRest, sizeof(kWindowRest)) || !ClientIsKnown())
    {
        s_state = State::Off;
        Platform::Print("scope size: the game's files are not the ones this was written for, nothing is done\n");
        return false;
    }
    s_state = State::Ready;
    Platform::Print("scope size: the sniper scope's frame is compared with the screen\n");
    return true;
}

bool InMap()
{
    return reinterpret_cast<YesNoFn>(TableOf(s_engine)[26])(s_engine); // IVEngineClient::IsInGame
}

// The scope's window handle, or 0 when the HUD does not hold one now.
uint32_t ScopeHandle()
{
    const uint8_t *const *list = Read<const uint8_t *const *>(s_hud + kListAt);
    const int count = Read<int>(s_hud + kCountAt);
    if (!list || count <= 0 || count > kMostParts)
    {
        return 0;
    }
    for (int i = 0; i < count; i++)
    {
        const uint8_t *part = list[i];
        if (part && Read<const uint8_t *>(part) == s_client + kScopePartTable)
        {
            uint8_t *scope = const_cast<uint8_t *>(part) - kPartInScope;
            if (Read<const uint8_t *>(scope) != s_client + kScopeTable)
            {
                return 0;
            }
            return reinterpret_cast<HandleFn>(TableOf(scope)[0])(scope);
        }
    }
    return 0;
}

// The two objects, checked. False while they are not there or if they are not the ones we know.
bool Objects(void *&surface, void *&panels)
{
    surface = *s_surfaceAt;
    panels = *s_panelsAt;
    if (!surface || !panels)
    {
        return false;
    }
    if (!s_callsChecked)
    {
        if (!CallsAreKnown(surface, panels))
        {
            s_state = State::Off;
            Platform::Print("scope size: the window system is not the one this was written for, nothing is done\n");
            return false;
        }
        s_callsChecked = true;
    }
    return true;
}

void Sizes(void *surface, int &screenWide, int &screenTall, int &windowWide, int &windowTall)
{
    reinterpret_cast<ScreenFn>(TableOf(surface)[kScreenSize])(surface, screenWide, screenTall);
    reinterpret_cast<ScreenFn>(TableOf(s_engine)[kWindowSize])(s_engine, windowWide, windowTall);
}

// Notes the screen size the game thinks it has while it draws the scope.
bool TakeLook(ScopeSize::Look &look, uint32_t &handle)
{
    void *surface, *panels;
    if (!Objects(surface, panels))
    {
        return false;
    }
    // While the game draws into a smaller picture it swaps the screen's size for that picture's. Not then.
    if (reinterpret_cast<YesNoFn>(TableOf(surface)[kScreenSizeSwapped])(surface))
    {
        return false;
    }
    handle = ScopeHandle();
    if (!handle)
    {
        return false;
    }
    Sizes(surface, look.screenWide, look.screenTall, look.windowWide, look.windowTall);
    reinterpret_cast<TwoOutFn>(TableOf(panels)[kGetPos])(panels, handle, look.x, look.y);
    reinterpret_cast<TwoOutFn>(TableOf(panels)[kGetSize])(panels, handle, look.wide, look.tall);
    return true;
}

// FAIR PLAY RULE, KEEP IT: the scope's frame is only ever set to the FULL SCREEN, place 0,0. A smaller, moved
// or hidden frame would take the scope's black away and show a player more than he may see. So this routine
// takes no place and no size: it asks for the sizes itself and does nothing unless the window and what the
// game draws into agree. Nothing else in a player build sets the frame.
bool FillScreen(uint32_t handle)
{
    void *surface = *s_surfaceAt;
    void *panels = *s_panelsAt;
    int screenWide = 0, screenTall = 0, wide = 0, tall = 0;
    Sizes(surface, screenWide, screenTall, wide, tall);
    if (!ScopeSize::WholeScreen(screenWide, screenTall, wide, tall))
    {
        return false;
    }
    reinterpret_cast<TwoInFn>(TableOf(panels)[kSetPos])(panels, handle, 0, 0);
    reinterpret_cast<TwoInFn>(TableOf(panels)[kSetSize])(panels, handle, wide, tall);
    return true;
}

} // namespace

// Called every tick: turns the scope fix on once the screen has stayed the same
// size for a while.
void Update()
{
    static uint32_t s_nextLook;
    static bool s_started;
    static ScopeSize::Judge s_judge;
    static int s_times;

    if (s_state == State::Off)
    {
        return;
    }
    const uint32_t now = GetTickCount();
    if (s_started && static_cast<int32_t>(now - s_nextLook) < 0)
    {
        return;
    }
    s_started = true;
    s_nextLook = now + ScopeSize::kLookEveryMs;
    if (!GetReady() || !GetConfig().ScopeSizeFix())
    {
        return;
    }

    ScopeSize::Look look = {};
    uint32_t handle = 0;
    look.now = now;
    look.inMap = InMap();
    if (!look.inMap || !TakeLook(look, handle))
    {
        s_judge.Forget();
        return;
    }
    if (!s_judge.Decide(look) || !FillScreen(handle))
    {
        return;
    }
    s_times++;
    if (s_times <= 50) // something that keeps undoing it must not fill the log
    {
        Platform::Print("scope size: put right (time %d): frame was %d x %d at %d,%d, screen is %d x %d, "
                        "screen the same for %u s\n",
                        s_times, look.wide, look.tall, look.x, look.y, look.windowWide, look.windowTall,
                        s_judge.CalmFor(now) / 1000u);
    }
}

#if defined(CSGC_SCOPE_SIZE_TEST)
// NOT CONNECTED: nothing in this release calls this. It is here if you need it.
bool ReadFrame(Frame &frame)
{
    ScopeSize::Look look = {};
    uint32_t handle = 0;
    if (s_state != State::Ready || !InMap() || !TakeLook(look, handle))
    {
        return false;
    }
    frame = { look.screenWide, look.screenTall, look.windowWide, look.windowTall, look.x, look.y, look.wide, look.tall };
    return true;
}

// NOT CONNECTED: nothing in this release calls this. It is here if you need it.
bool SetFrame(int x, int y, int wide, int tall)
{
    ScopeSize::Look look = {};
    uint32_t handle = 0;
    if (s_state != State::Ready || !InMap() || !TakeLook(look, handle))
    {
        return false;
    }
    void *panels = *s_panelsAt;
    reinterpret_cast<TwoInFn>(TableOf(panels)[kSetPos])(panels, handle, x, y);
    reinterpret_cast<TwoInFn>(TableOf(panels)[kSetSize])(panels, handle, wide, tall);
    return true;
}
#endif

} // namespace ClientScopeSize

#else // not the 32-bit Windows game

namespace ClientScopeSize
{
void Update()
{
}
} // namespace ClientScopeSize

#endif
