// Part of refund.cpp: The refund itself, and noting each purchase
// Not built on its own: refund.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
//-----------------------------------------------------------------------------
// refund
//-----------------------------------------------------------------------------

bool WeaponIsUnfired(void *weapon, const Purchase &purchase)
{
    // set in ItemPostFrame_ProcessPrimaryAttack, so it moves the moment the gun
    // is fired even if the player reloads afterwards
    if (s_off.lastShotTime >= 0 && ReadField<float>(weapon, s_off.lastShotTime) != purchase.lastShotTime)
    {
        return false;
    }

    if (s_off.clip1 >= 0 && ReadField<int>(weapon, s_off.clip1) != purchase.clip1)
    {
        return false;
    }

    // catches fire-then-reload, and grenade throws (which spend reserve)
    if (s_off.reserveAmmo >= 0 && ReadField<int>(weapon, s_off.reserveAmmo) != purchase.reserveAmmo)
    {
        return false;
    }

    return true;
}

// m_iHammerID is never populated in this build: CBaseEntity::KeyValue rejects
// "hammerid", and ParseMapData feeds bsp keys through KeyValue, so every entity
// keeps id 0. That makes IServerTools' hammer-id addressed removal useless
// (RemoveEntity(0) would take out worldspawn), so the weapon is handed back to
// the game to drop and then freed as an ownerless world entity.
bool RemoveDroppedWeapon(edict_t *weaponEdict, void *weapon)
{
    // proves this interface's vtable is aligned where we think it is before
    // calling the neighbouring slot that destroys an entity
    if (BaseEntityToEdict(weapon) != weaponEdict)
    {
        Platform::Print("refund: IServerGameEnts vtable check failed, refusing to remove\n");
        return false;
    }

    FreeContainingEntity(weaponEdict);

    if (EdictToBaseEntity(weaponEdict) == weapon)
    {
        Platform::Print("refund: weapon entity survived removal\n");
        return false;
    }

    return true;
}

void GiveMoney(void *player, edict_t *playerEdict, int amount)
{
    int money = ReadField<int>(player, s_off.account) + amount;

    float maxMoney = ConVarFloat(s_maxMoneyConVar);
    if (maxMoney > 0.0f && money > static_cast<int>(maxMoney))
    {
        money = static_cast<int>(maxMoney);
    }

    // written straight to m_iAccount instead of going through AddAccount:
    // outside freezetime AddAccount diverts positive amounts into
    // m_iAccountMoneyEarnedForNextRound, which would leave the refund
    // unspendable until the next round
    WriteField<int>(player, s_off.account, money);
    playerEdict->StateChanged();
}

void ReleaseWeaponPurchaseSlot(void *player, edict_t *playerEdict, int itemDefIndex)
{
    itemDefIndex = StockItemDef(itemDefIndex);
    if (s_off.purchasesThisRound < 0 || itemDefIndex < 0 || itemDefIndex >= s_off.purchasesCount)
    {
        return;
    }

    int offset = s_off.purchasesThisRound + itemDefIndex * s_off.purchasesStride;
    int count = ReadField<int>(player, offset);

    // without this mp_weapons_allow_typecount keeps counting the refunded gun
    // and blocks re-buying it
    if (count > 0)
    {
        WriteField<int>(player, offset, count - 1);
        playerEdict->StateChanged();
    }
}

// "weapon_ak47" -> "AK47", for the confirmation message
void WeaponDisplayName(void *weapon, char *out, int size)
{
    char classname[64] = {};
    if (!ToolsGetKeyValue(weapon, "classname", classname, sizeof(classname)))
    {
        snprintf(out, size, "weapon");
        out[size - 1] = '\0';
        return;
    }

    const char *name = classname;
    if (!strncmp(name, "weapon_", 7))
    {
        name += 7;
    }

    snprintf(out, size, "%s", name);
    out[size - 1] = '\0';

    for (char *c = out; *c; c++)
    {
        *c = static_cast<char>(toupper(static_cast<unsigned char>(*c)));
    }
}

