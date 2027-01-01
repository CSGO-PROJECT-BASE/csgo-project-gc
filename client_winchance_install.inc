// Part of client_winchance.cpp: pulled into that file by #include, in the order written there.
// Not built on its own and not in CMakeLists.txt.
//
// WIN CHANCE: START-UP.
// 32-bit Windows game only. Finds client.dll's "is the round-end report on?" check and
// replaces it, hooks CHLClient::LevelShutdown (the map-change call other features are told
// about through SetLevelChangeCallback and CompositeFix::OnLevelShutdown), and Install.

// --- install -------------------------------------------------------------------

// Finds where the code part of a loaded DLL starts and ends.
bool CodeRange(HMODULE module, uint8_t *&begin, uint8_t *&end)
{
    uint8_t *base = reinterpret_cast<uint8_t *>(module);
    const IMAGE_DOS_HEADER *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE)
    {
        return false;
    }
    const IMAGE_NT_HEADERS *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE)
    {
        return false;
    }

    const IMAGE_SECTION_HEADER *section = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++, section++)
    {
        if (!memcmp(section->Name, ".text", 5))
        {
            begin = base + section->VirtualAddress;
            end = begin + section->Misc.VirtualSize;
            return true;
        }
    }
    return false;
}

// Finds, in client.dll, the function the game asks "is the round-end report
// on?" and returns it. It is found through the one place that is certain: the
// handler for the report message itself, which starts
//
//     push ebp / mov ebp,esp / push esi / mov esi,[ebp+8]
//     cmp dword ptr [esi+10h],0 / jz ... / push edi
//     push offset "CCSGO_HudWinPanel" / mov ecx,<panels> / call <find panel>
//     test eax,eax / jz / lea edi,[eax-14h] / jmp / xor edi,edi
//     call <is the report on?>
uint8_t *FindReportEnabled(uint8_t *begin, uint8_t *end)
{
    static const uint8_t head[] = { 0x55, 0x8B, 0xEC, 0x56, 0x8B, 0x75, 0x08, 0x83, 0x7E, 0x10, 0x00,
        0x74, 0x34, 0x57, 0x68 };
    static const uint8_t middle[] = { 0x85, 0xC0, 0x74, 0x05, 0x8D, 0x78, 0xEC, 0xEB, 0x02, 0x33, 0xFF, 0xE8 };

    uint8_t *found = nullptr;
    for (uint8_t *at = begin; at + 0x40 < end; at++)
    {
        if (memcmp(at, head, sizeof(head)) || at[0x13] != 0xB9 || at[0x18] != 0xE8
            || memcmp(at + 0x1D, middle, sizeof(middle)))
        {
            continue;
        }

        const char *panel;
        memcpy(&panel, at + 0x0F, sizeof(panel));
        if (!Readable(panel, 18) || strcmp(panel, "CCSGO_HudWinPanel"))
        {
            continue;
        }

        if (found)
        {
            return nullptr; // more than one: not the client.dll this was built for
        }

        int32_t relative;
        memcpy(&relative, at + 0x29, sizeof(relative));
        found = at + 0x2D + relative;
    }

    if (!found || found < begin || found + 0x60 > end)
    {
        return nullptr;
    }
    return found;
}

// CHLClient::LevelShutdown (IBaseClientDLL slot 7, GetAllClasses being 8):
// the engine calls it from CL_ClearState, on a disconnect and before a new
// map loads -- the moment SetLevelChangeCallback is for. The game's
// server_spawn event turned out not to reach this listener in the 24 Oct
// 2026 test (the callback never ran on connecting), so this is what calls it;
// the event is kept as well (calling it twice changes nothing).
using LevelShutdownFn = void(__thiscall *)(void *);
LevelShutdownFn s_ogLevelShutdown;

void __fastcall Hk_LevelShutdown(void *self, void *)
{
    s_liveRound.Reset();
    // skin reuse lets go of the old map's skins before anything of the new
    // map loads (6 Dec 2026)
    CompositeFix::OnLevelShutdown();
    ClientFirstShotReady::OnLevelShutdown(); // 30 Dec 2026, "first_shot_ready"
    if (s_levelChangeCallback)
    {
        s_levelChangeCallback();
    }
    s_ogLevelShutdown(self);
}

// Notices when a map ends, so the numbers start afresh.
void HookLevelShutdown()
{
    constexpr int kLevelShutdownSlot = 7;
    void **table = *reinterpret_cast<void ***>(s_client);
    if (!Readable(table + kLevelShutdownSlot, sizeof(void *)) || s_ogLevelShutdown)
    {
        return;
    }
    const uint8_t *code = static_cast<const uint8_t *>(table[kLevelShutdownSlot]);
    if (!Readable(code, 4))
    {
        return;
    }
    DWORD oldProtect;
    if (!VirtualProtect(table + kLevelShutdownSlot, sizeof(void *), PAGE_READWRITE, &oldProtect))
    {
        return;
    }
    s_ogLevelShutdown = reinterpret_cast<LevelShutdownFn>(table[kLevelShutdownSlot]);
    table[kLevelShutdownSlot] = reinterpret_cast<void *>(&Hk_LevelShutdown);
    VirtualProtect(table + kLevelShutdownSlot, sizeof(void *), oldProtect, &oldProtect);
    Platform::Print("win chance: the client's level shutdown is heard (for the sticker models)\n");
}

int s_hearsRounds; // ClientWinChance::HearsRounds

