// Part of refund.cpp: What each player bought. Weapons, armour, the kit and grenade stacks
// Not built on its own: refund.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
//-----------------------------------------------------------------------------
// purchase tracking
//-----------------------------------------------------------------------------

// armour and the defuse kit never become entities, so they are tracked as
// player state rather than by weapon handle
enum PurchaseKind
{
    PurchaseWeapon = 0,
    PurchaseArmor,
    PurchaseHelmet,
    PurchaseHeavyArmor,
    PurchaseDefuser
};

// The items_game definitions armour and the kit are bought as. The game counts
// every purchase in m_iWeaponPurchasesThisRound under the definition bought,
// and lets a defuse kit be bought only ONCE a round by that count (server.so
// CanAcquire: "count above 0 means already bought"). A refund has to take the
// count back off, or the kit cannot be bought again that round (15 Nov 2026).
constexpr int EquipmentDefs[] = { 50 /* kevlar */, 51 /* assaultsuit */, 52 /* heavyassaultsuit */,
    55 /* defuser */, 56 /* cutters */ };
constexpr int EquipmentDefCount = sizeof(EquipmentDefs) / sizeof(EquipmentDefs[0]);

struct Equipment
{
    int armor = 0;
    uint8_t helmet = 0;
    uint8_t heavy = 0;
    uint8_t defuser = 0;
    int bought[EquipmentDefCount] = {}; // this round's purchase count of each EquipmentDefs entry
};

struct Purchase
{
    uint32_t handle = InvalidEHandleIndex;
    int price = 0;
    int round = -1;
    int slot = -1; // buy wheel slot from "buy unused <slot>", -1 if bought by name
    int kind = PurchaseWeapon;
    int clip1 = 0;
    int reserveAmmo = 0;
    int itemDefIndex = -1;
    float lastShotTime = 0.0f;

    // Grenades stack: the second flashbang bought is not a second entity but
    // one more in the owner's m_iAmmo[ammoType], on the entity the first one
    // created. A stacked purchase therefore shares its handle with every other
    // purchase of that grenade, and a refund of it hands back ONE count -- the
    // entity itself only goes when the last count does.
    bool stacked = false;
    int ammoType = -1;

    int prevArmor = 0;
    uint8_t prevHelmet = 0;
    int armorAfter = 0; // taking damage changes this, which blocks the refund
    uint8_t helmetAfter = 0;
    uint8_t heavyAfter = 0;
};

// A CS2-mesh variant (def 9000+N, csgo_gc/cs2_items.h) is the stock gun N:
// same price, and the game's purchase counts are kept under N (1 Nov 2026;
// on Windows cs2_items.cpp makes the game count it there -- a Linux server
// carrying the CS2 guns needs the same before this is right for it).
int StockItemDef(int itemDefIndex)
{
    return itemDefIndex >= 9000 && itemDefIndex < 9256 ? itemDefIndex - 9000 : itemDefIndex;
}

// The most a purchase of this item can have cost, from the "in game price" of
// each definition in items_game.txt (checked against the client schema on
// 2026-09-25). A tracked price is measured as the money that left the
// player's account across the whole buy command, so anything else that
// writes m_iAccount inside that command - the League team bank
// mirroring a teammate's purchase from the same tick into this player, for
// one - would otherwise be recorded as part of the price and handed back on
// refund. Capping at the real price means a refund can never pay out more
// than the item cost. Returns -1 for a definition not listed here, in which
// case the measured amount is kept as before. Keep in step with items_game
// if prices are ever changed there.
int MaxPriceForItemDef(int itemDefIndex)
{
    switch (StockItemDef(itemDefIndex))
    {
    case 1: return 700;   // deagle
    case 2: return 300;   // elite
    case 3: return 500;   // fiveseven
    case 4: return 200;   // glock
    case 7: return 2700;  // ak47
    case 8: return 3300;  // aug
    case 9: return 4750;  // awp
    case 10: return 2050; // famas
    case 11: return 5000; // g3sg1
    case 13: return 1800; // galilar
    case 14: return 5200; // m249
    case 16: return 3100; // m4a1 (M4A4)
    case 17: return 1050; // mac10
    case 19: return 2350; // p90
    case 23: return 1500; // mp5sd
    case 24: return 1200; // ump45
    case 25: return 2000; // xm1014
    case 26: return 1400; // bizon
    case 27: return 1300; // mag7
    case 28: return 1700; // negev
    case 29: return 1100; // sawedoff
    case 30: return 500;  // tec9
    case 31: return 200;  // taser
    case 32: return 200;  // hkp2000
    case 33: return 1500; // mp7
    case 34: return 1250; // mp9
    case 35: return 1050; // nova
    case 36: return 300;  // p250
    case 37: return 1100; // shield
    case 38: return 5000; // scar20
    case 39: return 3000; // sg556
    case 40: return 1700; // ssg08
    case 43: return 200;  // flashbang
    case 44: return 300;  // hegrenade
    case 45: return 300;  // smokegrenade
    case 46: return 400;  // molotov
    case 47: return 50;   // decoy
    case 48: return 600;  // incgrenade
    case 60: return 2900; // m4a1_silencer
    case 61: return 200;  // usp_silencer
    case 63: return 700;  // cz75a
    case 64: return 600;  // revolver
    case 68: return 100;  // tagrenade
    default: return -1;
    }
}

