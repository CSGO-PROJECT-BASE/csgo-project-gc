// Part of refund.cpp: A buy the game refused. Refunding the tile just bought, and trying the buy again after
// a refund
// Not built on its own: refund.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// "weapon_ak47" on the active weapon -> "ak47", the alias the buy command uses
bool ActiveWeaponBuyAlias(void *player, char *out, int size)
{
    if (s_off.activeWeapon < 0)
    {
        return false;
    }

    edict_t *weaponEdict = EdictFromHandle(ReadField<uint32_t>(player, s_off.activeWeapon));
    void *weapon = weaponEdict ? EdictToBaseEntity(weaponEdict) : nullptr;
    if (!weapon)
    {
        return false;
    }

    char classname[64] = {};
    if (!ToolsGetKeyValue(weapon, "classname", classname, sizeof(classname)))
    {
        return false;
    }

    const char *name = classname;
    if (!strncmp(name, "weapon_", 7))
    {
        name += 7;
    }

    snprintf(out, size, "%s", name);
    out[size - 1] = '\0';
    return true;
}

// whether the weapon in the player's hands is a grenade stack (see the grenade
// stacks section): a buy of it adds one rather than being refused
bool ActiveWeaponIsStacked(void *player)
{
    if (s_off.activeWeapon < 0)
    {
        return false;
    }

    edict_t *weaponEdict = EdictFromHandle(ReadField<uint32_t>(player, s_off.activeWeapon));
    void *weapon = weaponEdict ? EdictToBaseEntity(weaponEdict) : nullptr;
    int type;
    return weapon && WeaponIsStacked(player, weapon, type);
}

bool BuyChangedSomething(void *player, int moneyBefore, const std::vector<uint32_t> &handlesBefore)
{
    if (ReadField<int>(player, s_off.account) != moneyBefore)
    {
        return true;
    }

    std::vector<uint32_t> handlesAfter;
    CollectWeaponHandles(player, handlesAfter);
    return handlesAfter != handlesBefore;
}

// Which gun slot a buy command asks for: the primary (SMGs, heavy and rifles
// all share it) or the secondary (pistols). Grenades, armour, the defuse kit
// and the Zeus replace nothing, so they give GroundNone.
GroundSlot BuyTargetSlot(const CCommand &args)
{
    int position = BuySlotFromArgs(args);
    if (position >= 0)
    {
        // loadout positions, the same ones the buy menu sends:
        // 2-7 pistols, 8-13 SMGs, 14-19 rifles, 20-25 heavy, 26+ everything else
        if (position >= 2 && position <= 7)
        {
            return GroundSecondary;
        }
        if (position >= 8 && position <= 25)
        {
            return GroundPrimary;
        }
        return GroundNone;
    }

    const char *wanted = args.Arg(1);
    if (!wanted[0])
    {
        return GroundNone;
    }

    for (int def = 1; def <= 70; def++)
    {
        const char *name = nullptr;
        GroundSlot slot = GroundSlotForItemDef(def, &name);
        if ((slot == GroundPrimary || slot == GroundSecondary) && name && !strcasecmp(name, wanted))
        {
            return slot;
        }
    }

    return GroundNone;
}

// 21 Nov 2026: players kept clicking the tile of armour, a defuse kit, a
// grenade or the Zeus they had just bought, expecting it to be refunded, the
// way a gun's tile already works (28 Oct 2026). The game refuses that buy
// (already owned) and nothing happened, so players said refunds "sometimes"
// did not work for nades, armour, anything. Seen in Check-Refunds.bat on
// 21 Nov 2026: about 100 such clicks a day on server 2 alone.
//
// Only reached when the game refused the buy, so a click that really buys
// one more (a second flashbang) still buys it. The refund goes only to the
// item bought this round from that same buy menu tile. A grenade counts as
// owned only once the player holds as many of it as they are allowed (two
// flashbangs, one of anything else); a flashbang refused for the total
// grenade limit or for money is left alone.
bool RefundOwnedTile(edict_t *playerEdict, void *player, int position)
{
    if (position < 0)
    {
        return false;
    }

    auto it = s_purchases.find(PlayerEdictIndex(playerEdict));
    if (it == s_purchases.end())
    {
        return false;
    }

    const int round = CurrentRound();
    const Purchase *match = nullptr;
    for (auto purchase = it->second.rbegin(); purchase != it->second.rend(); ++purchase)
    {
        if (purchase->slot == position && (round < 0 || purchase->round == round))
        {
            match = &*purchase;
            break;
        }
    }

    if (!match)
    {
        return false;
    }

    if (match->stacked)
    {
        const int allowed = match->itemDefIndex == 43 /* flashbang */
            ? OwnLimitFromConVar(s_flashLimitConVar, OwnFlashbangLimit)
            : 1;
        if (allowed <= 0 || PlayerAmmo(player, match->ammoType) < allowed)
        {
            return false;
        }
    }

    // TryRefund removes the purchase, so nothing of it is read afterwards
    if (!TryRefund(playerEdict, "", position))
    {
        return false;
    }

    Platform::Print("refund: the tile of an owned item (buy menu slot %d) was clicked, refunded it\n", position);
    return true;
}

