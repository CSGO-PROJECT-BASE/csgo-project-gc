#pragma once

// Minimal, layout-exact subset of the CS:GO server SDK, transcribed from
// hl2sdk (branch csgo): public/edict.h, public/dt_send.h, public/dt_common.h,
// public/server_class.h, public/tier1/convar.h, public/eiface.h.
//
// 32-bit only, on Windows (server.dll, a listen server) and Linux (server.so,
// the dedicated server): struct layouts and vtable indices below must match
// the shipped binaries exactly. Everything here is validated at runtime by
// RefundSdk::CalibrateSendPropLayout before any of it is trusted.
//
// THE TWO PLATFORMS DIFFER IN EXACTLY TWO WAYS, and both are behind macros:
//
//   * Calling convention. MSVC x86 passes `this` in ecx, which a free function
//     can only receive as __fastcall with a dummy edx parameter; GCC passes it
//     as an ordinary first argument. REFUND_THIS / REFUND_THISCALL(obj) spell
//     a hook's parameter list and a call's leading arguments respectively.
//   * Virtual destructors. The Itanium ABI gives a virtual destructor TWO
//     vtable slots (complete + deleting) where MSVC gives it one, so every
//     interface that declares one is shifted by one on Linux. Two of ours do:
//     IServerGameEnts and IServerTools. Overloads (ICvar's FindVar /
//     FindCommand const pairs) are ordered differently by the two compilers
//     but either member of a pair works, so those indices stay put.

#include <cstdint>
#include <cstddef>
#include <cstring>

#if defined(_WIN64) || (!defined(_WIN32) && !defined(__i386__))
#error refund_sdk.h targets 32-bit windows and 32-bit linux only
#endif

#if defined(_WIN32)
#define REFUND_CALL __fastcall
#define REFUND_THIS void *self, void *edx
#define REFUND_THIS_FWD self, edx
#define REFUND_THISCALL(obj) (obj), nullptr
#define REFUND_VTABLE_DTOR_SLOTS 1
#else
#define REFUND_CALL
#define REFUND_THIS void *self
#define REFUND_THIS_FWD self
#define REFUND_THISCALL(obj) (obj)
#define REFUND_VTABLE_DTOR_SLOTS 2
#endif

namespace RefundSdk
{

//-----------------------------------------------------------------------------
// edict.h
//-----------------------------------------------------------------------------

constexpr int FlEdictChanged = 1 << 0;
constexpr int FlEdictFree = 1 << 1;
constexpr int FlEdictFull = 1 << 2;
constexpr int FlFullEdictChanged = 1 << 8;

struct edict_t
{
    int m_fStateFlags;
    int m_NetworkSerialNumber;
    void *m_pNetworkable;
    void *m_pUnk;

    bool IsFree() const
    {
        return (m_fStateFlags & FlEdictFree) != 0;
    }

    bool IsFull() const
    {
        return (m_fStateFlags & FlEdictFull) != 0;
    }

    // the real StateChanged() also resets the change-info serial through a
    // virtual into the engine; setting FL_FULL_EDICT_CHANGED makes the engine
    // re-encode the whole entity, so the delta offset list is not consulted
    void StateChanged()
    {
        m_fStateFlags |= (FlEdictChanged | FlFullEdictChanged);
    }
};

static_assert(sizeof(edict_t) == 16, "edict_t layout mismatch");

//-----------------------------------------------------------------------------
// dt_common.h / dt_send.h / server_class.h
//-----------------------------------------------------------------------------

enum SendPropType
{
    DPT_Int = 0,
    DPT_Float,
    DPT_Vector,
    DPT_VectorXY,
    DPT_String,
    DPT_Array,
    DPT_DataTable,
    DPT_Int64,
    DPT_NUMSendPropTypes
};

constexpr int SPropExclude = 1 << 6;
constexpr int SendPropOffsetMask = (1 << 20) - 1;

class SendTable;

// Field offsets are not accessed directly: SendProp is walked through the
// calibrated SendPropLayout below, because m_priority was added mid-life and a
// stride mismatch would silently produce garbage offsets.
struct SendPropLayout
{
    int stride;       // sizeof(SendProp)
    int typeOffset;   // -> SendPropType
    int nameOffset;   // -> char *
    int tableOffset;  // -> SendTable *
    int flagsOffset;  // -> int
    int offsetOffset; // -> int (masked with SendPropOffsetMask)
    int proxyOffset;  // -> SendTableProxyFn
    bool valid;
};

class SendTable
{
public:
    void *m_pProps;
    int m_nProps;
    char *m_pNetTableName;
    void *m_pPrecalc;
};

class ServerClass
{
public:
    char *m_pNetworkName;
    SendTable *m_pTable;
    ServerClass *m_pNext;
    int m_ClassID;
    int m_InstanceBaselineIndex;
};

//-----------------------------------------------------------------------------
// tier1/convar.h
//-----------------------------------------------------------------------------

class CCommand
{
public:
    int ArgC() const
    {
        return m_nArgc;
    }

