// Part of silent_reload.cpp: pulled into that file by #include, in the order written there.
// Not built on its own and not in CMakeLists.txt.
//
// THE NOISE RING ON THE RADAR.
// Windows game only. Lives with the silent reload because it listens through the same sound
// hook. Works out how far each of the player's own noises carries (steps, jump, landing,
// gunshot, knife, reload) and hands the numbers to the HUD script through a cvar
// (PublishNoise). NoteOwnNoise runs for every sound the game plays.

// --- the noise ring on the radar (13 Dec 2026; more sounds 17 Dec 2026) -----
// CS2 draws a ring round you on the radar each time you make a noise an enemy
// can hear, as big as the distance that noise carries. Each kind of noise has
// its own ring, so a gunshot and a footstep at the same moment both show:
//
//   0 running footstep   1 jump   2 landing   3 gunshot   4 knife   5 reload
//
// The HUD script (panorama scripts/hud/cs_radar_noise.js, added by
// GC/tools/pbin_radar_noise.py) draws them. They talk through one cvar the GC
// makes itself:
//
//   cs_radar_noise   "2 <count 0> <radius 0> <count 1> <radius 1> ... <count 5> <radius 5>"
//
// The first 2 says which layout this is. A count goes up by one per noise of
// that kind; a radius is in game units, -1 meaning heard all over the map.
//
// How far each noise is heard was checked on 17 Dec 2026 in this game's own
// files. A sound reaches another player only if both of these let it through:
//  - The server sends it only to players within 100 x (sound level - 50)
//    units (CPASAttenuationFilter: 2 x 1000 / (20 / (level - 50))). So 65 dB
//    = 1500, 60 dB = 1000, 75 dB = 2500. Gunshots go out another way (the
//    FireBullets temp entity), with no distance cut.
//  - Their game then plays it through the sound's operator stack (pak01
//    scripts/sound_operator_stacks.txt and game_sounds_*.txt). The stacks'
//    calc_falloff_curve (engine.dll 0x1006FEE0) takes the volume to exactly
//    0 at its input_max, unless the stack keeps a lowest volume. A sound with
//    no stack uses the old falloff, which never reaches 0, so for those the
//    server's cut is the edge.
// Which gives:
//  - running footsteps (<surface>.StepLeft/Right, 75 dB): CS_update_footsteps,
//    0 at 1100.
//  - jumps: the game plays Default.WalkJump (90 dB) as you leave the ground
//    (seen in the game 17 Dec 2026). Its entry sets CS_update_footsteps'
//    input_max to 600, so 0 at 600.
//  - landings (Land_<surface>.StepLeft, 75 dB): CS_update_physics with
//    input_max 1000 in every Land_ entry.
//  - reloads: CS_update_foley, 0 at 1100. The 60 dB parts (Bizon, G3SG1, MP5,
//    MP7, Tec-9, SSG 08, Five-SeveN, SCAR-20, Dual Berettas, FAMAS) are cut
//    by the server at 1000 first. Weapon.WeaponMove1-3 stop at 100.
//    A silent reload is only sent to players within the server's
//    silent_reload_radius, which comes in its message (500 by default).
//  - knife (Weapon_Knife.Slash, .Hit, .HitWall, .Stab, all 65 dB with no
//    stack): the server's cut, 1500. Left and right click use the same
//    level, so the same distance.
//  - gunshots: CS_update_weapon keeps a shot at 5% volume or more however
//    far away, and every gun's shot starts a "...Distant" version for far
//    players, so a shot is heard all over the map. Except: USP-S and M4A1-S
//    with the silencer on (Weapon_USP.SilencedShot, Weapon_M4A1.Silenced)
//    have no far version and fade out completely at 1500, and the MP5-SD
//    (Weapon_MP5.Single) at 1000. Those two numbers are scaled by
//    weapon_sound_falloff_multiplier, a server setting that is 1.0.
enum NoiseKind
{
    kNoiseStep,
    kNoiseJump,
    kNoiseLand,
    kNoiseShot,
    kNoiseKnife,
    kNoiseReload,
    kNoiseKinds
};
const char *const kNoiseNames[kNoiseKinds] = { "running step", "jump", "landing", "gunshot", "knife", "reload" };
constexpr int kNoiseWholeMap = -1;
constexpr float kNoiseStepRadius = 1100.0f;     // CS_update_footsteps
constexpr float kNoiseJumpRadius = 600.0f;      // Default.WalkJump: input_max 600
constexpr float kNoiseLandRadius = 1000.0f;     // Land_*: CS_update_physics, input_max 1000
constexpr float kNoiseFoleyRadius = 1100.0f;    // CS_update_foley
constexpr float kNoiseWeaponMoveRadius = 100.0f; // Weapon.WeaponMove1-3: input_max 100
constexpr float kNoiseSilencedRadius = 1500.0f; // USP-S / M4A1-S silencer on
constexpr float kNoiseMp5Radius = 1000.0f;      // MP5-SD
constexpr float kNoiseKnifeRadius = 1500.0f;    // 65 dB, the server's cut

