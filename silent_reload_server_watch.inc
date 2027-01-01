// Part of silent_reload.cpp: pulled into that file by #include, in the order written there.
// Not built on its own and not in CMakeLists.txt.
//
// SILENT RELOAD: THE SERVER, WATCHING FOR A HELD R.
// Built for the game servers (Linux csgo_gc.so) and for local games (Windows csgc.dll).
// The fixed addresses and offsets in the server library, each player's state, telling every
// player's game about a silent reload (Announce), making a reload silent (MakeSilent: the
// longer reload and the slowed animation), and the player command hook that sees who is
// holding R (Watch, Hk_ProcessUsercmds). Runs for every player command.

// What a message from the server carries (all uint32): version, the
// reloading player's entity index, how long the silent reload has left in
// milliseconds (0 = it is over, play their sounds normally again), the
// volume scale times 1000, the loudest sound level in dB, and the radius in
// game units (0 = no cut-off).
constexpr uint32_t kMessageVersion = 1;

constexpr int kMaxPlayers = 64;

//-----------------------------------------------------------------------------
// server half
//-----------------------------------------------------------------------------

// The game's server library (the CS:GO Project build: server.dll
// 12,156,264 bytes, image base 0x10000000; the servers' server.so 24,338,666
// bytes), checked 11 Dec 2026 from the RTTI and the vtables:
//   - CCSPlayer's vtable: server.dll 0x108FCC20 (".?AVCCSPlayer@@", complete
//     object at offset 0), server.so 0x12BE8D4 (address point of the
//     "9CCSPlayer" vtable).
//   - Slot 477 of it on Windows, 478 on Linux (GCC gives the destructor two
//     slots), is CBasePlayer::ProcessUsercmds: 0x1032AE50 / 0x7D3A40, the
//     same function.
//     CCSPlayer does not override it.
//   - CBaseCombatWeapon::m_bInReload is not sent to clients, so it has no
//     netvar. Its datamap offset is 0x9B1 in server.dll and 0x9C1 in
//     server.so, 0x79 after m_flNextPrimaryAttack (0x938 / 0x948) in both,
//     so it is read from there.
//   - CBaseCombatWeapon::CheckReload (server.dll 0x101E97B8) finishes the
//     reload once m_bInReload is set and curtime has reached
//     m_flNextPrimaryAttack, so moving that time later is what makes the
//     reload take longer.
// Both addresses are checked before the slot is swapped, so a different
// server library leaves everything alone.
#if defined(_WIN32)
constexpr uintptr_t kPlayerVTableRva = 0x008FCC20;
constexpr uintptr_t kProcessUsercmdsRva = 0x0032AE50;
constexpr int kProcessUsercmdsSlot = 0x774 / 4; // 477
#else
constexpr uintptr_t kPlayerVTableRva = 0x012BE8D4;
constexpr uintptr_t kProcessUsercmdsRva = 0x007D3A40;
constexpr int kProcessUsercmdsSlot = 0x778 / 4; // 478
#endif

constexpr int kInReloadAfterNextPrimary = 0x79;

// Other players hear a reload because the server sends them each of its
// sounds as a CS_UM_WeaponSound user message (69) while the reload runs:
// CWeaponCSBase's handler for the view model's sound events (server.dll
// 0x105A1F10) checks m_bInReload, fills a CCSUsrMsg_WeaponSound with the
// player's entity index and position and the sound's name, and sends it to
// the players who could hear it. So who hears a silent reload is decided
// here, on the server, where a player's own game cannot change it.
constexpr int kWeaponSoundMessage = 69;

// CUserCmd (0x68 bytes): buttons at 0x30. The newest command is the first.
constexpr int kUserCmdButtons = 0x30;
constexpr int kInReload = 1 << 13; // in_buttons.h IN_RELOAD

