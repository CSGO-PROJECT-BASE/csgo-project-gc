// Part of refund.cpp: The buy menu's list of guns on the ground, and picking one up
// Not built on its own: refund.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
//-----------------------------------------------------------------------------
// ground pickup
//
// CS2's buy menu lists the guns lying in your spawn that you or a teammate
// dropped, and a click picks one up. This is built the same way as the
// refund: the server side of this module notices the drops, pushes each
// player the list of what they may take as "setinfo cs_ground ...", and the
// buy menu (the patched buymenu.js) draws it to the right of the wheel and
// sends "buy pickup <entity index>" when one is clicked.
//
// What is listed, and what a pickup is allowed to take:
//   - a weapon that left a LIVING player's hands while that player stood in
//     a buy zone during the buy period: a G-drop, or the gun a buy pushed out
//     of its slot. Death drops never count, nor does anything dropped before
//     or after the buy period, or in an earlier round;
//   - dropped by you or by a player who was on your team when they dropped it;
//   - still lying on the ground, ownerless, with the dropper still recorded
//     as its previous owner (anyone else touching it since ends that), and
//     settled: at rest, and more than a second since it was dropped;
//   - only while the picker is alive, standing in a buy zone, in buy time;
//   - guns, pistols, grenades and the Zeus. Never the bomb or a knife.
//
// Every one of those is checked again when "buy pickup" arrives, so a
// hand-typed command or an edited buy menu cannot take anything the list
// would not have offered.
//
// Picking up is the game's own pickup: the weapon is moved to the picker's
// feet (IServerTools::SetKeyValue "origin", the same path the map loader
// uses to place every entity) and the player's own touch takes it. A gun or
// pistol already carried in that slot is then dropped with the game's own
// "drop", which is how CS2 swaps them, and that dropped gun then shows up in
// the list like any other. The swapped-out gun cannot be grabbed straight
// back by accident: CBaseCombatWeapon::Drop turns a weapon's pickup touch off
// for a second after it leaves someone's hands.
//-----------------------------------------------------------------------------

// how far from the picker a listed weapon may lie; a sanity cap, not the
// real rule (the real rule is that it was dropped inside the buy zone)
constexpr float GroundPickupRange = 1500.0f;
// The most rows listed at once, nearest first. A row is one kind of weapon
// with a count ("AK-47 x3"), so twelve rows covers far more than twelve
// weapons; the buy menu shows them as two columns of six.
constexpr size_t GroundMaxListed = 12;
// A cvar value travels in a 260 character buffer; the list stays well inside.
constexpr size_t GroundMaxStateLength = 240;
// a pickup that has not reached the player's hands by then is reported
constexpr auto GroundPickupTimeout = std::chrono::milliseconds{ 1500 };

enum GroundSlot
{
    GroundNone = 0,
    GroundPrimary,
    GroundSecondary,
    GroundGrenade,
    GroundTaser
};

// Which loadout slot an item definition goes in, and its short name -- the
// one the buy command and the equipment icons use. Keyed on the item
// definition rather than the classname, because the classname lies for the
// alternates (a USP-S is a weapon_hkp2000 entity, an M4A1-S a weapon_m4a1).
// Anything not listed (the bomb, knives, the shield, healthshots) is never
// offered.
// A CS2-model gun (item 9000 plus the stock gun's number, cs2_items.cpp: the AK-47 | Inheritance on the
// CS2 AK is 9007) is the stock gun for the pickup list. Without this a dropped CS2-model gun was never
// listed (13 Dec 2026: "ak on ground in buy zone not pickable in buy menu", a teammate's drop in spawn
// during freeze time).
int GroundStockDef(int itemDefIndex)
{
    return itemDefIndex > 9000 && itemDefIndex < 9100 ? itemDefIndex - 9000 : itemDefIndex;
}