// A buy that changes nothing is usually "not enough money". When the player
// asked for a gun and the money they are missing is sitting in the gun they
// bought this round FOR THAT SAME SLOT (an AK when they wanted an AWP, one
// pistol when they wanted another), refund that one and try again, so the
// swap works like CS2 without them knowing the refund command.
//
// Only ever inside the category. Running out of money on grenades, armour, a
// kit or a Zeus refunds nothing, and neither does a pistol the player cannot
// afford touch their rifle: before 7 October 2026 any failed buy refunded
// whatever was in the player's hands, which cost people their AK for a
// grenade they had no room or money for.
void RetryBuyAfterRefund(REFUND_THIS, edict_t *playerEdict, void *player, const CCommand &args)
{
    // "buy unused <position> unused2" is a buy for a teammate: it replaces
    // nothing of the buyer's, so it never costs them their own gun
    if (args.ArgC() > 3)
    {
        Platform::Print("refund: retry skipped, buying for a teammate\n");
        return;
    }

    const GroundSlot slot = BuyTargetSlot(args);
    if (slot != GroundPrimary && slot != GroundSecondary)
    {
        // 21 Nov 2026: the tile of armour, a kit, a grenade or the Zeus
        // bought this round was clicked again. That means "undo", the same
        // as a gun's tile (see RefundOwnedTile).
        if (RefundOwnedTile(playerEdict, player, BuySlotFromArgs(args)))
        {
            return;
        }
        Platform::Print("refund: retry skipped, not a gun (nothing to swap)\n");
        return;
    }

    uint32_t carriedHandle = InvalidEHandleIndex;
    void *carried = CarriedInSlot(player, slot, &carriedHandle);
    if (!carried)
    {
        Platform::Print("refund: retry skipped, nothing carried in that slot\n");
        return;
    }

    // "weapon_ak47" -> "ak47", to buy it back if the retry fails too
    char classname[64] = {};
    if (!ToolsGetKeyValue(carried, "classname", classname, sizeof(classname)))
    {
        Platform::Print("refund: retry skipped, no name for the carried weapon\n");
        return;
    }

    char alias[64];
    snprintf(alias, sizeof(alias), "%s", !strncmp(classname, "weapon_", 7) ? classname + 7 : classname);
    alias[sizeof(alias) - 1] = '\0';

    // 28 Oct 2026: the buy was refused because the gun in that slot IS the
    // one asked for (same buy menu position: the player clicked the tile of
    // the gun they bought). That click means "undo", as it always did by
    // name. Before this the gun was refunded and the very same gun bought
    // straight back, so nothing seemed to happen.
    bool sameItem = false;
    const int wantedPosition = BuySlotFromArgs(args);
    if (wantedPosition >= 0)
    {
        auto it = s_purchases.find(PlayerEdictIndex(playerEdict));
        if (it != s_purchases.end())
        {
            const int round = CurrentRound();
            for (const Purchase &purchase : it->second)
            {
                if (purchase.handle == carriedHandle && purchase.kind == PurchaseWeapon
                    && purchase.slot == wantedPosition && (round < 0 || purchase.round == round))
                {
                    sameItem = true;
                    break;
                }
            }
        }
    }

    if (!TryRefund(playerEdict, "", -1, carriedHandle))
    {
        Platform::Print("refund: retry skipped, %s is not refundable\n", alias);
        return;
    }

    if (sameItem)
    {
        Platform::Print("refund: the tile of the owned %s was clicked, refunded it\n", alias);
        return;
    }

    int money = ReadField<int>(player, s_off.account);
    std::vector<uint32_t> handles;
    CollectWeaponHandles(player, handles);
    std::vector<int> ammo;
    CollectPlayerAmmo(player, ammo);

    s_ogClientCommand(REFUND_THIS_FWD, playerEdict, args);
    RecordPurchase(playerEdict, player, money, BuySlotFromArgs(args), handles, ammo);

    if (BuyChangedSomething(player, money, handles))
    {
        return;
    }

    // the retry failed too, so put the original weapon back rather than leave
    // the player holding neither gun
    Platform::Print("refund: retry buy failed, restoring %s\n", alias);

    CCommand rebuy;
    rebuy.SetArgs("buy", alias);

    int restoreMoney = ReadField<int>(player, s_off.account);
    std::vector<uint32_t> restoreHandles;
    CollectWeaponHandles(player, restoreHandles);
    std::vector<int> restoreAmmo;
    CollectPlayerAmmo(player, restoreAmmo);

    s_ogClientCommand(REFUND_THIS_FWD, playerEdict, rebuy);
    RecordPurchase(playerEdict, player, restoreMoney, -1, restoreHandles, restoreAmmo);
}

// Panorama can read cvars through GameInterfaceAPI.GetSettingString, so the