std::atomic<unsigned> s_noiseCount[kNoiseKinds];
std::atomic<int> s_noiseRadius[kNoiseKinds];
std::atomic<unsigned> s_noiseTotal{ 0 };
unsigned s_noisePublished = 0;
void *s_noiseCvars;     // VEngineCvar007
void *s_noiseVar;       // the cs_radar_noise ConVar, once made
ULONGLONG s_noiseNextMake;
int s_noiseLogged[kNoiseKinds];
int s_noiseUnknownLogged;

// What the noise part reads off the player and their gun. Found once from
// the network tables; the gun's "reloading" flag is not networked, so its
// place comes from client.dll's prediction table (checked 17 Dec 2026:
// m_bInReload at 0x32B5 in C_BaseCombatWeapon, in the same build that has
// m_iClip1 at 0x3274 and m_flNextPrimaryAttack at 0x3248). It is only used
// when those two network values sit exactly there.
bool s_noiseFieldsTried;
uint32_t s_offActiveWeapon; // CCSPlayer::m_hActiveWeapon
uint32_t s_offInReload;     // C_BaseCombatWeapon::m_bInReload, 0 = not known
constexpr uint32_t kClientClip1 = 0x3274;
constexpr uint32_t kClientNextPrimary = 0x3248;
constexpr uint32_t kClientInReload = 0x32B5;

// The player's own reload: when it started (the gun's flag went on), and a
// reload sound that waits for the silent reload decision.
ULONGLONG s_reloadStart;
bool s_reloadWas;
struct PendingReloadRing
{
    bool waiting = false;
    ULONGLONG due = 0;
    float normal = 0.0f; // its ring if the reload turns out normal
};
PendingReloadRing s_pendingReload;

// 26 Dec 2026: the three values as one look finds them (0 = not found). The look sets nothing of ours.
struct NoiseFieldsFound
{
    uint32_t activeWeapon, clip, nextPrimary;
};

// Finds the values the noise rings need.
NoiseFieldsFound LookForNoiseFields(QuickTableLook::ReadableFn readable)
{
    NoiseFieldsFound found{};
    using AllClassesFn = const uint8_t *(__thiscall *)(void *);
    const uint8_t *clientClass = (*reinterpret_cast<AllClassesFn **>(s_baseClient))[kGetAllClassesSlot](s_baseClient);
    for (int guard = 0; clientClass && guard < 1024 && readable(clientClass, 0x14); guard++)
    {
        const char *name;
        const uint8_t *table;
        memcpy(&name, clientClass + 8, sizeof(name));
        memcpy(&table, clientClass + 0xC, sizeof(table));
        if (readable(name, 10) && !strcmp(name, "CCSPlayer"))
        {
            found.activeWeapon = FindNetworkValue(table, "m_hActiveWeapon", 0, readable);
        }
        else if (readable(name, 8) && !found.clip && (!strcmp(name, "CAK47") || !strcmp(name, "CWeaponCSBase")))
        {
            found.clip = FindNetworkValue(table, "m_iClip1", 0, readable);
            found.nextPrimary = FindNetworkValue(table, "m_flNextPrimaryAttack", 0, readable);
        }
        memcpy(&clientClass, clientClass + 0x10, sizeof(clientClass));
    }
    return found;
}