// The most a piece of equipment can have cost (item_kevlar 650,
// item_assaultsuit 1000, item_heavyassaultsuit 6000, item_defuser /
// item_cutters 400). Buying kevlar + helmet while already wearing full
// kevlar only sells the helmet, for 350 (the game's own rule, and the one the
// team bank's spend estimate uses), so that purchase is capped at 350: a
// helmet-only upgrade must never be refunded as if it were the full suit.
int MaxPriceForEquipment(int kind, int armorBefore)
{
    switch (kind)
    {
    case PurchaseArmor: return 650;
    case PurchaseHelmet: return armorBefore >= 100 ? 350 : 1000;
    case PurchaseHeavyArmor: return 6000;
    case PurchaseDefuser: return 400;
    default: return -1;
    }
}

int CapTrackedPrice(int measured, int cap, const char *what, int id)
{
    if (cap >= 0 && measured > cap)
    {
        Platform::Print("refund: measured $%d for %s %d is above its price $%d, tracking $%d "
                        "(money was written to the account during the buy)\n",
            measured, what, id, cap, cap);
        return cap;
    }
    return measured;
}

// keyed by player edict index
std::unordered_map<int, std::vector<Purchase>> s_purchases;

// a buy whose weapon entity had not appeared in m_hMyWeapons by the time the
// buy command returned; retried for a few frames before being given up on
struct PendingPurchase
{
    int playerIndex = -1;
    int price = 0;
    int slot = -1;
    int framesLeft = 0;
    std::vector<uint32_t> handlesBefore;
};

std::vector<PendingPurchase> s_pending;

int PlayerEdictIndex(edict_t *edict)
{
    if (!s_edictList || !edict)
    {
        return -1;
    }

    return static_cast<int>(edict - s_edictList);
}

void ReadWeaponState(void *weapon, Purchase &purchase)
{
    purchase.clip1 = s_off.clip1 >= 0 ? ReadField<int>(weapon, s_off.clip1) : 0;
    purchase.reserveAmmo = s_off.reserveAmmo >= 0 ? ReadField<int>(weapon, s_off.reserveAmmo) : 0;
    purchase.itemDefIndex = s_off.itemDefIndex >= 0 ? ReadField<uint16_t>(weapon, s_off.itemDefIndex) : -1;
    purchase.lastShotTime = s_off.lastShotTime >= 0 ? ReadField<float>(weapon, s_off.lastShotTime) : 0.0f;
}

void CollectWeaponHandles(void *player, std::vector<uint32_t> &out)
{
    out.clear();

    for (int i = 0; i < s_off.myWeaponsCount; i++)
    {
        uint32_t handle = ReadField<uint32_t>(player, s_off.myWeapons + i * s_off.myWeaponsStride);
        if (handle != InvalidEHandleIndex)
        {
            out.push_back(handle);
        }
    }
}

bool PlayerOwnsHandle(void *player, uint32_t handle)
{
    for (int i = 0; i < s_off.myWeaponsCount; i++)
    {
        if (ReadField<uint32_t>(player, s_off.myWeapons + i * s_off.myWeaponsStride) == handle)
        {
            return true;
        }
    }

    return false;
}

bool EquipmentTracked()
{
    return s_off.armorValue >= 0 && s_off.hasHelmet >= 0 && s_off.hasDefuser >= 0;
}

//-----------------------------------------------------------------------------
// grenade stacks
//
// In this engine a grenade weapon entity is a holder, not a count. Buying a
// flashbang the player does not own creates weapon_flashbang and gives one
// count in m_iAmmo[m_iPrimaryAmmoType] on the PLAYER; buying another gives one
// more count and creates nothing (CCSPlayer::HandleCommand_Buy_Internal); a
// throw takes one count back (CBaseCSGrenade::DecrementAmmo -> RemoveAmmo) and
// the entity is removed by the game only when the count reaches zero. Nothing
// on the entity -- m_iClip1, m_iPrimaryReserveAmmoCount, m_fLastShotTime --
// moves for any of that, which is why a refund that only looked at the entity
// took the whole stack away for the price of one.
//-----------------------------------------------------------------------------

