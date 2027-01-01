// Part of refund.cpp: The in-air kill icon
// Not built on its own: refund.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
//-----------------------------------------------------------------------------
// The in-air kill icon
//
// Rides on one more hook, IGameEventManager2::FireEvent, which every
// server-side game event passes through on its way to the players. Like the
// refund it lives in the GC, so it works on every server and offline with no
// plugin.
//
// CS:GO's kill feed has no "killer was in the air" icon
// and player_death has no field for one. The feed does have a "revenge" icon
// that competitive play never uses, switched on by the event's "revenge"
// field. So on a kill made while the killer is off the ground this sets
// revenge = 1 before the event goes out, and clears "revenge" and "dominated"
// on every other kill so the icon can only mean one thing. The game's kill
// feed layout (code.pbin, tools/pbin_killfeed.py) draws the jumping figure in
// that place. A client without the patched layout shows the old revenge icon.
// Off switch: "inair_kill_icon" "0".
//-----------------------------------------------------------------------------

constexpr int FlOnGround = 1 << 0;
constexpr int MoveTypeNoclip = 8;
constexpr int MoveTypeLadder = 9;

void *s_gameEventManager;

using FireEventFn = bool(REFUND_CALL *)(REFUND_THIS, void *, bool);
FireEventFn s_ogFireEvent;
bool s_extrasHooked;

struct ExtrasOffsets
{
    int flags = -1;        // CBasePlayer::m_fFlags
    int groundEntity = -1; // CBasePlayer::m_hGroundEntity
    int moveType = -1;     // CBaseEntity::movetype (a byte)
    int waterLevel = -1;   // CBasePlayer::m_nWaterLevel (a byte)
};

ExtrasOffsets s_extraOff;

bool s_inAirIcon;

const char *EventName(void *event)
{
    using Fn = const char *(REFUND_CALL *)(REFUND_THIS);
    return VirtualAt<Fn>(event, VTable::EventGetName)(REFUND_THISCALL(event));
}

int EventInt(void *event, const char *key)
{
    using Fn = int(REFUND_CALL *)(REFUND_THIS, const char *, int);
    return VirtualAt<Fn>(event, VTable::EventGetInt)(REFUND_THISCALL(event), key, 0);
}

// NOT CONNECTED: nothing in this release calls this. It is here if you need it.
float EventFloat(void *event, const char *key)
{
    using Fn = float(REFUND_CALL *)(REFUND_THIS, const char *, float);
    return VirtualAt<Fn>(event, VTable::EventGetFloat)(REFUND_THISCALL(event), key, 0.0f);
}

const char *EventString(void *event, const char *key)
{
    using Fn = const char *(REFUND_CALL *)(REFUND_THIS, const char *, const char *);
    const char *value = VirtualAt<Fn>(event, VTable::EventGetString)(REFUND_THISCALL(event), key, "");
    return value ? value : "";
}

void EventSetInt(void *event, const char *key, int value)
{
    using Fn = void(REFUND_CALL *)(REFUND_THIS, const char *, int);
    VirtualAt<Fn>(event, VTable::EventSetInt)(REFUND_THISCALL(event), key, value);
}

// The event interface is reached through hand-counted slots like everything
// else here, so the first event is checked before any is trusted: its vtable
// must be readable as far as the last slot used, and the name it gives must
// look like an event name. One failure switches the extras off for good.
bool EventUsable(void *event)
{
    static int state; // 0 unknown, 1 ok, -1 rejected

    if (state)
    {
        return state > 0;
    }

    state = -1;

    if (!IsReadable(event, sizeof(void *)))
    {
        Platform::Print("extras: game event %p is not readable, extras disabled\n", event);
        return false;
    }

    void **vtable = GetVTable(event);
    if (!IsReadable(vtable, sizeof(void *) * (VTable::EventSetInt + 1)))
    {
        Platform::Print("extras: game event vtable is not readable, extras disabled\n");
        return false;
    }

    const char *name = EventName(event);
    if (!name || !IsReadable(name, 2))
    {
        Platform::Print("extras: game event name is not readable, extras disabled\n");
        return false;
    }

    int length = 0;
    while (length < 64 && IsReadable(name + length, 1) && name[length])
    {
        char c = name[length];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'))
        {
            Platform::Print("extras: game event name does not look like one, extras disabled\n");
            return false;
        }
        length++;
    }

    if (length < 3 || length >= 64)
    {
        Platform::Print("extras: game event name has length %d, extras disabled\n", length);
        return false;
    }

    state = 1;
    Platform::Print("extras: game events ok (first seen: %s)\n", name);
    return true;
}

// Finds a player by their server number.
void *PlayerByUserId(int userId)
{
    if (userId <= 0 || !s_engine)
    {
        return nullptr;
    }

    using Fn = int(REFUND_CALL *)(REFUND_THIS, const edict_t *);
    for (int i = 1; i <= MaxClientIndex(); i++)
    {
        edict_t *edict = nullptr;
        void *player = PlayerAt(i, &edict);
        if (!player || !EngineUsable(edict))
        {
            continue;
        }

        if (VirtualAt<Fn>(s_engine, VTable::GetPlayerUserId)(REFUND_THISCALL(s_engine), edict) == userId)
        {
            return player;
        }
    }

    return nullptr;
}

// Guns, the Zeus and knives. Not a grenade, fire, the bomb or the world.
bool InAirWeaponCounts(const char *weapon)
{
    if (!weapon[0] || strstr(weapon, "grenade") || strstr(weapon, "projectile"))
    {
        return false;
    }

    static const char *const kNever[] = { "inferno", "molotov", "flashbang", "decoy", "planted_c4", "c4",
        "world", "worldspawn", "trigger_hurt", "env_fire", "prop_exploding_barrel" };
    for (const char *never : kNever)
    {
        if (!strcmp(weapon, never))
        {
            return false;
        }
    }

    return true;
}

// True when a player is in the air, not on the ground, a ladder or in water.
bool PlayerInAir(void *player)
{
    if (!PlayerAlive(player))
    {
        return false;
    }

    if (ReadField<int>(player, s_extraOff.flags) & FlOnGround)
    {
        return false;
    }

    if (ReadField<uint32_t>(player, s_extraOff.groundEntity) != InvalidEHandleIndex)
    {
        return false;
    }

    int moveType = ReadField<uint8_t>(player, s_extraOff.moveType);
    if (moveType == MoveTypeLadder || moveType == MoveTypeNoclip)
    {
        return false;
    }

    // 2 is waist deep, 3 is head under water
    return ReadField<uint8_t>(player, s_extraOff.waterLevel) < 2;
}

// Runs at each death: adds the jumping icon to the kill feed when the killer was
// in the air.
void OnPlayerDeath(void *event)
{
    if (!s_inAirIcon)
    {
        return;
    }

    int victimId = EventInt(event, "userid");
    int attackerId = EventInt(event, "attacker");
    bool inAir = false;

    if (attackerId > 0 && attackerId != victimId && InAirWeaponCounts(EventString(event, "weapon")))
    {
        void *attacker = PlayerByUserId(attackerId);
        inAir = attacker && PlayerInAir(attacker);
    }

    EventSetInt(event, "revenge", inAir ? 1 : 0);
    EventSetInt(event, "dominated", 0);

    if (inAir)
    {
        Platform::Print("extras: in-air kill by userid %d\n", attackerId);
    }
}