// The buy menu slot of a gun on the ground.
GroundSlot GroundSlotForItemDef(int itemDefIndex, const char **shortName = nullptr)
{
    itemDefIndex = GroundStockDef(itemDefIndex);
    struct Entry
    {
        int def;
        GroundSlot slot;
        const char *name;
    };

    static const Entry entries[] = {
        { 1, GroundSecondary, "deagle" },
        { 2, GroundSecondary, "elite" },
        { 3, GroundSecondary, "fiveseven" },
        { 4, GroundSecondary, "glock" },
        { 30, GroundSecondary, "tec9" },
        { 32, GroundSecondary, "hkp2000" },
        { 36, GroundSecondary, "p250" },
        { 61, GroundSecondary, "usp_silencer" },
        { 63, GroundSecondary, "cz75a" },
        { 64, GroundSecondary, "revolver" },

        { 7, GroundPrimary, "ak47" },
        { 8, GroundPrimary, "aug" },
        { 9, GroundPrimary, "awp" },
        { 10, GroundPrimary, "famas" },
        { 11, GroundPrimary, "g3sg1" },
        { 13, GroundPrimary, "galilar" },
        { 14, GroundPrimary, "m249" },
        { 16, GroundPrimary, "m4a1" },
        { 17, GroundPrimary, "mac10" },
        { 19, GroundPrimary, "p90" },
        { 23, GroundPrimary, "mp5sd" },
        { 24, GroundPrimary, "ump45" },
        { 25, GroundPrimary, "xm1014" },
        { 26, GroundPrimary, "bizon" },
        { 27, GroundPrimary, "mag7" },
        { 28, GroundPrimary, "negev" },
        { 29, GroundPrimary, "sawedoff" },
        { 33, GroundPrimary, "mp7" },
        { 34, GroundPrimary, "mp9" },
        { 35, GroundPrimary, "nova" },
        { 38, GroundPrimary, "scar20" },
        { 39, GroundPrimary, "sg556" },
        { 40, GroundPrimary, "ssg08" },
        { 60, GroundPrimary, "m4a1_silencer" },

        { 43, GroundGrenade, "flashbang" },
        { 44, GroundGrenade, "hegrenade" },
        { 45, GroundGrenade, "smokegrenade" },
        { 46, GroundGrenade, "molotov" },
        { 47, GroundGrenade, "decoy" },
        { 48, GroundGrenade, "incgrenade" },
        { 68, GroundGrenade, "tagrenade" },

        { 31, GroundTaser, "taser" },
    };

    for (const Entry &entry : entries)
    {
        if (entry.def == itemDefIndex)
        {
            if (shortName)
            {
                *shortName = entry.name;
            }
            return entry.slot;
        }
    }

    return GroundNone;
}

struct GroundDrop
{
    uint32_t handle = InvalidEHandleIndex; // as it sat in the dropper's m_hMyWeapons (a buy drop: its own handle)
    void *entity = nullptr;                // the weapon itself, so a reused edict slot never matches
    uint32_t prevOwnerAtDrop = InvalidEHandleIndex; // m_hPrevOwner when recorded; any change means someone touched it
    int dropper = -1;                      // edict index
    int team = 0;                          // the dropper's team when they dropped it
    int round = -1;
    int itemDefIndex = -1;

    // A dropped weapon is a physics object. Moving it only moves the entity,
    // so while it is still flying or rolling the physics puts it straight
    // back; and CBaseCombatWeapon::Drop turns its pickup touch off for a
    // second anyway. So a weapon is only offered once it has lain still for
    // a couple of scans and is past that second.
    std::chrono::steady_clock::time_point droppedAt;
    float lastOrigin[3] = {};
    int stillScans = 0;
};

// how long a dropped weapon waits before it is offered, and how many scans
// (100 ms apart) it has to lie still first
constexpr auto GroundSettleTime = std::chrono::milliseconds{ 1200 };
constexpr int GroundStillScans = 2;

// what each player was carrying at the last look, to see drops happen
struct HeldSnapshot
{
    std::vector<uint32_t> handles;
    bool alive = false;
    bool inBuyZone = false;
    int team = 0;
};

struct PendingPickup
{
    int playerIndex = -1;
    uint32_t handle = InvalidEHandleIndex;
    std::string name;
    std::chrono::steady_clock::time_point deadline;
};

std::vector<GroundDrop> s_drops;
std::unordered_map<int, HeldSnapshot> s_held;
std::vector<PendingPickup> s_pendingPickups;
std::unordered_map<int, std::string> s_pushedGround;
int s_clientMax;
bool s_groundEnabled;

bool GroundTracked()
{
    return s_off.origin >= 0 && s_off.teamNum >= 0 && s_off.weaponOwner >= 0 && s_off.prevOwner >= 0
        && s_off.itemDefIndex >= 0 && s_off.inBuyZone >= 0 && s_off.lifeState >= 0 && s_off.myWeapons >= 0;
}

