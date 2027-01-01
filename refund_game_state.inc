// Part of refund.cpp: The offsets found, reading cvars, the round and the buy period
// Not built on its own: refund.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
struct Offsets
{
    int account = -1;
    int inBuyZone = -1;
    int lifeState = -1;
    int activeWeapon = -1;
    int myWeapons = -1;
    int myWeaponsCount = 0;
    int myWeaponsStride = 4;
    int purchasesThisRound = -1;
    int purchasesCount = 0;
    int purchasesStride = 4;

    int freezePeriod = -1;
    int warmupPeriod = -1;
    int roundStartTime = -1;
    int totalRoundsPlayed = -1;

    int clip1 = -1;
    int reserveAmmo = -1;
    int itemDefIndex = -1;
    int lastShotTime = -1;
    // which slot of the owner's m_iAmmo a stackable weapon (a grenade) counts in
    int primaryAmmoType = -1;

    // the owner's m_iAmmo array: where grenade counts actually live
    int ammo = -1;
    int ammoCount = 0;
    int ammoStride = 4;

    int armorValue = -1;
    int hasHelmet = -1;
    int hasHeavyArmor = -1;
    int hasDefuser = -1;

    // the ground pickup (see "ground pickup" below)
    int origin = -1;      // CBaseEntity::m_vecOrigin
    int teamNum = -1;     // CBaseEntity::m_iTeamNum, read off the player
    int weaponOwner = -1; // CBaseCombatWeapon::m_hOwner
    int weaponState = -1; // CBaseCombatWeapon::m_iState
    int prevOwner = -1;   // CWeaponCSBase::m_hPrevOwner
};

Offsets s_off;
void *s_buyTimeConVar;
void *s_maxMoneyConVar;
void *s_grenadeTotalConVar; // ammo_grenade_limit_total, for the buy grid
void *s_flashLimitConVar;   // ammo_grenade_limit_flashbang, for the buy grid
bool s_enabled;

//-----------------------------------------------------------------------------
// game state
//-----------------------------------------------------------------------------

// ConVar's members sit behind two base classes, and the exact position of
// CVValue_t moved between branches, so the layout is anchored at runtime on
// m_pParent (which points at the ConVar itself for engine-declared cvars) and
// cross-checked against the string form of the value.
struct ConVarLayout
{
    int parent = -1;
    int valueString = -1;
    int floatValue = -1;
    bool xorWithParent = false; // 28 Oct 2026, see CalibrateConVarLayout
    bool valid = false;
};

float BitsToFloat(uint32_t bits)
{
    float value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

ConVarLayout s_convarLayout;

// True when the text is a number.
bool IsNumericString(const char *text)
{
    if (!IsPropName(text))
    {
        return false;
    }

    bool digit = false;
    for (const char *c = text; *c; c++)
    {
        if (*c >= '0' && *c <= '9')
        {
            digit = true;
        }
        else if (*c != '.' && *c != '-' && *c != '+')
        {
            return false;
        }
    }

    return digit;
}

// Finds out how console settings are laid out in this version of the game,
// instead of trusting fixed numbers.
bool CalibrateConVarLayout(void *convar, const char *name)
{
    for (int offset = 16; offset <= 72; offset += 4)
    {
        if (!IsReadable(static_cast<uint8_t *>(convar) + offset + 20, 4))
        {
            break;
        }

        // m_pParent points at the cvar itself for the copy that won
        // registration; a second module declaring the same name gets its
        // m_pParent pointed at the winner instead, and the values live there
        void *parent = ReadField<void *>(convar, offset);
        if (parent != convar)
        {
            if (!IsReadable(parent, 128))
            {
                continue;
            }

            const char *parentName = ReadField<const char *>(parent, ConVarField::Name);
            if (!IsPropName(parentName) || strcmp(parentName, name))
            {
                continue;
            }
        }

        // m_pParent, m_pszDefaultValue, then CVValue_t{ m_pszString,
        // m_StringLength, m_fValue, m_nValue }
        int valueString = offset + 8;
        int floatValue = offset + 16;

        const char *text = ReadField<const char *>(parent, valueString);
        if (!IsNumericString(text))
        {
            continue;
        }

        // 28 Oct 2026: this CS:GO build keeps m_fValue (and m_nValue) XORed
        // with the low 32 bits of the parent cvar's own address, so the plain
        // compare never matched and mp_buytime and mp_maxmoney were never
        // read. Worked out from the servers' own logs: mp_maxmoney's value
        // word 9b3769a0 ^ its parent dd4d69a0 = 467a0000 = 16000.0. A build
        // that stores the value plainly still matches the first test.
        const double expected = atof(text);
        const uint32_t raw = ReadField<uint32_t>(parent, floatValue);
        const uint32_t key = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(parent));
        bool xorWithParent = false;
        if (fabs(expected - BitsToFloat(raw)) > 0.01)
        {
            if (fabs(expected - BitsToFloat(raw ^ key)) > 0.01)
            {
                continue;
            }
            xorWithParent = true;
        }

        s_convarLayout.parent = offset;
        s_convarLayout.valueString = valueString;
        s_convarLayout.floatValue = floatValue;
        s_convarLayout.xorWithParent = xorWithParent;
        s_convarLayout.valid = true;

        Platform::Print("refund: ConVar layout: parent +%d, value +%d%s\n", offset, floatValue,
            xorWithParent ? " (stored XORed with the cvar's address)" : "");
        return true;
    }

    return false;
}

