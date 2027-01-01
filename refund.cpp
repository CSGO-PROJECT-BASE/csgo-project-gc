// Weapon refunds in the buy menu, and the server hooks many other features
// ride on.

#include "stdafx.h"
#include "refund.h"
#include "refund_sdk.h"
#include "platform.h"
#include "config.h" // the refund_enabled switch
#include "grenade_swap.h" // 13 Dec 2026, rides on these hooks too
#include "silent_reload.h" // rides on these hooks too (11 Dec 2026)
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#if defined(_WIN32)
#include <windows.h>
#define strcasecmp _stricmp
#else
#include <strings.h> // strcasecmp
#include <dlfcn.h>
#include <link.h>
#include <sys/mman.h>
#include <sys/uio.h>
#include <unistd.h>
#include <cerrno>
#endif

using namespace RefundSdk;

namespace
{

#include "refund_memory.inc" // Reading memory safely
#include "refund_netvars.inc" // Finding the game's networked values (send tables)
#include "refund_interfaces.inc" // The server's interfaces, its modules, and turning edicts into entities and back
#include "refund_entity_handles.inc" // The thing a handle names, and only that thing (its serial number is checked)
#include "refund_user_messages.inc" // The SendUserMessage hook, which hides the drop message and lets the silent reload choose who hears it
#include "refund_game_state.inc" // The offsets found, reading cvars, the round and the buy period
#include "refund_purchases.inc" // What each player bought. Weapons, armour, the kit and grenade stacks
#include "refund_take_back.inc" // The refund itself, and noting each purchase
#include "refund_ground_pickup.inc" // The buy menu's list of guns on the ground, and picking one up
#include "refund_team_items.inc" // Who on the team already has what, and what you own, for the buy menu
void ClearGround()
{
    s_pushedTeam.clear();
    s_pushedOwn.clear();
    s_drops.clear();
    s_held.clear();
    s_pendingPickups.clear();
    s_pushedGround.clear();
}

// Called every tick: looks for guns on the ground and tells the players.
void UpdateGround()
{
    if (!s_groundEnabled || !s_edictList)
    {
        return;
    }

    static std::chrono::steady_clock::time_point nextScan;
    const auto now = std::chrono::steady_clock::now();
    if (now < nextScan)
    {
        return;
    }
    nextScan = now + std::chrono::milliseconds{ 100 };

    ScanForDrops();
    CheckPendingPickups();

    static int tick;
    if (++tick % 3 == 0)
    {
        PushGroundState();
    }
}

void ClearRefundPushes(); // 7 Oct 2026: what each player was last told they can refund, further down

void REFUND_CALL Hk_ServerActivate(REFUND_THIS, edict_t *edictList, int edictCount, int clientMax)
{
    s_edictList = edictList;
    s_betweenMaps = false;
    s_edictCount = edictCount;
    s_clientMax = clientMax;
    s_purchases.clear();
    s_pending.clear();
    ClearGround();
    ClearRefundPushes();
    SilentReload::LevelChanged();
    s_ogServerActivate(REFUND_THIS_FWD, edictList, edictCount, clientMax);
}

void REFUND_CALL Hk_LevelShutdown(REFUND_THIS)
{
    s_edictList = nullptr;
    s_betweenMaps = true;
    s_edictCount = 0;
    s_purchases.clear();
    s_pending.clear();
    ClearGround();
    ClearRefundPushes();
    SilentReload::LevelChanged();
    s_ogLevelShutdown(REFUND_THIS_FWD);
}

#include "refund_buy_again.inc" // A buy the game refused. Refunding the tile just bought, and trying the buy again after a refund
#include "refund_kick_queue.inc" // Kicks asked for by other threads
#include "refund_button.inc" // Telling each player what they can refund (cs_refund)
#include "refund_kill_icon.inc" // The in-air kill icon
#include "refund_enemy_voice.inc" // Both teams hear each other at half time and at the end
#include "refund_game_events.inc" // The one game event hook
#include "refund_edict_list.inc" // Finding the server's edict list without waiting for a map load

// Runs for each console command a player sends to the server: takes the refund
// and pick up commands out.
void REFUND_CALL Hk_ClientCommand(REFUND_THIS, edict_t *entity, const CCommand &args)
{
    if (s_enabled && !s_edictList)
    {
        FindEdictListFromPlayer(entity);
    }

    const char *command = args.Arg(0);
    bool isBuy = !strcmp(command, "buy");

    if (s_enabled && s_edictList)
    {
        // "buy refund" rather than a bare "refund": buy is a real server
        // ConCommand, so the client engine is guaranteed to forward it
        // "buy pickup <entity>" from the buy menu's ground list. Never
        // forwarded: it is not an item the game could sell.
        if (isBuy && !strcmp(args.Arg(1), "pickup"))
        {
            const char *target = args.Arg(2);
            if (target[0] >= '0' && target[0] <= '9')
            {
                TryGroundPickup(entity, atoi(target));
            }
            return;
        }

        if (isBuy && !strcmp(args.Arg(1), "refund"))
        {
            const char *target = args.Arg(2);
            bool numeric = target[0] >= '0' && target[0] <= '9';

            if (TryRefund(entity, numeric ? "" : target, numeric ? atoi(target) : -1))
            {
                return;
            }

            // fall through on failure so the game prints its own buy-zone /
            // "can't buy right now" feedback instead of nothing happening
        }
        else if (isBuy)
        {
            if (void *player = EdictToBaseEntity(entity))
            {
                Platform::Print("refund: buy '%s' '%s'%s by player %d\n", args.Arg(1), args.Arg(2),
                    args.ArgC() > 3 ? " for a teammate" : "", PlayerEdictIndex(entity));

                DropStalePurchases();
                ForgetSpentEquipment(player, s_purchases[PlayerEdictIndex(entity)]);

                // asking to buy the gun already in your hands means undo, since
                // the game would only refuse it as already owned -- unless what
                // is in your hands is a grenade, where the game sells you one
                // more and "buy flashbang" while holding one is exactly how a
                // second flashbang is bought
                char alias[64];
                if (args.Arg(1)[0] && ActiveWeaponBuyAlias(player, alias, sizeof(alias))
                    && !strcasecmp(alias, args.Arg(1)) && !ActiveWeaponIsStacked(player)
                    && TryRefund(entity, ""))
                {
                    return;
                }

                Equipment equipmentBefore = ReadEquipment(player);
                int moneyBefore = ReadField<int>(player, s_off.account);
                std::vector<uint32_t> handlesBefore;
                CollectWeaponHandles(player, handlesBefore);
                std::vector<int> ammoBefore;
                CollectPlayerAmmo(player, ammoBefore);
                std::vector<uint8_t> edictsBefore;
                if (s_groundEnabled)
                {
                    SnapshotFullEdicts(edictsBefore);
                }

                s_ogClientCommand(REFUND_THIS_FWD, entity, args);

                int spent = moneyBefore - ReadField<int>(player, s_off.account);

                // 28 Oct 2026: a buy that changed the player's weapons but took
                // no money from them (something else wrote their money during
                // the buy, such as the league team bank) is never tracked, so
                // it never gets a REFUND button. Said, so it can be counted.
                if (spent <= 0 && BuyChangedSomething(player, moneyBefore, handlesBefore))
                {
                    Platform::Print("refund: player %d buy took no money ($%d -> $%d), not tracked\n",
                        PlayerEdictIndex(entity), moneyBefore, ReadField<int>(player, s_off.account));
                }

                // a buy for a teammate (Ctrl) lands on the floor, not in hands
                if (spent > 0 && s_groundEnabled)
                {
                    RecordBuyDrops(entity, player, edictsBefore);
                }
                int slot = BuySlotFromArgs(args);

                // armour and the defuse kit never produce a weapon entity, so
                // they have to be recognised before the handle diff gives up
                if (spent <= 0 || !RecordEquipmentPurchase(entity, player, spent, slot, equipmentBefore))
                {
                    RecordPurchase(entity, player, moneyBefore, slot, handlesBefore, ammoBefore);
                }

                AutoRefundReplaced(entity, player, handlesBefore);

                if (!BuyChangedSomething(player, moneyBefore, handlesBefore))
                {
                    Platform::Print("refund: buy changed nothing, trying refund+retry\n");
                    RetryBuyAfterRefund(REFUND_THIS_FWD, entity, player, args);
                }

                return;
            }
        }
    }

    s_ogClientCommand(REFUND_THIS_FWD, entity, args);
}

#include "refund_install.inc" // Finding everything the refund needs and putting the hooks in
} // namespace