struct Player
{
    void *entity = nullptr;   // the CCSPlayer this slot was last seen with
    bool held = false;        // R in the newest command
    float pressAt = 0.0f;     // curtime R went down
    bool inReload = false;    // the weapon's m_bInReload, as last seen
    uint32_t weaponHandle = 0;
    float startAt = 0.0f;     // when the reload started
    float normalEnd = 0.0f;   // when it would have finished
    bool decided = false;     // stays a normal reload
    bool silent = false;
    float silentEnd = 0.0f;
    uint32_t viewModelHandle = 0;
    float rate = 1.0f;        // the playback rate put on the view model
    int clipAtStart = -1;     // bullets in the magazine when the reload started
    uint32_t lockHandle = 0;  // a gun switched away from after its magazine went in
    float lockUntil = 0.0f;   // ... which may not fire before this
};

struct Offsets
{
    int activeWeapon = -1; // CCSPlayer::m_hActiveWeapon
    int nextAttack = -1;   // CBaseCombatCharacter::m_flNextAttack
    int viewModel = -1;    // CBasePlayer::m_hViewModel[0]
    int nextPrimary = -1;  // CBaseCombatWeapon::m_flNextPrimaryAttack
    int nextSecondary = -1;
    int weaponIdle = -1;   // CBaseCombatWeapon::m_flTimeWeaponIdle
    int inReload = -1;     // m_flNextPrimaryAttack + 0x79
    int playbackRate = -1; // CBaseViewModel::m_flPlaybackRate
    int origin = -1;       // CBaseEntity::m_vecOrigin, read off players
    int clip = -1;         // CBaseCombatWeapon::m_iClip1
};

// A recipient list of our own, handed to the engine in place of the game's
// when a silent reload's sound should only reach the players close by.
// IRecipientFilter: the destructor (one slot on Windows, two on Linux), then
// IsReliable, IsInitMessage, GetRecipientCount, GetRecipientIndex.
struct RecipientList
{
    void **vtable;
    bool reliable;
    bool init;
    int count;
    int players[kMaxPlayers + 1];
};

using ProcessUsercmdsFn = void(REFUND_CALL *)(REFUND_THIS, void *, int, int, int, bool);

Refund::ServerHost s_serverHost;
Offsets s_off;
bool s_offsetsTried;
bool s_offsetsOk;
int s_hookState; // 0 not yet, 1 in, -1 given up
int s_hookTries;
uintptr_t s_serverBase;
ProcessUsercmdsFn s_ogProcessUsercmds;
Player s_players[kMaxPlayers + 1];
unsigned s_silentCount;
unsigned s_soundsHeld;    // reload sounds held back while the hold was undecided
unsigned s_soundsNarrowed; // silent reload sounds sent to fewer players
RecipientList s_list;

template<typename T>
T Field(const void *base, int offset)
{
    T value;
    memcpy(&value, static_cast<const uint8_t *>(base) + offset, sizeof(T));
    return value;
}

template<typename T>
void SetField(void *base, int offset, T value)
{
    memcpy(static_cast<uint8_t *>(base) + offset, &value, sizeof(T));
}

float Curtime()
{
    auto *globals = static_cast<CGlobalVars *>(s_serverHost.globals);
    return globals ? globals->curtime : 0.0f;
}

float TickInterval()
{
    float interval = 0.0f;
    if (s_serverHost.globals)
    {
        memcpy(&interval, static_cast<const uint8_t *>(s_serverHost.globals) + 32, sizeof(interval));
    }
    return (interval > 0.0005f && interval < 0.1f) ? interval : 1.0f / 64.0f;
}

int MaxClients()
{
    auto *globals = static_cast<CGlobalVars *>(s_serverHost.globals);
    return globals ? std::clamp(globals->maxClients, 0, kMaxPlayers) : 0;
}

edict_t *EdictAt(int index)
{
    if (!s_serverHost.edictList || index <= 0 || index >= MaxEdicts)
    {
        return nullptr;
    }
    edict_t *edict = static_cast<edict_t *>(s_serverHost.edictList) + index;
    return edict->IsFree() ? nullptr : edict;
}

void *EntityAt(int index)
{
    edict_t *edict = EdictAt(index);
    return edict ? Refund::ServerEdictToEntity(edict) : nullptr;
}

