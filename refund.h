#pragma once

// CS2-style weapon refund, implemented in-process next to the GC so it works
// on listen servers and offline play without a server plugin.
namespace Refund
{
// Called every frame from the steam callback hooks. Performs a one-time lazy
// install once server.dll is loaded, then does nothing until the level changes.
void Update();
} // namespace Refund

// What the server-side modules that ride on the refund's install need from
// it. Pointers are the raw interface objects; nothing here
// names a type from refund_sdk.h so this header stays usable everywhere.
namespace Refund
{
struct ServerHost
{
    bool enabled = false;               // the refund's hooks are installed
    void *engine = nullptr;             // IVEngineServer
    void *serverTools = nullptr;        // IServerTools
    void *serverGameEnts = nullptr;     // IServerGameEnts
    void *cvar = nullptr;               // ICvar
    void *globals = nullptr;            // CGlobalVars
    void *edictList = nullptr;          // edict_t[], null between levels
    int edictCount = 0;
};

// Fills `out`; false until the refund has resolved the server interfaces.
bool GetServerHost(ServerHost &out);

// "CBaseCSGrenadeProjectile", "m_flSpawnTime" -> offset into the entity,
// from the send tables the refund walked at install.
bool FindServerNetvar(const char *className, const char *propName, int &offset);

// The refund's vtable slot swap (page protection handled on both platforms).
bool PatchServerVTable(void *instance, int index, void *replacement, void **original);

// The refund's readability probe (VirtualQuery / process_vm_readv).
bool ServerMemoryReadable(const void *address, size_t size);

// IServerGameEnts::EdictToBaseEntity; null for a free or empty edict.
void *ServerEdictToEntity(void *edict);

// IServerTools::GetKeyValue( entity, "classname" ).
bool ServerEntityClassname(void *entity, char *out, int size);

// A cvar's value, read through the refund's calibrated ConVar layout. False
// until the refund has calibrated it, or when there is no such cvar.
bool ServerConVarFloat(const char *name, float &out);

// Clears a cvar's notify flag (no "Server cvar changed" line in chat).
bool ServerConVarQuiet(const char *name);

// IVEngineServer::ServerCommand. The text must end with a newline.
bool ServerRunCommand(const char *command);

// 11 Dec 2026, for the silent reload (silent_reload.cpp): a say over every
// user message the server sends, through the refund's SendUserMessage hook.
// The function returns 0 to send it as the game asked, 1 not to send it, or
// 2 to send it to the recipient filter it puts in *replacement instead (an
// IRecipientFilter-shaped object that must live until the call returns).
using UserMessageFilterFn = int (*)(void *filter, int message, const void *msg, void **replacement);
void SetUserMessageFilter(UserMessageFilterFn filter);

// Puts the refund's SendUserMessage hook in now rather than at the first
// refund (it is only ever put in once). `playerIndex` must be a real
// player's: the engine interface is checked against them first.
bool InstallUserMessageHook(int playerIndex);

void *ServerEntityByHandle(uint32_t handle); // null when the one it named is gone, whatever has its place now

// A player's Steam account id from the engine's network id ("STEAM_1:y:z"),
// 0 for bots and empty slots.
uint32_t ServerPlayerAccountId(int playerIndex);
} // namespace Refund

// Kicks a player off the server by steam id, with `reason` shown to them,
// through the engine interfaces refund.cpp already holds (IVEngineServer's
// ServerCommand, "kickid"). Safe to call from any thread: the request is
// queued and carried out on the game thread in Refund::Update. Returns false
// when the server interfaces are not available (refund_enabled 0, or the
// server library never resolved) -- the caller should say so, since the
// player then stays. Used by the inventory voucher check (voucher_mode 3).
bool Refund_KickPlayer(uint64_t steamId, const char *reason);
