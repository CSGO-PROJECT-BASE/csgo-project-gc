#include "stdafx.h"
#include "client_held_map.h"
#include "client_leftover_server.h"
#include "config.h"
#include "held_map_rules.h"
#include "platform.h"

// See client_held_map.h.
//
// engine.dll of the 2023 build (sha256 bcca98731eab..., image base
// 0x10000000), read 25 Dec 2026. The "map" command is a fixed object in the
// engine's own data at 0x105AA3DC: its name at +0Ch, its function
// (0x102310A0) at +18h. Both are checked; if one differs nothing is changed.
//   the command's words: how many at +0, the length of the first at +4, the
//     whole text at +8 (the "connect" command, 0x100DA6F4, reads it that way)

#if defined(_WIN32) && !defined(_WIN64)

#include <windows.h>
#include <cstring>
#include <string>

namespace ClientHeldMap
{

namespace
{

constexpr uint32_t kMapCommandRva = 0x5AA3DC;
constexpr uint32_t kMapFunctionRva = 0x2310A0;
constexpr int kTextSize = 512;

using CommandFn = void(__cdecl *)(const int *args);

bool s_tried;
CommandFn s_original;
std::string s_held; // empty = nothing held
DWORD s_heldAt;
bool s_letThrough;
bool s_stopSent; // for the kept map: "disconnect" was queued

// Runs in place of the "map" command: holds a new map back while the last server
// is still closing.
void __cdecl MapCommand(const int *args)
{
    const bool letThrough = s_letThrough;
    s_letThrough = false;
    LeftoverServer::Facts facts;
    // a map already kept means our own "disconnect" may be under way too
    const bool stopAsked = ClientLeftoverServer::StopAsked() || !s_held.empty();
    if (letThrough || !GetConfig().StopLeftoverServer() || args[0] < 2 || args[1] <= 0 || args[1] >= kTextSize
        || !ClientLeftoverServer::ReadFacts(facts) || !HeldMap::MustWait(facts, stopAsked))
    {
        if (facts.readable && facts.serverState >= LeftoverServer::kServerRunning && !facts.inGame)
        {
            Platform::Print("left-over server: a map went straight to the game with a server running: server %d, host %d, next %d, "
                            "signon %d, loading %d, recording %d\n",
                facts.serverState, facts.hostState, facts.hostNextState, facts.signonState, facts.loadingScreen ? 1 : 0,
                facts.playingDemo ? 1 : 0);
        }
        s_held.clear(); // a newer request that goes through replaces a kept one
        s_original(args);
        return;
    }
    const char *text = reinterpret_cast<const char *>(args + 2) + args[1];
    const size_t length = strnlen(text, kTextSize - args[1]);
    if (s_held.empty())
    {
        s_heldAt = GetTickCount();
        s_stopSent = false; // Update() sends it, so a "connect" right behind this map is not cancelled
        Platform::Print("left-over server: a map was asked for while it was still running; stopping it first, the map is kept\n");
    }
    s_held = "map " + std::string(text, length) + "\n";
}

void Install()
{
    uint8_t *base = reinterpret_cast<uint8_t *>(GetModuleHandleA("engine.dll"));
    uint8_t *command = base + kMapCommandRva;
    // the addresses in the engine were already checked by ReadFacts
    MEMORY_BASIC_INFORMATION info;
    if (!VirtualQuery(command, &info, sizeof(info)) || info.State != MEM_COMMIT || (info.Protect != PAGE_READWRITE && info.Protect != PAGE_WRITECOPY))
    {
        return;
    }
    const char *name = *reinterpret_cast<const char **>(command + 0x0C);
    CommandFn *function = reinterpret_cast<CommandFn *>(command + 0x18);
    if (name < reinterpret_cast<char *>(base) || name > reinterpret_cast<char *>(base) + kMapCommandRva
        || memcmp(name, "map", 4) != 0 || reinterpret_cast<uint8_t *>(*function) != base + kMapFunctionRva)
    {
        Platform::Print("left-over server: the map command is not as expected; a map is never kept\n");
        return;
    }
    s_original = *function;
    *function = MapCommand;
}

} // namespace

// Called every tick: starts the held map once the old server is gone.
void Update()
{
    if (s_tried && s_held.empty())
    {
        return;
    }
    LeftoverServer::Facts facts;
    if (!ClientLeftoverServer::ReadFacts(facts)) // not found yet, or not this engine
    {
        return;
    }
    if (!s_tried)
    {
        s_tried = true;
        Install();
        return;
    }
    const HeldMap::Next next = HeldMap::WhatNow(facts, GetTickCount() - s_heldAt);
    if (next == HeldMap::Next::Wait)
    {
        if (!s_stopSent && facts.readable)
        {
            s_stopSent = true;
            ClientLeftoverServer::QueueCommand("disconnect\n");
        }
        return;
    }
    const std::string text = s_held;
    s_held.clear();
    if (next == HeldMap::Next::Drop)
    {
        Platform::Print("left-over server: the kept map was dropped, the game is already joining something else\n");
        return;
    }
    s_letThrough = next == HeldMap::Next::StartLate;
    Platform::Print("left-over server: %s; the kept map starts now\n", s_letThrough ? "not gone after 5 seconds" : "gone");
    ClientLeftoverServer::QueueCommand(text.c_str());
}

} // namespace ClientHeldMap

#else

namespace ClientHeldMap
{
void Update() {}
} // namespace ClientHeldMap

#endif