int MaxClientIndex()
{
    int count = s_clientMax;
    if (count <= 0 && s_globals)
    {
        count = s_globals->maxClients;
    }
    return std::clamp(count, 0, 64);
}

// CBaseEntity::m_vecOrigin. Every weapon lying loose and every player is
// unparented, so the local origin IS the world position.
bool ReadOrigin(void *entity, float out[3])
{
    if (!entity || s_off.origin < 0)
    {
        return false;
    }

    for (int i = 0; i < 3; i++)
    {
        out[i] = ReadField<float>(entity, s_off.origin + i * 4);
        if (!std::isfinite(out[i]) || std::fabs(out[i]) > 65536.0f)
        {
            return false;
        }
    }

    return true;
}

float DistanceSquared(const float a[3], const float b[3])
{
    float dx = a[0] - b[0];
    float dy = a[1] - b[1];
    float dz = a[2] - b[2];
    return dx * dx + dy * dy + dz * dz;
}

void *PlayerAt(int index, edict_t **edictOut = nullptr)
{
    if (!s_edictList || index <= 0 || index > MaxClientIndex())
    {
        return nullptr;
    }

    edict_t *edict = s_edictList + index;
    void *player = EdictToBaseEntity(edict);
    if (edictOut)
    {
        *edictOut = edict;
    }
    return player;
}

bool PlayerAlive(void *player)
{
    return ReadField<uint8_t>(player, s_off.lifeState) == LifeAlive;
}

int TeamOf(void *entity)
{
    return ReadField<int>(entity, s_off.teamNum);
}

// The weapon a drop points at, if it is still lying there untouched: nobody
// holds it, the game still names the dropper as its last owner, and it is
// still the same kind of item (an edict slot freed and reused by something
// else fails one of these).
void *LiveGroundWeapon(const GroundDrop &drop, edict_t **edictOut = nullptr)
{
    edict_t *weaponEdict = EdictFromHandle(drop.handle);
    void *weapon = weaponEdict ? EdictToBaseEntity(weaponEdict) : nullptr;
    if (!weapon)
    {
        return nullptr;
    }

    if (ReadField<uint32_t>(weapon, s_off.weaponOwner) != InvalidEHandleIndex)
    {
        return nullptr;
    }

    // WEAPON_NOT_CARRIED; a weapon in someone's hands or on their back is not 0
    if (s_off.weaponState >= 0 && ReadField<int>(weapon, s_off.weaponState) != 0)
    {
        return nullptr;
    }

    // Anyone who picks it up and drops it again becomes its previous owner,
    // so an unchanged value means nobody has had it since it was recorded.
    if (ReadField<uint32_t>(weapon, s_off.prevOwner) != drop.prevOwnerAtDrop)
    {
        return nullptr;
    }

    if (ReadField<uint16_t>(weapon, s_off.itemDefIndex) != drop.itemDefIndex)
    {
        return nullptr;
    }

    if (drop.entity && weapon != drop.entity)
    {
        return nullptr;
    }

    if (edictOut)
    {
        *edictOut = weaponEdict;
    }
    return weapon;
}

bool GroundDropSettled(const GroundDrop &drop)
{
    return drop.stillScans >= GroundStillScans
        && std::chrono::steady_clock::now() - drop.droppedAt >= GroundSettleTime;
}

// Notes a gun that was dropped, and by whom.
void RecordGroundDrop(uint32_t handle, int dropper, int team, int round)
{
    edict_t *weaponEdict = EdictFromHandle(handle);
    void *weapon = weaponEdict ? EdictToBaseEntity(weaponEdict) : nullptr;
    if (!weapon)
    {
        // refunded, or a grenade that was thrown: gone, not dropped
        return;
    }

    // dropped out of this player's hands: the game names them as its last owner
    const uint32_t prevOwner = ReadField<uint32_t>(weapon, s_off.prevOwner);
    if (prevOwner == InvalidEHandleIndex || static_cast<int>(prevOwner & EntEntryMask) != dropper)
    {
        return;
    }

    GroundDrop drop;
    drop.handle = handle;
    drop.prevOwnerAtDrop = prevOwner;
    drop.dropper = dropper;
    drop.team = team;
    drop.round = round;
    drop.itemDefIndex = ReadField<uint16_t>(weapon, s_off.itemDefIndex);
    drop.droppedAt = std::chrono::steady_clock::now();
    ReadOrigin(weapon, drop.lastOrigin);

    const char *shortName = nullptr;
    if (GroundSlotForItemDef(drop.itemDefIndex, &shortName) == GroundNone)
    {
        return;
    }

    // handed straight to someone else, or not really on the floor
    if (!LiveGroundWeapon(drop))
    {
        return;
    }
    drop.entity = weapon;

    s_drops.erase(std::remove_if(s_drops.begin(), s_drops.end(),
                      [&](const GroundDrop &old) { return (old.handle & EntEntryMask) == (handle & EntEntryMask); }),
        s_drops.end());
    s_drops.push_back(drop);

    Platform::Print("pickup: player %d dropped %s in the buy zone (entity %d, team %d)\n",
        dropper, shortName, static_cast<int>(handle & EntEntryMask), team);
}

