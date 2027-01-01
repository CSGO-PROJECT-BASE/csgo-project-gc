// Part of client_progress.cpp: pulled into that file by #include, in the order written there.
// Not built on its own and not in CMakeLists.txt.
//
// CLIENT PROGRESS: THE SCOREBOARD'S RATINGS AND START-UP.
// The game's own objects (interfaces, the player resource), the ratings written into the
// scoreboard once a second (WriteRatings), whether the match is Wingman, the game event
// listener, Install, and SendQueued (user messages the GC queued for the game).

using Clock = std::chrono::steady_clock;

constexpr int kDispatchUserMessageSlot = 38; // CHLClient::DispatchUserMessage
constexpr int kMaxPlayers = 64;

void *s_client;       // VClient018
void *s_engine;       // VEngineClient014
void *s_eventManager; // GAMEEVENTSMANAGER002
void *s_entityList;   // VClientEntityList003

void *s_resourceClass;     // ClientClass of CCSPlayerResource
uint32_t s_rankingOffset;  // m_iCompetitiveRanking in the player resource; 0 = not found

// 19 Dec 2026: fewer questions to Windows. While a RememberReadable is alive
// (only inside WriteRatings, on the game thread) a stretch of memory Windows
// has said is readable is not asked about again: the search for the ratings
// in the player resource's table asks about the same stretch for every name.
// Only "readable" answers are kept, only for the exact stretch Windows
// named, and all of it is forgotten when the RememberReadable ends, so
// nothing is trusted past the one call it was asked in. Everywhere else
// Readable asks Windows every time, as before.
struct KnownRegion
{
    uintptr_t begin;
    uintptr_t end;
};
constexpr int kKnownRegions = 8;
KnownRegion s_known[kKnownRegions];
int s_knownNext;
bool s_remember;

struct RememberReadable
{
    RememberReadable()
    {
        memset(s_known, 0, sizeof(s_known));
        s_knownNext = 0;
        s_remember = true;
    }
    ~RememberReadable()
    {
        s_remember = false;
        memset(s_known, 0, sizeof(s_known));
    }
    RememberReadable(const RememberReadable &) = delete;
    RememberReadable &operator=(const RememberReadable &) = delete;
};

// True when that piece of memory can be read without crashing.
bool Readable(const void *address, size_t size)
{
    if (!address)
    {
        return false;
    }
    const uintptr_t from = reinterpret_cast<uintptr_t>(address);
    if (s_remember)
    {
        for (const KnownRegion &known : s_known)
        {
            // size <= end - from, written so that it cannot wrap round
            if (from >= known.begin && from < known.end && size <= known.end - from)
            {
                return true;
            }
        }
    }
    MEMORY_BASIC_INFORMATION info;
    if (!VirtualQuery(address, &info, sizeof(info)))
    {
        return false;
    }
    if (info.State != MEM_COMMIT || !info.Protect || (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
    {
        return false;
    }
    const uintptr_t end = reinterpret_cast<uintptr_t>(info.BaseAddress) + info.RegionSize;
    if (from + size > end)
    {
        return false;
    }
    if (s_remember)
    {
        s_known[s_knownNext++ % kKnownRegions] = KnownRegion{ reinterpret_cast<uintptr_t>(info.BaseAddress), end };
    }
    return true;
}

// A network table's named value: how far into the object it sits, or 0.
// Same layout walk as client_winchance.cpp (RecvTable props +0, count +4;
// RecvProp 0x3C bytes: name +0, inner table +0x28, offset +0x2C).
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

// 26 Dec 2026: one look with the given check. Gives the player resource's class and the offset as found
// (0 = not found); it sets nothing.
uint32_t LookForRankingOffset(QuickTableLook::ReadableFn readable, const uint8_t **resourceClass)
{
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
            return FindNetworkValue(table, "m_iCompetitiveRanking", 0, readable);
        }
        memcpy(&clientClass, clientClass + 0x10, sizeof(clientClass));
    }
    return 0;
}

// Finds where the game keeps each player's rank on the scoreboard.
void FindRankingOffset()
{
    if (s_rankingOffset || !s_client)
    {
        return;
    }
    const uint8_t *resourceClass = nullptr;
    QuickTableLook::Begin();
    uint32_t offset = LookForRankingOffset(&QuickTableLook::Check, &resourceClass);
    if (QuickTableLook::Refused())
    {
        resourceClass = nullptr;
        offset = LookForRankingOffset(&Readable, &resourceClass);
        Platform::Print("progress: the quick look was refused somewhere, looked again the old way\n");
    }
    if (resourceClass && offset > 0 && offset < 0x10000)
    {
        s_resourceClass = const_cast<uint8_t *>(resourceClass);
        s_rankingOffset = offset;
        Platform::Print("progress: scoreboard ratings found (player resource +0x%x)\n", offset);
    }
}

