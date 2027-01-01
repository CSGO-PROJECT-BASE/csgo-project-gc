// Part of refund.cpp: Who on the team already has what, and what you own, for the buy menu
// Not built on its own: refund.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// --- Team items for the buy menu ---------------------------------------------
// The grid buy menu marks each item with the colours of the teammates who
// already carry it. The menu's script cannot see another player's weapons, so
// the server sends each player the list, the same way as the ground list:
// "setinfo cs_team <state>". The state is "player:item.item.item;player:..."
// where player is the teammate's entity number and an item is an item
// definition number, or k (kevlar), h (kevlar and helmet) or d (defuse kit).
// Only sent to a living player standing in a buy zone during buy time, and
// only when it changed; everyone else is sent an empty list once.
constexpr size_t TeamMaxStateLength = 240;
std::unordered_map<int, std::string> s_pushedTeam;

// What a team mate carries, for the buy menu.
std::string TeamItemsOf(void *player)
{
    std::string items;
    std::vector<int> seen;

    for (int i = 0; i < s_off.myWeaponsCount; i++)
    {
        edict_t *weaponEdict = EdictFromHandle(ReadField<uint32_t>(player, s_off.myWeapons + i * s_off.myWeaponsStride));
        void *weapon = weaponEdict ? EdictToBaseEntity(weaponEdict) : nullptr;
        if (!weapon)
        {
            continue;
        }

        int def = GroundStockDef(ReadField<uint16_t>(weapon, s_off.itemDefIndex)); // a CS2-model gun counts as its stock gun
        if (GroundSlotForItemDef(def) == GroundNone || std::find(seen.begin(), seen.end(), def) != seen.end())
        {
            continue;
        }
        seen.push_back(def);

        if (!items.empty())
        {
            items += '.';
        }
        items += std::to_string(def);
    }

    if (EquipmentTracked())
    {
        if (ReadField<int>(player, s_off.armorValue) > 0)
        {
            if (!items.empty())
            {
                items += '.';
            }
            items += ReadField<uint8_t>(player, s_off.hasHelmet) ? 'h' : 'k';
        }
        if (ReadField<uint8_t>(player, s_off.hasDefuser))
        {
            if (!items.empty())
            {
                items += '.';
            }
            items += 'd';
        }
    }

    return items;
}

// What the player carries themselves, for the grid to grey out: the same
// tokens as the team list, sent as "setinfo cs_own <item.item.item>". A tile
// is only worth greying when buying it again would do nothing, so:
//  - a flashbang is only listed once the player holds two (one in hand still
//    leaves room for another);
//  - kevlar and the helmet are only listed while the armour is at 100 (worn
//    armour is worth buying again);
//  - once the player carries as many grenades as ammo_grenade_limit_total
//    (4) allows, the token "g" is added: the grid then greys every grenade
//    tile, because no grenade of any type can be bought. Before 2 Nov 2026 a
//    second flashbang still showed as buyable with four grenades held.
constexpr int OwnFlashbangDef = 43;
constexpr int OwnFlashbangLimit = 2;
constexpr int OwnGrenadeTotalLimit = 4;
std::unordered_map<int, std::string> s_pushedOwn;

// The server's grenade limit from its cvar, or the game's default when the
// cvar could not be read. Zero or less means "no limit to show".
int OwnLimitFromConVar(void *convar, int fallback)
{
    if (!convar)
    {
        return fallback;
    }
    const float value = ConVarFloat(convar);
    return value < 0.0f ? fallback : static_cast<int>(value + 0.5f);
}