// Which edict slots hold an entity, for spotting what a buy creates.
void SnapshotFullEdicts(std::vector<uint8_t> &out)
{
    out.assign(MaxEdicts, 0);
    if (!s_edictList)
    {
        return;
    }
    for (int i = 1; i < MaxEdicts; i++)
    {
        const edict_t *edict = s_edictList + i;
        out[i] = !edict->IsFree() && edict->IsFull();
    }
}

// Holding Ctrl in the buy menu buys for a teammate: the game makes the weapon
// and puts it straight on the floor in front of the buyer. It is never in
// anyone's hands, so the drop scan never sees it leave them -- but it is a
// weapon on the ground in spawn that the team should be able to take. So a
// buy that spent money is checked for weapons that appeared on the floor
// during it, and those are recorded as dropped by the buyer.
void RecordBuyDrops(edict_t *playerEdict, void *player, const std::vector<uint8_t> &fullBefore)
{
    if (!s_groundEnabled || !s_edictList || fullBefore.size() != static_cast<size_t>(MaxEdicts)
        || !PlayerAlive(player) || !ReadField<uint8_t>(player, s_off.inBuyZone) || !InBuyPeriod())
    {
        return;
    }

    const int buyer = PlayerEdictIndex(playerEdict);
    const int maxClients = MaxClientIndex();

    for (int i = maxClients + 1; i < MaxEdicts; i++)
    {
        edict_t *edict = s_edictList + i;
        if (fullBefore[i] || edict->IsFree() || !edict->IsFull())
        {
            continue;
        }

        void *weapon = EdictToBaseEntity(edict);
        if (!weapon)
        {
            continue;
        }

        // checked before any weapon-sized read: this slot could hold anything
        char classname[64] = {};
        if (!ToolsGetKeyValue(weapon, "classname", classname, sizeof(classname)) || strncmp(classname, "weapon_", 7))
        {
            continue;
        }

        if (ReadField<uint32_t>(weapon, s_off.weaponOwner) != InvalidEHandleIndex)
        {
            continue; // it went into someone's hands after all
        }

        // the game may or may not name the buyer as its previous owner; either
        // way, nobody else can have had it yet
        const uint32_t prevOwner = ReadField<uint32_t>(weapon, s_off.prevOwner);
        if (prevOwner != InvalidEHandleIndex && static_cast<int>(prevOwner & EntEntryMask) != buyer)
        {
            continue;
        }

        GroundDrop drop;
        drop.handle = EntityOwnHandle(weapon);
        drop.entity = weapon;
        drop.prevOwnerAtDrop = prevOwner;
        drop.dropper = buyer;
        drop.team = TeamOf(player);
        drop.round = CurrentRound();
        drop.itemDefIndex = ReadField<uint16_t>(weapon, s_off.itemDefIndex);
        drop.droppedAt = std::chrono::steady_clock::now();
        ReadOrigin(weapon, drop.lastOrigin);

        const char *shortName = nullptr;
        if (GroundSlotForItemDef(drop.itemDefIndex, &shortName) == GroundNone || !LiveGroundWeapon(drop))
        {
            continue;
        }

        s_drops.erase(std::remove_if(s_drops.begin(), s_drops.end(),
                          [&](const GroundDrop &old) { return static_cast<int>(old.handle & EntEntryMask) == i; }),
            s_drops.end());
        s_drops.push_back(drop);

        Platform::Print("pickup: player %d bought %s onto the floor (entity %d, team %d)\n",
            buyer, shortName, i, drop.team);
    }
}

