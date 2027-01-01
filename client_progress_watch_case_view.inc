// Part of client_progress.cpp: pulled into that file by #include, in the order written there.
// Not built on its own and not in CMakeLists.txt.
//
// CLIENT PROGRESS: CASE WATCH, THE VIEW STAYS ON THE SUSPECT.
// UpdateCaseLock: while a case is being reviewed, the replay's view is kept on the Suspect.

// --- Case Watch: the view stays on the Suspect (11 Dec 2026) --------------
// spec_lock_to_accountid did not stop a reviewer switching players in a
// replay, so the view is put back by command: spec_player "The Suspect" (the
// replay camera picks the player by name; changing to the player it already
// shows does nothing) and spec_mode 4 (first person). Within a tenth of a
// second of any key or mouse button going down (a switch always comes from
// one), again a fifth of a second later (in case the switch landed after the
// first), and every half second anyway (the mouse wheel has no key state).

constexpr int kExecuteClientCmdSlot = 108; // IVEngineClient::ExecuteClientCmd(const char *), checked in engine.dll 11 Dec 2026
constexpr uint32_t kSuspectAccount = 100;
const char kSuspectName[] = "The Suspect";

void RunCommand(const char *command)
{
    using Fn = void(__thiscall *)(void *, const char *);
    (*reinterpret_cast<Fn **>(s_engine))[kExecuteClientCmdSlot](s_engine, command);
}

// The Suspect of an anonymous case copy: account 100 in Steam's test
// universe (4) and the name The Suspect. player_info_t: Steam id at +8, name
// at +16, bot flag at +316 (as PlayerSteamId above).
bool SuspectInReplay()
{
    using GetPlayerInfoFn = bool(__thiscall *)(void *, int, void *);
    for (int entity = 1; entity <= kMaxPlayers; entity++)
    {
        uint8_t info[512] = {};
        if (!(*reinterpret_cast<GetPlayerInfoFn **>(s_engine))[8](s_engine, entity, info) || info[316])
        {
            continue;
        }
        uint64_t steamId;
        memcpy(&steamId, info + 8, sizeof(steamId));
        if ((steamId >> 56) == 4 && static_cast<uint32_t>(steamId) == kSuspectAccount &&
            !strncmp(reinterpret_cast<const char *>(info + 16), kSuspectName, sizeof(kSuspectName)))
        {
            return true;
        }
    }
    return false;
}

// True when a key or mouse button has gone down since the last look.
bool KeyWentDown()
{
    static bool s_down[256];
    bool any = false;
    for (int key = 1; key < 255; key++)
    {
        const bool down = (GetAsyncKeyState(key) & 0x8000) != 0;
        if (down && !s_down[key])
        {
            any = true;
        }
        s_down[key] = down;
    }
    return any;
}

// While a Case Watch case plays: locks the view to the suspect and hides who it
// is.
void UpdateCaseLock()
{
    static Clock::time_point s_next, s_nextScan, s_nextForce;
    static bool s_case;
    const auto now = Clock::now();
    if (now < s_next)
    {
        return;
    }
    s_next = now + std::chrono::milliseconds{ 100 };
    if (!EngineBool(82)) // IVEngineClient::IsPlayingDemo
    {
        if (s_case)
        {
            s_case = false;
            if (void *var = FindOwnCvar("spec_lock_to_accountid"))
            {
                SetCvarText(var, "0");
            }
            Platform::Print("progress: Case Watch case recording stopped, view unlocked\n");
        }
        return;
    }
    if (!s_case && now >= s_nextScan)
    {
        s_nextScan = now + std::chrono::seconds{ 1 };
        if (SuspectInReplay())
        {
            s_case = true;
            s_nextForce = now;
            Platform::Print("progress: Case Watch case recording playing, view locked on the Suspect\n");
        }
    }
    if (!s_case)
    {
        return;
    }
    const bool pressed = KeyWentDown();
    if (!pressed && now < s_nextForce)
    {
        return;
    }
    s_nextForce = now + std::chrono::milliseconds{ pressed ? 200 : 500 };
    RunCommand("spec_player \"The Suspect\"; spec_mode 4");
    static const struct { const char *name; const char *value; } kCase[] = {
        { "spec_lock_to_accountid", "100" },
        { "voice_enable", "1" },
        { "spec_autodirector", "0" },
    };
    for (const auto &want : kCase)
    {
        void *var = FindOwnCvar(want.name);
        std::string current;
        if (var && ReadOwnCvar(var, want.name, current) && current != want.value)
        {
            SetCvarText(var, want.value);
        }
    }
}