// The same, spread over several ticks.
void FindNoiseFields()
{
    if (s_noiseFieldsTried || !s_baseClient)
    {
        return;
    }
    s_noiseFieldsTried = true;
    QuickTableLook::Begin();
    NoiseFieldsFound found = LookForNoiseFields(&QuickTableLook::Check);
    if (QuickTableLook::Refused())
    {
        found = LookForNoiseFields(&Readable);
        Platform::Print("radar noise: the quick look was refused somewhere, looked again the old way\n");
    }
    s_offActiveWeapon = found.activeWeapon;
    const uint32_t clip = found.clip;
    const uint32_t nextPrimary = found.nextPrimary;
    s_offInReload = (clip == kClientClip1 && nextPrimary == kClientNextPrimary) ? kClientInReload : 0;
    Platform::Print("radar noise: fields: active weapon %x, clip %x, next attack %x -> reload flag %s\n", s_offActiveWeapon,
        clip, nextPrimary, s_offInReload ? "found" : "not found (reload rings go by the sound names alone)");
}

// The player's own living character, or null.
uint8_t *OwnLivingPlayer(int *index)
{
    const int local = LocalPlayer();
    uint8_t *player = ClientEntity(local);
    if (!player || local < 1 || local > kMaxPlayers)
    {
        return nullptr;
    }
    if (s_offLife && Readable(player + s_offLife, 1) && player[s_offLife] != 0)
    {
        return nullptr;
    }
    if (index)
    {
        *index = local;
    }
    return player;
}

int OwnWeaponIndex(const uint8_t *player)
{
    if (!player || !s_offActiveWeapon || !Readable(player + s_offActiveWeapon, 4))
    {
        return 0;
    }
    const uint32_t handle = Field<uint32_t>(player, s_offActiveWeapon);
    const int index = static_cast<int>(handle & EntEntryMask);
    return (handle != InvalidEHandleIndex && index > kMaxPlayers && index < 4096) ? index : 0;
}

// 1 = the player's own gun is reloading, 0 = it is not, -1 = cannot tell.
int OwnGunReloading(const uint8_t *player)
{
    if (!s_offInReload)
    {
        return -1;
    }
    uint8_t *weapon = ClientEntity(OwnWeaponIndex(player));
    if (!weapon || !Readable(weapon + s_offInReload, 1))
    {
        return 0;
    }
    return weapon[s_offInReload] != 0 ? 1 : 0;
}

// How far the server sends a sound of this level (CPASAttenuationFilter).
float ServerSoundCut(int level)
{
    if (level <= 0)
    {
        return 100000.0f; // no level: no distance cut
    }
    return level > 50 ? 100.0f * static_cast<float>(level - 50) : 500.0f;
}

void AddNoise(int kind, float radius, const char *entry, int level)
{
    const int value = radius < 0.0f ? kNoiseWholeMap : static_cast<int>(std::clamp(radius, 50.0f, 16000.0f));
    s_noiseRadius[kind].store(value);
    s_noiseCount[kind].fetch_add(1);
    s_noiseTotal.fetch_add(1);
    if (s_noiseLogged[kind] < 3)
    {
        s_noiseLogged[kind]++;
        if (value == kNoiseWholeMap)
        {
            Platform::Print("radar noise: %s (%s, %d dB) -> heard all over the map\n", kNoiseNames[kind], entry, level);
        }
        else
        {
            Platform::Print("radar noise: %s (%s, %d dB) -> a ring of %d units\n", kNoiseNames[kind], entry, level, value);
        }
    }
}

bool EntryIs(const char *entry, const char *name)
{
    return !_stricmp(entry, name);
}

// A gunshot's ring, or 0 for "not a gunshot".
float ShotRadius(const char *entry)
{
    if (_strnicmp(entry, "Weapon_", 7) != 0 || Contains(entry, "Distant") || Contains(entry, "PartyHorn"))
    {
        return 0.0f;
    }
    if (EntryIs(entry, "Weapon_USP.SilencedShot") || EntryIs(entry, "Weapon_M4A1.Silenced"))
    {
        return kNoiseSilencedRadius;
    }
    if (EntryIs(entry, "Weapon_MP5.Single"))
    {
        return kNoiseMp5Radius;
    }
    const char *dot = strrchr(entry, '.');
    if (dot && (!_stricmp(dot, ".Single") || !_stricmp(dot, ".SingleFocused") || !_stricmp(dot, ".SilencedSingle")))
    {
        return static_cast<float>(kNoiseWholeMap);
    }
    return 0.0f;
}