// Looks at what every player is carrying, and records what left the hands of
// a living player standing in a buy zone since the last look.
void ScanForDrops()
{
    const bool buyPeriod = InBuyPeriod();
    const int round = CurrentRound();

    s_drops.erase(std::remove_if(s_drops.begin(), s_drops.end(),
                      [&](const GroundDrop &drop) {
                          return (round >= 0 && drop.round != round) || !LiveGroundWeapon(drop);
                      }),
        s_drops.end());

    // still lying where it was at the last look?
    for (GroundDrop &drop : s_drops)
    {
        float now[3];
        if (!ReadOrigin(LiveGroundWeapon(drop), now))
        {
            drop.stillScans = 0;
            continue;
        }

        drop.stillScans = DistanceSquared(now, drop.lastOrigin) < 1.0f ? drop.stillScans + 1 : 0;
        memcpy(drop.lastOrigin, now, sizeof(now));
    }

    const int maxClients = MaxClientIndex();
    for (int index = 1; index <= maxClients; index++)
    {
        void *player = PlayerAt(index);
        if (!player)
        {
            s_held.erase(index);
            continue;
        }

        HeldSnapshot now;
        CollectWeaponHandles(player, now.handles);
        now.alive = PlayerAlive(player);
        now.inBuyZone = ReadField<uint8_t>(player, s_off.inBuyZone) != 0;
        now.team = TeamOf(player);

        auto it = s_held.find(index);
        if (it != s_held.end() && buyPeriod && it->second.alive && now.alive
            && (it->second.inBuyZone || now.inBuyZone))
        {
            for (uint32_t handle : it->second.handles)
            {
                if (std::find(now.handles.begin(), now.handles.end(), handle) == now.handles.end())
                {
                    RecordGroundDrop(handle, index, it->second.team, round);
                }
            }
        }

        s_held[index] = std::move(now);
    }
}

// "entity:shortname:itemdef:mine:dropper:count" per kind of weapon, nearest first -- what
// the buy menu needs to draw a row and to ask for it back. Only digits,
// lowercase names and separators ever go in, so nothing from a player
// (a name, say) can end up inside the quoted setinfo.
std::string GroundStateFor(int index, void *player, bool buyPeriod, int round)
{
    if (!buyPeriod || !PlayerAlive(player) || !ReadField<uint8_t>(player, s_off.inBuyZone))
    {
        return std::string();
    }

    float at[3];
    if (!ReadOrigin(player, at))
    {
        return std::string();
    }

    const int team = TeamOf(player);

    struct Listed
    {
        const GroundDrop *drop;
        float distance;
    };
    std::vector<Listed> listed;

    for (const GroundDrop &drop : s_drops)
    {
        if (drop.team != team || (round >= 0 && drop.round != round) || !GroundDropSettled(drop))
        {
            continue;
        }

        void *weapon = LiveGroundWeapon(drop);
        float where[3];
        if (!weapon || !ReadOrigin(weapon, where))
        {
            continue;
        }

        float distance = DistanceSquared(at, where);
        if (distance > GroundPickupRange * GroundPickupRange)
        {
            continue;
        }

        listed.push_back({ &drop, distance });
    }

    std::sort(listed.begin(), listed.end(), [](const Listed &a, const Listed &b) { return a.distance < b.distance; });

    // One row per kind of weapon. The row stands for the nearest one of that
    // kind -- that is the one a click takes -- and carries how many there are.
    // It is marked as the player's own only when every one of them is, and
    // names a dropper only when one player dropped them all (0 otherwise,
    // which the buy menu shows as "Team").
    struct Row
    {
        const GroundDrop *nearest;
        int count;
        bool allMine;
        int dropper;
    };
    std::vector<Row> rows;

    for (const Listed &entry : listed)
    {
        auto it = std::find_if(rows.begin(), rows.end(),
            [&](const Row &row) {
                return GroundStockDef(row.nearest->itemDefIndex) == GroundStockDef(entry.drop->itemDefIndex);
            });
        if (it == rows.end())
        {
            rows.push_back({ entry.drop, 1, entry.drop->dropper == index, entry.drop->dropper });
            continue;
        }

        it->count++;
        it->allMine = it->allMine && entry.drop->dropper == index;
        if (it->dropper != entry.drop->dropper)
        {
            it->dropper = 0;
        }
    }

    if (rows.size() > GroundMaxListed)
    {
        rows.resize(GroundMaxListed);
    }

    // "entity:shortname:itemdef:mine:dropper:count"
    std::string state;
    for (const Row &row : rows)
    {
        const char *shortName = "";
        GroundSlotForItemDef(row.nearest->itemDefIndex, &shortName);

        std::string entry;
        entry += std::to_string(row.nearest->handle & EntEntryMask);
        entry += ':';
        entry += shortName;
        entry += ':';
        entry += std::to_string(GroundStockDef(row.nearest->itemDefIndex)); // the buy menu's icon is the stock gun's
        entry += ':';
        entry += row.allMine ? '1' : '0';
        entry += ':';
        entry += std::to_string(row.dropper);
        entry += ':';
        entry += std::to_string(row.count);

        if (state.size() + entry.size() + 1 > GroundMaxStateLength)
        {
            break;
        }
        if (!state.empty())
        {
            state += ',';
        }
        state += entry;
    }

    return state;
}