namespace Refund
{

void Update()
{
    if (!s_installAttempted)
    {
        // P7: at most twice a second, not once a frame.
        //
        // TryInstall returns without latching while the server library is not
        // loaded, and on a client connected to a DEDICATED server that is the
        // permanent state -- there is no server.dll in the process and there
        // never will be. So this ran GetModuleHandleA on every single frame
        // for the whole session, and GetModuleHandleA takes the loader lock:
        // a few hundred acquisitions a second, contending with every
        // LoadLibrary the game, the Steam overlay and the graphics driver do
        // while it is compiling shaders. Cheap on average, and exactly the
        // shape that produces an occasional hitch nobody can reproduce.
        //
        // Retrying still matters -- a player can start a listen server later
        // in the session -- but twice a second finds it just as well, and the
        // install only has to beat the first weapon they buy.
        static std::chrono::steady_clock::time_point nextAttempt;
        const auto now = std::chrono::steady_clock::now();
        if (now < nextAttempt)
        {
            return;
        }
        nextAttempt = now + std::chrono::milliseconds{ 500 };
        TryInstall();
        return;
    }

    if (!s_enabled)
    {
        return;
    }

    // 28 Oct 2026: both Steam hooks call this again (steam_hook.cpp). On a
    // dedicated server the game server's hook does not run every frame (the
    // engine only runs the game server's Steam callbacks a few times a
    // second), so running only from there, as from 26 Oct, left the refund
    // list going out late and the REFUND buttons missing at the start of
    // rounds. Once per engine frame, whichever hook gets here first.
    if (s_globals)
    {
        static int s_lastFrame = -1;
        const int frame = s_globals->framecount;
        if (frame == s_lastFrame)
        {
            return;
        }
        s_lastFrame = frame;
    }

    ProcessKickQueue();

    SilentReload::ServerUpdate(); // 11 Dec 2026, silent_reload.h
    GrenadeSwap::ServerUpdate();  // 13 Dec 2026, grenade_swap.h

    UpdateGround();
    UpdateTeamItems();

    ForgetLostPurchases();

    if (!s_pending.empty())
    {
        ResolvePendingPurchases();
    }

    // throttled: this walks every tracked purchase and only sends anything when
    // the refundable set actually changes
    static std::chrono::steady_clock::time_point nextPush;
    if (auto now = std::chrono::steady_clock::now(); now >= nextPush)
    {
        nextPush = now + std::chrono::milliseconds{ 250 };
        PushRefundState();
    }
}

#include "refund_server_access.inc" // What other files use to reach the server through the refund (Refund::Server...)
} // namespace Refund

bool Refund_KickPlayer(uint64_t steamId, const char *reason)
{
    if (!s_enabled || !s_engine)
    {
        return false;
    }
    std::lock_guard lock{ s_kickMutex };
    s_kickQueue.push_back({ steamId, reason ? reason : "" });
    return true;
}
