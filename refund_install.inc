// Part of refund.cpp: Finding everything the refund needs and putting the hooks in
// Not built on its own: refund.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
//-----------------------------------------------------------------------------
// install
//-----------------------------------------------------------------------------

// Finds where the game keeps the player and round values this needs.
bool ResolvePlayerAndRules()
{
    bool ok = true;
    Netvar var;

    // a prop resolving to 0 means the offset came off the wrong SendProp field;
    // reading there hits the entity's vtable and writing there would corrupt it
    auto plausible = [](const Netvar &found) { return found.offset > 0 && found.offset < 0x8000; };

    auto resolve = [&](const char *cls, const char *prop, int &out, bool required) {
        if (FindNetvar(cls, prop, var) && plausible(var))
        {
            out = var.offset;
            Platform::Print("refund:   %s::%s = %d\n", cls, prop, var.offset);
            return;
        }

        Platform::Print("refund:   %s::%s = %s\n", cls, prop, required ? "MISSING" : "missing (optional)");
        ok = ok && !required;
    };

    auto resolveArray = [&](const char *cls, const char *prop, int &out, int &count, int &stride, bool required) {
        if (FindNetvar(cls, prop, var) && plausible(var) && var.elementCount > 0 && var.elementStride > 0)
        {
            out = var.offset;
            count = var.elementCount;
            stride = var.elementStride;
            Platform::Print("refund:   %s::%s = %d [%d] stride %d\n",
                cls, prop, var.elementCount ? var.offset : 0, var.elementCount, var.elementStride);
            return;
        }

        Platform::Print("refund:   %s::%s = %s\n", cls, prop, required ? "MISSING" : "missing (optional)");
        ok = ok && !required;
    };

    resolve("CCSPlayer", "m_iAccount", s_off.account, true);
    resolve("CCSPlayer", "m_bInBuyZone", s_off.inBuyZone, true);
    resolve("CCSPlayer", "m_lifeState", s_off.lifeState, true);
    resolve("CCSPlayer", "m_hActiveWeapon", s_off.activeWeapon, false);
    resolve("CCSPlayer", "m_iTeamNum", s_off.teamNum, false);
    resolve("CCSGameRulesProxy", "m_bFreezePeriod", s_off.freezePeriod, true);
    resolve("CCSGameRulesProxy", "m_bWarmupPeriod", s_off.warmupPeriod, false);
    resolve("CCSGameRulesProxy", "m_fRoundStartTime", s_off.roundStartTime, false);
    resolve("CCSGameRulesProxy", "m_totalRoundsPlayed", s_off.totalRoundsPlayed, false);

    resolveArray("CCSPlayer", "m_hMyWeapons",
        s_off.myWeapons, s_off.myWeaponsCount, s_off.myWeaponsStride, true);
    resolveArray("CCSPlayer", "m_iWeaponPurchasesThisRound",
        s_off.purchasesThisRound, s_off.purchasesCount, s_off.purchasesStride, false);
    // grenade counts; without it a stack is refunded whole, as it was before
    resolveArray("CCSPlayer", "m_iAmmo",
        s_off.ammo, s_off.ammoCount, s_off.ammoStride, false);

    resolve("CCSPlayer", "m_ArmorValue", s_off.armorValue, false);
    resolve("CCSPlayer", "m_bHasHelmet", s_off.hasHelmet, false);
    resolve("CCSPlayer", "m_bHasHeavyArmor", s_off.hasHeavyArmor, false);
    resolve("CCSPlayer", "m_bHasDefuser", s_off.hasDefuser, false);

    if (!EquipmentTracked())
    {
        Platform::Print("refund: armour/defuser netvars missing, equipment not refundable\n");
    }

    if (s_off.totalRoundsPlayed < 0)
    {
        Platform::Print("refund: no round counter, purchases will not expire at round end\n");
    }

    return ok;
}

