// Part of silent_reload.cpp: pulled into that file by #include, in the order written there.
// Not built on its own and not in CMakeLists.txt.
//
// SILENT RELOAD: THE SERVER, WHO HEARS A RELOAD.
// Built for the game servers (Linux csgo_gc.so) and for local games (Windows csgc.dll).
// The server sends each reload sound to the players who could hear it. This narrows that list
// for a silent reload (FilterUserMessage and the stand-in recipient list), and TryHook puts
// the player command hook in the first time a real player is on the server.

//-----------------------------------------------------------------------------
// who hears a reload (the server's CS_UM_WeaponSound messages)
//-----------------------------------------------------------------------------

bool PlayerOrigin(int index, float out[3])
{
    void *entity = EntityAt(index);
    if (!entity || s_off.origin <= 0)
    {
        return false;
    }
    memcpy(out, static_cast<const uint8_t *>(entity) + s_off.origin, 12);
    return std::isfinite(out[0]) && std::isfinite(out[1]) && std::isfinite(out[2]);
}

// Which reloading player a CCSUsrMsg_WeaponSound is about. The message holds
// the player's entity index followed by their position (server.dll: index
// at +8, x y z at +0xC..+0x14); rather than trust one layout on both
// compilers, look for an index of a player who is reloading followed by
// that player's own position.
int MessagePlayer(const void *msg)
{
    if (!msg || !Refund::ServerMemoryReadable(msg, 0x40))
    {
        return 0;
    }
    const uint8_t *bytes = static_cast<const uint8_t *>(msg);
    for (int at = 4; at <= 0x2C; at += 4)
    {
        const int index = Field<int>(bytes, at);
        if (index < 1 || index > kMaxPlayers || !s_players[index].inReload)
        {
            continue;
        }
        float origin[3];
        if (!PlayerOrigin(index, origin))
        {
            continue;
        }
        bool same = true;
        for (int i = 0; i < 3; i++)
        {
            const float value = Field<float>(bytes, at + 4 + i * 4);
            same = same && std::isfinite(value) && std::fabs(value - origin[i]) < 4.0f;
        }
        if (same)
        {
            return index;
        }
    }
    return 0;
}

#if defined(_WIN32)
void *__fastcall ListDestroy(void *self, void *, unsigned)
{
    return self;
}
#else
void ListDestroy(void *)
{
}
#endif
bool REFUND_CALL ListReliable(REFUND_THIS)
{
    return static_cast<RecipientList *>(self)->reliable;
}
bool REFUND_CALL ListInit(REFUND_THIS)
{
    return static_cast<RecipientList *>(self)->init;
}
int REFUND_CALL ListCount(REFUND_THIS)
{
    return static_cast<RecipientList *>(self)->count;
}
int REFUND_CALL ListIndex(REFUND_THIS, int slot)
{
    const RecipientList *list = static_cast<RecipientList *>(self);
    return (slot >= 0 && slot < list->count) ? list->players[slot] : -1;
}

void *s_listVTable[4 + REFUND_VTABLE_DTOR_SLOTS];

// The original filter's own answers, through its vtable.
template<typename R, typename... Args>
R FilterCall(void *filter, int method, Args... args)
{
    using Fn = R(REFUND_CALL *)(REFUND_THIS, Args...);
    Fn fn = reinterpret_cast<Fn>((*reinterpret_cast<void ***>(filter))[REFUND_VTABLE_DTOR_SLOTS + method]);
    return fn(REFUND_THISCALL(filter), args...);
}

