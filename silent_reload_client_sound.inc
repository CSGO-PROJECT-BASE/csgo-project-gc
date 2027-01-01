// Part of silent_reload.cpp: pulled into that file by #include, in the order written there.
// Not built on its own and not in CMakeLists.txt.
//
// SILENT RELOAD: THE PLAYER'S GAME, WHOSE SOUNDS TO QUIETEN.
// Windows game only. What the server said about each player's reload (Verdict,
// ApplyVerdict), the cheap memory check the sound hook uses, finding the game's own fields,
// who a sound belongs to, where the listener is, and which sounds count as reload sounds.

//-----------------------------------------------------------------------------
// client half (the players' game)
//-----------------------------------------------------------------------------

// engine.dll's IEngineSoundClient003, slot 5: the EmitSound that takes a
// sound level. Checked 11 Dec 2026 at a call site in client.dll
// (0x10363649, CSoundEmitterSystem playing a sound script entry): the
// arguments after the filter are the entity, the channel, the script entry,
// its hash, the wave file, the volume (float), the sound level (from
// CSoundParameters +0x14), the seed, the flags, the pitch, the origin, the
// direction, the origin list, "update positions", the sound time, the
// speaker entity and a parameter block.
constexpr int kEmitSoundSlot = 5;
constexpr int kGetLocalPlayerSlot = 12; // IVEngineClient014
constexpr int kGetClientEntitySlot = 3; // IClientEntityList
constexpr int kGetAllClassesSlot = 8;   // IBaseClientDLL

using EmitSoundFn = int(__thiscall *)(void *, void *, int, int, const char *, unsigned, const char *, float, int, int,
    int, int, const float *, const float *, void *, int, float, int, void *);

struct Verdict
{
    bool active = false;
    ULONGLONG until = 0;
    float volume = 1.0f;
    int level = 150;
    float radius = 0.0f;
    float animRate = 0.0f; // the player's own first-person animation speed, 0 = leave it
};

Verdict s_verdicts[kMaxPlayers + 1];
bool s_anyVerdict;
bool s_clientTried;
EmitSoundFn s_ogEmitSound;
void *s_engineClient; // VEngineClient014
void *s_entityList;   // VClientEntityList003
void *s_baseClient;   // VClient018
bool s_fieldsTried;
uint32_t s_offOrigin;   // m_vecOrigin
uint32_t s_offOwner;    // m_hOwnerEntity
uint32_t s_offLife;     // m_lifeState
uint32_t s_offObsMode;  // m_iObserverMode
uint32_t s_offObsTarget; // m_hObserverTarget
uint32_t s_offViewModel; // CCSPlayer::m_hViewModel[0]
uint32_t s_offVmRate;    // CBaseViewModel::m_flPlaybackRate
uint32_t s_offVmSeq;     // CBaseViewModel::m_nSequence
uint32_t s_offFlags;     // CBasePlayer::m_fFlags (radar noise ring)
uint32_t s_offVelocity;  // CBasePlayer::m_vecVelocity[0]
uint32_t s_offMaxspeed;  // CBasePlayer::m_flMaxspeed

// The player's own first-person animation while their reload is silent
// (UpdateOwnAnimation).
bool s_ownSlowed;
int s_ownViewModel;
int s_ownSequence;
float s_ownRate;

// 18 Dec 2026 (FPS drops in heavy gunfire): each check used to ask Windows
// (VirtualQuery), and the sound hook below runs for every sound in the game,
// several checks each. On some PCs each of those calls is slow (the same
// thing behind the 13 Dec stutter, client_progress.cpp), so hundreds of
// gunshot, impact and shell sounds a second cost real frame time. A region
// Windows has said is readable is now remembered for half a second, per
// thread, so the same memory (the player, their gun, the sound names) is
// only asked about about twice a second.
constexpr ULONGLONG kKnownRegionMs = 500;
constexpr int kKnownRegions = 8;
struct KnownRegion
{
    uintptr_t base;
    uintptr_t end;
    ULONGLONG until;
};