// weapon props live on every concrete weapon class; pick whichever one carries
// the whole set rather than assuming a particular gun exists
bool ResolveWeaponProps()
{
    for (const std::string &className : s_classNames)
    {
        Netvar clip, def;
        if (!FindNetvar(className.c_str(), "m_iClip1", clip)
            || !FindNetvar(className.c_str(), "m_iItemDefinitionIndex", def))
        {
            continue;
        }

        s_off.clip1 = clip.offset;
        s_off.itemDefIndex = def.offset;

        Netvar var;
        if (FindNetvar(className.c_str(), "m_iPrimaryReserveAmmoCount", var))
        {
            s_off.reserveAmmo = var.offset;
        }

        if (FindNetvar(className.c_str(), "m_fLastShotTime", var))
        {
            s_off.lastShotTime = var.offset;
        }

        if (FindNetvar(className.c_str(), "m_iPrimaryAmmoType", var) && var.offset > 0)
        {
            s_off.primaryAmmoType = var.offset;
        }

        Platform::Print("refund: weapon props from %s: clip1 %d, def %d, reserve %d, lastShot %d, ammoType %d\n",
            className.c_str(), s_off.clip1, s_off.itemDefIndex, s_off.reserveAmmo, s_off.lastShotTime,
            s_off.primaryAmmoType);

        if (!StacksTracked())
        {
            Platform::Print("refund: grenade count netvars missing, a stack refunds whole\n");
        }

        // The ground pickup's props. They are members of CBaseEntity,
        // CBaseCombatWeapon and CWeaponCSBase, so every class carrying one has
        // it at the same place; m_hPrevOwner is only on the CS weapons, which
        // this class may not be, so that one is looked for on any class.
        auto offsetOn = [](const char *cls, const char *prop) {
            Netvar found;
            return FindNetvar(cls, prop, found) && found.offset > 0 && found.offset < 0x8000 ? found.offset : -1;
        };
        s_off.origin = offsetOn(className.c_str(), "m_vecOrigin");
        s_off.weaponOwner = offsetOn(className.c_str(), "m_hOwner");
        s_off.weaponState = offsetOn(className.c_str(), "m_iState");
        s_off.prevOwner = offsetOn(className.c_str(), "m_hPrevOwner");
        for (const std::string &other : s_classNames)
        {
            if (s_off.prevOwner >= 0)
            {
                break;
            }
            s_off.prevOwner = offsetOn(other.c_str(), "m_hPrevOwner");
        }
        Platform::Print("pickup: origin %d, owner %d, state %d, prevOwner %d\n",
            s_off.origin, s_off.weaponOwner, s_off.weaponState, s_off.prevOwner);

        if (s_off.reserveAmmo < 0 && s_off.lastShotTime < 0)
        {
            // with neither signal a fired-then-reloaded gun would look untouched
            Platform::Print("refund: no usable fired-state signal, disabled\n");
            return false;
        }

        return true;
    }

    Platform::Print("refund: no weapon class carried the required props\n");
    return false;
}

// The ConVar field offsets are calibrated from the first cvar we resolve, and
// the value is only trusted once the name at ConCommandBase's fixed offset
// reads back as the cvar we actually asked for.
void *ResolveConVar(const char *name, float minValue, float maxValue)
{
    if (!s_cvar)
    {
        return nullptr;
    }

    using Fn = void *(REFUND_CALL *)(REFUND_THIS, const char *);
    void *convar = VirtualAt<Fn>(s_cvar, VTable::FindVar)(REFUND_THISCALL(s_cvar), name);

    if (!convar || !IsReadable(convar, 128))
    {
        Platform::Print("refund: cvar %s not found\n", name);
        return nullptr;
    }

    const char *actual = ReadField<const char *>(convar, ConVarField::Name);
    if (!IsPropName(actual) || strcmp(actual, name))
    {
        Platform::Print("refund: ConVar layout check failed for %s\n", name);
        return nullptr;
    }

    if (!s_convarLayout.valid && !CalibrateConVarLayout(convar, name))
    {
        Platform::Print("refund: could not calibrate ConVar layout from %s\n", name);

        // the object's first words, so a layout that differs on this build
        // can be read off the log: each is printed raw, then as what it looks
        // like (the cvar itself, a readable string, or a float)
        for (int word = 0; word < 24; word++)
        {
            uint32_t raw = ReadField<uint32_t>(convar, word * 4);
            const void *asPointer = reinterpret_cast<const void *>(static_cast<uintptr_t>(raw));
            float asFloat = ReadField<float>(convar, word * 4);
            const char *looksLike = asPointer == convar ? "self" : IsPropName(static_cast<const char *>(asPointer)) ? "str" : "";
            if (looksLike[0] == 's' && looksLike[1] == 't')
            {
                Platform::Print("refund:   +%-3d %08x  str \"%.32s\"\n", word * 4, raw, static_cast<const char *>(asPointer));
            }
            else
            {
                Platform::Print("refund:   +%-3d %08x  %s int %d float %g\n", word * 4, raw, looksLike, static_cast<int>(raw), asFloat);
            }
        }
        return nullptr;
    }

    float value = ConVarFloat(convar);
    if (!(value >= minValue) || value > maxValue)
    {
        Platform::Print("refund: cvar %s read as %f, rejected\n", name, value);
        return nullptr;
    }

    Platform::Print("refund: %s = %.1f\n", name, value);
    return convar;
}