// Finds the game object that holds every player's scoreboard numbers.
uint8_t *PlayerResource()
{
    if (!s_rankingOffset || !s_entityList)
    {
        return nullptr;
    }
    using HighestFn = int(__thiscall *)(void *);
    using EntityFn = uint8_t *(__thiscall *)(void *, int);
    const auto resourceAt = [](int index) -> uint8_t * {
        uint8_t *entity = (*reinterpret_cast<EntityFn **>(s_entityList))[3](s_entityList, index);
        if (!entity || !Readable(entity, 12))
        {
            return nullptr;
        }
        void *networkable = entity + 8;
        using ClassFn = void *(__thiscall *)(void *);
        ClassFn *table = *reinterpret_cast<ClassFn **>(networkable);
        if (!Readable(table, 3 * sizeof(void *)) || table[2](networkable) != s_resourceClass)
        {
            return nullptr;
        }
        return entity;
    };
    static int s_index;
    uint8_t *found = s_index > kMaxPlayers ? resourceAt(s_index) : nullptr;
    if (!found)
    {
        s_index = 0;
        const int highest = (*reinterpret_cast<HighestFn **>(s_entityList))[6](s_entityList);
        for (int index = kMaxPlayers + 1; index <= highest && index < 4096; index++)
        {
            found = resourceAt(index);
            if (found)
            {
                s_index = index;
                break;
            }
        }
    }
    if (!found || !Readable(found + s_rankingOffset, (kMaxPlayers + 1) * sizeof(int)))
    {
        return nullptr;
    }
    return found;
}

bool EngineBool(int slot)
{
    using Fn = bool(__thiscall *)(void *);
    return (*reinterpret_cast<Fn **>(s_engine))[slot](s_engine);
}

// player_info_t's 64-bit Steam id (+8) and bot flag (+316), as
// client_winchance.cpp reads them.
bool PlayerSteamId(int entity, uint64_t &steamId)
{
    uint8_t info[512] = {};
    using GetPlayerInfoFn = bool(__thiscall *)(void *, int, void *);
    if (!(*reinterpret_cast<GetPlayerInfoFn **>(s_engine))[8](s_engine, entity, info))
    {
        return false;
    }
    if (info[316] != 0)
    {
        return false; // a bot
    }
    memcpy(&steamId, info + 8, sizeof(steamId));
    return steamId > 76561197960265728ULL;
}

void *FindOwnCvar(const char *name);
bool ReadOwnCvar(void *var, const char *name, std::string &out);

// Whether the match being played is Wingman: the server's game_type 0 with
// game_mode 2, which every client is sent (16 Dec 2026). False when the
// cvars could not be read.
bool ReadWingman(bool &wingman)
{
    void *type = FindOwnCvar("game_type");
    void *mode = FindOwnCvar("game_mode");
    std::string typeText, modeText;
    if (!type || !mode || !ReadOwnCvar(type, "game_type", typeText) || !ReadOwnCvar(mode, "game_mode", modeText))
    {
        return false;
    }
    wingman = atoi(typeText.c_str()) == 0 && atoi(modeText.c_str()) == 2;
    return true;
}