bool StacksTracked()
{
    return s_off.ammo >= 0 && s_off.ammoCount > 0 && s_off.primaryAmmoType >= 0;
}

int WeaponAmmoType(void *weapon)
{
    if (s_off.primaryAmmoType < 0)
    {
        return -1;
    }

    int type = ReadField<int>(weapon, s_off.primaryAmmoType);
    return (type >= 0 && type < s_off.ammoCount) ? type : -1;
}

int PlayerAmmo(void *player, int type)
{
    if (s_off.ammo < 0 || type < 0 || type >= s_off.ammoCount)
    {
        return 0;
    }

    return ReadField<int>(player, s_off.ammo + type * s_off.ammoStride);
}

void SetPlayerAmmo(void *player, edict_t *playerEdict, int type, int count)
{
    if (s_off.ammo < 0 || type < 0 || type >= s_off.ammoCount)
    {
        return;
    }

    WriteField<int>(player, s_off.ammo + type * s_off.ammoStride, count < 0 ? 0 : count);
    playerEdict->StateChanged();
}

void CollectPlayerAmmo(void *player, std::vector<int> &out)
{
    out.clear();

    if (s_off.ammo < 0)
    {
        return;
    }

    out.reserve(static_cast<size_t>(s_off.ammoCount));
    for (int type = 0; type < s_off.ammoCount; type++)
    {
        out.push_back(ReadField<int>(player, s_off.ammo + type * s_off.ammoStride));
    }
}

// whether this weapon keeps its count on the owner rather than on itself; a
// gun's per-weapon reserve leaves its owner's m_iAmmo slot at zero, so a
// non-zero slot is the stack
bool WeaponIsStacked(void *player, void *weapon, int &typeOut)
{
    typeOut = -1;
    if (!StacksTracked())
    {
        return false;
    }

    int type = WeaponAmmoType(weapon);
    if (type < 0 || PlayerAmmo(player, type) <= 0)
    {
        return false;
    }

    typeOut = type;
    return true;
}

// the owned weapon that counts in m_iAmmo[type], if any
uint32_t OwnedWeaponForAmmoType(void *player, int type)
{
    for (int i = 0; i < s_off.myWeaponsCount; i++)
    {
        uint32_t handle = ReadField<uint32_t>(player, s_off.myWeapons + i * s_off.myWeaponsStride);
        if (handle == InvalidEHandleIndex)
        {
            continue;
        }

        edict_t *weaponEdict = EdictFromHandle(handle);
        void *weapon = weaponEdict ? EdictToBaseEntity(weaponEdict) : nullptr;
        if (weapon && WeaponAmmoType(weapon) == type)
        {
            return handle;
        }
    }

    return InvalidEHandleIndex;
}

// a stacked purchase is refundable while there is still a count to hand back
bool StackRefundable(void *player, const Purchase &purchase)
{
    return purchase.stacked && PlayerOwnsHandle(player, purchase.handle)
        && PlayerAmmo(player, purchase.ammoType) > 0;
}

// Reads what armour and kit a player has.
Equipment ReadEquipment(void *player)
{
    Equipment equipment;
    if (!EquipmentTracked())
    {
        return equipment;
    }

    equipment.armor = ReadField<int>(player, s_off.armorValue);
    equipment.helmet = ReadField<uint8_t>(player, s_off.hasHelmet);
    equipment.defuser = ReadField<uint8_t>(player, s_off.hasDefuser);

    if (s_off.hasHeavyArmor >= 0)
    {
        equipment.heavy = ReadField<uint8_t>(player, s_off.hasHeavyArmor);
    }

    if (s_off.purchasesThisRound >= 0)
    {
        for (int i = 0; i < EquipmentDefCount; i++)
        {
            if (EquipmentDefs[i] < s_off.purchasesCount)
            {
                equipment.bought[i] = ReadField<int>(player,
                    s_off.purchasesThisRound + EquipmentDefs[i] * s_off.purchasesStride);
            }
        }
    }

    return equipment;
}

const char *EquipmentName(int kind)
{
    switch (kind)
    {
    case PurchaseArmor: return "KEVLAR";
    case PurchaseHelmet: return "KEVLAR+HELMET";
    case PurchaseHeavyArmor: return "HEAVYARMOR";
    case PurchaseDefuser: return "DEFUSER";
    default: return "ITEM";
    }
}

bool IsArmour(const Purchase &purchase)
{
    return purchase.kind == PurchaseArmor || purchase.kind == PurchaseHelmet || purchase.kind == PurchaseHeavyArmor;
}