// A reload sound's ring at normal loudness.
float ReloadRadius(const char *entry, int level)
{
    const float stack = (entry && Contains(entry, "Weapon.WeaponMove")) ? kNoiseWeaponMoveRadius : kNoiseFoleyRadius;
    return (std::min)(stack, ServerSoundCut(level));
}

// Your own reload made a sound: draws the ring that shows how far others hear
// it.
void NoteOwnReloadSound(const char *entry, int level, int local)
{
    const float normal = ReloadRadius(entry, level);
    const Verdict &verdict = s_verdicts[local];
    if (verdict.active && GetTickCount64() < verdict.until)
    {
        AddNoise(kNoiseReload, verdict.radius > 0.0f ? (std::min)(verdict.radius, normal) : normal, entry, level);
        return;
    }
    // Early in a reload the server may still be waiting to see whether R is
    // held (silent_reload_hold, 0.18 s), and its answer needs a moment to get
    // here. So a sound in the first 0.35 s waits for it.
    const ULONGLONG now = GetTickCount64();
    if (s_reloadStart && now < s_reloadStart + 350)
    {
        s_pendingReload.due = s_reloadStart + 350;
        s_pendingReload.normal = s_pendingReload.waiting ? (std::max)(s_pendingReload.normal, normal) : normal;
        s_pendingReload.waiting = true;
        return;
    }
    AddNoise(kNoiseReload, normal, entry, level);
}

// What the sound hook needs about the player's own character, read once a
// frame by ClientUpdate (18 Dec 2026). The hook used to read it itself for
// every sound in the game, from every player: in a big fight that was
// hundreds of times a second for something that only changes once a frame.
// s_ownLocal is 0 while there is no living own character.
std::atomic<int> s_ownLocal{ 0 };
std::atomic<int> s_ownWeapon{ 0 };
std::atomic<int> s_ownReloading{ 0 }; // as OwnGunReloading: 1, 0 or -1

uint8_t *RefreshOwnState()
{
    if (!s_fieldsTried)
    {
        FindFields();
    }
    if (!s_noiseFieldsTried)
    {
        FindNoiseFields();
    }
    int local = 0;
    uint8_t *player = OwnLivingPlayer(&local);
    s_ownWeapon.store(player ? OwnWeaponIndex(player) : 0, std::memory_order_relaxed);
    s_ownReloading.store(player ? OwnGunReloading(player) : 0, std::memory_order_relaxed);
    s_ownLocal.store(player ? local : 0, std::memory_order_relaxed);
    return player;
}

// A sound name that could ever give a ring (18 Dec 2026). Everything else
// (bullet impacts, ricochets, shells, hits, voices, the map's own sounds) is
// let through at once, without looking anything up.
bool NoiseCandidate(const char *entry)
{
    if (!_strnicmp(entry, "weapon", 6))
    {
        return true; // shots, knife, reload parts (Weapon_...), and "weapons/" files
    }
    if (EntryIs(entry, "Default.WalkJump") || Contains(entry, ".StepLeft") || Contains(entry, ".StepRight"))
    {
        return true;
    }
    // ReloadSound's wave file form: a file under weapons/ behind the sound characters
    const char *name = entry;
    while (*name && strchr("*#@><^)}$!?~&`", *name))
    {
        name++;
    }
    return !_strnicmp(name, "weapons/", 8) || !_strnicmp(name, "weapons\\", 8);
}

