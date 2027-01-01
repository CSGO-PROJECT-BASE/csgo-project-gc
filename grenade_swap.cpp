#include "stdafx.h"
#include "grenade_swap.h"
#include "config.h"
#include "platform.h"
#include <cstring>

// See grenade_swap.h for what this does and docs/GRENADE_SWAP.md for how the
// numbers below were found.

#if defined(_WIN32) || defined(__linux__)

#include "refund.h"
#include "refund_sdk.h"

#if defined(_WIN32)
#include <windows.h>
#else
#include <dlfcn.h>
#endif

using namespace RefundSdk;

namespace
{

constexpr int kMaxPlayers = 64;

// The game's server library (the CS:GO Project build: server.dll
// 12,156,264 bytes, image base 0x10000000; the servers' server.so 24,338,666
// bytes), read 13 Dec 2026 from the RTTI and the vtables:
//   - The eight grenade classes' vtables (".?AV<name>@@" on Windows,
//     "<len><name>" typeinfo on Linux), in the order of kClassNames.
//   - Holster: slot 294 on Windows, 300 on Linux. CBaseCSGrenade::Holster
//     (server.dll 0x1058EC20, server.so 0xD329F0) clears m_bRedraw,
//     m_bPinPulled and m_fThrowTime, resets m_flThrowStrength to 1, removes
//     the weapon if the owner has no grenades of that type left, then calls
//     CWeaponCSBase::Holster. No grenade class overrides it.
//   - ThrowGrenade: slot 460 on Windows, 466 on Linux (0x1058FE20 /
//     0xD31500), the slot after StartGrenadeThrow. No grenade class overrides
//     it either.
//   - CBaseCSGrenade::ItemPostFrame (slot 302 / 308) throws once
//     0 < m_fThrowTime < curtime with:
//         owner->RemoveAmmo(1, m_iPrimaryAmmoType, false);   // E8 at the site below
//         this->ThrowGrenade();                              // the slot above
//     RemoveAmmo is server.dll 0x101E1C70 (thiscall, ret 0xC) and server.so
//     0x5CFC80 (cdecl). Before the hook goes in, the call at that site is
//     read and must still point there.
//   - StartGrenadeThrow (0x1058FCC0) sets m_fThrowTime = curtime + 0.1
//     (the float at 0x109898B0).
// Field offsets come from the send tables and must match these, or the hook
// stays out: m_fThrowTime 0xAF4 / 0xB04, m_bPinPulled 0xAF2 / 0xB02,
// m_iPrimaryAmmoType 0x95C / 0x96C, m_hOwner 0x930 / 0x940.
const char *const kClassNames[] = { "CFlashbang", "CHEGrenade", "CSmokeGrenade", "CMolotovGrenade",
    "CIncendiaryGrenade", "CDecoyGrenade", "CSensorGrenade", "CSnowball" };
constexpr int kClassCount = sizeof(kClassNames) / sizeof(kClassNames[0]);

#if defined(_WIN32)
const uintptr_t kVTableRva[kClassCount] = { 0x0094D204, 0x0094D9AC, 0x009539F4, 0x009501C0, 0x00950938, 0x0094B924,
    0x00951F98, 0x0095417C };
constexpr int kHolsterSlot = 294;
constexpr int kThrowSlot = 460;
constexpr uintptr_t kHolsterRva = 0x0058EC20;
constexpr uintptr_t kThrowRva = 0x0058FE20;
constexpr uintptr_t kRemoveAmmoRva = 0x001E1C70;
constexpr uintptr_t kRemoveAmmoCallSiteRva = 0x0058F793; // inside ItemPostFrame
constexpr int kExpectThrowTime = 0xAF4;
constexpr int kExpectPinPulled = 0xAF2;
constexpr int kExpectAmmoType = 0x95C;
constexpr int kExpectOwner = 0x930;
#else
const uintptr_t kVTableRva[kClassCount] = { 0x012F8910, 0x012F9AB0, 0x013010B4, 0x01304C18, 0x013053C8, 0x01305BF8,
    0x013064B8, 0x012F9100 };
constexpr int kHolsterSlot = 300;
constexpr int kThrowSlot = 466;
constexpr uintptr_t kHolsterRva = 0x00D329F0;
constexpr uintptr_t kThrowRva = 0x00D31500;
constexpr uintptr_t kRemoveAmmoRva = 0x005CFC80;
constexpr uintptr_t kRemoveAmmoCallSiteRva = 0x00D33A8B;
constexpr int kExpectThrowTime = 0xB04;
constexpr int kExpectPinPulled = 0xB02;
constexpr int kExpectAmmoType = 0x96C;
constexpr int kExpectOwner = 0x940;
#endif

using HolsterFn = bool(REFUND_CALL *)(REFUND_THIS, void *switchingTo);
using ThrowFn = void(REFUND_CALL *)(REFUND_THIS);
#if defined(_WIN32)
using RemoveAmmoFn = void(REFUND_CALL *)(REFUND_THIS, int count, int ammoIndex, bool always);
#else
using RemoveAmmoFn = void (*)(void *self, int count, int ammoIndex, bool always);
#endif

struct Offsets
{
    int throwTime = -1; // CBaseCSGrenade::m_fThrowTime
    int pinPulled = -1; // CBaseCSGrenade::m_bPinPulled
    int ammoType = -1;  // CBaseCombatWeapon::m_iPrimaryAmmoType
    int owner = -1;     // CBaseCombatWeapon::m_hOwner
    int lifeState = -1; // CBasePlayer::m_lifeState
    int health = -1;    // CBasePlayer::m_iHealth
};

Refund::ServerHost s_serverHost;
Offsets s_off;
int s_state; // 0 not yet, 1 in, -1 given up
int s_tries;
uintptr_t s_serverBase;
HolsterFn s_ogHolster;
RemoveAmmoFn s_removeAmmo;
unsigned s_saved; // throws that would have been lost

template<typename T>
T Field(const void *base, int offset)
{
    T value;
    memcpy(&value, static_cast<const uint8_t *>(base) + offset, sizeof(T));
    return value;
}

int MaxClients()
{
    auto *globals = static_cast<CGlobalVars *>(s_serverHost.globals);
    if (!globals)
    {
        return 0;
    }
    return globals->maxClients < kMaxPlayers ? globals->maxClients : kMaxPlayers;
}

void *EntityAt(int index)
{
    if (!s_serverHost.edictList || index <= 0 || index >= MaxEdicts)
    {
        return nullptr;
    }
    edict_t *edict = static_cast<edict_t *>(s_serverHost.edictList) + index;
    return edict->IsFree() ? nullptr : Refund::ServerEdictToEntity(edict);
}

void *EntityFromHandle(uint32_t handle)
{
    const int index = handle != InvalidEHandleIndex ? static_cast<int>(handle & EntEntryMask) : 0;
    return index > 0 && index <= kMaxPlayers ? Refund::ServerEntityByHandle(handle) : nullptr;
}

bool ResolveOffsets()
{
    Refund::FindServerNetvar("CHEGrenade", "m_fThrowTime", s_off.throwTime);
    Refund::FindServerNetvar("CHEGrenade", "m_bPinPulled", s_off.pinPulled);
    Refund::FindServerNetvar("CHEGrenade", "m_iPrimaryAmmoType", s_off.ammoType);
    Refund::FindServerNetvar("CHEGrenade", "m_hOwner", s_off.owner);
    Refund::FindServerNetvar("CCSPlayer", "m_lifeState", s_off.lifeState);
    Refund::FindServerNetvar("CCSPlayer", "m_iHealth", s_off.health);

    const bool ok = s_off.throwTime == kExpectThrowTime && s_off.pinPulled == kExpectPinPulled
        && s_off.ammoType == kExpectAmmoType && s_off.owner == kExpectOwner && s_off.lifeState > 0 && s_off.health > 0;
    if (!ok)
    {
        Platform::Print("grenadeswap: off, the grenade fields are not where this build expects (throw %d, pin %d, "
                        "ammo %d, owner %d, life %d, health %d)\n",
            s_off.throwTime, s_off.pinPulled, s_off.ammoType, s_off.owner, s_off.lifeState, s_off.health);
    }
    return ok;
}

bool OwnerAlive(void *owner)
{
    return Field<uint8_t>(owner, s_off.lifeState) == 0 && Field<int>(owner, s_off.health) > 0;
}

bool REFUND_CALL Hk_Holster(REFUND_THIS, void *switchingTo)
{
    void *grenade = self;
    // Only a real switch to another weapon (dropping passes no weapon), only
    // once the throw has started and the pin is no longer held.
    if (grenade && switchingTo && Field<float>(grenade, s_off.throwTime) > 0.0f
        && Field<uint8_t>(grenade, s_off.pinPulled) == 0)
    {
        void *owner = EntityFromHandle(Field<uint32_t>(grenade, s_off.owner));
        if (owner && OwnerAlive(owner))
        {
            const int ammoType = Field<int>(grenade, s_off.ammoType);
#if defined(_WIN32)
            s_removeAmmo(REFUND_THISCALL(owner), 1, ammoType, false);
#else
            s_removeAmmo(owner, 1, ammoType, false);
#endif
            void **vtable = *static_cast<void ***>(grenade);
            reinterpret_cast<ThrowFn>(vtable[kThrowSlot])(REFUND_THISCALL(grenade));
            s_saved++;
            if (GetConfig().GrenadeSwapLog())
            {
                Platform::Print("grenadeswap: thrown on the swap (%u so far)\n", s_saved);
            }
        }
    }
    return s_ogHolster(REFUND_THIS_FWD, switchingTo);
}

// Finds where the server's DLL starts in memory, from one of its functions.
bool ServerBaseFrom(void *function)
{
#if defined(_WIN32)
    (void)function;
    HMODULE server = GetModuleHandleA("server.dll");
    s_serverBase = reinterpret_cast<uintptr_t>(server);
    return server != nullptr;
#else
    Dl_info where = {};
    if (!function || !dladdr(function, &where) || !where.dli_fbase || !where.dli_fname)
    {
        return false;
    }
    const char *file = strrchr(where.dli_fname, '/');
    file = file ? file + 1 : where.dli_fname;
    if (strcmp(file, "server.so") != 0)
    {
        return false;
    }
    s_serverBase = reinterpret_cast<uintptr_t>(where.dli_fbase);
    return true;
#endif
}

// The server library's base, through the first real player's vtable.
bool FindServerBase()
{
    const int maxClients = MaxClients();
    for (int i = 1; i <= maxClients; i++)
    {
        void *entity = EntityAt(i);
        if (!entity || !Refund::ServerMemoryReadable(entity, sizeof(void *)))
        {
            continue;
        }
        void **vtable = *reinterpret_cast<void ***>(entity);
        if (Refund::ServerMemoryReadable(vtable, sizeof(void *)) && ServerBaseFrom(vtable[0]))
        {
            return true;
        }
    }
    return false;
}

// Every number checked against the loaded library before anything is touched.
bool CheckLibrary()
{
    const uint8_t *site = reinterpret_cast<const uint8_t *>(s_serverBase + kRemoveAmmoCallSiteRva);
    if (!Refund::ServerMemoryReadable(site, 5) || site[0] != 0xE8)
    {
        return false;
    }
    int32_t rel = 0;
    memcpy(&rel, site + 1, sizeof(rel));
    if (reinterpret_cast<uintptr_t>(site) + 5 + static_cast<uintptr_t>(rel) != s_serverBase + kRemoveAmmoRva)
    {
        return false;
    }
    for (int c = 0; c < kClassCount; c++)
    {
        void **vtable = reinterpret_cast<void **>(s_serverBase + kVTableRva[c]);
        if (!Refund::ServerMemoryReadable(vtable + kThrowSlot, sizeof(void *))
            || reinterpret_cast<uintptr_t>(vtable[kHolsterSlot]) != s_serverBase + kHolsterRva
            || reinterpret_cast<uintptr_t>(vtable[kThrowSlot]) != s_serverBase + kThrowRva)
        {
            return false;
        }
    }
    return true;
}

void TryInstall()
{
    if (!FindServerBase())
    {
        // nobody on the server yet; give up only after a long while
        if (++s_tries > 200000)
        {
            s_state = -1;
        }
        return;
    }
    if (!CheckLibrary())
    {
        s_state = -1;
        Platform::Print("grenadeswap: off, this server library is not the one the numbers are for (base %08x)\n",
            static_cast<unsigned>(s_serverBase));
        return;
    }
    if (!ResolveOffsets())
    {
        s_state = -1;
        return;
    }

    s_removeAmmo = reinterpret_cast<RemoveAmmoFn>(s_serverBase + kRemoveAmmoRva);
    int patched = 0;
    for (int c = 0; c < kClassCount; c++)
    {
        // PatchServerVTable reads the vtable from an object's first word
        void *table = reinterpret_cast<void *>(s_serverBase + kVTableRva[c]);
        void *fakeObject = table;
        void *original = nullptr;
        if (!Refund::PatchServerVTable(&fakeObject, kHolsterSlot, reinterpret_cast<void *>(&Hk_Holster), &original))
        {
            Platform::Print("grenadeswap: could not hook %s\n", kClassNames[c]);
            continue;
        }
        if (!s_ogHolster)
        {
            s_ogHolster = reinterpret_cast<HolsterFn>(original);
        }
        patched++;
    }
    s_state = patched ? 1 : -1;
    Platform::Print(patched ? "grenadeswap: on, a grenade let go is thrown even if you swap straight away (%d types)\n"
                            : "grenadeswap: off, no grenade type could be hooked (%d)\n",
        patched);
}

} // namespace

namespace GrenadeSwap
{
void ServerUpdate()
{
    if (s_state != 0 || !GetConfig().GrenadeSwapThrow())
    {
        return;
    }
    if (!Refund::GetServerHost(s_serverHost) || !s_serverHost.enabled || !s_serverHost.edictList
        || !s_serverHost.globals)
    {
        return;
    }
    TryInstall();
}
} // namespace GrenadeSwap

#else

namespace GrenadeSwap
{
void ServerUpdate() {}
} // namespace GrenadeSwap

#endif