// Once a second in a live game: write the ratings the host gave, and note
// players nobody has asked about yet.
void WriteRatings()
{
    const bool inGame = EngineBool(26);  // IVEngineClient::IsInGame
    const bool demo = EngineBool(82);    // IVEngineClient::IsPlayingDemo (engine.dll, checked 2 Nov 2026)
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        s_playingDemo = demo;
    }
    if (!inGame || demo)
    {
        return;
    }
    RememberReadable remember; // until this function returns
    FindRankingOffset();
    uint8_t *resource = PlayerResource();
    if (!resource)
    {
        return;
    }
    int *ranking = reinterpret_cast<int *>(resource + s_rankingOffset);
    const auto now = Clock::now();
    bool wingman = false;
    const bool modeKnown = ReadWingman(wingman);

    // 19 Dec 2026: the 64 questions to the engine are asked before the lock
    // is taken, not under it, so the GC's worker thread (which shares the
    // lock) is not kept waiting for them. Same players, same order.
    uint64_t steamIds[kMaxPlayers + 1] = {};
    for (int entity = 1; entity <= kMaxPlayers; entity++)
    {
        uint64_t steamId = 0;
        if (PlayerSteamId(entity, steamId))
        {
            steamIds[entity] = steamId;
        }
    }

    std::lock_guard<std::mutex> lock(s_mutex);
    if (modeKnown && wingman != s_wingman)
    {
        // Wingman shows each player's Wingman rating, 5v5 their 5v5 one: what
        // was asked for under the other mode is asked for again
        s_wingman = wingman;
        s_asks.clear();
        s_ratings.clear();
        Platform::Print("progress: the scoreboard shows %s ratings in this match\n", wingman ? "Wingman" : "5v5");
    }
    for (int entity = 1; entity <= kMaxPlayers; entity++)
    {
        const uint64_t steamId = steamIds[entity]; // 0: nobody there, or a bot
        if (!steamId)
        {
            continue;
        }
        const auto found = s_ratings.find(steamId);
        if (found != s_ratings.end())
        {
            ranking[entity] = found->second;
        }
        RatingAsk &ask = s_asks[steamId]; // a new player is due at once
        if (!ask.settled && now >= ask.next)
        {
            ask.next = now + kAskAgainNoAnswer;
            s_wanted.push_back(steamId);
        }
    }
}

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
        using NameFn = const char *(__thiscall *)(void *);
        const char *name = (*reinterpret_cast<NameFn **>(event))[1](event);
        if (name && !strcmp(name, "cs_win_panel_match"))
        {
            std::lock_guard<std::mutex> lock(s_mutex);
            s_matchEnded = true;
        }
        else if (name && !strcmp(name, "game_newmap"))
        {
            // A new map: ratings may have moved since the last one.
            std::lock_guard<std::mutex> lock(s_mutex);
            s_asks.clear();
            s_ratings.clear();
        }
    }

    virtual int GetEventDebugID()
    {
        return 42; // EVENT_DEBUG_ID_INIT
    }
};

EventListener s_listener;

// Finds everything the ratings and menus need in the game's DLL.
bool Install(HMODULE client)
{
    using CreateInterfaceFn = void *(*)(const char *, int *);
    auto clientFactory = reinterpret_cast<CreateInterfaceFn>(
        reinterpret_cast<void *>(GetProcAddress(client, "CreateInterface")));
    HMODULE engine = GetModuleHandleA("engine.dll");
    auto engineFactory = engine ? reinterpret_cast<CreateInterfaceFn>(
                                      reinterpret_cast<void *>(GetProcAddress(engine, "CreateInterface")))
                                : nullptr;
    if (!clientFactory || !engineFactory)
    {
        return false;
    }
    s_client = clientFactory("VClient018", nullptr);
    s_engine = engineFactory("VEngineClient014", nullptr);
    s_eventManager = engineFactory("GAMEEVENTSMANAGER002", nullptr);
    s_entityList = clientFactory("VClientEntityList003", nullptr);
    if (!s_client || !s_engine || !s_eventManager)
    {
        Platform::Print("progress: game interfaces missing, ratings and the XP screen stay off\n");
        return false;
    }
    using AddFn = bool(__thiscall *)(void *, void *, const char *, bool);
    AddFn add = (*reinterpret_cast<AddFn **>(s_eventManager))[3];
    add(s_eventManager, &s_listener, "cs_win_panel_match", false);
    add(s_eventManager, &s_listener, "game_newmap", false);
    Platform::Print("progress: ready (scoreboard ratings, end of match XP)\n");
    return true;
}

// Sends the messages that were waiting for a live match.
void SendQueued()
{
    std::vector<std::pair<int, std::string>> messages;
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        messages.swap(s_messages);
    }
    // Only into a live match (the end of match screens): a message handed to
    // the game with no match loaded has nothing to land on.
    if (messages.empty() || !EngineBool(26) || EngineBool(82))
    {
        return;
    }
    for (const auto &message : messages)
    {
        using DispatchFn = bool(__thiscall *)(void *, int, int, int, const void *);
        DispatchFn dispatch = (*reinterpret_cast<DispatchFn **>(s_client))[kDispatchUserMessageSlot];
        dispatch(s_client, message.first, 0, static_cast<int>(message.second.size()), message.second.data());
    }
}