int HandleIndex(uint32_t handle)
{
    if (handle == InvalidEHandleIndex)
    {
        return 0;
    }
    const int index = static_cast<int>(handle & EntEntryMask);
    return index < MaxEdicts ? index : 0;
}

void Changed(int index)
{
    if (edict_t *edict = EdictAt(index))
    {
        edict->StateChanged();
    }
}

bool EligibleWeapon(void *weapon)
{
    char name[64] = {};
    if (!Refund::ServerEntityClassname(weapon, name, sizeof(name)) || strncmp(name, "weapon_", 7) != 0)
    {
        return false;
    }
    // shell by shell: their reload is a loop of short inserts, not one long
    // reload, so it is left as the game has it
    return strcmp(name, "weapon_nova") != 0 && strcmp(name, "weapon_xm1014") != 0
        && strcmp(name, "weapon_sawedoff") != 0;
}

// Finds where the game keeps the gun values this needs.
void ResolveOffsets()
{
    if (s_offsetsTried)
    {
        return;
    }
    s_offsetsTried = true;

    Refund::FindServerNetvar("CCSPlayer", "m_hActiveWeapon", s_off.activeWeapon);
    Refund::FindServerNetvar("CCSPlayer", "m_flNextAttack", s_off.nextAttack);
    Refund::FindServerNetvar("CCSPlayer", "m_hViewModel", s_off.viewModel);
    Refund::FindServerNetvar("CCSPlayer", "m_vecOrigin", s_off.origin);

    // the weapon fields sit in CBaseCombatWeapon, so any gun's class carries them
    static const char *const kWeaponClasses[] = { "CAK47", "CWeaponM4A1", "CDEagle", "CWeaponGlock", "CWeaponHKP2000",
        "CWeaponAWP", "CWeaponP250" };
    for (const char *className : kWeaponClasses)
    {
        int primary = -1;
        if (!Refund::FindServerNetvar(className, "m_flNextPrimaryAttack", primary) || primary <= 0)
        {
            continue;
        }
        s_off.nextPrimary = primary;
        s_off.inReload = primary + kInReloadAfterNextPrimary;
        Refund::FindServerNetvar(className, "m_flNextSecondaryAttack", s_off.nextSecondary);
        Refund::FindServerNetvar(className, "m_flTimeWeaponIdle", s_off.weaponIdle);
        Refund::FindServerNetvar(className, "m_iClip1", s_off.clip);
        break;
    }

    if (!Refund::FindServerNetvar("CPredictedViewModel", "m_flPlaybackRate", s_off.playbackRate))
    {
        Refund::FindServerNetvar("CBaseViewModel", "m_flPlaybackRate", s_off.playbackRate);
    }

    s_offsetsOk = s_off.activeWeapon > 0 && s_off.nextPrimary > 0;
    Platform::Print("silentreload: fields: weapon %d, next attack %d, view model %d, origin %d, primary %d, secondary %d, "
                    "idle %d, in reload %d, playback rate %d%s\n",
        s_off.activeWeapon, s_off.nextAttack, s_off.viewModel, s_off.origin, s_off.nextPrimary, s_off.nextSecondary,
        s_off.weaponIdle, s_off.inReload, s_off.playbackRate, s_offsetsOk ? "" : " -- missing, silent reload stays off");
}

#if defined(_WIN32)
void ApplyVerdict(int index, float remaining, float volume, int level, float radius, float animRate); // client half, below
#endif