    const char *Arg(int index) const
    {
        if (index < 0 || index >= m_nArgc)
        {
            return "";
        }

        return m_ppArgv[index];
    }

    // enough to hand a bare command such as "drop" back to the game's own
    // ClientCommand, which is what the engine would have passed it
    void SetSingleArg(const char *token)
    {
        memset(this, 0, sizeof(*this));

        size_t length = strlen(token);
        if (length + 1 >= CommandMaxLength)
        {
            return;
        }

        memcpy(m_pArgSBuffer, token, length + 1);
        memcpy(m_pArgvBuffer, token, length + 1);

        m_nArgc = 1;
        m_nArgv0Size = static_cast<int>(length);
        m_ppArgv[0] = m_pArgvBuffer;
    }

    void SetArgs(const char *arg0, const char *arg1)
    {
        memset(this, 0, sizeof(*this));

        size_t length0 = strlen(arg0);
        size_t length1 = strlen(arg1);
        if (length0 + length1 + 2 >= CommandMaxLength)
        {
            return;
        }

        memcpy(m_pArgSBuffer, arg0, length0);
        m_pArgSBuffer[length0] = ' ';
        memcpy(m_pArgSBuffer + length0 + 1, arg1, length1 + 1);

        memcpy(m_pArgvBuffer, arg0, length0 + 1);
        memcpy(m_pArgvBuffer + length0 + 1, arg1, length1 + 1);

        m_nArgc = 2;
        m_nArgv0Size = static_cast<int>(length0) + 1;
        m_ppArgv[0] = m_pArgvBuffer;
        m_ppArgv[1] = m_pArgvBuffer + length0 + 1;
    }

private:
    enum
    {
        CommandMaxArgc = 64,
        CommandMaxLength = 512
    };