void FinishRefund(edict_t *playerEdict, void *player, const Purchase &purchase, const char *name)
{
    GiveMoney(player, playerEdict, purchase.price);
    ReleaseWeaponPurchaseSlot(player, playerEdict, purchase.itemDefIndex);

    PrintToPlayer(playerEdict, "Refunded %s for $%d\n", name, purchase.price);
    Platform::Print("refund: player %d refunded %s for $%d\n",
        PlayerEdictIndex(playerEdict), name, purchase.price);
}

// When a buy replaces a weapon in an occupied slot the game drops the old one
// on the floor for free. If that weapon was bought this round and never fired,
// refund it instead - this needs no input from the player at all, and the
// game's internal slot drop is silent, unlike the "drop" command.
void AutoRefundReplaced(edict_t *playerEdict, void *player, const std::vector<uint32_t> &handlesBefore)
{
    auto it = s_purchases.find(PlayerEdictIndex(playerEdict));
    if (it == s_purchases.end() || it->second.empty())
    {
        return;
    }

    std::vector<uint32_t> handlesAfter;
    CollectWeaponHandles(player, handlesAfter);

    int round = CurrentRound();
    auto &purchases = it->second;

    for (int i = static_cast<int>(purchases.size()) - 1; i >= 0; i--)
    {
        const Purchase &purchase = purchases[i];

        if (round >= 0 && purchase.round != round)
        {
            continue;
        }

        // only weapons this buy took away: anything already gone beforehand was
        // dropped deliberately, maybe handed to a team mate, and is not ours
        bool ownedBefore = std::find(handlesBefore.begin(), handlesBefore.end(), purchase.handle)
            != handlesBefore.end();
        bool ownedAfter = std::find(handlesAfter.begin(), handlesAfter.end(), purchase.handle)
            != handlesAfter.end();

        if (!ownedBefore || ownedAfter)
        {
            continue;
        }

        // a grenade stack is never displaced by a buy; its entity leaving
        // m_hMyWeapons means the last one was thrown, not replaced
        if (purchase.stacked)
        {
            continue;
        }

        edict_t *weaponEdict = EdictFromHandle(purchase.handle);
        void *weapon = weaponEdict ? EdictToBaseEntity(weaponEdict) : nullptr;
        if (!weapon || !WeaponIsUnfired(weapon, purchase))
        {
            continue;
        }

        if (BaseEntityToEdict(weapon) != weaponEdict)
        {
            continue;
        }

        char name[64];
        WeaponDisplayName(weapon, name, sizeof(name));

        if (!RemoveDroppedWeapon(weaponEdict, weapon))
        {
            continue;
        }

        FinishRefund(playerEdict, player, purchase, name);
        purchases.erase(purchases.begin() + i);
    }
}