// Reads a console setting as a number.
float ConVarFloat(void *convar)
{
    if (!convar || !s_convarLayout.valid)
    {
        return -1.0f;
    }

    void *parent = ReadField<void *>(convar, s_convarLayout.parent);
    if (!parent || !IsReadable(parent, s_convarLayout.floatValue + 4))
    {
        return -1.0f;
    }

    uint32_t raw = ReadField<uint32_t>(parent, s_convarLayout.floatValue);
    if (s_convarLayout.xorWithParent)
    {
        raw ^= static_cast<uint32_t>(reinterpret_cast<uintptr_t>(parent));
    }
    return BitsToFloat(raw);
}

void *GetGameRules()
{
    // 7 Oct 2026: this is asked several times in every scan, and each time
    // it built a string and looked it up in the table. The table is filled
    // once at start-up and never changes after that, so the entry is looked
    // up once and remembered.
    static const std::pair<const void *, SendTableProxyFn> *s_rulesProxy;
    if (!s_rulesProxy)
    {
        auto it = s_tableProxies.find("CCSGameRulesProxy::cs_gamerules_data");
        if (it == s_tableProxies.end())
        {
            return nullptr;
        }
        s_rulesProxy = &it->second;
    }

    // SendProxy_CSGameRules ignores its struct/data arguments and simply
    // returns the CCSGameRules singleton after flagging all recipients, so this
    // is a supported way to reach it without scanning for g_pGameRules
    SendProxyRecipients recipients{};
    void *rules = s_rulesProxy->second(s_rulesProxy->first, nullptr, nullptr, &recipients, 0);

    if (!rules || !IsReadable(rules, 4))
    {
        return nullptr;
    }

    // the proxied offsets are relative to CCSGameRules, not to the proxy
    // entity; a bool netvar reading as anything but 0/1 means that assumption
    // broke and every other offset here is untrustworthy too
    if (s_off.freezePeriod >= 0 && ReadField<uint8_t>(rules, s_off.freezePeriod) > 1)
    {
        static bool warned;
        if (!warned)
        {
            warned = true;
            Platform::Print("refund: gamerules offsets look wrong, refusing refunds\n");
        }

        return nullptr;
    }

    return rules;
}

int CurrentRound()
{
    void *rules = GetGameRules();
    if (!rules || s_off.totalRoundsPlayed < 0)
    {
        return -1;
    }

    return ReadField<int>(rules, s_off.totalRoundsPlayed);
}

// mp_buytime when the cvar could be read, the config's refund_buytime when it
// could not. It used to be "no cvar, freeze period only", which on a build
// where the cvar layout would not calibrate silently shrank every refund
// window to freeze time.
float BuyTimeSeconds()
{
    if (s_buyTimeConVar)
    {
        float value = ConVarFloat(s_buyTimeConVar);
        if (value > 0.0f)
        {
            return value;
        }
    }
    return GetConfig().RefundBuyTime();
}

// True while players can still buy.
bool InBuyPeriod()
{
    void *rules = GetGameRules();
    if (!rules)
    {
        return false;
    }

    if (s_off.warmupPeriod >= 0 && ReadField<uint8_t>(rules, s_off.warmupPeriod))
    {
        return true;
    }

    if (s_off.freezePeriod >= 0 && ReadField<uint8_t>(rules, s_off.freezePeriod))
    {
        return true;
    }

    float buyTime = BuyTimeSeconds();
    if (buyTime <= 0.0f || s_off.roundStartTime < 0 || !s_globals)
    {
        // degraded mode: without a round start time there is no way to
        // measure the buy period, so the freeze period is all that is proved
        return false;
    }

    float elapsed = s_globals->curtime - ReadField<float>(rules, s_off.roundStartTime);
    return elapsed >= 0.0f && elapsed < buyTime;
}