// Tells every player's game how this player's reload should sound.
void Announce(int index, float remaining, float animRate = 0.0f)
{
    const GCConfig &config = GetConfig();
    const float volume = std::clamp(config.SilentReloadVolume(), 0.0f, 1.0f);
    const int level = std::clamp(config.SilentReloadSoundLevel(), 20, 150);
    const float radius = (std::max)(config.SilentReloadRadius(), 0.0f);
    const uint32_t ms = remaining > 0.0f ? static_cast<uint32_t>(remaining * 1000.0f) : 0u;

    GCMessageWrite write{ k_EMsgNetworkSilentReload };
    write.WriteUint32(kMessageVersion);
    write.WriteUint32(static_cast<uint32_t>(index));
    write.WriteUint32(ms);
    write.WriteUint32(static_cast<uint32_t>(volume * 1000.0f + 0.5f));
    write.WriteUint32(static_cast<uint32_t>(level));
    write.WriteUint32(static_cast<uint32_t>(radius + 0.5f));
    // how fast the reloading player's own game should play the animation
    // (x1000, 0 = leave it); added 11 Dec 2026 after the other six, so games
    // that only read six still read the rest right
    write.WriteUint32(static_cast<uint32_t>(animRate * 1000.0f + 0.5f));

    const int maxClients = MaxClients();
    for (int i = 1; i <= maxClients; i++)
    {
        if (!EntityAt(i))
        {
            continue;
        }
        const uint32_t accountId = Refund::ServerPlayerAccountId(i);
        if (accountId)
        {
            SilentReloadNetSend(76561197960265728ull + accountId, write.Data(), write.Size());
        }
    }

#if defined(_WIN32)
    // a listen server (offline game): the player is in this same process
    ApplyVerdict(index, remaining, volume, level, radius, animRate);
#endif
}

void RestoreViewModel(Player &player)
{
    if (s_off.playbackRate <= 0 || !player.viewModelHandle)
    {
        return;
    }
    void *viewModel = Refund::ServerEntityByHandle(player.viewModelHandle);
    if (viewModel && std::fabs(Field<float>(viewModel, s_off.playbackRate) - player.rate) < 0.001f)
    {
        SetField<float>(viewModel, s_off.playbackRate, 1.0f);
        // not marked as changed: see MakeSilent
    }
}

// The reload is over (done, or cut short by a weapon switch or death).
void EndReload(int index, Player &player, void *oldWeapon = nullptr)
{
    if (player.silent)
    {
        // Switched away after the magazine went in but before the silent
        // reload's end (the owner's 11 Dec 2026 test): the game keeps the
        // bullets, and drawing the gun again would let it fire about a
        // second later instead of at the silent reload's end. That gun now
        // stays unable to fire until then (Watch keeps its next attack time
        // there). Cut short before the magazine went in, nothing changes.
        const float now = Curtime();
        if (oldWeapon && s_off.clip > 0 && player.clipAtStart >= 0 && now < player.silentEnd - 0.05f
            && Field<int>(oldWeapon, s_off.clip) > player.clipAtStart)
        {
            player.lockHandle = player.weaponHandle;
            player.lockUntil = player.silentEnd;
        }
        RestoreViewModel(player);
        if (Curtime() < player.silentEnd - 0.1f)
        {
            Announce(index, 0.0f); // cut short: their next sounds are normal again
        }
    }
    player.inReload = false;
    player.weaponHandle = 0;
    player.decided = false;
    player.silent = false;
    player.viewModelHandle = 0;
    player.rate = 1.0f;
    player.clipAtStart = -1;
}