// wantedHandle names one weapon outright (the swap inside a category, see
// RetryBuyAfterRefund); otherwise a buy wheel slot, otherwise the held weapon
bool TryRefund(edict_t *playerEdict, const char *wanted, int wantedSlot = -1,
    uint32_t wantedHandle = InvalidEHandleIndex)
{
    int playerIndex = PlayerEdictIndex(playerEdict);

    auto it = s_purchases.find(playerIndex);
    if (it == s_purchases.end() || it->second.empty())
    {
        Platform::Print("refund: refused, nothing tracked for player %d\n", playerIndex);
        return false;
    }

    void *player = EdictToBaseEntity(playerEdict);
    if (!player)
    {
        return false;
    }

    if (ReadField<uint8_t>(player, s_off.lifeState) != LifeAlive)
    {
        Platform::Print("refund: refused, not alive\n");
        return false;
    }

    if (!ReadField<uint8_t>(player, s_off.inBuyZone))
    {
        Platform::Print("refund: refused, not in a buy zone\n");
        return false;
    }

    if (!InBuyPeriod())
    {
        Platform::Print("refund: refused, buy period over\n");
        return false;
    }

    int round = CurrentRound();
    auto &purchases = it->second;
    ForgetSpentEquipment(player, purchases);

    uint32_t activeHandle = InvalidEHandleIndex;
    if (s_off.activeWeapon >= 0)
    {
        activeHandle = ReadField<uint32_t>(player, s_off.activeWeapon);
    }

    for (int i = static_cast<int>(purchases.size()) - 1; i >= 0; i--)
    {
        const Purchase &purchase = purchases[i];

        if (round >= 0 && purchase.round != round)
        {
            continue;
        }

        if (purchase.kind != PurchaseWeapon)
        {
            // armour and the defuse kit have no entity to point at, so they can
            // only be named explicitly - which is what the buy menu button does
            if (wantedSlot < 0 || purchase.slot != wantedSlot)
            {
                continue;
            }

            if (!EquipmentRefundable(player, purchase, purchases))
            {
                Platform::Print("refund: refused, %s is worn out, or other armour bought after it goes back first\n", EquipmentName(purchase.kind));
                continue;
            }

            RestoreEquipment(player, playerEdict, purchase);
            GiveMoney(player, playerEdict, purchase.price);
            // 15 Nov 2026: without this the game still counts the refunded kit
            // as bought, and refuses to sell another one this round
            ReleaseWeaponPurchaseSlot(player, playerEdict, purchase.itemDefIndex);

            PrintToPlayer(playerEdict, "Refunded %s for $%d\n",
                EquipmentName(purchase.kind), purchase.price);
            Platform::Print("refund: player %d refunded %s for $%d\n",
                playerIndex, EquipmentName(purchase.kind), purchase.price);

            purchases.erase(purchases.begin() + i);
            return true;
        }

        // with no explicit target this refunds the gun in your hands, which is
        // how the command says "this one"
        if (wantedHandle != InvalidEHandleIndex ? purchase.handle != wantedHandle
            : wantedSlot >= 0 ? purchase.slot != wantedSlot : purchase.handle != activeHandle)
        {
            continue;
        }

        edict_t *weaponEdict = EdictFromHandle(purchase.handle);
        void *weapon = weaponEdict ? EdictToBaseEntity(weaponEdict) : nullptr;
        if (!weapon)
        {
            continue;
        }

        // the serial number packed into the handle also guards against the
        // edict slot having been recycled since the purchase
        if (!PlayerOwnsHandle(player, purchase.handle))
        {
            continue;
        }

        // a grenade's entity does not change when one is thrown; the count on
        // the owner does, and that is the only thing there is to check
        if (purchase.stacked ? !StackRefundable(player, purchase) : !WeaponIsUnfired(weapon, purchase))
        {
            Platform::Print(purchase.stacked ? "refund: refused, grenade stack is empty\n"
                                             : "refund: refused, weapon has been fired\n");
            continue;
        }

        if (wanted && *wanted)
        {
            char classname[64] = {};
            if (!ToolsGetKeyValue(weapon, "classname", classname, sizeof(classname))
                || !strstr(classname, wanted))
            {
                continue;
            }
        }

        // One flashbang out of two: take one count back and leave the entity
        // -- and the other flashbang -- exactly where it is. Only the last
        // count takes the entity with it, below.
        if (purchase.stacked && PlayerAmmo(player, purchase.ammoType) > 1)
        {
            char name[64];
            WeaponDisplayName(weapon, name, sizeof(name));

            SetPlayerAmmo(player, playerEdict, purchase.ammoType, PlayerAmmo(player, purchase.ammoType) - 1);

            FinishRefund(playerEdict, player, purchase, name);
            purchases.erase(purchases.begin() + i);
            return true;
        }

        // checked before dropping so a failure here cannot leave the gun on the
        // floor with no refund paid
        if (BaseEntityToEdict(weapon) != weaponEdict)
        {
            Platform::Print("refund: IServerGameEnts vtable check failed, refusing to remove\n");
            return false;
        }

        if (purchase.handle == activeHandle)
        {
            // the held weapon has to be detached first, and the game's own drop
            // handling is the only safe way to do that; the notice it prints is
            // swallowed for the duration of this one call
            bool suppressed = EnsureUserMessageHook(playerEdict);
            s_suppressUserMessages = suppressed;

            // 28 Oct 2026: "drop cs_refund", not a bare "drop". The game ignores
            // the extra word, but the server plugin blocks "drop" in warmup
            // (serverguard.sp) and SourceMod sees this command too, so every
            // refund of the gun in a player's hands failed in warmup with
            // "drop did not release the weapon". The plugin lets "drop
            // cs_refund" through.
            CCommand drop;
            drop.SetArgs("drop", "cs_refund");
            s_ogClientCommand(REFUND_THISCALL(s_serverGameClients), playerEdict, drop);

            s_suppressUserMessages = false;

            if (PlayerOwnsHandle(player, purchase.handle))
            {
                Platform::Print("refund: drop did not release the weapon, aborting "
                                "(a plugin blocking \"drop\" does this)\n");
                return false;
            }
        }
        // a weapon that is not in the player's hands can go straight away: the
        // ehandles in m_hMyWeapons null themselves when the entity is destroyed,
        // and the player carries on holding whatever they already had

        char name[64];
        WeaponDisplayName(weapon, name, sizeof(name));

        if (!RemoveDroppedWeapon(weaponEdict, weapon))
        {
            return false;
        }

        // the last grenade of its type: the entity is gone, so the count goes
        // too, or the next one bought would start from one rather than zero
        if (purchase.stacked)
        {
            SetPlayerAmmo(player, playerEdict, purchase.ammoType, 0);
        }

        FinishRefund(playerEdict, player, purchase, name);
        purchases.erase(purchases.begin() + i);
        return true;
    }

    if (wantedHandle != InvalidEHandleIndex)
    {
        Platform::Print("refund: refused, weapon (handle 0x%08x) is not a refundable purchase\n", wantedHandle);
    }
    else if (wantedSlot >= 0)
    {
        Platform::Print("refund: refused, nothing refundable in buy menu slot %d\n", wantedSlot);
    }
    else
    {
        Platform::Print("refund: refused, held weapon (handle 0x%08x) is not a refundable purchase\n",
            activeHandle);
    }
    return false;
}