// True when that piece of memory can be read without crashing.
bool Readable(const void *address, size_t size)
{
    if (!address)
    {
        return false;
    }
    const uintptr_t from = reinterpret_cast<uintptr_t>(address);
    const uintptr_t to = from + size;
    if (to < from)
    {
        return false;
    }
    thread_local KnownRegion known[kKnownRegions] = {};
    thread_local unsigned nextKnown = 0;
    const ULONGLONG now = GetTickCount64();
    for (const KnownRegion &region : known)
    {
        if (from >= region.base && to <= region.end && now < region.until)
        {
            return true;
        }
    }
    MEMORY_BASIC_INFORMATION info;
    if (!VirtualQuery(address, &info, sizeof(info)))
    {
        return false;
    }
    if (info.State != MEM_COMMIT || !info.Protect || (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
    {
        return false;
    }
    const uintptr_t end = reinterpret_cast<uintptr_t>(info.BaseAddress) + info.RegionSize;
    if (to > end)
    {
        return false;
    }
    known[nextKnown++ % kKnownRegions] = KnownRegion{ reinterpret_cast<uintptr_t>(info.BaseAddress), end, now + kKnownRegionMs };
    return true;
}

// Turns a reload sound down, or lets it play, from what the server decided.
void ApplyVerdict(int index, float remaining, float volume, int level, float radius, float animRate)
{
    if (index < 1 || index > kMaxPlayers)
    {
        return;
    }
    Verdict &verdict = s_verdicts[index];
    if (!(remaining > 0.0f))
    {
        verdict.active = false;
        return;
    }
    // a little longer than the reload, for the last sound and the network
    verdict.active = true;
    verdict.until = GetTickCount64() + static_cast<ULONGLONG>(((std::min)(remaining, 15.0f) + 0.4f) * 1000.0f);
    verdict.volume = std::clamp(volume, 0.0f, 1.0f);
    verdict.level = std::clamp(level, 20, 150);
    verdict.radius = (std::max)(radius, 0.0f);
    verdict.animRate = (animRate > 0.05f && animRate < 0.999f) ? animRate : 0.0f;
    s_anyVerdict = true;
}

// A network table's named value: how far into the object it sits, or 0.
// The same walk as client_progress.cpp (RecvTable props +0, count +4;
// RecvProp 0x3C bytes: name +0, inner table +0x28, offset +0x2C).
// 26 Dec 2026: the check to use is handed in (quick_table_look.h): first the one that asks Windows nothing,
// and Readable, as before, only if that one refused anything.
uint32_t FindNetworkValue(const uint8_t *table, const char *name, int depth, QuickTableLook::ReadableFn readable)
{
    if (depth > 4 || !readable(table, 0x10))
    {
        return 0;
    }
    const uint8_t *props;
    int count;
    memcpy(&props, table, sizeof(props));
    memcpy(&count, table + 4, sizeof(count));
    if (count <= 0 || count > 4096 || !readable(props, static_cast<size_t>(count) * 0x3C))
    {
        return 0;
    }
    for (int i = 0; i < count; i++)
    {
        const uint8_t *prop = props + i * 0x3C;
        const char *propName;
        const uint8_t *inner;
        uint32_t offset;
        memcpy(&propName, prop, sizeof(propName));
        memcpy(&inner, prop + 0x28, sizeof(inner));
        memcpy(&offset, prop + 0x2C, sizeof(offset));
        if (readable(propName, 2) && !strncmp(propName, name, 64))
        {
            return offset;
        }
        if (inner)
        {
            if (const uint32_t found = FindNetworkValue(inner, name, depth + 1, readable))
            {
                return offset + found;
            }
        }
    }
    return 0;
}

// 26 Dec 2026: the eleven values as one look finds them (0 = not found). The look sets nothing of ours.
struct FieldsFound
{
    uint32_t origin, owner, life, obsMode, obsTarget, viewModel, flags, velocity, maxspeed, vmRate, vmSeq;
};

// Goes through the game's tables to find the values the radar rings need.
FieldsFound LookForFields(QuickTableLook::ReadableFn readable)
{
    FieldsFound found{};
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
            found.origin = FindNetworkValue(table, "m_vecOrigin", 0, readable);
            found.owner = FindNetworkValue(table, "m_hOwnerEntity", 0, readable);
            found.life = FindNetworkValue(table, "m_lifeState", 0, readable);
            found.obsMode = FindNetworkValue(table, "m_iObserverMode", 0, readable);
            found.obsTarget = FindNetworkValue(table, "m_hObserverTarget", 0, readable);
            found.viewModel = FindNetworkValue(table, "m_hViewModel", 0, readable);
            found.flags = FindNetworkValue(table, "m_fFlags", 0, readable);
            found.velocity = FindNetworkValue(table, "m_vecVelocity[0]", 0, readable);
            found.maxspeed = FindNetworkValue(table, "m_flMaxspeed", 0, readable);
        }
        else if (readable(name, 20) && (!strcmp(name, "CPredictedViewModel") || (!found.vmRate && !strcmp(name, "CBaseViewModel"))))
        {
            found.vmRate = FindNetworkValue(table, "m_flPlaybackRate", 0, readable);
            found.vmSeq = FindNetworkValue(table, "m_nSequence", 0, readable);
        }
        memcpy(&clientClass, clientClass + 0x10, sizeof(clientClass));
    }
    return found;
}