// Every sound the game plays: if it is one the player's own character makes
// and enemies can hear, it gets its ring.
void NoteOwnNoise(int entity, const char *entry, const char *sample, int level)
{
    if (!entry || !*entry || !NoiseCandidate(entry))
    {
        return;
    }
    const int local = s_ownLocal.load(std::memory_order_relaxed);
    if (local < 1 || local > kMaxPlayers)
    {
        return; // no living own character this frame
    }
    // another player's sounds always carry that player's number, and never
    // give a ring: nothing to look up (most gunfire in a fight is this)
    if (entity >= 1 && entity <= kMaxPlayers && entity != local)
    {
        return;
    }
    const int weapon = s_ownWeapon.load(std::memory_order_relaxed);
    // -1 is the game's "from the local player"; a player's own gun sounds
    // come from their gun
    const bool own = entity == -1 || entity == local || (weapon && entity == weapon);

    // jumps, footsteps, landings
    if (own && EntryIs(entry, "Default.WalkJump"))
    {
        AddNoise(kNoiseJump, (std::min)(kNoiseJumpRadius, ServerSoundCut(level)), entry, level);
        return;
    }
    if (own && !Contains(entry, "SuitLand") && (Contains(entry, ".StepLeft") || Contains(entry, ".StepRight")))
    {
        if (_strnicmp(entry, "Land_", 5) == 0)
        {
            AddNoise(kNoiseLand, (std::min)(kNoiseLandRadius, ServerSoundCut(level)), entry, level);
        }
        else
        {
            // a step played by the player's own game (a ladder, say); running
            // steps never come this way (TrackOwnSteps)
            AddNoise(kNoiseStep, (std::min)(kNoiseStepRadius, ServerSoundCut(level)), entry, level);
        }
        return;
    }
    if (own)
    {
        const float shot = ShotRadius(entry);
        if (shot != 0.0f)
        {
            AddNoise(kNoiseShot, shot, entry, level);
            return;
        }
        if (!_strnicmp(entry, "Weapon_Knife.", 13) && !Contains(entry, "Deploy"))
        {
            AddNoise(kNoiseKnife, (std::min)(kNoiseKnifeRadius, ServerSoundCut(level)), entry, level);
            return;
        }
    }
    // Reload sounds come from the first-person model, which is no player's
    // number. Another player's reload sounds always carry their number.
    if (ReloadSound(entry, sample) && !Contains(entry, "LookAt") && !Contains(entry, "Inspect"))
    {
        const int reloading = s_ownReloading.load(std::memory_order_relaxed);
        if (reloading == 1 || (reloading == -1 && (own || entity <= 0 || entity > kMaxPlayers)))
        {
            NoteOwnReloadSound(entry, level, local);
            return;
        }
    }
    if (own && s_noiseUnknownLogged < 25 && level > 0)
    {
        s_noiseUnknownLogged++;
        Platform::Print("radar noise: no ring for own sound %s (entity %d, %d dB)\n", entry, entity, level);
    }
}

// Each frame: when the player's own gun starts reloading, and the reload
// sound waiting for the silent reload decision.
void TrackOwnReload()
{
    const bool reloading = s_ownLocal.load(std::memory_order_relaxed) != 0 && s_ownReloading.load(std::memory_order_relaxed) == 1;
    const ULONGLONG now = GetTickCount64();
    if (reloading && !s_reloadWas)
    {
        s_reloadStart = now;
    }
    else if (!reloading && s_reloadWas)
    {
        s_reloadStart = 0;
    }
    s_reloadWas = reloading;
    if (s_pendingReload.waiting && now >= s_pendingReload.due)
    {
        s_pendingReload.waiting = false;
        const int local = LocalPlayer();
        const bool silent = local >= 1 && local <= kMaxPlayers && s_verdicts[local].active && now < s_verdicts[local].until;
        const float radius = silent && s_verdicts[local].radius > 0.0f ? (std::min)(s_verdicts[local].radius, s_pendingReload.normal)
                                                                        : s_pendingReload.normal;
        AddNoise(kNoiseReload, radius, silent ? "first reload sound, silent" : "first reload sound", 0);
    }
}