// the buy menu sends "buy unused <slot>"; buying by name has no wheel slot
int BuySlotFromArgs(const CCommand &args)
{
    if (strcmp(args.Arg(1), "unused"))
    {
        return -1;
    }

    const char *slot = args.Arg(2);
    return (slot[0] >= '0' && slot[0] <= '9') ? atoi(slot) : -1;
}

// Notes a buy of armour or a kit, so it can be sold back.
bool RecordEquipmentPurchase(edict_t *playerEdict, void *player, int spent, int slot,
    const Equipment &before)
{
    if (!EquipmentTracked())
    {
        return false;
    }

    Equipment after = ReadEquipment(player);

    Purchase purchase;
    purchase.price = spent;
    purchase.slot = slot;
    purchase.round = CurrentRound();
    purchase.prevArmor = before.armor;
    purchase.prevHelmet = before.helmet;
    purchase.armorAfter = after.armor;
    purchase.helmetAfter = after.helmet;
    purchase.heavyAfter = after.heavy;

    if (!before.defuser && after.defuser)
    {
        purchase.kind = PurchaseDefuser;
    }
    else if (!before.heavy && after.heavy)
    {
        purchase.kind = PurchaseHeavyArmor;
    }
    else if (!before.helmet && after.helmet)
    {
        purchase.kind = PurchaseHelmet;
    }
    else if (after.armor > before.armor)
    {
        purchase.kind = PurchaseArmor;
    }
    else
    {
        return false;
    }

    purchase.price = CapTrackedPrice(spent, MaxPriceForEquipment(purchase.kind, before.armor), "equipment kind", purchase.kind);

    // which definition the game counted this buy under (kevlar, the suit, the
    // kit...), so a refund can take that count back off again
    for (int i = 0; i < EquipmentDefCount; i++)
    {
        if (after.bought[i] > before.bought[i])
        {
            purchase.itemDefIndex = EquipmentDefs[i];
            break;
        }
    }

    s_purchases[PlayerEdictIndex(playerEdict)].push_back(purchase);

    Platform::Print("refund: tracked $%d %s (slot %d, def %d) for player %d\n",
        purchase.price, EquipmentName(purchase.kind), slot, purchase.itemDefIndex, PlayerEdictIndex(playerEdict));

    return true;
}

