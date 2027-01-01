// Part of client_winchance.cpp: pulled into that file by #include, in the order written there.
// Not built on its own and not in CMakeLists.txt.
//
// WIN CHANCE: THE GAME SIDE, HEARING THE ROUND.
// 32-bit Windows game only. The game's own objects, what each side bought (from the player
// resource), who each player is, the game event listener that feeds the round (and keeps
// RoundLive and TeamOf up to date for other features), and Send, which hands the game the
// finished graph.

using Clock = std::chrono::steady_clock;

constexpr int kRoundImpactScoreMessage = 79; // CS_UM_RoundImpactScoreData
constexpr int kDispatchUserMessageSlot = 38; // CHLClient::DispatchUserMessage

void *s_client;       // VClient018
void *s_engine;       // VEngineClient014
void *s_eventManager; // GAMEEVENTSMANAGER002
void **s_gameTypes;   // where client.dll keeps its game types object

void *s_entityList;   // VClientEntityList003

// What each side bought. The game keeps, for every player, a running total
// of what they had at the start of each round (the player resource's
// m_iMatchStats_EquipmentValue_Total, which every player's game is sent for
// both teams). The difference between that total before a round and after
// it is what the player had this round.
void *s_resourceClass;        // the ClientClass of CCSPlayerResource
uint32_t s_equipmentOffset;   // where that list of totals sits in the player resource; 0 = not found
constexpr int kMaxPlayers = 64;
int s_equipmentBefore[kMaxPlayers + 1];
bool s_equipmentBeforeKnown;

WinChance::Round s_round;
bool s_sendPending;
Clock::time_point s_sendAt;

// For RoundLive (client_winchance.h has the order of the events). The game's
// thread only (events are fired there).
WinChance::LiveRound s_liveRound;

// For TeamOf (5 Dec 2026): each player's side, by entity number, from
// player_spawn and player_team. Cleared when a map loads.
struct SideSeen
{
    uint64_t xuid = 0;
    int team = 0;
};
SideSeen s_sides[kMaxPlayers + 1];

void NoteSide(const WinChance::Identity &identity, int team)
{
    if (identity.entityIndex <= 0 || identity.entityIndex > kMaxPlayers || identity.bot || identity.xuid == 0)
    {
        return;
    }
    s_sides[identity.entityIndex].xuid = identity.xuid;
    s_sides[identity.entityIndex].team = team == 2 || team == 3 ? team : 0; // T or CT; spectators and unassigned are 0
}

void ForgetSides()
{
    for (SideSeen &side : s_sides)
    {
        side = SideSeen{};
    }
}
void (*s_levelChangeCallback)(); // SetLevelChangeCallback

double Seconds()
{
    return std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
}