// Running footsteps (13 Dec 2026): the game's own running steps for the local
// player are played from the server's sound messages, which do not pass
// through the sound hook above (only landings and jumps do). So a step is
// counted here from the player's own movement instead, the way the game
// decides it plays one: on the ground, not crouched, and faster than walking
// (shift is 52% of the gun's top speed; a little over that makes a sound).
// One step every 0.3 s while that lasts, the game's running step rate.
void TrackOwnSteps(uint8_t *player)
{
    static ULONGLONG s_nextStep = 0;
    if (!s_offFlags || !s_offVelocity)
    {
        return;
    }
    if (!player || !Readable(player + s_offVelocity, 12) || !Readable(player + s_offFlags, 4))
    {
        return;
    }
    int flags;
    float velocity[3];
    memcpy(&flags, player + s_offFlags, sizeof(flags));
    memcpy(velocity, player + s_offVelocity, sizeof(velocity));
    float maxspeed = 0.0f;
    if (s_offMaxspeed && Readable(player + s_offMaxspeed, 4))
    {
        memcpy(&maxspeed, player + s_offMaxspeed, sizeof(maxspeed));
    }
    if (!(maxspeed > 50.0f && maxspeed < 1000.0f))
    {
        maxspeed = 250.0f;
    }
    const float speed = std::sqrt(velocity[0] * velocity[0] + velocity[1] * velocity[1]);
    const bool onGround = (flags & 1) != 0;
    const bool ducked = (flags & 2) != 0;
    const ULONGLONG now = GetTickCount64();
    if (!onGround || ducked || !(speed > maxspeed * 0.52f + 5.0f))
    {
        s_nextStep = 0; // the first step comes as soon as the player is fast again
        return;
    }
    if (s_nextStep && now < s_nextStep)
    {
        return;
    }
    s_nextStep = now + 300;
    AddNoise(kNoiseStep, kNoiseStepRadius, "running", 75);
}

// On the game's main thread (SilentReload::ClientUpdate): puts the latest
// noise of each kind into cs_radar_noise for the HUD script.
void PublishNoise()
{
    // The cvar is made before the first noise, so that noise is not lost
    // while the cvar is being made.
    if (!s_engineClient)
    {
        return;
    }
    if (!s_noiseCvars)
    {
        HMODULE vstdlib = GetModuleHandleA("vstdlib.dll");
        using CreateInterfaceFn = void *(__cdecl *)(const char *, int *);
        auto factory = vstdlib ? reinterpret_cast<CreateInterfaceFn>(reinterpret_cast<void *>(GetProcAddress(vstdlib, "CreateInterface")))
                               : nullptr;
        s_noiseCvars = factory ? factory("VEngineCvar007", nullptr) : nullptr;
        if (!s_noiseCvars)
        {
            return;
        }
    }
    if (!s_noiseVar)
    {
        using FindVarFn = void *(__thiscall *)(void *, const char *);
        void *var = (*reinterpret_cast<FindVarFn **>(s_noiseCvars))[16](s_noiseCvars, "cs_radar_noise");
        if (!var || !Readable(var, 0x40))
        {
            // made once with setinfo (IVEngineClient::ExecuteClientCmd, slot 108), at most every 5 s
            const ULONGLONG now = GetTickCount64();
            if (now >= s_noiseNextMake)
            {
                s_noiseNextMake = now + 5000;
                using CmdFn = void(__thiscall *)(void *, const char *);
                (*reinterpret_cast<CmdFn **>(s_engineClient))[108](s_engineClient, "setinfo cs_radar_noise \"0 0\"");
            }
            return;
        }
        // setinfo makes it a userinfo cvar, which would be sent to the server
        // every time it changes: take that off, the ring is nobody else's business
        int &flags = *reinterpret_cast<int *>(static_cast<uint8_t *>(var) + 20);
        flags &= ~(1 << 9);
        s_noiseVar = var;
        Platform::Print("radar noise: cs_radar_noise is ready\n");
    }
    const unsigned total = s_noiseTotal.load();
    if (total == s_noisePublished)
    {
        return;
    }
    char text[160];
    int used = snprintf(text, sizeof(text), "2");
    for (int kind = 0; kind < kNoiseKinds && used > 0 && used < static_cast<int>(sizeof(text)); kind++)
    {
        used += snprintf(text + used, sizeof(text) - used, " %u %d", s_noiseCount[kind].load(), s_noiseRadius[kind].load());
    }
    using SetValueFn = void(__thiscall *)(void *, const char *);
    (*reinterpret_cast<SetValueFn **>(s_noiseVar))[14](s_noiseVar, text);
    s_noisePublished = total;
}