void ResolveConVars()
{
    // warmup.cfg sets mp_buytime 9999, so the ceiling has to be above that
    s_buyTimeConVar = ResolveConVar("mp_buytime", 1.0f, 100000.0f);
    s_maxMoneyConVar = ResolveConVar("mp_maxmoney", 1.0f, 1000000.0f);
    s_grenadeTotalConVar = ResolveConVar("ammo_grenade_limit_total", 0.0f, 100.0f);
    s_flashLimitConVar = ResolveConVar("ammo_grenade_limit_flashbang", 0.0f, 100.0f);

    if (!s_buyTimeConVar)
    {
        Platform::Print("refund: mp_buytime unreadable, buy period taken as refund_buytime = %.0fs from config\n",
            GetConfig().RefundBuyTime());
    }
}

// Goes through the game's network tables to find each value's place.
bool BuildNetvars(ServerClass *head)
{
    const SendTable *first = head->m_pTable;
    Platform::Print("refund: first table %p (%s: %d props at %p)\n", static_cast<const void *>(first),
        first && IsReadable(first, sizeof(SendTable)) && IsPropName(first->m_pNetTableName) ? first->m_pNetTableName : "?",
        first && IsReadable(first, sizeof(SendTable)) ? first->m_nProps : -1,
        first && IsReadable(first, sizeof(SendTable)) ? first->m_pProps : nullptr);

    if (!CalibrateSendPropLayout(head->m_pTable))
    {
        Platform::Print("refund: FAILED to calibrate SendProp layout, disabled\n");
        return false;
    }

    Platform::Print("refund: SendProp stride %d, name +%d, offset +%d\n",
        s_propLayout.stride, s_propLayout.nameOffset, s_propLayout.offsetOffset);

    for (ServerClass *cls = head; cls; cls = cls->m_pNext)
    {
        if (!IsReadable(cls, sizeof(ServerClass)) || !IsPropName(cls->m_pNetworkName))
        {
            break;
        }

        s_classNames.emplace_back(cls->m_pNetworkName);

        WalkSendTable(s_classNames.back(), cls->m_pTable, 0, 0);

        if (s_classNames.size() > 4096)
        {
            break;
        }
    }

    Platform::Print("refund: %zu server classes, %zu netvars\n",
        s_classNames.size(), s_netvars.size());

    return true;
}

bool s_installAttempted;

// The refund button state reaches the client as "setinfo cs_refund ..." sent
// through IVEngineServer::ClientCommand. A client only runs server-sent
// commands that carry FCVAR_SERVER_CAN_EXECUTE (cl_restrict_server_commands),
// and it exempts itself when it is the listen-server host -- which is why the
// button works offline and never appears on a dedicated server. setinfo has
// no such flag, so the client-side copy of this module gives it one. setinfo
// can only touch FCVAR_USERINFO cvars (it refuses anything else), so what a
// server gains is the ability to set userinfo keys, which is what it needs.
constexpr int FcvarServerCanExecute = 1 << 28;