void SendGroundState(edict_t *playerEdict, const char *state)
{
    using Fn = void (*)(void *, edict_t *, const char *, ...);
    auto clientCommand = reinterpret_cast<Fn>(GetVTable(s_engine)[VTable::EngineClientCommand]);
    clientCommand(s_engine, playerEdict, "setinfo cs_ground \"%s\"\n", state);
}

// Empties every list a player was sent, for when the feature switches off.
void ClearClientGroundLists()
{
    if (!s_engine || !s_edictList)
    {
        return;
    }

    for (auto &entry : s_pushedGround)
    {
        edict_t *playerEdict = nullptr;
        if (!entry.second.empty() && PlayerAt(entry.first, &playerEdict) && EngineUsable(playerEdict))
        {
            SendGroundState(playerEdict, "");
        }
    }
    s_pushedGround.clear();
}

// Tells everybody what lies on the ground.
void PushGroundState()
{
    if (!s_engine || !s_edictList)
    {
        return;
    }

    // once for everyone: each reads the gamerules through a checked read
    const bool buyPeriod = InBuyPeriod();
    const int round = CurrentRound();

    const int maxClients = MaxClientIndex();
    for (int index = 1; index <= maxClients; index++)
    {
        edict_t *playerEdict = nullptr;
        void *player = PlayerAt(index, &playerEdict);
        if (!player)
        {
            s_pushedGround.erase(index);
            continue;
        }

        std::string state = GroundStateFor(index, player, buyPeriod, round);

        // Everyone gets one push even when there is nothing to list: the
        // client keeps its cvar across a map change and when someone new
        // takes a leaver's slot, so an old list must be cleared, not assumed
        // absent.
        auto it = s_pushedGround.find(index);
        if (it != s_pushedGround.end() && it->second == state)
        {
            continue;
        }

        if (!EngineUsable(playerEdict))
        {
            continue;
        }

        s_pushedGround[index] = state;
        SendGroundState(playerEdict, state.c_str());
    }
}

// IServerTools::SetKeyValue( entity, "origin", "x y z" ): CBaseEntity::KeyValue
// turns that into SetAbsOrigin (baseentity_shared.cpp in the SDK), which also
// moves the entity in the spatial partition the touch checks use. Read back afterwards, so a slot that turned
// out to be wrong switches the feature off instead of being called again.
bool MoveWeaponTo(void *weapon, const float to[3])
{
    char value[96];
    snprintf(value, sizeof(value), "%.2f %.2f %.2f", to[0], to[1], to[2]);

    using Fn = bool(REFUND_CALL *)(REFUND_THIS, void *, const char *, const char *);
    VirtualAt<Fn>(s_serverTools, VTable::SetKeyValueString)(REFUND_THISCALL(s_serverTools), weapon, "origin", value);

    float now[3];
    if (!ReadOrigin(weapon, now) || DistanceSquared(now, to) > 4.0f)
    {
        Platform::Print("pickup: moving the weapon did not take (asked %s), ground pickup disabled\n", value);
        s_groundEnabled = false;
        ClearClientGroundLists();
        return false;
    }

    return true;
}

