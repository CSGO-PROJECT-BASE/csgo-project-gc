// Part of refund.cpp: The one game event hook
// Not built on its own: refund.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
void OnGameEvent(void *event)
{
    const char *name = EventName(event);
    if (!name)
    {
        return;
    }

    if (!strcmp(name, "player_death"))
    {
        OnPlayerDeath(event);
    }
    else if (!strcmp(name, "player_spawn"))
    {
        // 20 Dec 2026: a new life starts with nothing to refund (warmup into
        // the match keeps the round number at 0, so the round alone misses it)
        if (void *player = PlayerByUserId(EventInt(event, "userid")))
        {
            ForgetPlayerPurchases(PlayerEdictIndex(BaseEntityToEdict(player)));
        }
    }
    else if (!strcmp(name, "round_prestart") || !strcmp(name, "round_start"))
    {
        CloseEnemyVoice();
    }
    else if (!strcmp(name, "announce_phase_end"))
    {
        OpenEnemyVoice("half time");
    }
    else if (!strcmp(name, "cs_win_panel_match"))
    {
        OpenEnemyVoice("end of the match");
    }
}

bool REFUND_CALL Hk_FireEvent(REFUND_THIS, void *event, bool dontBroadcast)
{
    if (event && s_edictList && s_enabled && EventUsable(event))
    {
        OnGameEvent(event);
    }

    return s_ogFireEvent(REFUND_THIS_FWD, event, dontBroadcast);
}

// Turns on the small extras, such as the in-air kill icon.
void InstallExtras()
{
    s_inAirIcon = GetConfig().InAirKillIcon();

    if (!s_gameEventManager)
    {
        Platform::Print("extras: no game event manager, in-air icon disabled\n");
        return;
    }

    Netvar var;
    if (FindNetvar("CCSPlayer", "m_fFlags", var))
    {
        s_extraOff.flags = var.offset;
    }
    if (FindNetvar("CCSPlayer", "m_hGroundEntity", var))
    {
        s_extraOff.groundEntity = var.offset;
    }
    if (FindNetvar("CCSPlayer", "movetype", var))
    {
        s_extraOff.moveType = var.offset;
    }
    if (FindNetvar("CCSPlayer", "m_nWaterLevel", var))
    {
        s_extraOff.waterLevel = var.offset;
    }

    if (s_extraOff.flags <= 0 || s_extraOff.groundEntity <= 0 || s_extraOff.moveType <= 0
        || s_extraOff.waterLevel <= 0 || s_off.lifeState < 0)
    {
        Platform::Print("extras: player netvars missing, in-air icon disabled\n");
        s_inAirIcon = false;
    }

    if (!IsReadable(GetVTable(s_gameEventManager) + VTable::FireEvent, sizeof(void *))
        || !PatchVTable(s_gameEventManager, VTable::FireEvent, reinterpret_cast<void *>(&Hk_FireEvent),
            reinterpret_cast<void **>(&s_ogFireEvent)))
    {
        Platform::Print("extras: game event hook FAILED, in-air icon disabled\n");
        return;
    }

    s_extrasHooked = true;
    Platform::Print("extras: in-air kill icon %s\n", s_inAirIcon ? "on" : "off");
}