// Finds the gun that belongs to a buy. A bought gun is a brand new one that
// nobody has dropped.
bool ResolveNewWeapon(int playerIndex, void *player, int price, int slot,
    const std::vector<uint32_t> &handlesBefore, bool verbose)
{
    std::vector<uint32_t> handlesAfter;
    CollectWeaponHandles(player, handlesAfter);

    for (uint32_t handle : handlesAfter)
    {
        if (std::find(handlesBefore.begin(), handlesBefore.end(), handle) != handlesBefore.end())
        {
            continue;
        }

        edict_t *weaponEdict = EdictFromHandle(handle);
        void *weapon = weaponEdict ? EdictToBaseEntity(weaponEdict) : nullptr;

        if (!weapon)
        {
            if (verbose)
            {
                Platform::Print("refund:   new handle 0x%08x -> index %d, edict unresolved\n",
                    handle, static_cast<int>(handle & EntEntryMask));
            }

            continue;
        }

        // A bought weapon is a brand new entity that nobody has ever dropped.
        // One with a previous owner came off the floor -- walked over, or
        // taken from the buy menu's ground list in the same breath as a buy
        // -- and counting it as the purchase would let "buy refund" delete a
        // teammate's gun and pay out for it.
        if (s_off.prevOwner >= 0 && ReadField<uint32_t>(weapon, s_off.prevOwner) != InvalidEHandleIndex)
        {
            if (verbose)
            {
                Platform::Print("refund:   new handle 0x%08x had a previous owner, not counted as bought\n", handle);
            }
            continue;
        }

        Purchase purchase;
        purchase.handle = handle;
        purchase.price = price;
        purchase.slot = slot;
        purchase.round = CurrentRound();
        ReadWeaponState(weapon, purchase);
        purchase.price = CapTrackedPrice(price, MaxPriceForItemDef(purchase.itemDefIndex), "item def", purchase.itemDefIndex);
        // the first grenade of a type: its count is already on the owner, and
        // the next one bought will land on this same entity
        purchase.stacked = WeaponIsStacked(player, weapon, purchase.ammoType);

        s_purchases[playerIndex].push_back(purchase);

        Platform::Print("refund: tracked $%d purchase (item def %d, slot %d, entity %d%s) for player %d\n",
            purchase.price, purchase.itemDefIndex, slot, static_cast<int>(handle & EntEntryMask),
            purchase.stacked ? ", stacked" : "", playerIndex);

        return true;
    }

    if (verbose)
    {
        Platform::Print("refund:   %zu -> %zu owned handles, no new entity yet\n",
            handlesBefore.size(), handlesAfter.size());
    }

    return false;
}