// Makes the console command setinfo usable on a local server, where the engine
// hides it.
void UnlockSetinfoForServer()
{
    static bool s_done;
    if (s_done || !s_cvar)
    {
        return;
    }
    s_done = true;

    using Fn = void *(REFUND_CALL *)(REFUND_THIS, const char *);
    void *command = VirtualAt<Fn>(s_cvar, VTable::FindCommand)(REFUND_THISCALL(s_cvar), "setinfo");
    if (!command || !IsReadable(command, 24))
    {
        // a dedicated server has no setinfo; nothing to do here
        return;
    }

    const char *actual = ReadField<const char *>(command, ConVarField::Name);
    if (!IsPropName(actual) || strcmp(actual, "setinfo"))
    {
        Platform::Print("refund: setinfo lookup returned '%s', leaving it alone\n", IsPropName(actual) ? actual : "?");
        return;
    }

    int flags = ReadField<int>(command, ConVarField::Flags);
    if (flags & FcvarServerCanExecute)
    {
        return;
    }

    WriteField<int>(command, ConVarField::Flags, flags | FcvarServerCanExecute);
    Platform::Print("refund: setinfo marked server-executable (flags %08x) so cs_refund reaches this client\n",
        flags | FcvarServerCanExecute);
}

// Sets everything up once the server has started. Tries again on the next tick
// when it has not.
void TryInstall()
{
    if (!GetConfig().RefundEnabled())
    {
        Platform::Print("refund: disabled by config.txt (refund_enabled 0)\n");
        Platform::Print("pickup: off as well, it runs on the refund's hooks\n");
        s_installAttempted = true;
        return;
    }

#if defined(_WIN32)
    HMODULE server = GetModuleHandleA("server.dll");
    if (!server)
    {
        // listen server not started yet, try again next frame
        return;
    }

    auto factory = reinterpret_cast<CreateInterfaceFn>(GetProcAddress(server, "CreateInterface"));
#else
    LinuxModule server;
    if (!FindLinuxModule(kServerModuleNames, std::size(kServerModuleNames), server))
    {
        // server library not loaded yet, try again next frame
        return;
    }

    auto factory = reinterpret_cast<CreateInterfaceFn>(dlsym(server.handle, "CreateInterface"));
#endif
    if (!factory)
    {
        Platform::Print("refund: the server library has no CreateInterface, disabled\n");
        s_installAttempted = true;
        return;
    }

    s_serverGameDll = factory("ServerGameDLL005", nullptr);
    s_serverGameClients = factory("ServerGameClients004", nullptr);
    s_serverGameEnts = factory("ServerGameEnts001", nullptr);
    s_serverTools = factory("VSERVERTOOLS001", nullptr);
    s_playerInfoManager = factory("PlayerInfoManager002", nullptr);

#if defined(_WIN32)
    if (HMODULE engine = GetModuleHandleA("engine.dll"))
    {
        if (auto engineFactory = reinterpret_cast<CreateInterfaceFn>(GetProcAddress(engine, "CreateInterface")))
        {
            s_engine = engineFactory("VEngineServer023", nullptr);
            s_gameEventManager = engineFactory("GAMEEVENTSMANAGER002", nullptr);
        }
    }

    if (HMODULE vstdlib = GetModuleHandleA("vstdlib.dll"))
    {
        if (auto cvarFactory = reinterpret_cast<CreateInterfaceFn>(GetProcAddress(vstdlib, "CreateInterface")))
        {
            s_cvar = cvarFactory("VEngineCvar007", nullptr);
        }
    }
#else
    if (LinuxModule engine; FindLinuxModule(kEngineModuleNames, std::size(kEngineModuleNames), engine))
    {
        if (auto engineFactory = reinterpret_cast<CreateInterfaceFn>(dlsym(engine.handle, "CreateInterface")))
        {
            s_engine = engineFactory("VEngineServer023", nullptr);
            s_gameEventManager = engineFactory("GAMEEVENTSMANAGER002", nullptr);
        }
    }

    if (LinuxModule vstdlib; FindLinuxModule(kVstdlibModuleNames, std::size(kVstdlibModuleNames), vstdlib))
    {
        if (auto cvarFactory = reinterpret_cast<CreateInterfaceFn>(dlsym(vstdlib.handle, "CreateInterface")))
        {
            s_cvar = cvarFactory("VEngineCvar007", nullptr);
        }
    }
#endif

    UnlockSetinfoForServer();

    if (!s_serverGameDll || !s_serverGameClients || !s_serverGameEnts || !s_serverTools)
    {
        Platform::Print("refund: missing server interfaces (dll %p clients %p ents %p tools %p), disabled\n",
            s_serverGameDll, s_serverGameClients, s_serverGameEnts, s_serverTools);
        s_installAttempted = true;
        return;
    }

    // One line per step from here on. This is the only code in the module
    // that calls into the server through hand-counted vtable slots, and if
    // a slot is wrong on some build the process dies in it -- so the log has
    // to say which step was the last one that ran.
    Platform::Print("refund: interfaces resolved (dll %p clients %p ents %p tools %p engine %p cvar %p)\n",
        s_serverGameDll, s_serverGameClients, s_serverGameEnts, s_serverTools, s_engine, s_cvar);

    using GetAllServerClassesFn = ServerClass *(REFUND_CALL *)(REFUND_THIS);
    ServerClass *head = VirtualAt<GetAllServerClassesFn>(s_serverGameDll, VTable::GetAllServerClasses)(
        REFUND_THISCALL(s_serverGameDll));

    if (!head || !IsReadable(head, sizeof(ServerClass)) || !IsPropName(head->m_pNetworkName))
    {
        // the class list is built by static initializers, so it should be valid
        // the moment the module is loaded; bail rather than guess
        Platform::Print("refund: GetAllServerClasses returned %p, disabled\n", head);
        s_installAttempted = true;
        return;
    }

    s_installAttempted = true;
    Platform::Print("refund: server class list ok (first %s)\n", head->m_pNetworkName);

    if (s_playerInfoManager)
    {
        using Fn = CGlobalVars *(REFUND_CALL *)(REFUND_THIS);
        s_globals = VirtualAt<Fn>(s_playerInfoManager, VTable::GetGlobalVars)(REFUND_THISCALL(s_playerInfoManager));
        Platform::Print("refund: globals %p\n", static_cast<void *>(s_globals));
    }

    if (!BuildNetvars(head))
    {
        return;
    }
    Platform::Print("refund: netvars built\n");

    bool ok = ResolvePlayerAndRules();
    Platform::Print("refund: player/rules %s\n", ok ? "ok" : "FAILED");
    ok = ResolveWeaponProps() && ok;
    Platform::Print("refund: weapon props %s\n", ok ? "ok" : "FAILED");

    ResolveConVars();
    Platform::Print("refund: convars resolved (buytime %p maxmoney %p)\n", s_buyTimeConVar, s_maxMoneyConVar);

    if (!ok)
    {
        Platform::Print("refund: required netvars missing, disabled\n");
        return;
    }

    bool hooked = PatchVTable(s_serverGameDll, VTable::ServerActivate,
                      reinterpret_cast<void *>(&Hk_ServerActivate), reinterpret_cast<void **>(&s_ogServerActivate))
        && PatchVTable(s_serverGameDll, VTable::LevelShutdown,
            reinterpret_cast<void *>(&Hk_LevelShutdown), reinterpret_cast<void **>(&s_ogLevelShutdown))
        && PatchVTable(s_serverGameClients, VTable::ClientCommand,
            reinterpret_cast<void *>(&Hk_ClientCommand), reinterpret_cast<void **>(&s_ogClientCommand));

    if (!hooked)
    {
        Platform::Print("refund: hook install FAILED, disabled\n");
        return;
    }

    s_enabled = true;
    Platform::Print("refund: enabled - bind a key to \"buy refund\"\n");
    // 14 Nov 2026: the one start-up line a player can use, now that the rest
    // of the GC's lines stay out of the console.
    Platform::Tell("Refund what you just bought in the buy zone: bind a key to \"buy refund\" "
                   "(for example: bind f2 \"buy refund\")\n");

    s_groundEnabled = GetConfig().GroundPickupEnabled() && GroundTracked();
    Platform::Print("pickup: %s\n", s_groundEnabled ? "enabled - the buy menu lists teammates' drops"
            : !GetConfig().GroundPickupEnabled() ? "disabled by config.txt (ground_pickup_enabled 0)"
                                                 : "disabled, netvars missing");

    InstallExtras();
}