    int m_nArgc;
    int m_nArgv0Size;
    char m_pArgSBuffer[CommandMaxLength];
    char m_pArgvBuffer[CommandMaxLength];
    const char *m_ppArgv[CommandMaxArgc];
};

//-----------------------------------------------------------------------------
// const.h / basehandle.h
//-----------------------------------------------------------------------------

constexpr int MaxEdictBits = 11;
constexpr int MaxEdicts = 1 << MaxEdictBits;
constexpr uint32_t InvalidEHandleIndex = 0xffffffff;
constexpr uint32_t EntEntryMask = (1 << 16) - 1;
constexpr int LifeAlive = 0;

//-----------------------------------------------------------------------------
// globalvars_base.h (no vtable)
//-----------------------------------------------------------------------------

struct CGlobalVars
{
    float realtime;
    int framecount;
    float absoluteframetime;
    float absoluteframestarttimestddev;
    float curtime;
    float frametime;
    int maxClients;
    int tickcount;
};

static_assert(offsetof(CGlobalVars, curtime) == 16, "CGlobalVars layout mismatch");

//-----------------------------------------------------------------------------
// tier1/convar.h field offsets
//
// ConCommandBase: vtable, m_pNext, m_bRegistered, m_pszName, m_pszHelpString,
// m_nFlags (24 bytes), then the IConVar base vtable, then ConVar's own members.
//-----------------------------------------------------------------------------

namespace ConVarField
{
constexpr int Name = 12;
constexpr int Flags = 20; // ConCommandBase::m_nFlags, shared by ConCommand
constexpr int Parent = 28;
constexpr int FloatValue = 44;
constexpr int IntValue = 48;
} // namespace ConVarField

// ConCommand's own members start after ConCommandBase, which is vtable,
// m_pNext, m_bRegistered, m_pszName, m_pszHelpString, m_nFlags = 24 bytes.
namespace ConCommandField
{
constexpr int Callback = 24;
constexpr int HasCompletionCallback = 32;
constexpr int UsingNewCallback = 33;
constexpr int UsingCallbackInterface = 34;
} // namespace ConCommandField

using CommandCallbackFn = void (*)(const CCommand &args);

//-----------------------------------------------------------------------------
// eiface.h vtable indices
//
// These are counted straight off the abstract_class declarations in
// public/eiface.h. The interface version strings the shipped server.dll
// exposes (ServerGameDLL005 / ServerGameEnts001 / ServerGameClients004) match
// the sdk exactly, so the orders below are the shipped orders.
//-----------------------------------------------------------------------------

namespace VTable
{
// IServerGameDLL: 0 DLLInit, 1 GameInit, 2 LevelInit, 3 ServerActivate,
// 4 GameFrame, 5 PreClientUpdate, 6 LevelShutdown, 7 GameShutdown,
// 8 DLLShutdown, 9 GetTickInterval, 10 GetAllServerClasses
constexpr int ServerActivate = 3;
constexpr int LevelShutdown = 6;
constexpr int GetAllServerClasses = 10;

// IServerGameClients: 0 GetPlayerLimits, 1 ClientConnect, 2 ClientActive,
// 3 ClientFullyConnect, 4 ClientDisconnect, 5 ClientPutInServer, 6 ClientCommand,
// 7 SetCommandClient
constexpr int ClientCommand = 6;
constexpr int SetCommandClient = 7;

// IServerGameEnts: 0 ~dtor, 1 MarkEntitiesAsTouching, 2 FreeContainingEntity,
// 3 BaseEntityToEdict, 4 EdictToBaseEntity -- MSVC slots; the destructor is
// two slots on Linux, so everything after it moves down by one there.
constexpr int FreeContainingEntity = 1 + REFUND_VTABLE_DTOR_SLOTS;
constexpr int BaseEntityToEdict = 2 + REFUND_VTABLE_DTOR_SLOTS;
constexpr int EdictToBaseEntity = 3 + REFUND_VTABLE_DTOR_SLOTS;

// IHandleEntity, the first base of every entity: 0 ~dtor, 1 SetRefEHandle,
// 2 GetRefEHandle (one later on Linux, as above). Read, never called.
constexpr int GetRefEHandle = 1 + REFUND_VTABLE_DTOR_SLOTS;

// IPlayerInfoManager: 0 GetPlayerInfo, 1 GetGlobalVars
constexpr int GetGlobalVars = 1;

// IVEngineServer (VEngineServer023), counted off the declaration order in
// public/eiface.h. GetPlayerUserId is called first as a harmless alignment
// check before anything else on this interface is trusted.
constexpr int GetPlayerUserId = 17;
// The slot after GetPlayerUserId in eiface.h, in every version of it:
// const char *GetPlayerNetworkIDString( const edict_t * ). "STEAM_1:Y:Z".
constexpr int GetPlayerNetworkIDString = 18;
// eiface.h declares ServerCommand, ServerExecute, ClientCommand back to back,
// so ServerCommand is two slots before the ClientCommand that is known to
// work (it is how cs_refund reaches every client).
constexpr int ServerCommand = 38;
constexpr int EngineClientCommand = 40;
constexpr int SendUserMessage = 46;
constexpr int ClientPrintf = 47;

// ICvar : IAppSystem. IAppSystem contributes 9 slots (Connect, Disconnect,
// QueryInterface, Init, Shutdown, GetDependencies, GetTier, Reconnect,
// IsSingleton), then AllocateDLLIdentifier, RegisterConCommand,
// UnregisterConCommand, UnregisterConCommands, HasCommandLineValue,
// FindCommandBase, FindCommandBase const, FindVar.
// FindVar is confirmed working at runtime (mp_buytime resolves), so the
// neighbouring FindCommand index is trustworthy too.
constexpr int FindVar = 16;
constexpr int FindCommand = 18;

// IServerTools : IBaseInterface, which contributes a virtual destructor slot
// (one on MSVC, two on Linux -- the +1 below is the Linux extra).
// FirstEntity / NextEntity walk every entity, the ones with no edict too
// (spawn points).
constexpr int ServerToolsFirstEntity = 6 + REFUND_VTABLE_DTOR_SLOTS;
constexpr int ServerToolsNextEntity = 7 + REFUND_VTABLE_DTOR_SLOTS;
constexpr int FindEntityByHammerID = 8 + REFUND_VTABLE_DTOR_SLOTS;
constexpr int GetKeyValue = 9 + REFUND_VTABLE_DTOR_SLOTS;
constexpr int SetKeyValue = 10 + REFUND_VTABLE_DTOR_SLOTS;
// SetKeyValue is three overloads declared in the order (const char *),
// (float), (const Vector &). GCC lays overloads out in declaration order, so
// on Linux the string one is the slot above. MSVC groups overloads and lays
// them out in REVERSE, so in the Windows server.dll it is the third of the
// three. The ground pickup calls this one and reads the origin back, so a
// wrong slot switches the pickup off instead of being called again.
#if defined(_WIN32)
constexpr int SetKeyValueString = 12 + REFUND_VTABLE_DTOR_SLOTS;
#else
constexpr int SetKeyValueString = 10 + REFUND_VTABLE_DTOR_SLOTS;
#endif
// CreateEntityByName / DispatchSpawn come straight after the three
// SetKeyValue overloads.
constexpr int ServerToolsCreateEntityByName = 13 + REFUND_VTABLE_DTOR_SLOTS;
constexpr int ServerToolsDispatchSpawn = 14 + REFUND_VTABLE_DTOR_SLOTS;
constexpr int ServerToolsRemoveEntity = 20 + REFUND_VTABLE_DTOR_SLOTS;

// IGameEventManager2 (GAMEEVENTSMANAGER002), public/igameevents.h: ~dtor,
// LoadEventsFromFile, Reset, AddListener, FindListener, RemoveListener,
// AddListenerGlobal, CreateEvent, FireEvent. The destructor is one slot on
// MSVC and two on Linux.
constexpr int FireEvent = 7 + REFUND_VTABLE_DTOR_SLOTS;

// IGameEvent, same header: ~dtor, GetName, IsReliable, IsLocal, IsEmpty,
// GetBool, GetInt, GetUint64, GetFloat, GetString, GetWString, GetPtr,
// SetBool, SetInt. No overloads, so the order is the same on both compilers.
constexpr int EventGetName = 0 + REFUND_VTABLE_DTOR_SLOTS;
constexpr int EventGetInt = 5 + REFUND_VTABLE_DTOR_SLOTS;
constexpr int EventGetFloat = 7 + REFUND_VTABLE_DTOR_SLOTS;
constexpr int EventGetString = 8 + REFUND_VTABLE_DTOR_SLOTS;
constexpr int EventSetInt = 12 + REFUND_VTABLE_DTOR_SLOTS;
} // namespace VTable

using CreateInterfaceFn = void *(*)(const char *name, int *returnCode);

// SendProxy_CSGameRules writes into this before returning the gamerules
// singleton; oversized on purpose so the recipient bit vector cannot overrun.
struct SendProxyRecipients
{
    uint8_t padding[64];
};

using SendTableProxyFn = void *(*)(const void *prop, const void *structBase,
    const void *data, SendProxyRecipients *recipients, int objectId);

} // namespace RefundSdk