bool Readable(const void *address, size_t size)
{
    MEMORY_BASIC_INFORMATION info;
    if (!address || !VirtualQuery(address, &info, sizeof(info)))
    {
        return false;
    }
    if (info.State != MEM_COMMIT || !info.Protect || (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
    {
        return false;
    }
    const uintptr_t end = reinterpret_cast<uintptr_t>(info.BaseAddress) + info.RegionSize;
    return reinterpret_cast<uintptr_t>(address) + size <= end;
}

// --- the game's own objects ----------------------------------------------------

const char *EventName(void *event)
{
    using Fn = const char *(__thiscall *)(void *);
    return (*reinterpret_cast<Fn **>(event))[1](event);
}

int EventInt(void *event, const char *key)
{
    using Fn = int(__thiscall *)(void *, const char *, int);
    return (*reinterpret_cast<Fn **>(event))[6](event, key, 0);
}

// --- what each side bought -----------------------------------------------------

// Looks through a network table (and the tables inside it) for a named value
// and returns how far into the object it sits, or 0.
//
// The game's layout, the same in every Source game:
//   RecvTable: props (+0), how many (+4), name (+0xC)
//   RecvProp, 0x3C bytes each: name (+0), table inside it (+0x28), offset (+0x2C)
// 26 Dec 2026: the check to use is handed in (quick_table_look.h): first the one that asks Windows nothing,
// and Readable, as before, only if that one refused anything.
uint32_t FindNetworkValue(const uint8_t *table, const char *name, int depth, QuickTableLook::ReadableFn readable)
{
    if (depth > 4 || !readable(table, 0x10))
    {
        return 0;
    }

    const uint8_t *props;
    int count;
    memcpy(&props, table, sizeof(props));
    memcpy(&count, table + 4, sizeof(count));
    if (count <= 0 || count > 4096 || !readable(props, static_cast<size_t>(count) * 0x3C))
    {
        return 0;
    }

    for (int i = 0; i < count; i++)
    {
        const uint8_t *prop = props + i * 0x3C;
        const char *propName;
        const uint8_t *inner;
        uint32_t offset;
        memcpy(&propName, prop, sizeof(propName));
        memcpy(&inner, prop + 0x28, sizeof(inner));
        memcpy(&offset, prop + 0x2C, sizeof(offset));

        if (readable(propName, 2) && !strncmp(propName, name, 64))
        {
            return offset;
        }
        if (inner)
        {
            if (const uint32_t found = FindNetworkValue(inner, name, depth + 1, readable))
            {
                return offset + found;
            }
        }
    }
    return 0;
}

// Finds where the player resource keeps the equipment totals. Tried again
// each round until it works: the game fills its tables in a little after it
// starts.
//
// 26 Dec 2026: one look with the given check. Gives the player resource's class and the offset as found
// (0 = not found); it sets nothing.
uint32_t LookForEquipmentTotals(QuickTableLook::ReadableFn readable, const uint8_t **resourceClass)
{
    // ClientClass: name (+8), table (+0xC), next (+0x10)
    using AllClassesFn = const uint8_t *(__thiscall *)(void *);
    const uint8_t *clientClass = (*reinterpret_cast<AllClassesFn **>(s_client))[8](s_client);
    for (int guard = 0; clientClass && guard < 1024 && readable(clientClass, 0x14); guard++)
    {
        const char *name;
        const uint8_t *table;
        memcpy(&name, clientClass + 8, sizeof(name));
        memcpy(&table, clientClass + 0xC, sizeof(table));
        if (readable(name, 18) && !strcmp(name, "CCSPlayerResource"))
        {
            *resourceClass = clientClass;
            return FindNetworkValue(table, "m_iMatchStats_EquipmentValue_Total", 0, readable);
        }
        memcpy(&clientClass, clientClass + 0x10, sizeof(clientClass));
    }
    return 0;
}

// Finds where the game keeps what each team bought, which the win chance uses.
void FindEquipmentTotals()
{
    if (s_equipmentOffset)
    {
        return;
    }

    const uint8_t *resourceClass = nullptr;
    QuickTableLook::Begin();
    uint32_t offset = LookForEquipmentTotals(&QuickTableLook::Check, &resourceClass);
    if (QuickTableLook::Refused())
    {
        resourceClass = nullptr;
        offset = LookForEquipmentTotals(&Readable, &resourceClass);
        Platform::Print("win chance: the quick look was refused somewhere, looked again the old way\n");
    }
    if (resourceClass && offset > 0 && offset < 0x10000)
    {
        s_resourceClass = const_cast<uint8_t *>(resourceClass);
        s_equipmentOffset = offset;
        Platform::Print("win chance: team buys found (player resource +0x%x)\n", offset);
    }
}

// The player resource itself: the one entity of that class. Looked for again
// each time, because it is a new object on every map.
const uint8_t *PlayerResource()
{
    if (!s_equipmentOffset || !s_entityList)
    {
        return nullptr;
    }

    using HighestFn = int(__thiscall *)(void *);
    using EntityFn = uint8_t *(__thiscall *)(void *, int);

    // Is the entity in this slot the player resource? Gives the entity back
    // if so, nullptr if not.
    const auto resourceAt = [](int index) -> uint8_t * {
        uint8_t *entity = (*reinterpret_cast<EntityFn **>(s_entityList))[3](s_entityList, index);
        if (!entity || !Readable(entity, 12))
        {
            return nullptr;
        }

        // the second table of the entity (IClientNetworkable) says what class it is
        void *networkable = entity + 8;
        using ClassFn = void *(__thiscall *)(void *);
        ClassFn *table = *reinterpret_cast<ClassFn **>(networkable);
        if (!Readable(table, 3 * sizeof(void *)) || table[2](networkable) != s_resourceClass)
        {
            return nullptr;
        }
        return entity;
    };

    // 7 Oct 2026: the player resource sits in the same entity slot for a
    // whole map, but it was looked for from scratch at every round start and
    // every round end -- every entity above the players, with two memory
    // checks each. The slot it was last found in is tried first now; the full
    // look only happens when it is not there any more (a new map).
    static int s_resourceIndex;
    uint8_t *found = s_resourceIndex > kMaxPlayers ? resourceAt(s_resourceIndex) : nullptr;
    if (!found)
    {
        s_resourceIndex = 0;
        const int highest = (*reinterpret_cast<HighestFn **>(s_entityList))[6](s_entityList);
        for (int index = kMaxPlayers + 1; index <= highest && index < 4096; index++)
        {
            found = resourceAt(index);
            if (found)
            {
                s_resourceIndex = index;
                break;
            }
        }
    }

    if (!found)
    {
        return nullptr;
    }
    return Readable(found + s_equipmentOffset, (kMaxPlayers + 1) * sizeof(int)) ? found : nullptr;
}

// Before the round: remember everybody's running total.
void NoteEquipmentBefore()
{
    s_equipmentBeforeKnown = false;
    FindEquipmentTotals();
    if (const uint8_t *resource = PlayerResource())
    {
        memcpy(s_equipmentBefore, resource + s_equipmentOffset, sizeof(s_equipmentBefore));
        s_equipmentBeforeKnown = true;
    }
}

// After the round: what each player's total went up by is what they had.
void TellRoundTheBuys()
{
    if (!s_equipmentBeforeKnown)
    {
        return;
    }
    const uint8_t *resource = PlayerResource();
    if (!resource)
    {
        return;
    }

    int now[kMaxPlayers + 1];
    memcpy(now, resource + s_equipmentOffset, sizeof(now));
    for (const int entity : s_round.Entities())
    {
        if (entity >= 1 && entity <= kMaxPlayers)
        {
            s_round.Equipment(s_round.UserIdOfEntity(entity), now[entity] - s_equipmentBefore[entity]);
        }
    }
}

// Who a user id is: their entity number, Steam id and whether they are a bot.
WinChance::Identity Identify(int userId)
{
    WinChance::Identity identity;

    using ForUserIdFn = int(__thiscall *)(void *, int);
    identity.entityIndex = (*reinterpret_cast<ForUserIdFn **>(s_engine))[9](s_engine, userId);
    if (identity.entityIndex <= 0)
    {
        return identity;
    }

    // player_info_t: version (8 bytes), xuid (8), name (128), user id (4),
    // guid (33, then padding), friends id (4), friends name (128), then the
    // "is a bot" byte at 316. The engine fills in about 340 bytes.
    uint8_t info[512] = {};
    using GetPlayerInfoFn = bool(__thiscall *)(void *, int, void *);
    if ((*reinterpret_cast<GetPlayerInfoFn **>(s_engine))[8](s_engine, identity.entityIndex, info))
    {
        memcpy(&identity.xuid, info + 8, sizeof(identity.xuid));
        identity.bot = info[316] != 0;
    }
    return identity;
}

// Classic mode (bomb and hostage maps) played as competitive, Wingman or a
// scrimmage. Not casual, deathmatch, arms race or Danger Zone.
bool ModeHasReport()
{
    void *gameTypes = s_gameTypes ? *s_gameTypes : nullptr;
    if (!gameTypes)
    {
        return false;
    }

    using Fn = int(__thiscall *)(void *);
    Fn *table = *reinterpret_cast<Fn **>(gameTypes);
    const int type = table[8](gameTypes);
    const int mode = table[9](gameTypes);
    return type == 0 && mode >= 1 && mode <= 3;
}

// What the game asks to decide between the old round-end panel and the one
// with the graph. The original said yes only on Valve's own matchmaking for
// accounts with Prime or the stats subscription; this replaces it.
bool __cdecl ReportEnabled()
{
    return ModeHasReport();
}

// --- hearing the round ---------------------------------------------------------

class EventListener
{
public:
    virtual ~EventListener()
    {
    }

    virtual void FireGameEvent(void *event)
    {
        if (!event)
        {
            return;
        }
        const char *name = EventName(event);
        if (!name)
        {
            return;
        }
        s_liveRound.Heard(name, !strcmp(name, "round_start") ? EventInt(event, "timelimit") : 0, Seconds());

        if (!strcmp(name, "player_hurt"))
        {
            s_round.PlayerHurt(EventInt(event, "attacker"), EventInt(event, "userid"),
                EventInt(event, "dmg_health"));
        }
        else if (!strcmp(name, "player_death"))
        {
            s_round.PlayerDied(EventInt(event, "userid"), Seconds());
        }
        else if (!strcmp(name, "player_spawn"))
        {
            const int userId = EventInt(event, "userid");
            const WinChance::Identity identity = Identify(userId);
            s_round.PlayerSpawned(userId, EventInt(event, "teamnum"), identity);
            NoteSide(identity, EventInt(event, "teamnum"));
        }
        else if (!strcmp(name, "player_team"))
        {
            // only for TeamOf: a player moved to a side (or left one)
            const int userId = EventInt(event, "userid");
            NoteSide(Identify(userId), EventInt(event, "disconnect") ? 0 : EventInt(event, "team"));
        }
        else if (!strcmp(name, "player_disconnect"))
        {
            s_round.PlayerLeft(EventInt(event, "userid"));
        }
        else if (!strcmp(name, "round_freeze_end"))
        {
            s_round.WentLive(Seconds());
        }
        else if (!strcmp(name, "server_spawn"))
        {
            // a map is about to load (fired by the engine itself, before it)
            ForgetSides();
            if (s_levelChangeCallback)
            {
                s_levelChangeCallback();
            }
        }
        else if (!strcmp(name, "round_start") || !strcmp(name, "round_announce_warmup")
            || !strcmp(name, "begin_new_match") || !strcmp(name, "round_announce_match_start"))
        {
            // only for RoundLive (above): the graph has nothing to do with them
        }
        else if (!strcmp(name, "bomb_planted"))
        {
            s_round.BombPlanted(Seconds());
        }
        else if (!strcmp(name, "bomb_exploded"))
        {
            s_round.BombExploded(Seconds());
        }
        else if (!strcmp(name, "bomb_defused"))
        {
            s_round.BombDefused(Seconds());
        }
        else if (!strcmp(name, "round_end"))
        {
            s_round.Ended(EventInt(event, "winner"), EventInt(event, "reason"), Seconds(), s_liveRound.Warmup());
            if (s_round.Ready() && ModeHasReport())
            {
                // Not from inside the event: the panel is being told about
                // the end of the round by this same event. A moment later.
                s_sendPending = true;
                s_sendAt = Clock::now() + std::chrono::milliseconds{ 300 };
            }
        }
        else
        {
            // round_prestart / cs_pre_restart / game_newmap: a new round is
            // being set up; the players are about to spawn again.
            s_sendPending = false;
            s_round.Reset();
            NoteEquipmentBefore();
        }
    }

    virtual int GetEventDebugID()
    {
        return 42; // EVENT_DEBUG_ID_INIT
    }
};

EventListener s_listener;

bool AddListener(const char *name)
{
    using Fn = bool(__thiscall *)(void *, void *, const char *, bool);
    return (*reinterpret_cast<Fn **>(s_eventManager))[3](s_eventManager, &s_listener, name, false);
}

void Send()
{
    TellRoundTheBuys();
    const std::string message = s_round.Message();
    if (message.empty())
    {
        return;
    }

    using DispatchFn = bool(__thiscall *)(void *, int, int, int, const void *);
    DispatchFn dispatch = (*reinterpret_cast<DispatchFn **>(s_client))[kDispatchUserMessageSlot];
    dispatch(s_client, kRoundImpactScoreMessage, 0, static_cast<int>(message.size()), message.data());
}
