#include "stdafx.h"
#include "client_leftover_server.h"
#include "config.h"
#include "leftover_server_rules.h"
#include "platform.h"

// See client_leftover_server.h.
//
// engine.dll of the 2023 build (sha256 bcca98731eab..., image base
// 0x10000000), read 25 Dec 2026. Every byte named here is checked first; if
// one differs nothing is ever stopped.
//   the server's state: the "changelevel" command, 0x102314B7:
//     cmp dword [state],2; jge +13h; push "Can't changelevel, not running server\n"; call [..]
//   the host state and the next one: the frame's check, 0x102318FA, the same
//     place client_clean_exit.cpp reads: 4 = running, 5 = stopping the server
//   the player's signon state: IVEngineClient::IsConnected (slot 27) itself:
//     mov eax,[client]; cmp dword [eax+108h],2; setge al; ret
//   the command: IVEngineClient::ClientCmd_Unrestricted (slot 114), which
//     only puts it in the queue, so it runs where a typed one runs. Not slot
//     108 (ExecuteClientCmd), which runs the whole queue there and then.

#if defined(_WIN32) && !defined(_WIN64)

#include <windows.h>
#include <cstring>

namespace ClientLeftoverServer
{

namespace
{

constexpr uint32_t kChangelevelCheckRva = 0x2314B7;
constexpr uint32_t kFrameCheckRva = 0x2318FA;
constexpr uint32_t kQueueCommandRva = 0xB64C0;
constexpr uint32_t kQueueCommandEnd = 0xFD; // cmp ... add esp,8; pop ebp; ret 8
constexpr int kIsInGameSlot = 26;
constexpr int kIsConnectedSlot = 27;
constexpr int kIsLoadingSlot = 28;
constexpr int kIsPlayingDemoSlot = 82;
constexpr int kQueueCommandSlot = 114;
constexpr uint32_t kSignonOffset = 0x108;
const char kNotRunning[] = "Can't changelevel, not running server\n";

using CreateInterfaceFn = void *(__cdecl *)(const char *name, int *returnCode);
using AskFn = bool(__thiscall *)(void *);
using QueueCommandFn = void(__thiscall *)(void *, const char *, bool);

bool s_tried;
void *s_engine;
const int *s_serverState;
const int *s_hostState;
const int *s_hostNext;
uint8_t *const *s_client;
LeftoverServer::Watch s_watch;
LeftoverServer::FactsNote s_note;
DWORD s_lastLook;

bool Readable(const void *address, size_t size)
{
    MEMORY_BASIC_INFORMATION info;
    if (!address || !VirtualQuery(address, &info, sizeof(info)) || info.State != MEM_COMMIT
        || (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
    {
        return false;
    }
    const uintptr_t end = reinterpret_cast<uintptr_t>(info.BaseAddress) + info.RegionSize;
    return reinterpret_cast<uintptr_t>(address) + size <= end;
}

bool InImage(HMODULE module, uint32_t address, size_t size)
{
    const uint8_t *base = reinterpret_cast<const uint8_t *>(module);
    const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
    const uintptr_t begin = reinterpret_cast<uintptr_t>(base);
    return address >= begin && address + size <= begin + nt->OptionalHeader.SizeOfImage
        && Readable(reinterpret_cast<const void *>(address), size);
}

uint32_t Read32(const uint8_t *at)
{
    uint32_t value;
    memcpy(&value, at, 4);
    return value;
}

bool Find(HMODULE engine)
{
    const uint8_t *base = reinterpret_cast<const uint8_t *>(engine);

    // 83 3D [state] 02 7D 13 68 [text] FF 15
    const uint8_t *check = base + kChangelevelCheckRva;
    if (!Readable(check, 16) || check[0] != 0x83 || check[1] != 0x3D || check[6] != 0x02 || check[7] != 0x7D || check[8] != 0x13
        || check[9] != 0x68 || check[14] != 0xFF || check[15] != 0x15)
    {
        return false;
    }
    const uint32_t state = Read32(check + 2);
    const uint32_t text = Read32(check + 10);
    if (!InImage(engine, state, 4) || !InImage(engine, text, sizeof(kNotRunning))
        || memcmp(reinterpret_cast<const void *>(text), kNotRunning, sizeof(kNotRunning)) != 0)
    {
        return false;
    }

    // 8B 0D [current] 83 F9 06 74 ?? 83 F9 07 74 ?? A1 [next]
    const uint8_t *frame = base + kFrameCheckRva;
    if (!Readable(frame, 21) || frame[0] != 0x8B || frame[1] != 0x0D || frame[6] != 0x83 || frame[7] != 0xF9 || frame[8] != 0x06
        || frame[9] != 0x74 || frame[11] != 0x83 || frame[12] != 0xF9 || frame[13] != 0x07 || frame[14] != 0x74
        || frame[16] != 0xA1)
    {
        return false;
    }
    const uint32_t current = Read32(frame + 2);
    if (Read32(frame + 17) != current + 4 || !InImage(engine, current, 8))
    {
        return false;
    }

    auto create = reinterpret_cast<CreateInterfaceFn>(reinterpret_cast<void *>(GetProcAddress(engine, "CreateInterface")));
    void *client = create ? create("VEngineClient014", nullptr) : nullptr;
    if (!client || !Readable(client, 4))
    {
        return false;
    }
    void **table = *reinterpret_cast<void ***>(client);
    if (!Readable(table, (kQueueCommandSlot + 1) * 4))
    {
        return false;
    }

    // A1 [client] 83 B8 08 01 00 00 02 0F 9D C0 C3
    static const uint8_t connectedEnd[] = { 0x83, 0xB8, 0x08, 0x01, 0x00, 0x00, 0x02, 0x0F, 0x9D, 0xC0, 0xC3 };
    const uint8_t *connected = static_cast<const uint8_t *>(table[kIsConnectedSlot]);
    if (!Readable(connected, 16) || connected[0] != 0xA1 || memcmp(connected + 5, connectedEnd, sizeof(connectedEnd)) != 0
        || !InImage(engine, Read32(connected + 1), 4))
    {
        return false;
    }

    // the queueing command call: its start, and its end with "ret 8" (two arguments)
    static const uint8_t queueStart[] = { 0x55, 0x8B, 0xEC, 0x8B, 0x0D };
    static const uint8_t queueEnd[] = { 0x83, 0xC4, 0x08, 0x5D, 0xC2, 0x08, 0x00 };
    const uint8_t *queue = static_cast<const uint8_t *>(table[kQueueCommandSlot]);
    if (queue != base + kQueueCommandRva || !Readable(queue, 0x110) || memcmp(queue, queueStart, sizeof(queueStart)) != 0
        || queue[kQueueCommandEnd] != 0xE8 || memcmp(queue + kQueueCommandEnd + 5, queueEnd, sizeof(queueEnd)) != 0)
    {
        return false;
    }

    s_serverState = reinterpret_cast<const int *>(state);
    s_hostState = reinterpret_cast<const int *>(current);
    s_hostNext = reinterpret_cast<const int *>(current + 4);
    s_client = reinterpret_cast<uint8_t *const *>(Read32(connected + 1));
    s_engine = client;
    return true;
}

bool Ask(int slot)
{
    return (*reinterpret_cast<AskFn **>(s_engine))[slot](s_engine);
}

} // namespace

// For client_held_map.cpp only: the facts as they are this moment (false when
// the engine was not found or not checked yet), whether the server was told to
// stop, and a command put in the game's own queue.
bool ReadFacts(LeftoverServer::Facts &facts)
{
    uint8_t *client = s_engine ? *s_client : nullptr;
    if (!client)
    {
        return false;
    }
    facts.readable = true;
    facts.serverState = *s_serverState;
    facts.hostState = *s_hostState;
    facts.hostNextState = *s_hostNext;
    facts.signonState = *reinterpret_cast<const int *>(client + kSignonOffset);
    facts.inGame = Ask(kIsInGameSlot);
    facts.loadingScreen = Ask(kIsLoadingSlot);
    facts.playingDemo = Ask(kIsPlayingDemoSlot);
    return true;
}

bool StopAsked()
{
    return s_watch.Asked();
}

void QueueCommand(const char *text)
{
    (*reinterpret_cast<QueueCommandFn **>(s_engine))[kQueueCommandSlot](s_engine, text, false);
}

// Stops a local server that was left running after going back to the main menu.
void Update()
{
    const DWORD now = GetTickCount();
    if (now - s_lastLook < LeftoverServer::kLookEveryMs || !GetConfig().StopLeftoverServer())
    {
        return;
    }
    s_lastLook = now;
    if (!s_tried)
    {
        HMODULE engine = GetModuleHandleA("engine.dll");
        if (!engine)
        {
            return;
        }
        s_tried = true;
        if (!Find(engine))
        {
            s_engine = nullptr;
            Platform::Print("left-over server: engine.dll is not as expected; nothing is stopped at the menu\n");
        }
    }
    if (!s_engine)
    {
        return;
    }

    LeftoverServer::Facts facts;
    facts.serverState = *s_serverState;
    facts.readable = *s_client != nullptr;
    if (facts.readable && facts.serverState >= LeftoverServer::kServerRunning) // no local server: nothing more to ask
    {
        ReadFacts(facts);
    }
    if (s_note.Due(facts, now))
    {
        Platform::Print("left-over server: a server is running on this PC without its player, unchanged for 5 seconds: server %d, "
                        "host %d, next %d, signon %d, in game %d, loading %d, recording %d\n",
            facts.serverState, facts.hostState, facts.hostNextState, facts.signonState, facts.inGame ? 1 : 0,
            facts.loadingScreen ? 1 : 0, facts.playingDemo ? 1 : 0);
    }
    switch (s_watch.Look(facts, now))
    {
    case LeftoverServer::Act::Stop:
        Platform::Print("left-over server: at the menu with this PC's own server still running after a load that was refused; "
                        "stopping it, so the next map starts properly\n");
        QueueCommand("disconnect\n");
        break;
    case LeftoverServer::Act::Stopped:
        Platform::Print("left-over server: stopped\n");
        break;
    case LeftoverServer::Act::StillThere:
        Platform::Print("left-over server: still running 5 seconds after it was told to stop\n");
        break;
    case LeftoverServer::Act::Nothing:
        break;
    }
}

} // namespace ClientLeftoverServer

#else

namespace ClientLeftoverServer
{
void Update() {}
} // namespace ClientLeftoverServer

#endif
