// Part of refund.cpp: Kicks asked for by other threads
// Not built on its own: refund.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
//-----------------------------------------------------------------------------
// kicks requested from other threads (the GC worker), carried out here
//-----------------------------------------------------------------------------

struct KickRequest
{
    uint64_t steamId;
    std::string reason;
};

std::mutex s_kickMutex;
std::vector<KickRequest> s_kickQueue;

// "STEAM_X:Y:Z" -> account id (Z * 2 + Y). 0 for bots and anything else.
uint32_t AccountIdFromNetworkId(const char *networkId)
{
    if (!networkId || strncmp(networkId, "STEAM_", 6) != 0)
    {
        return 0;
    }
    char *end = nullptr;
    strtoul(networkId + 6, &end, 10);
    if (!end || *end != ':')
    {
        return 0;
    }
    const unsigned long y = strtoul(end + 1, &end, 10);
    if (!end || *end != ':')
    {
        return 0;
    }
    const unsigned long z = strtoul(end + 1, &end, 10);
    return static_cast<uint32_t>(z * 2 + y);
}

// Kicks the players the GC asked to be kicked, on the game's own thread.
void ProcessKickQueue()
{
    std::vector<KickRequest> requests;
    {
        std::lock_guard lock{ s_kickMutex };
        requests.swap(s_kickQueue);
    }
    if (requests.empty())
    {
        return;
    }
    if (!s_engine || !s_edictList)
    {
        Platform::Print("refund: %zu kick request(s) dropped, no server interfaces\n", requests.size());
        return;
    }

    using NetworkIdFn = const char *(REFUND_CALL *)(REFUND_THIS, const edict_t *);
    using UserIdFn = int(REFUND_CALL *)(REFUND_THIS, const edict_t *);
    using ServerCommandFn = void(REFUND_CALL *)(REFUND_THIS, const char *);

    for (const KickRequest &request : requests)
    {
        const uint32_t accountId = static_cast<uint32_t>(request.steamId & 0xffffffffu);
        bool found = false;
        // player edicts are 1..maxclients; 64 is the engine's ceiling
        for (int index = 1; index <= 64 && index < MaxEdicts; index++)
        {
            edict_t *playerEdict = s_edictList + index;
            if (playerEdict->IsFree() || !EdictToBaseEntity(playerEdict))
            {
                continue;
            }
            const char *networkId = VirtualAt<NetworkIdFn>(s_engine, VTable::GetPlayerNetworkIDString)(REFUND_THISCALL(s_engine), playerEdict);
            if (AccountIdFromNetworkId(networkId) != accountId)
            {
                continue;
            }
            if (!EngineUsable(playerEdict))
            {
                break;
            }
            const int userId = VirtualAt<UserIdFn>(s_engine, VTable::GetPlayerUserId)(REFUND_THISCALL(s_engine), playerEdict);
            // kickid takes the rest of the line as the message; quotes would
            // end it early, so they are dropped
            std::string reason = request.reason;
            reason.erase(std::remove_if(reason.begin(), reason.end(), [](char c) { return c == '"' || c == ';' || c == '\n'; }), reason.end());
            char command[512];
            snprintf(command, sizeof(command), "kickid %d %s\n", userId, reason.c_str());
            Platform::Print("refund: kicking %llu (userid %d): %s\n",
                static_cast<unsigned long long>(request.steamId), userId, reason.c_str());
            VirtualAt<ServerCommandFn>(s_engine, VTable::ServerCommand)(REFUND_THISCALL(s_engine), command);
            found = true;
            break;
        }
        if (!found)
        {
            Platform::Print("refund: kick of %llu requested but they are not on the server\n",
                static_cast<unsigned long long>(request.steamId));
        }
    }
}