// A player's own part of the buy menu: what they have and what they can sell.
std::string OwnStateFor(void *player, bool buyPeriod)
{
    std::string items;
    if (!buyPeriod || !PlayerAlive(player) || !ReadField<uint8_t>(player, s_off.inBuyZone))
    {
        return items;
    }

    const int team = TeamOf(player);
    if (team != 2 && team != 3)
    {
        return items;
    }

    const int flashLimit = OwnLimitFromConVar(s_flashLimitConVar, OwnFlashbangLimit);
    const int grenadeLimit = OwnLimitFromConVar(s_grenadeTotalConVar, OwnGrenadeTotalLimit);
    int grenades = 0;

    std::vector<int> seen;
    for (int i = 0; i < s_off.myWeaponsCount; i++)
    {
        edict_t *weaponEdict = EdictFromHandle(ReadField<uint32_t>(player, s_off.myWeapons + i * s_off.myWeaponsStride));
        void *weapon = weaponEdict ? EdictToBaseEntity(weaponEdict) : nullptr;
        if (!weapon)
        {
            continue;
        }

        int def = GroundStockDef(ReadField<uint16_t>(weapon, s_off.itemDefIndex)); // a CS2-model gun counts as its stock gun
        if (GroundSlotForItemDef(def) == GroundNone || std::find(seen.begin(), seen.end(), def) != seen.end())
        {
            continue;
        }
        seen.push_back(def);

        // how many of this grenade type are carried: the ammo count when it
        // can be read, otherwise at least the one in the slot
        int carried = 1;
        if (GroundSlotForItemDef(def) == GroundGrenade)
        {
            if (StacksTracked())
            {
                const int count = PlayerAmmo(player, WeaponAmmoType(weapon));
                carried = count > 0 ? count : 1;
            }
            grenades += carried;
        }

        if (def == OwnFlashbangDef)
        {
            // without the ammo counts there is no telling one from two, and
            // a tile greyed too early is worse than one not greyed
            if (!StacksTracked() || carried < flashLimit)
            {
                continue;
            }
        }

        if (!items.empty())
        {
            items += '.';
        }
        items += std::to_string(def);
    }

    // every grenade slot full: nothing in the grenades column can be bought
    if (grenadeLimit > 0 && grenades >= grenadeLimit)
    {
        if (!items.empty())
        {
            items += '.';
        }
        items += 'g';
    }

    if (EquipmentTracked())
    {
        if (ReadField<int>(player, s_off.armorValue) >= 100)
        {
            if (!items.empty())
            {
                items += '.';
            }
            items += ReadField<uint8_t>(player, s_off.hasHelmet) ? 'h' : 'k';
        }
        if (ReadField<uint8_t>(player, s_off.hasDefuser))
        {
            if (!items.empty())
            {
                items += '.';
            }
            items += 'd';
        }
    }

    return items;
}

// A team's part of the buy menu: what each player has.
std::string TeamStateFor(int index, void *player, bool buyPeriod)
{
    std::string state;
    if (!buyPeriod || !PlayerAlive(player) || !ReadField<uint8_t>(player, s_off.inBuyZone))
    {
        return state;
    }

    const int team = TeamOf(player);
    if (team != 2 && team != 3)
    {
        return state;
    }

    const int maxClients = MaxClientIndex();
    for (int other = 1; other <= maxClients; other++)
    {
        if (other == index)
        {
            continue;
        }

        void *mate = PlayerAt(other);
        if (!mate || TeamOf(mate) != team || !PlayerAlive(mate))
        {
            continue;
        }

        std::string items = TeamItemsOf(mate);
        if (items.empty())
        {
            continue;
        }

        std::string entry = std::to_string(other) + ':' + items;
        if (state.size() + entry.size() + 1 > TeamMaxStateLength)
        {
            break;
        }
        if (!state.empty())
        {
            state += ';';
        }
        state += entry;
    }

    return state;
}

// Called often: sends the buy menu what the team has, only when something
// changed.
void UpdateTeamItems()
{
    if (!s_engine || !s_edictList || !GroundTracked())
    {
        return;
    }

    static std::chrono::steady_clock::time_point nextPush;
    const auto now = std::chrono::steady_clock::now();
    if (now < nextPush)
    {
        return;
    }
    nextPush = now + std::chrono::milliseconds{ 300 };

    const bool buyPeriod = InBuyPeriod();
    const int maxClients = MaxClientIndex();
    for (int index = 1; index <= maxClients; index++)
    {
        edict_t *playerEdict = nullptr;
        void *player = PlayerAt(index, &playerEdict);
        if (!player)
        {
            s_pushedTeam.erase(index);
            s_pushedOwn.erase(index);
            continue;
        }

        // the player's own items first, in a block of its own so the team
        // list's early exits below cannot skip it
        {
            std::string own = OwnStateFor(player, buyPeriod);
            auto ownIt = s_pushedOwn.find(index);
            if ((ownIt == s_pushedOwn.end() || ownIt->second != own) && EngineUsable(playerEdict))
            {
                s_pushedOwn[index] = own;
                using OwnFn = void (*)(void *, edict_t *, const char *, ...);
                auto ownCommand = reinterpret_cast<OwnFn>(GetVTable(s_engine)[VTable::EngineClientCommand]);
                ownCommand(s_engine, playerEdict, "setinfo cs_own \"%s\"\n", own.c_str());
            }
        }

        std::string state = TeamStateFor(index, player, buyPeriod);

        // one push even when empty, for the same reason as the ground list:
        // the client keeps its cvar across a map change
        auto it = s_pushedTeam.find(index);
        if (it != s_pushedTeam.end() && it->second == state)
        {
            continue;
        }

        if (!EngineUsable(playerEdict))
        {
            continue;
        }

        s_pushedTeam[index] = state;
        using Fn = void (*)(void *, edict_t *, const char *, ...);
        auto clientCommand = reinterpret_cast<Fn>(GetVTable(s_engine)[VTable::EngineClientCommand]);
        clientCommand(s_engine, playerEdict, "setinfo cs_team \"%s\"\n", state.c_str());
    }
}