// A buy that created no entity but raised one of the owner's ammo counts is
// one more grenade on a stack the player already holds. Tracked against that
// stack's entity so it can be refunded one count at a time.
bool RecordStackTopUp(edict_t *playerEdict, void *player, int spent, int slot,
    const std::vector<int> &ammoBefore)
{
    if (!StacksTracked() || ammoBefore.size() != static_cast<size_t>(s_off.ammoCount))
    {
        return false;
    }

    for (int type = 0; type < s_off.ammoCount; type++)
    {
        int now = PlayerAmmo(player, type);
        if (now <= ammoBefore[static_cast<size_t>(type)])
        {
            continue;
        }

        uint32_t handle = OwnedWeaponForAmmoType(player, type);
        edict_t *weaponEdict = handle != InvalidEHandleIndex ? EdictFromHandle(handle) : nullptr;
        void *weapon = weaponEdict ? EdictToBaseEntity(weaponEdict) : nullptr;
        if (!weapon)
        {
            continue;
        }

        Purchase purchase;
        purchase.handle = handle;
        purchase.price = spent;
        purchase.slot = slot;
        purchase.round = CurrentRound();
        ReadWeaponState(weapon, purchase);
        purchase.price = CapTrackedPrice(spent, MaxPriceForItemDef(purchase.itemDefIndex), "item def", purchase.itemDefIndex);
        purchase.stacked = true;
        purchase.ammoType = type;

        s_purchases[PlayerEdictIndex(playerEdict)].push_back(purchase);

        Platform::Print("refund: tracked $%d stack top-up (item def %d, slot %d, entity %d, %d -> %d) for player %d\n",
            purchase.price, purchase.itemDefIndex, slot, static_cast<int>(handle & EntEntryMask),
            ammoBefore[static_cast<size_t>(type)], now, PlayerEdictIndex(playerEdict));

        return true;
    }

    return false;
}

// Notes a buy, so it can be sold back.
void RecordPurchase(edict_t *playerEdict, void *player, int moneyBefore, int slot,
    const std::vector<uint32_t> &handlesBefore, const std::vector<int> &ammoBefore)
{
    int spent = moneyBefore - ReadField<int>(player, s_off.account);
    if (spent <= 0)
    {
        return;
    }

    int playerIndex = PlayerEdictIndex(playerEdict);
    if (ResolveNewWeapon(playerIndex, player, spent, slot, handlesBefore, false))
    {
        return;
    }

    // a second flashbang: no new entity, one more count on the owner
    if (RecordStackTopUp(playerEdict, player, spent, slot, ammoBefore))
    {
        return;
    }

    // armour, defuser and nvg never become entities, and a gun bought for a
    // team mate is dropped without ever being held - but the weapon may also
    // simply not be equipped until a later frame, so retry
    PendingPurchase pending;
    pending.playerIndex = playerIndex;
    pending.price = spent;
    pending.slot = slot;
    pending.framesLeft = 32;
    pending.handlesBefore = handlesBefore;
    s_pending.push_back(std::move(pending));
}

// Links the buys of the last tick to the guns that came out of them.
void ResolvePendingPurchases()
{
    for (size_t i = 0; i < s_pending.size();)
    {
        PendingPurchase &pending = s_pending[i];
        bool done = false;

        edict_t *playerEdict = (s_edictList && pending.playerIndex > 0)
            ? s_edictList + pending.playerIndex
            : nullptr;

        if (void *player = playerEdict ? EdictToBaseEntity(playerEdict) : nullptr)
        {
            bool lastChance = pending.framesLeft <= 1;
            done = ResolveNewWeapon(pending.playerIndex, player, pending.price, pending.slot,
                pending.handlesBefore, lastChance);

            if (!done && lastChance)
            {
                Platform::Print("refund: $%d spent with no new weapon entity, not refundable (player %d, slot %d)\n",
                    pending.price, pending.playerIndex, pending.slot);
            }
        }
        else
        {
            done = true;
        }

        if (done || --pending.framesLeft <= 0)
        {
            s_pending.erase(s_pending.begin() + i);
        }
        else
        {
            i++;
        }
    }
}

void DropStalePurchases()
{
    int round = CurrentRound();
    if (round < 0)
    {
        return;
    }

    for (auto &entry : s_purchases)
    {
        auto &purchases = entry.second;
        purchases.erase(std::remove_if(purchases.begin(), purchases.end(),
                            [round](const Purchase &purchase) { return purchase.round != round; }),
            purchases.end());
    }
}

//-----------------------------------------------------------------------------
// hooks
//-----------------------------------------------------------------------------


