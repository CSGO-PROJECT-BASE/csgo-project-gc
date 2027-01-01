// Part of refund.cpp: Telling each player what they can refund (cs_refund)
// Not built on its own: refund.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// refundable buy-wheel slots are pushed to each client as "cs_refund". setinfo
// is used because it creates the cvar on the client if it does not exist yet.
std::unordered_map<int, std::string> s_pushedState;

// 7 Oct 2026: called when a map starts and when one ends. With nothing
// remembered, PushRefundState below tells every player their list again --
// an empty one, which is what clears a list left over from the last map.
void ClearRefundPushes()
{
    s_pushedState.clear();
}

// Tells each player what they can sell back right now.
void PushRefundState()
{
    if (!s_engine || !s_edictList)
    {
        return;
    }

    int round = CurrentRound();

    // 7 Oct 2026: this used to go through only the players who had bought
    // something, which left two gaps.
    //
    // A map change in the middle of a round threw the purchases away, and
    // with them the only reason to tell those players anything: their buy
    // menus kept the last map's refund list until they next bought something.
    // Every player in the game is now told, the way the ground list already
    // works, so an empty list goes out as soon as a player has no entry here.
    //
    // And purchases are kept per player SLOT. When a player left, theirs
    // stayed, so someone joining into that slot in the same round who picked
    // the leaver's unfired gun up off the floor could refund it for money
    // they never paid. An empty slot now forgets its purchases.
    const int maxClients = MaxClientIndex();
    static const std::vector<Purchase> s_noPurchases;
    for (int playerIndex = 1; playerIndex <= maxClients; playerIndex++)
    {
        edict_t *playerEdict = s_edictList + playerIndex;
        void *player = EdictToBaseEntity(playerEdict);
        if (!player)
        {
            s_purchases.erase(playerIndex);
            s_pushedState.erase(playerIndex);
            continue;
        }

        const auto entry = s_purchases.find(playerIndex);
        const std::vector<Purchase> &purchases = entry != s_purchases.end() ? entry->second : s_noPurchases;

        std::string state;
        // grenades bought this round, per ammo type, already offered: two
        // flashbangs bought and one thrown is ONE refund, not two buttons of
        // which the second would be refused
        std::unordered_map<int, int> stackOffered;
        for (const Purchase &purchase : purchases)
        {
            if (purchase.slot < 0 || (round >= 0 && purchase.round != round))
            {
                continue;
            }

            char name[64];

            if (purchase.kind != PurchaseWeapon)
            {
                if (!EquipmentRefundable(player, purchase, purchases))
                {
                    continue;
                }

                snprintf(name, sizeof(name), "%s", EquipmentName(purchase.kind));
                name[sizeof(name) - 1] = '\0';
            }
            else
            {
                if (!PlayerOwnsHandle(player, purchase.handle))
                {
                    continue;
                }

                edict_t *weaponEdict = EdictFromHandle(purchase.handle);
                void *weapon = weaponEdict ? EdictToBaseEntity(weaponEdict) : nullptr;
                if (!weapon)
                {
                    continue;
                }

                if (purchase.stacked)
                {
                    int &offered = stackOffered[purchase.ammoType];
                    if (offered >= PlayerAmmo(player, purchase.ammoType))
                    {
                        continue;
                    }
                    offered++;
                }
                else if (!WeaponIsUnfired(weapon, purchase))
                {
                    continue;
                }

                WeaponDisplayName(weapon, name, sizeof(name));
            }

            if (!state.empty())
            {
                state += ',';
            }

            // "slot:NAME:price" - everything the buy menu needs to draw a button
            state += std::to_string(purchase.slot);
            state += ':';
            state += name;
            state += ':';
            state += std::to_string(purchase.price);
        }

        const auto pushedIt = s_pushedState.find(playerIndex);
        if (pushedIt != s_pushedState.end() && pushedIt->second == state)
        {
            continue;
        }

        // an empty list to a player who has never been told anything is not
        // worth a log line (that is every player at the start of every map)
        const bool worthLogging = !state.empty() || pushedIt != s_pushedState.end();
        s_pushedState[playerIndex] = state;

        if (!EngineUsable(playerEdict))
        {
            continue;
        }

        // variadic member functions are __cdecl on msvc x86 with this pushed as
        // the first stack argument, not passed in ecx
        using Fn = void (*)(void *, edict_t *, const char *, ...);
        auto clientCommand = reinterpret_cast<Fn>(GetVTable(s_engine)[VTable::EngineClientCommand]);
        clientCommand(s_engine, playerEdict, "setinfo cs_refund \"%s\"\n", state.c_str());

        if (worthLogging)
        {
            Platform::Print("refund: pushed cs_refund \"%s\" to player %d\n", state.c_str(), playerIndex);
        }
    }
}