// 20 Dec 2026: armour bought in two goes (kevlar, then the helmet) is undone
// the last one first. Taking the kevlar back first left a helmet with no
// armour under it, and the helmet's money could not be had back any more.
const Purchase *NewestArmour(const std::vector<Purchase> &purchases)
{
    for (auto purchase = purchases.rbegin(); purchase != purchases.rend(); ++purchase)
    {
        if (IsArmour(*purchase))
        {
            return &*purchase;
        }
    }
    return nullptr;
}

// 20 Dec 2026: armour that is not as the last purchase left it (they were
// shot) is never refundable again, and neither is a kit that has gone. Before,
// the number was only looked at when the refund was asked for, so being shot
// and then back at 100 by any road made the old purchase good again.
void ForgetSpentEquipment(void *player, std::vector<Purchase> &purchases)
{
    if (purchases.empty() || !EquipmentTracked())
    {
        return;
    }

    const Equipment now = ReadEquipment(player);
    const Purchase *armour = NewestArmour(purchases);
    const bool armourSpent = armour
        && (now.armor != armour->armorAfter || now.helmet != armour->helmetAfter || now.heavy != armour->heavyAfter);
    if (!armourSpent && now.defuser)
    {
        return;
    }

    purchases.erase(std::remove_if(purchases.begin(), purchases.end(),
                        [&](const Purchase &purchase) {
                            return (armourSpent && IsArmour(purchase)) || (!now.defuser && purchase.kind == PurchaseDefuser);
                        }),
        purchases.end());
}

// Nothing a player bought before they died, left or were spawned again can be
// refunded by whoever is in their place now.
void ForgetPlayerPurchases(int playerIndex)
{
    s_purchases.erase(playerIndex);
    s_pending.erase(std::remove_if(s_pending.begin(), s_pending.end(),
                        [&](const PendingPurchase &pending) { return pending.playerIndex == playerIndex; }),
        s_pending.end());
}

// Every frame: a moment on the way (dead, or armour at 60) must not be missed.
void ForgetLostPurchases()
{
    if (!s_edictList)
    {
        return;
    }

    for (auto it = s_purchases.begin(); it != s_purchases.end();)
    {
        const int playerIndex = it->first;
        std::vector<Purchase> &purchases = it->second;
        ++it; // the entry may go below

        if (purchases.empty())
        {
            continue;
        }

        void *player = playerIndex > 0 && playerIndex < MaxEdicts ? EdictToBaseEntity(s_edictList + playerIndex) : nullptr;
        if (!player || ReadField<uint8_t>(player, s_off.lifeState) != LifeAlive)
        {
            ForgetPlayerPurchases(playerIndex);
            continue;
        }

        ForgetSpentEquipment(player, purchases);
    }
}

// still refundable only while the player has not been shot: armour absorbing
// damage is the equivalent of firing a gun
bool EquipmentRefundable(void *player, const Purchase &purchase, const std::vector<Purchase> &purchases)
{
    if (IsArmour(purchase) && NewestArmour(purchases) != &purchase)
    {
        return false;
    }

    Equipment now = ReadEquipment(player);

    switch (purchase.kind)
    {
    case PurchaseDefuser:
        return now.defuser != 0;

    case PurchaseHeavyArmor:
        return now.heavy != 0 && now.armor == purchase.armorAfter;

    case PurchaseHelmet:
        return now.helmet != 0 && now.armor == purchase.armorAfter;

    case PurchaseArmor:
        return now.armor == purchase.armorAfter;

    default:
        return false;
    }
}

// Gives a player back the armour and kit they had before the buy that is
// refunded.
void RestoreEquipment(void *player, edict_t *playerEdict, const Purchase &purchase)
{
    switch (purchase.kind)
    {
    case PurchaseDefuser:
        WriteField<uint8_t>(player, s_off.hasDefuser, 0);
        break;

    case PurchaseHeavyArmor:
        if (s_off.hasHeavyArmor >= 0)
        {
            WriteField<uint8_t>(player, s_off.hasHeavyArmor, 0);
        }

        WriteField<uint8_t>(player, s_off.hasHelmet, purchase.prevHelmet);
        WriteField<int>(player, s_off.armorValue, purchase.prevArmor);
        break;

    case PurchaseHelmet:
        WriteField<uint8_t>(player, s_off.hasHelmet, purchase.prevHelmet);
        WriteField<int>(player, s_off.armorValue, purchase.prevArmor);
        break;

    case PurchaseArmor:
        WriteField<int>(player, s_off.armorValue, purchase.prevArmor);
        break;

    default:
        return;
    }

    playerEdict->StateChanged();
}