// Turns a reload into a silent one: quieter and slower.
void MakeSilent(int index, Player &player, void *self, void *weapon, int weaponIndex)
{
    const GCConfig &config = GetConfig();
    const float now = Curtime();
    const float stretch = std::clamp(config.SilentReloadTime(), 1.0f, 4.0f);
    const float normal = player.normalEnd - player.startAt;
    const float silentEnd = player.startAt + normal * stretch;
    const float later = silentEnd - player.normalEnd;
    if (normal < 0.2f || normal > 10.0f || later < 0.05f)
    {
        player.decided = true;
        return;
    }

    // Everything the reload set to "the reload ends now" moves to the new end.
    auto atNormalEnd = [&](float value) { return std::fabs(value - player.normalEnd) < 0.03f; };
    SetField<float>(weapon, s_off.nextPrimary, silentEnd);
    if (s_off.nextSecondary > 0 && atNormalEnd(Field<float>(weapon, s_off.nextSecondary)))
    {
        SetField<float>(weapon, s_off.nextSecondary, silentEnd);
    }
    if (s_off.weaponIdle > 0)
    {
        const float idle = Field<float>(weapon, s_off.weaponIdle);
        if (idle > player.normalEnd - 0.05f && idle < player.normalEnd + 3.0f)
        {
            SetField<float>(weapon, s_off.weaponIdle, idle + later);
        }
    }
    Changed(weaponIndex);

    // The bullets go in when curtime reaches the PLAYER's m_flNextAttack, not
    // the weapon's m_flNextPrimaryAttack: CWeaponCSBase::ItemPostFrame
    // (server.dll 0x1059EF82) checks m_bInReload, then compares curtime with
    // the owner's m_flNextAttack (+0x6CC) before filling the magazine. A
    // magazine reload sets it a little before the weapon's time, so it never
    // matched "the normal end" and was left alone: the magazine went in at the
    // normal time, and a quick switch skipped the rest (seen in the owner's
    // 11 Dec 2026 test). It is now stretched the same way, from the reload's
    // start, so the magazine goes in late and the gun is ready at silentEnd.
    float attackWas = -1.0f, attackNow = -1.0f;
    if (s_off.nextAttack > 0)
    {
        const float attack = Field<float>(self, s_off.nextAttack);
        if (attack > now && attack < player.normalEnd + 1.0f)
        {
            const float stretched = (std::min)(player.startAt + (attack - player.startAt) * stretch, silentEnd);
            SetField<float>(self, s_off.nextAttack, stretched);
            attackWas = attack - player.startAt;
            attackNow = stretched - player.startAt;
        }
    }
    Changed(index);

    // The first-person animation, slowed so the magazine goes in when the gun
    // is ready again rather than early.
    //
    // 11 Dec 2026 (the owner's clip at 18:12): when the server sent the slower
    // speed, the player's own game threw away the part of the animation it
    // had already played and started it again (the gun lifted, snapped back,
    // and lifted again; on a gun whose magazine comes out early, it came out
    // twice). So the server's own copy of the view model is slowed (it is the
    // one that times the reload sounds other players are sent) but is not
    // marked as changed, so the new speed is not sent. The player's own game
    // slows its animation itself, from the speed in the message below
    // (UpdateOwnAnimation, client half).
    const float animRate = std::clamp((player.normalEnd - now) / (silentEnd - now), 0.2f, 1.0f);
    player.viewModelHandle = 0;
    player.rate = 1.0f;
    if (s_off.viewModel > 0 && s_off.playbackRate > 0 && silentEnd - now > 0.05f)
    {
        const uint32_t handle = Field<uint32_t>(self, s_off.viewModel);
        void *viewModel = Refund::ServerEntityByHandle(handle);
        if (viewModel && std::fabs(Field<float>(viewModel, s_off.playbackRate) - 1.0f) < 0.01f)
        {
            SetField<float>(viewModel, s_off.playbackRate, animRate);
            player.viewModelHandle = handle;
            player.rate = animRate;
        }
    }

    player.silent = true;
    player.silentEnd = silentEnd;
    Announce(index, silentEnd - now, animRate);

    s_silentCount++;
    if (config.SilentReloadLog())
    {
        char name[64] = {};
        Refund::ServerEntityClassname(weapon, name, sizeof(name));
        Platform::Print("silentreload: player %d, %s: %.2fs reload now %.2fs, magazine in at %.2fs now %.2fs "
                        "(animation x%.2f), silent reload %u (sounds held %u, narrowed %u)\n",
            index, name, normal, silentEnd - player.startAt, attackWas, attackNow, player.rate, s_silentCount,
            s_soundsHeld, s_soundsNarrowed);
    }
}

// The number of a player from the entity itself.
int IndexOf(void *self)
{
    const int maxClients = MaxClients();
    for (int i = 1; i <= maxClients; i++)
    {
        if (s_players[i].entity == self && EntityAt(i) == self)
        {
            return i;
        }
    }
    for (int i = 1; i <= maxClients; i++)
    {
        if (EntityAt(i) == self)
        {
            s_players[i] = Player{};
            s_players[i].entity = self;
            return i;
        }
    }
    return 0;
}

