// Part of refund.cpp: What other files use to reach the server through the refund (Refund::Server...)
// Not built on its own: refund.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
bool GetServerHost(ServerHost &out)
{
    out = ServerHost{};
    if (!s_installAttempted || !s_serverGameEnts || !s_serverTools)
    {
        return false;
    }
    out.enabled = s_enabled;
    out.engine = s_engine;
    out.serverTools = s_serverTools;
    out.serverGameEnts = s_serverGameEnts;
    out.cvar = s_cvar;
    out.globals = s_globals;
    out.edictList = s_edictList;
    out.edictCount = s_edictCount;
    return true;
}

void SetUserMessageFilter(UserMessageFilterFn filter)
{
    s_userMessageFilter = filter;
}

// Puts the refund's SendUserMessage hook in now rather than at the first refund
// (it is only ever put in once). `playerIndex` must be a real player's: the
// engine interface is checked against them first.
bool InstallUserMessageHook(int playerIndex)
{
    if (!s_edictList || playerIndex <= 0 || playerIndex > 64)
    {
        return false;
    }
    edict_t *playerEdict = s_edictList + playerIndex;
    if (playerEdict->IsFree() || !EdictToBaseEntity(playerEdict))
    {
        return false;
    }
    return EnsureUserMessageHook(playerEdict);
}

// A player's Steam account id from the engine's network id ("STEAM_1:y:z"), 0
// for bots and empty slots.
uint32_t ServerPlayerAccountId(int playerIndex)
{
    if (!s_engine || !s_edictList || playerIndex <= 0 || playerIndex > 64)
    {
        return 0;
    }
    edict_t *playerEdict = s_edictList + playerIndex;
    if (playerEdict->IsFree() || !EdictToBaseEntity(playerEdict))
    {
        return 0;
    }
    using NetworkIdFn = const char *(REFUND_CALL *)(REFUND_THIS, const edict_t *);
    const char *networkId = VirtualAt<NetworkIdFn>(s_engine, VTable::GetPlayerNetworkIDString)(REFUND_THISCALL(s_engine), playerEdict);
    return AccountIdFromNetworkId(networkId);
}

bool FindServerNetvar(const char *className, const char *propName, int &offset)
{
    Netvar var;
    if (!FindNetvar(className, propName, var))
    {
        return false;
    }
    offset = var.offset;
    return true;
}

bool PatchServerVTable(void *instance, int index, void *replacement, void **original)
{
    return PatchVTable(instance, index, replacement, original);
}

bool ServerMemoryReadable(const void *address, size_t size)
{
    return IsReadable(address, size);
}

void *ServerEdictToEntity(void *edict)
{
    return EdictToBaseEntity(static_cast<edict_t *>(edict));
}

// 1 Dec 2026: a cvar's value through
// the calibrated reader above (CS:GO scrambles the stored numbers).
bool ServerConVarFloat(const char *name, float &out)
{
    if (!s_cvar || !s_convarLayout.valid || !name)
    {
        return false;
    }
    using Fn = void *(REFUND_CALL *)(REFUND_THIS, const char *);
    void *convar = VirtualAt<Fn>(s_cvar, VTable::FindVar)(REFUND_THISCALL(s_cvar), name);
    if (!convar || !IsReadable(convar, 128))
    {
        return false;
    }
    const char *actual = ReadField<const char *>(convar, ConVarField::Name);
    if (!IsPropName(actual) || strcmp(actual, name))
    {
        return false;
    }
    out = ConVarFloat(convar);
    return true;
}

// 6 Dec 2026, for the half time voice: clears a cvar's "notify" flag, so
// changing it does not print "Server cvar ... changed" in every player's chat.
bool ServerConVarQuiet(const char *name)
{
    if (!s_cvar || !name)
    {
        return false;
    }
    using Fn = void *(REFUND_CALL *)(REFUND_THIS, const char *);
    void *convar = VirtualAt<Fn>(s_cvar, VTable::FindVar)(REFUND_THISCALL(s_cvar), name);
    if (!convar || !IsReadable(convar, 128))
    {
        return false;
    }
    const char *actual = ReadField<const char *>(convar, ConVarField::Name);
    if (!IsPropName(actual) || strcmp(actual, name))
    {
        return false;
    }
    constexpr int kNotify = 1 << 8; // FCVAR_NOTIFY
    const int flags = ReadField<int>(convar, ConVarField::Flags);
    if (flags & kNotify)
    {
        WriteField<int>(convar, ConVarField::Flags, flags & ~kNotify);
    }
    return true;
}

// 1 Dec 2026: a server console command.
bool ServerRunCommand(const char *command)
{
    if (!s_engine || !command)
    {
        return false;
    }
    using ServerCommandFn = void(REFUND_CALL *)(REFUND_THIS, const char *);
    VirtualAt<ServerCommandFn>(s_engine, VTable::ServerCommand)(REFUND_THISCALL(s_engine), command);
    return true;
}

void *ServerEntityByHandle(uint32_t handle)
{
    edict_t *edict = EdictFromHandle(handle);
    return edict ? EdictToBaseEntity(edict) : nullptr;
}

bool ServerEntityClassname(void *entity, char *out, int size)
{
    if (!entity || !out || size <= 0)
    {
        return false;
    }
    out[0] = '\0';
    return ToolsGetKeyValue(entity, "classname", out, size);
}