// The weapon in the given slot the player carries now, if any.
void *CarriedInSlot(void *player, GroundSlot slot, uint32_t *handleOut)
{
    for (int i = 0; i < s_off.myWeaponsCount; i++)
    {
        uint32_t handle = ReadField<uint32_t>(player, s_off.myWeapons + i * s_off.myWeaponsStride);
        edict_t *weaponEdict = EdictFromHandle(handle);
        void *weapon = weaponEdict ? EdictToBaseEntity(weaponEdict) : nullptr;
        if (!weapon)
        {
            continue;
        }

        if (GroundSlotForItemDef(ReadField<uint16_t>(weapon, s_off.itemDefIndex)) == slot)
        {
            if (handleOut)
            {
                *handleOut = handle;
            }
            return weapon;
        }
    }

    return nullptr;
}

// Drops the gun the player carries in that slot, the way G does, so the one
// from the floor can take its place. Only ever the slot the pickup needs.
bool DropCarried(edict_t *playerEdict, void *player, void * /*weapon*/, uint32_t handle)
{
    if (s_off.activeWeapon < 0)
    {
        return false;
    }

    // The server cannot switch a player's weapon: in CS:GO that only comes in
    // with the player's own input. So the buy menu switches to the slot on
    // the player's side ("slot1" / "slot2") just before it asks for the
    // pickup, and by the time the request arrives the gun to swap out is the
    // one in their hands. If it is not, nothing of theirs is dropped.
    if (ReadField<uint32_t>(player, s_off.activeWeapon) != handle)
    {
        Platform::Print("pickup: the weapon to swap out is not in player %d's hands\n", PlayerEdictIndex(playerEdict));
        return false;
    }

    // CS2 says nothing when it swaps; the "You dropped your X" notice goes
    bool suppressed = EnsureUserMessageHook(playerEdict);
    s_suppressUserMessages = suppressed;

    CCommand drop;
    drop.SetSingleArg("drop");
    s_ogClientCommand(REFUND_THISCALL(s_serverGameClients), playerEdict, drop);

    s_suppressUserMessages = false;

    return !PlayerOwnsHandle(player, handle);
}

// The game's own grenade limits, at their default values: one of each type
// but two flashbangs (ammo_grenade_limit_flashbang), four in all
// (ammo_grenade_limit_total). Without the grenade counts this cannot tell,
// and says yes; the game's own touch then decides.
bool RoomForGrenade(void *player, int itemDefIndex)
{
    if (!StacksTracked())
    {
        return true;
    }

    int total = 0;
    int sameType = 0;
    for (int i = 0; i < s_off.myWeaponsCount; i++)
    {
        edict_t *weaponEdict = EdictFromHandle(ReadField<uint32_t>(player, s_off.myWeapons + i * s_off.myWeaponsStride));
        void *weapon = weaponEdict ? EdictToBaseEntity(weaponEdict) : nullptr;
        if (!weapon)
        {
            continue;
        }

        int def = ReadField<uint16_t>(weapon, s_off.itemDefIndex);
        if (GroundSlotForItemDef(def) != GroundGrenade)
        {
            continue;
        }

        int count = PlayerAmmo(player, WeaponAmmoType(weapon));
        total += count;
        if (def == itemDefIndex)
        {
            sameType = count;
        }
    }

    const int limit = itemDefIndex == 43 ? 2 : 1; // 43 = flashbang
    return sameType < limit && total < 4;
}