// The same, spread over several ticks so the game does not stutter.
void FindFields()
{
    if (s_fieldsTried || !s_baseClient)
    {
        return;
    }
    s_fieldsTried = true;
    QuickTableLook::Begin();
    FieldsFound found = LookForFields(&QuickTableLook::Check);
    if (QuickTableLook::Refused())
    {
        found = LookForFields(&Readable);
        Platform::Print("silentreload: the quick look was refused somewhere, looked again the old way\n");
    }
    s_offOrigin = found.origin;
    s_offOwner = found.owner;
    s_offLife = found.life;
    s_offObsMode = found.obsMode;
    s_offObsTarget = found.obsTarget;
    s_offViewModel = found.viewModel;
    s_offFlags = found.flags;
    s_offVelocity = found.velocity;
    s_offMaxspeed = found.maxspeed;
    s_offVmRate = found.vmRate;
    s_offVmSeq = found.vmSeq;
    Platform::Print("radar noise: fields: flags %x, velocity %x, max speed %x\n", s_offFlags, s_offVelocity, s_offMaxspeed);
    Platform::Print("silentreload: sound fields: origin %x, owner %x, life %x, observer %x/%x, view model %x "
                    "(speed %x, sequence %x)\n",
        s_offOrigin, s_offOwner, s_offLife, s_offObsMode, s_offObsTarget, s_offViewModel, s_offVmRate, s_offVmSeq);
}

uint8_t *ClientEntity(int index)
{
    if (!s_entityList || index <= 0 || index >= 4096)
    {
        return nullptr;
    }
    using EntityFn = uint8_t *(__thiscall *)(void *, int);
    uint8_t *entity = (*reinterpret_cast<EntityFn **>(s_entityList))[kGetClientEntitySlot](s_entityList, index);
    return Readable(entity, 0x40) ? entity : nullptr;
}

int LocalPlayer()
{
    if (!s_engineClient)
    {
        return 0;
    }
    using LocalFn = int(__thiscall *)(void *);
    return (*reinterpret_cast<LocalFn **>(s_engineClient))[kGetLocalPlayerSlot](s_engineClient);
}

int HandleToPlayer(uint32_t handle)
{
    const int index = static_cast<int>(handle & EntEntryMask);
    return (handle != InvalidEHandleIndex && index >= 1 && index <= kMaxPlayers) ? index : 0;
}

// The player a sound belongs to: the player entity itself, or the owner of
// the weapon (or other entity) it is played from.
int OwnerPlayer(int entity)
{
    if (entity >= 1 && entity <= kMaxPlayers)
    {
        return entity;
    }
    if (!s_offOwner)
    {
        return 0;
    }
    uint8_t *object = ClientEntity(entity);
    if (!object || !Readable(object + s_offOwner, 4))
    {
        return 0;
    }
    return HandleToPlayer(Field<uint32_t>(object, s_offOwner));
}

bool EntityOrigin(int index, float out[3])
{
    uint8_t *entity = ClientEntity(index);
    if (!entity || !s_offOrigin || !Readable(entity + s_offOrigin, 12))
    {
        return false;
    }
    memcpy(out, entity + s_offOrigin, 12);
    return std::isfinite(out[0]) && std::isfinite(out[1]) && std::isfinite(out[2]);
}

// Where this player hears from: themselves, or the player they are watching
// once they are dead.
bool ListenerOrigin(float out[3])
{
    const int local = LocalPlayer();
    uint8_t *entity = ClientEntity(local);
    if (!entity)
    {
        return false;
    }
    if (s_offLife && s_offObsMode && s_offObsTarget && Readable(entity + s_offLife, 1)
        && Field<uint8_t>(entity, s_offLife) != 0 && Readable(entity + s_offObsMode, 4)
        && Readable(entity + s_offObsTarget, 4))
    {
        const int mode = Field<int>(entity, s_offObsMode);
        const int target = HandleToPlayer(Field<uint32_t>(entity, s_offObsTarget));
        if ((mode == 4 || mode == 5) && target && EntityOrigin(target, out)) // in eye, chase
        {
            return true;
        }
    }
    return EntityOrigin(local, out);
}

bool Contains(const char *text, const char *word)
{
    const size_t length = strlen(word);
    for (const char *at = text; *at; at++)
    {
        if (!_strnicmp(at, word, length))
        {
            return true;
        }
    }
    return false;
}

// Weapon handling sounds (magazine out and in, bolt, slide, cover, box):
// a weapon's script entry, or a file under weapons/. Not shots, and not
// taking a weapon out.
bool ReloadSound(const char *entry, const char *sample)
{
    const char *name = entry && Readable(entry, 1) && *entry ? entry : sample;
    if (!name || !Readable(name, 1))
    {
        return false;
    }
    if (_strnicmp(name, "weapon_", 7) != 0)
    {
        // a wave file: skip the sound characters in front (~, ), ^ ...)
        while (*name && strchr("*#@><^)}$!?~&`", *name))
        {
            name++;
        }
        if (_strnicmp(name, "weapons/", 8) != 0 && _strnicmp(name, "weapons\\", 8) != 0)
        {
            return false;
        }
    }
    static const char *const kNot[] = { "single", "double", "burst", "draw", "deploy", "zoom", "distant", "silencer_" };
    for (const char *word : kNot)
    {
        if (Contains(name, word))
        {
            return false;
        }
    }
    return true;
}