// Refund::SetUserMessageFilter: 0 send as the game asked, 1 do not send,
// 2 send to *replacement instead.
int FilterUserMessage(void *filter, int message, const void *msg, void **replacement)
{
    if (message != kWeaponSoundMessage || !filter || !GetConfig().SilentReloadEnabled())
    {
        return 0;
    }
    const int index = MessagePlayer(msg);
    if (!index)
    {
        return 0;
    }
    const Player &player = s_players[index];
    if (!player.silent)
    {
        // R is still down and the hold time is not up yet: this reload may
        // be about to turn silent, so its sound waits (only the very first
        // sound of a few guns comes this early)
        if (!player.decided && player.held)
        {
            s_soundsHeld++;
            return 1;
        }
        return 0;
    }

    const float radius = GetConfig().SilentReloadRadius();
    float from[3];
    if (radius <= 0.0f || !PlayerOrigin(index, from))
    {
        return 0;
    }
    if (!Refund::ServerMemoryReadable(*reinterpret_cast<void **>(filter), sizeof(void *) * (4 + REFUND_VTABLE_DTOR_SLOTS)))
    {
        return 0;
    }
    const int count = FilterCall<int>(filter, 2);
    if (count < 0 || count > 255)
    {
        return 0;
    }
    if (!s_listVTable[0])
    {
#if defined(_WIN32)
        s_listVTable[0] = reinterpret_cast<void *>(&ListDestroy);
#else
        s_listVTable[0] = reinterpret_cast<void *>(&ListDestroy);
        s_listVTable[1] = reinterpret_cast<void *>(&ListDestroy);
#endif
        s_listVTable[REFUND_VTABLE_DTOR_SLOTS + 0] = reinterpret_cast<void *>(&ListReliable);
        s_listVTable[REFUND_VTABLE_DTOR_SLOTS + 1] = reinterpret_cast<void *>(&ListInit);
        s_listVTable[REFUND_VTABLE_DTOR_SLOTS + 2] = reinterpret_cast<void *>(&ListCount);
        s_listVTable[REFUND_VTABLE_DTOR_SLOTS + 3] = reinterpret_cast<void *>(&ListIndex);
    }
    s_list.vtable = s_listVTable;
    s_list.reliable = FilterCall<bool>(filter, 0);
    s_list.init = FilterCall<bool>(filter, 1);
    s_list.count = 0;
    const float reach = radius * radius;
    for (int slot = 0; slot < count; slot++)
    {
        const int recipient = FilterCall<int, int>(filter, 3, slot);
        float to[3];
        if (recipient < 1 || recipient > kMaxPlayers || !PlayerOrigin(recipient, to))
        {
            continue; // not a player in the world (GOTV): not close by either
        }
        const float dx = to[0] - from[0];
        const float dy = to[1] - from[1];
        const float dz = to[2] - from[2];
        if ((recipient == index || dx * dx + dy * dy + dz * dz <= reach) && s_list.count < kMaxPlayers)
        {
            s_list.players[s_list.count++] = recipient;
        }
    }
    if (s_list.count == count)
    {
        return 0;
    }
    s_soundsNarrowed++;
    if (!s_list.count)
    {
        return 1;
    }
    *replacement = &s_list;
    return 2;
}

// Finds where the server's DLL starts in memory, from one of its functions.
bool ServerBaseFor(void *function)
{
#if defined(_WIN32)
    (void)function;
    HMODULE server = GetModuleHandleA("server.dll");
    s_serverBase = reinterpret_cast<uintptr_t>(server);
    return server != nullptr;
#else
    Dl_info where = {};
    if (!function || !dladdr(function, &where) || !where.dli_fbase || !where.dli_fname)
    {
        return false;
    }
    const char *file = strrchr(where.dli_fname, '/');
    file = file ? file + 1 : where.dli_fname;
    if (strcmp(file, "server.so") != 0)
    {
        return false;
    }
    s_serverBase = reinterpret_cast<uintptr_t>(where.dli_fbase);
    return true;
#endif
}

// Puts the command hook in through the first real player's vtable. Bots are
// CCSBot (another vtable), so only humans come here.
void TryHook()
{
    const int maxClients = MaxClients();
    bool sawPlayer = false;
    for (int i = 1; i <= maxClients; i++)
    {
        void *entity = EntityAt(i);
        if (!entity || !Refund::ServerMemoryReadable(entity, sizeof(void *)))
        {
            continue;
        }
        void **vtable = *reinterpret_cast<void ***>(entity);
        if (!Refund::ServerMemoryReadable(vtable + kProcessUsercmdsSlot, sizeof(void *)))
        {
            continue;
        }
        sawPlayer = true;
        if (!ServerBaseFor(vtable[kProcessUsercmdsSlot]))
        {
            continue;
        }
        const uintptr_t table = reinterpret_cast<uintptr_t>(vtable);
        const uintptr_t slot = reinterpret_cast<uintptr_t>(vtable[kProcessUsercmdsSlot]);
        if (table != s_serverBase + kPlayerVTableRva || slot != s_serverBase + kProcessUsercmdsRva)
        {
            continue; // a bot, or a server library these numbers are not for
        }
        if (!Refund::PatchServerVTable(entity, kProcessUsercmdsSlot, reinterpret_cast<void *>(&Hk_ProcessUsercmds),
                reinterpret_cast<void **>(&s_ogProcessUsercmds)))
        {
            s_hookState = -1;
            Platform::Print("silentreload: off, the player command hook could not be put in\n");
            return;
        }
        s_hookState = 1;
        Refund::SetUserMessageFilter(&FilterUserMessage);
        const bool sounds = Refund::InstallUserMessageHook(i);
        Platform::Print("silentreload: %s\n", sounds ? "reload sounds go only to players close by"
                                                       : "no hold on the reload sound messages, everyone hears them (quieter)");
        Platform::Print("silentreload: on (hold R %.2fs, reload x%.2f, sound x%.2f at most %d dB, heard within %.0f units)\n",
            GetConfig().SilentReloadHold(), GetConfig().SilentReloadTime(), GetConfig().SilentReloadVolume(),
            GetConfig().SilentReloadSoundLevel(), GetConfig().SilentReloadRadius());
        return;
    }
    // Players about but none with the expected vtable, for a good while:
    // this is not the server library the numbers are for.
    if (sawPlayer && ++s_hookTries > 20000)
    {
        s_hookState = -1;
        Platform::Print("silentreload: off, no player has the expected class (server base %08x)\n",
            static_cast<unsigned>(s_serverBase));
    }
}