// Gives a player the gun they asked for from the buy menu, after checking they
// may have it.
bool TryGroundPickup(edict_t *playerEdict, int entityIndex)
{
    const int index = PlayerEdictIndex(playerEdict);
    void *player = EdictToBaseEntity(playerEdict);
    if (!player || !s_groundEnabled)
    {
        return false;
    }

    if (!PlayerAlive(player))
    {
        Platform::Print("pickup: refused, player %d not alive\n", index);
        return false;
    }

    if (!ReadField<uint8_t>(player, s_off.inBuyZone))
    {
        PrintToPlayer(playerEdict, "You can only pick weapons up from the buy menu in a buy zone\n");
        return false;
    }

    if (!InBuyPeriod())
    {
        PrintToPlayer(playerEdict, "The buy period is over\n");
        return false;
    }

    const int team = TeamOf(player);
    const int round = CurrentRound();

    const GroundDrop *found = nullptr;
    for (const GroundDrop &drop : s_drops)
    {
        if (static_cast<int>(drop.handle & EntEntryMask) == entityIndex)
        {
            found = &drop;
            break;
        }
    }

    edict_t *weaponEdict = nullptr;
    void *weapon = found ? LiveGroundWeapon(*found, &weaponEdict) : nullptr;
    if (!weapon || found->team != team || (round >= 0 && found->round != round) || !GroundDropSettled(*found))
    {
        Platform::Print("pickup: refused, entity %d is not a teammate's drop on the ground\n", entityIndex);
        PrintToPlayer(playerEdict, "That weapon is not there any more\n");
        return false;
    }

    float at[3];
    float where[3];
    if (!ReadOrigin(player, at) || !ReadOrigin(weapon, where)
        || DistanceSquared(at, where) > GroundPickupRange * GroundPickupRange)
    {
        Platform::Print("pickup: refused, entity %d is too far from player %d\n", entityIndex, index);
        return false;
    }

    const char *shortName = "weapon";
    const GroundSlot slot = GroundSlotForItemDef(found->itemDefIndex, &shortName);
    const uint32_t handle = found->handle;

    if (slot == GroundTaser && CarriedInSlot(player, GroundTaser, nullptr))
    {
        PrintToPlayer(playerEdict, "You already have a Zeus\n");
        return true;
    }

    if (slot == GroundGrenade && !RoomForGrenade(player, found->itemDefIndex))
    {
        PrintToPlayer(playerEdict, "You cannot carry another of those\n");
        return true;
    }

    // Moved first, before anything of the player's is dropped: this is the
    // one call that proves the SetKeyValue slot, and if it fails nobody
    // should have lost their gun to it. Until the slot below is free the
    // weapon just lies at their feet.
    const float to[3] = { at[0], at[1], at[2] + 16.0f }; // a little above the feet, inside the player's box
    if (!MoveWeaponTo(weapon, to))
    {
        PrintToPlayer(playerEdict, "Could not pick that weapon up\n");
        return true;
    }

    if (slot == GroundPrimary || slot == GroundSecondary)
    {
        uint32_t carriedHandle = InvalidEHandleIndex;
        if (void *carried = CarriedInSlot(player, slot, &carriedHandle))
        {
            if (!DropCarried(playerEdict, player, carried, carriedHandle))
            {
                Platform::Print("pickup: could not drop what player %d carries in that slot\n", index);
                PrintToPlayer(playerEdict, "The weapon is at your feet; hold yours and drop it to take it\n");
                return true;
            }
        }
    }

    PendingPickup pending;
    pending.playerIndex = index;
    pending.handle = handle;
    pending.name = shortName;
    pending.deadline = std::chrono::steady_clock::now() + GroundPickupTimeout;
    s_pendingPickups.push_back(std::move(pending));

    Platform::Print("pickup: player %d picking up %s (entity %d, dropped by %d)\n",
        index, shortName, entityIndex, found->dropper);
    return true;
}

bool PlayerOwnsIndex(void *player, int entityIndex)
{
    for (int i = 0; i < s_off.myWeaponsCount; i++)
    {
        uint32_t handle = ReadField<uint32_t>(player, s_off.myWeapons + i * s_off.myWeaponsStride);
        if (handle != InvalidEHandleIndex && static_cast<int>(handle & EntEntryMask) == entityIndex)
        {
            return true;
        }
    }
    return false;
}

// Checks a moment later that the player really got the gun.
void CheckPendingPickups()
{
    if (s_pendingPickups.empty())
    {
        return;
    }

    const auto now = std::chrono::steady_clock::now();
    for (size_t i = 0; i < s_pendingPickups.size();)
    {
        const PendingPickup &pending = s_pendingPickups[i];
        edict_t *playerEdict = nullptr;
        void *player = PlayerAt(pending.playerIndex, &playerEdict);

        if (player && PlayerOwnsIndex(player, static_cast<int>(pending.handle & EntEntryMask)))
        {
            Platform::Print("pickup: player %d has the %s\n", pending.playerIndex, pending.name.c_str());
        }
        else if (now >= pending.deadline)
        {
            Platform::Print("pickup: player %d did not take the %s\n", pending.playerIndex, pending.name.c_str());
            if (player)
            {
                PrintToPlayer(playerEdict, "The weapon is at your feet but you could not carry it\n");
            }
        }
        else
        {
            i++;
            continue;
        }

        s_pendingPickups.erase(s_pendingPickups.begin() + i);
    }
}