// Watches one player: a reload started while R is held becomes a silent one.
void Watch(void *self, int buttons)
{
    const int index = IndexOf(self);
    if (index <= 0)
    {
        return;
    }
    Player &player = s_players[index];
    const float now = Curtime();

    const bool holding = (buttons & kInReload) != 0;
    if (holding && !player.held)
    {
        player.pressAt = now;
    }
    player.held = holding;

    const uint32_t handle = Field<uint32_t>(self, s_off.activeWeapon);
    const int weaponIndex = HandleIndex(handle);
    void *weapon = weaponIndex > kMaxPlayers ? Refund::ServerEntityByHandle(handle) : nullptr;
    if (player.inReload && (!weapon || handle != player.weaponHandle))
    {
        // switched away or dropped it
        const int oldIndex = HandleIndex(player.weaponHandle);
        void *oldWeapon = oldIndex > kMaxPlayers ? Refund::ServerEntityByHandle(player.weaponHandle) : nullptr;
        if (oldWeapon && !Refund::ServerMemoryReadable(static_cast<uint8_t *>(oldWeapon) + s_off.nextPrimary, 0x80))
        {
            oldWeapon = nullptr;
        }
        EndReload(index, player, oldWeapon);
    }

    // a gun whose silent reload was cut short after its magazine went in
    // may not fire before the silent reload would have ended
    if (player.lockHandle)
    {
        if (now >= player.lockUntil)
        {
            player.lockHandle = 0;
        }
        else if (weapon && handle == player.lockHandle
            && Refund::ServerMemoryReadable(static_cast<uint8_t *>(weapon) + s_off.nextPrimary, 0x80)
            && Field<float>(weapon, s_off.nextPrimary) < player.lockUntil)
        {
            SetField<float>(weapon, s_off.nextPrimary, player.lockUntil);
            Changed(weaponIndex);
        }
    }
    if (!weapon || !Refund::ServerMemoryReadable(static_cast<uint8_t *>(weapon) + s_off.nextPrimary, 0x80))
    {
        return;
    }

    const uint8_t inReloadByte = Field<uint8_t>(weapon, s_off.inReload);
    if (inReloadByte > 1)
    {
        return; // not a bool: this is not the field we think it is
    }
    const bool inReload = inReloadByte == 1;
    if (!player.inReload && inReload)
    {
        // A reload started during the last simulated commands.
        player.inReload = true;
        player.weaponHandle = handle;
        player.startAt = now - TickInterval();
        player.normalEnd = Field<float>(weapon, s_off.nextPrimary);
        player.clipAtStart = s_off.clip > 0 ? Field<int>(weapon, s_off.clip) : -1;
        player.lockHandle = 0;
        player.silent = false;
        player.viewModelHandle = 0;
        player.rate = 1.0f;
        // An automatic reload (empty magazine, R not down) stays normal, and
        // so does anything that does not look like a magazine reload.
        player.decided = !holding || player.normalEnd - now < 0.3f || !EligibleWeapon(weapon);
    }
    else if (player.inReload && !inReload)
    {
        EndReload(index, player);
        return;
    }

    if (!player.inReload || player.silent)
    {
        return;
    }
    if (!holding)
    {
        player.decided = true; // let go in time: a normal reload
        return;
    }
    const float hold = std::clamp(GetConfig().SilentReloadHold(), 0.05f, 1.0f);
    if (!player.decided && now - player.pressAt >= hold && now < player.normalEnd - 0.1f)
    {
        MakeSilent(index, player, self, weapon, weaponIndex);
    }
}

void REFUND_CALL Hk_ProcessUsercmds(REFUND_THIS, void *cmds, int numcmds, int totalcmds, int dropped, bool paused)
{
    if (cmds && totalcmds > 0 && !paused && s_offsetsOk && s_serverHost.edictList && GetConfig().SilentReloadEnabled())
    {
        int buttons = 0;
        memcpy(&buttons, static_cast<const uint8_t *>(cmds) + kUserCmdButtons, sizeof(buttons));
        Watch(self, buttons);
    }
    s_ogProcessUsercmds(REFUND_THIS_FWD, cmds, numcmds, totalcmds, dropped, paused);
}