// Finds the game functions the win chance graph needs.
bool Install(HMODULE client)
{
    uint8_t *begin = nullptr, *end = nullptr;
    if (!CodeRange(client, begin, end))
    {
        Platform::Print("win chance: client.dll could not be read, the round-end graph stays off\n");
        return false;
    }

    uint8_t *reportEnabled = FindReportEnabled(begin, end);
    // It must start the way the one this was written against does
    // (push ebp / mov ebp,esp / mov ecx,[...]) ...
    static const uint8_t start[] = { 0x55, 0x8B, 0xEC, 0x8B, 0x0D };
    if (!reportEnabled || memcmp(reportEnabled, start, sizeof(start)))
    {
        Platform::Print("win chance: the game's report check was not found, the round-end graph stays off\n");
        return false;
    }

    // ... and ask the game types object for the game type and then the mode:
    //     mov ecx,[game types] / mov eax,[ecx] / call dword ptr [eax+20h]
    static const uint8_t askType[] = { 0x8B, 0x01, 0xFF, 0x50, 0x20 };
    for (int i = 5; i < 0x58 && !s_gameTypes; i++)
    {
        if (reportEnabled[i] == 0x8B && reportEnabled[i + 1] == 0x0D
            && !memcmp(reportEnabled + i + 6, askType, sizeof(askType)))
        {
            memcpy(&s_gameTypes, reportEnabled + i + 2, sizeof(s_gameTypes));
        }
    }
    if (!s_gameTypes || !Readable(s_gameTypes, sizeof(void *)))
    {
        s_gameTypes = nullptr;
        Platform::Print("win chance: the game types object was not found, the round-end graph stays off\n");
        return false;
    }

    using CreateInterfaceFn = void *(*)(const char *, int *);
    auto clientFactory = reinterpret_cast<CreateInterfaceFn>(
        reinterpret_cast<void *>(GetProcAddress(client, "CreateInterface")));
    HMODULE engine = GetModuleHandleA("engine.dll");
    auto engineFactory = engine ? reinterpret_cast<CreateInterfaceFn>(
                                      reinterpret_cast<void *>(GetProcAddress(engine, "CreateInterface")))
                                : nullptr;
    if (!clientFactory || !engineFactory)
    {
        Platform::Print("win chance: game interfaces missing, the round-end graph stays off\n");
        return false;
    }

    s_client = clientFactory("VClient018", nullptr);
    s_engine = engineFactory("VEngineClient014", nullptr);
    s_eventManager = engineFactory("GAMEEVENTSMANAGER002", nullptr);
    // Only for the team buys; without it the graph still works, on players
    // alive and the bomb alone.
    s_entityList = clientFactory("VClientEntityList003", nullptr);
    if (!s_client || !s_engine || !s_eventManager)
    {
        Platform::Print("win chance: client %p, engine %p, events %p, the round-end graph stays off\n", s_client,
            s_engine, s_eventManager);
        return false;
    }
    HookLevelShutdown(); // whatever else below fails: the sticker models need it

    // The function that hands the game a message from the server must be
    // where it is expected and look like a function.
    void **clientTable = *reinterpret_cast<void ***>(s_client);
    static const uint8_t prologue[] = { 0x55, 0x8B, 0xEC };
    uint8_t *dispatch = Readable(clientTable + kDispatchUserMessageSlot, sizeof(void *))
        ? static_cast<uint8_t *>(clientTable[kDispatchUserMessageSlot])
        : nullptr;
    if (!dispatch || dispatch < begin || dispatch + 0x40 > end || memcmp(dispatch, prologue, sizeof(prologue)))
    {
        Platform::Print("win chance: the game's message entry was not found, the round-end graph stays off\n");
        return false;
    }

    // Everything the round needs to be followed, before anything in the game
    // is changed.
    if (!AddListener("player_death") || !AddListener("player_hurt") || !AddListener("player_spawn")
        || !AddListener("round_freeze_end") || !AddListener("round_end"))
    {
        Platform::Print("win chance: the game would not take the event listener, the round-end graph stays off\n");
        return false;
    }
    s_hearsRounds = 1; // whatever else below fails, RoundLive works from here
    AddListener("player_disconnect");
    AddListener("bomb_planted");
    AddListener("bomb_exploded");
    AddListener("bomb_defused");
    AddListener("round_prestart");
    AddListener("cs_pre_restart");
    AddListener("game_newmap");
    // for RoundLive only (the graph works without them)
    AddListener("round_start");
    AddListener("round_announce_warmup");
    AddListener("begin_new_match");
    AddListener("round_announce_match_start");
    // for the sticker models (SetLevelChangeCallback)
    AddListener("server_spawn");
    // for TeamOf
    AddListener("player_team");

    // Replace the game's "is the report on?" with ours: a jump at its start.
    // Only the main thread runs this code and this is the main thread.
    DWORD oldProtect;
    if (!VirtualProtect(reportEnabled, 5, PAGE_EXECUTE_READWRITE, &oldProtect))
    {
        Platform::Print("win chance: could not open the report check for writing, the round-end graph stays off\n");
        return false;
    }
    const int32_t relative =
        static_cast<int32_t>(reinterpret_cast<uint8_t *>(&ReportEnabled) - (reportEnabled + 5));
    reportEnabled[0] = 0xE9;
    memcpy(reportEnabled + 1, &relative, sizeof(relative));
    VirtualProtect(reportEnabled, 5, oldProtect, &oldProtect);
    FlushInstructionCache(GetCurrentProcess(), reportEnabled, 5);

    Platform::Print("win chance: the round-end graph is ready\n");
    return true;
}
