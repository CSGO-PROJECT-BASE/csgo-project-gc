// this file sucks, don't scroll down!!! all you need to know is
// that this is the bridge betweem the game and ClientGC/ServerGC
#include "stdafx.h"
#include "steam_hook.h"
#include "appid.h"
#include "gc_client.h"
#include "gc_server.h"
#include "platform.h"
#if !defined(__APPLE__)
#include "refund.h" // windows listen server and linux dedicated server
#include "cs2_items.h" // Cs2Items::UpdateServer: CS2-mesh guns can be bought on the Linux servers
#endif
#include "composite_fix.h" // skin texture thread crash guard (Windows client only; empty elsewhere)
#include "client_stats_look.h" // the stats screen: blue body picture, weapon graph scale (Windows client only)
#include "client_progress.h" // scoreboard ratings and the end of match XP screen (2 Nov 2026)
#include "gc_lfp.h" // Looking to Play: lobby invites to listed players become launcher party invites (2 Nov 2026)
#include "client_winchance.h" // the round-end win chance graph (Windows client only; empty elsewhere)
#include "silent_reload.h" // CS2 silent reload: server half rides on the refund, client half here (11 Dec 2026)
#include "client_stickers.h" // free sticker placement (Windows client only; empty elsewhere)
#include "client_inventory_order.h" // the inventory's "Newest" sort by acquisition time (Windows client only)
#include "hotspot_sampler.h" // where the game spends a long GC message (Windows client only)
#include "client_so_index.h" // item lookups in the SO cache from an index (Windows client only)
#include "client_error_note.h" // the game's own fatal error message kept for the crash report (Windows client only)
#include "client_cache_limits.h" // the game's model and sound caches kept smaller (Windows client only)
#include "client_memory_map.h" // test only: what fills the game's memory (Windows client only)
#include "client_frame_bench.h" // test only: the FPS benchmark (Windows client only)
#if defined(CSGC_FPS_TEST)
#include "client_panorama_fps.h" // test build only: hidden FPS settings usable in the console
#endif
#include "client_fast_cores.h" // the main thread on the fastest cores (Windows client only)
#include "client_sound_device.h" // sound follows the Windows playback device (Windows client only)
#include "skin_refill.h" // the player's own skins put back after a texture reload (Windows client only)
#include "client_fast_sincos.h" // faster sines and cosines in two hot maths functions (3 Dec 2026)
#include "client_scope_size.h" // the sniper scope's frame kept as big as the screen (26 Dec 2026)
#if defined(CSGC_SCOPE_SIZE_TEST)
#include "client_test_scope_size.h" // test build only
#endif
#include "client_console_tidy.h" // settings the game saves but cannot read back, no longer saved (Windows client only)
#include "client_playerid.h" // the player-ID trace at most playerid_hz times a second (Windows client only)
#include "client_operation.h" // the operation pages: client.dll's active season from cs_operation (Windows client only)
#include "client_item_prewarm.h" // other players' skins and stickers made before first sight (Windows client only)
#include "skin_quality.h" // the player's skin composites lossless and properly mip-mapped (Windows client only)
#include "client_freeze_watch.h" // a dump when the game draws no frame for a while (Windows client only)
#include "client_movie_layers.h" // our own green screen and depth layers for filming (12 Dec 2026)
#include "client_paused_frames.h" // the picture work below kept going while a recording is paused (21 Dec 2026)
#include "client_clean_exit.h" // quitting ends the game before the stock material system tidy-up (21 Dec 2026)
#include "client_quit_timer.h" // a quit that hangs is ended once everything is saved (29 Dec 2026)
#include "client_held_map.h" // a map asked for right after a refusal is kept until that server is gone (25 Dec 2026)
#include "client_leftover_server.h" // this PC's own server stopped at the menu after a refused load (25 Dec 2026)
#include "client_tidy_and_highlights.h" // tier0 tidy-up on the main thread only, highlight scan once per playback (22 Dec 2026)
#if defined(CSGC_HITREG_PROBE)
#include "hitreg_probe.h" // bot hitreg test build only (-DCSGC_HITREG_PROBE=ON)
#endif
#include <chrono>
#include <string>
#include <unordered_map>
#include <funchook.h>

struct SteamNetworkingIdentity;

// defines STEAM_PRIVATE_API
#include <steam/steam_api_common.h>

#undef STEAM_PRIVATE_API // we need these public so we can proxy them
#define STEAM_PRIVATE_API(...) __VA_ARGS__

#include <steam/steam_api.h>
#include <steam/steam_gameserver.h>
#include <steam/isteamgamecoordinator.h>

// these should come after steam includes
#include "networking_client.h"
#include "networking_server.h"
#include "cloud_files.h" // C2: Steam Cloud answered locally, and its fake call results
#include "config.h"
#include "server_stats.h"

// UserStatsReceived_t fails with the new csgo appid, which causes gc callbacks to not run
// to work around this, spoof user stats requests when running under this appid specifically
// we also need to patch serverbrowser to allow for appids over 900...
static void CheckServerBrowserPatch()
{
    static bool attempted = false;

    if (attempted)
    {
        return;
    }

    attempted = true;

    if (AppId::IsOriginal())
    {
        // no need for this patch
        return;
    }

    if (!Platform::PatchServerBrowserAppId(AppId::GetOverride()))
    {
        Platform::Print("serverbrowser patch failed\n");
    }
    else
    {
        Platform::Print("serverbrowser patch succeeded\n");
    }
}

class GCMessageQueue
{
public:
    size_t Size() const
    {
        return m_messages.size();
    }

    // the next message's type, for the frame watch (FrameWatch); 0 when none
    uint32_t FrontType() const
    {
        return m_messages.empty() ? 0 : m_messages.front().type;
    }

    bool IsMessageAvailable(uint32_t &size)
    {
        if (m_messages.empty())
        {
            return false;
        }

        Message &message = m_messages.front();
        size = static_cast<uint32_t>(message.buffer.size());

        return true;
    }

    bool RetrieveMessage(uint32_t &type, void *buffer, uint32_t bufferSize, uint32_t &size)
    {
        if (m_messages.empty())
        {
            size = 0;
            return false;
        }

        Message &message = m_messages.front();
        type = message.type;
        size = static_cast<uint32_t>(message.buffer.size());

        if (bufferSize < message.buffer.size())
        {
            return false;
        }

        memcpy(buffer, message.buffer.data(), message.buffer.size());
        m_messages.pop();
        return true;
    }

    // S-H1, belt to the enqueue gate's braces: even on a logged-on server the
    // game can stop draining this queue (a hung frame, a map change, a client
    // that never runs the callback), and an unbounded queue behind a stalled
    // consumer is a leak with extra steps. Oldest first, because in a queue of
    // SO cache updates the newest ones are the truth.
    //
    // 7 Oct 2026: `capped` is false for the PLAYER'S game. The cap above is a
    // server setting (server_queue_max, 256 unless config.txt says otherwise)
    // but it was applied to the player's own queue as well, and that queue is
    // filled in one go each frame before the game reads any of it. Anything
    // that sends more than 256 messages at once -- opening a storage unit
    // with more than about 250 items in it, or the launcher adding that many
    // items while the game is running -- had its OLDEST messages thrown away,
    // so those items never showed up. The server's queue is capped as before.
    void AddMessage(uint32_t type, std::vector<uint8_t> &&buffer, bool capped = true)
    {
        int maxMessages = capped ? GetConfig().ServerQueueMax() : 0;
        if (maxMessages > 0)
        {
            while (m_messages.size() >= static_cast<size_t>(maxMessages))
            {
                m_messages.pop();
                g_serverStats.queueDrops.fetch_add(1, std::memory_order_relaxed);
            }
        }

        Message &dest = m_messages.emplace();
        dest.type = type;
        dest.buffer = std::move(buffer);
    }

private:
    struct Message
    {
        uint32_t type{};
        std::vector<uint8_t> buffer;
    };

    std::queue<Message> m_messages;
};

template<typename GC, typename Networking>
class GCWrapper final
{
public:
    template<typename... Args>
    GCWrapper(ISteamNetworkingMessages *networkingMessages, Args &&...args)
        : m_gc{ std::forward<Args>(args)... }
        , m_networking{ networkingMessages }
    {
    }

    GC m_gc;
    Networking m_networking;
    GCMessageQueue m_messageQueue;
};

// these are in file scope for networking, callbacks and gc server
// client connect/disconnect notifications
static GCWrapper<ClientGC, NetworkingClient> *s_clientGC;
static GCWrapper<ServerGC, NetworkingServer> *s_serverGC;

// silent_reload.h: straight to the networking worker (thread safe), not
// through the server GC's host events, which a dedicated server only drains
// a few times a second -- far too late for a reload's sounds.
void SilentReloadNetSend(uint64_t steamId, const void *data, uint32_t size)
{
    if (s_serverGC && steamId)
    {
        s_serverGC->m_networking.SendMessage(steamId, data, size);
    }
}

// S-H2: drops the not-logged-on hold (defined with the rest of the hold, above
// Hk_SteamGameServer_RunCallbacks) when the ServerGC it belongs to goes away
static void ClearLogonHold();

// S5: set once by SteamHookInstall. Only narrows behaviour when
// server_strip_client_proxies is on (S-H6). srcds and the client share one binary and
// the split is decided at runtime, so this is the only thing that knows which
// half of the code is allowed to exist in this process.
static bool s_dedicated;

// Compares an interface name with the ones we know.
template<size_t N>
inline bool InterfaceMatches(const char *name, const char (&compare)[N])
{
    size_t length = strlen(name);
    if (length != (N - 1))
    {
        return false;
    }

    // compare the full version
    if (!memcmp(name, compare, length))
    {
        return true; // matches
    }

    // compare the base name without the last 3 digits
    if (!memcmp(name, compare, length - 3))
    {
        Platform::Print("Got interface version %s, expecting %s\n", name, compare);
        return false; // not a match
    }

    return false; // not a match
}

// srcds has no client SteamAPI context, so the regular SteamNetworkingUtils()
// accessor returns null there; grab the interface from the gameserver pipe
static ISteamNetworkingUtils *GetGameServerNetworkingUtils()
{
    ISteamNetworkingUtils *utils = static_cast<ISteamNetworkingUtils *>(
        SteamInternal_FindOrCreateGameServerInterface(0, STEAMNETWORKINGUTILS_INTERFACE_VERSION));

    if (!utils)
    {
        utils = SteamNetworkingUtils();
    }

    return utils;
}

static void GnsDebugOutput(ESteamNetworkingSocketsDebugOutputType, const char *message)
{
    Platform::Print("GNS: %s\n", message);
}

#include "steam_hook_coordinator_proxy.inc" // ISteamGameCoordinator, the way every GC message comes in and goes out
#include "steam_hook_utils_proxy.inc" // ISteamUtils, the signature check
#include "steam_hook_user_stats_proxy.inc" // ISteamUserStats, and the stats Steam does not have
#include "steam_hook_game_server_proxy.inc" // ISteamGameServer
#include "steam_hook_user_proxy.inc" // ISteamUser
#include "steam_hook_matchmaking_proxies.inc" // ISteamMatchmakingServers, and ISteamMatchmaking for Looking to Play invites
#include "steam_hook_client_proxy.inc" // ISteamClient, which hands out all the proxies above
#include "steam_hook_callbacks.inc" // Steam callbacks and call results, the spoofed ones and the real ones
#include "steam_hook_frame_watch.inc" // The game's frames watched, and long GC messages and stalls written to the log
static void Hk_SteamAPI_RunCallbacks()
{
    // Profiling build only (profile.h): one frame boundary per engine frame,
    // and a zone per piece of work below. Nothing in a normal build.
    GC_FRAME();
    GC_ZONE("gc.steam.RunCallbacks");
    if (s_clientGC)
    {
        FrameWatch::Frame();
        ClientFreezeWatch::FrameDone(); // 5 Dec 2026
        ClientCleanExit::Update(); // 21 Dec 2026: puts its hook in once
        ClientTidyAndHighlights::Update(); // 22 Dec 2026: puts its hooks in once
    }

    // 21 Dec 2026 (client_paused_frames.h): while a recording is paused this
    // hook is not called, and the movie layers, stickers and charms, item
    // prewarm and bots' skins run from the drawn pictures instead. True only
    // in the run just after that (nothing drawn since): they are left out
    // once, so none runs twice in a row. Always false in normal play.
    const bool pictureWorkDone = ClientPausedFrames::SkipPictureWork();

    {
        GC_ZONE("gc.steam.OgRunCallbacks");
        Og_SteamAPI_RunCallbacks();
    }

    DeliverFakeCallResults();  // C2: cloud-file completions

#if !defined(__APPLE__)
    // 28 Oct 2026: called from this hook AND the game server's one below,
    // as before 26 Oct. The 26 Oct change ran it only from the game server's
    // hook on a dedicated server, but that hook does not run every frame, so
    // the refund list reached players late and REFUND buttons were missing at
    // the start of rounds. Refund::Update itself now does its work at most
    // once per engine frame, so being called from both costs nothing extra.
    {
        GC_ZONE("gc.refund.Update");
        Refund::Update();
    }
#endif

    // RESTORED 27 Sep 2026. Guards materialsystem.dll's skin (composite)
    // texture thread against a texture that was freed while still queued.
    // Without it the game dies inside materialsystem.dll a few seconds into
    // loading a map -- two of the three crash dumps from 26 Sep show exactly that.
    // It was in the old C:\CSGO Project\.dev\csgo_gc copy (8 Sep) and was
    // left behind when the GC moved here. Installs once, when
    // materialsystem.dll is loaded; does nothing on the Linux server.
    {
        GC_ZONE("gc.compositefix.Update");
        CompositeFix::Update();
    }

    // Our own movie layers for the Montage Maker (client_movie_layers.h,
    // 12 Dec 2026). Does nothing unless the launcher started this game for
    // filming and a recording is playing.
    {
        GC_ZONE("gc.movielayers.Update");
        if (!pictureWorkDone)
        {
            ClientMovieLayers::Update();
        }
    }

    // Scoreboard ratings and the end of match XP and rating screens
    // (client_progress.cpp, 2 Nov 2026).
    {
        GC_ZONE("gc.progress.Update");
        ClientProgress::Update();
    }

    // The round-end "Your Team's Win Chance" graph (client_winchance.cpp).
    {
        GC_ZONE("gc.winchance.Update");
        ClientWinChance::Update();
    }

    // Other players' silent reloads quieter and short-range (silent_reload.h,
    // 11 Dec 2026). Puts its sound hook in once. Since 13 Dec 2026 it also counts
    // the player's own running steps each frame for the radar's footstep ring.
    SilentReload::ClientUpdate();

    // The stats screen's body picture in blue and its weapon graph scaled to
    // the best weapon (client_stats_look.cpp).
    {
        GC_ZONE("gc.statslook.Update");
        ClientStatsLook::Update();
    }

    // Free sticker placement: placed stickers, the apply view and the
    // generated sticker models (client_stickers.cpp).
    {
        GC_ZONE("gc.stickers.Update");
        if (!pictureWorkDone)
        {
            ClientStickers::Update();
        }
    }

    // The in-game inventory's "Newest" sort, ranked by when the player got
    // each item instead of by item id (client_inventory_order.cpp).
    {
        GC_ZONE("gc.inventoryorder.Update");
        ClientInventoryOrder::Update();
    }

    // Item lookups in the SO cache answered from an index, not a walk over
    // every item: the black screen with big inventories (client_so_index.cpp,
    // 14 Nov 2026). Installs itself as soon as client.dll is loaded, before
    // the GC hands the game its inventory.
    {
        GC_ZONE("gc.soindex.Update");
        ClientSoIndex::Update();
    }

    // Five settings the game writes to config.cfg but refuses to read back
    // ("Unknown command" at every start) are no longer written
    // (client_console_tidy.cpp, 14 Nov 2026). Once, at start-up.
    {
        GC_ZONE("gc.consoletidy.Update");
        ClientConsoleTidy::Update();
    }

    // The game's own "Engine Error" message is written to cs_engine_error.txt
    // when the game stops itself, for the launcher's crash report
    // (client_error_note.cpp, 19 Nov 2026). Once, at start-up.
    ClientErrorNote::Update();

    // The game's model cache and sound cache held to model_cache_mb and
    // sound_cache_mb instead of 1024 MB and 256 MB, so the 32-bit game has
    // more room before it runs out (client_cache_limits.cpp, 2 Dec 2026).
    {
        GC_ZONE("gc.cachelimits.Update");
        ClientCacheLimits::Update();
        ClientLeftoverServer::Update(); // 25 Dec 2026
        ClientHeldMap::Update(); // 25 Dec 2026
    }

    // Test only, off unless "memory_map" "1": csgo_gc/memory_map.txt at each
    // new memory high, saying who asked for each big block
    // (client_memory_map.cpp, 2 Dec 2026).
    {
        GC_ZONE("gc.memorymap.Update");
        ClientMemoryMap::Update();
    }

    // Test only: the FPS benchmark (client_frame_bench.cpp, 2 Dec 2026). Times
    // every frame while the benchmark's own config has set cs_bench 1; one clock
    // read a frame otherwise.
    {
        GC_ZONE("gc.framebench.Update");
        FrameBench::Update();
    }
#if defined(CSGC_FPS_TEST)
    // Test build only (CSGC_FPS_TEST): the hidden threading and HUD settings
    // made usable in the console for the benchmark's sweep.
    ClientPanoramaFps::Update();
#endif

    // The main thread kept on the processor's fastest cores, once, a few
    // seconds in (client_fast_cores.cpp, 2 Dec 2026). "fast_cores" "0" turns it off.
    {
        GC_ZONE("gc.fastcores.Update");
        ClientFastCores::Update();
    }

    // The game's sound follows the Windows playback device (client_sound_device.cpp,
    // 22 Dec 2026). One number read a frame. "sound_device_follow" "0" turns it off.
    {
        GC_ZONE("gc.sounddevice.Update");
        ClientSoundDevice::Update();
    }

    // Six of the game's angle functions with faster sines and cosines, once
    // (client_fast_sincos.cpp, 3 Dec 2026). "fast_sincos" "0" turns it off.
    {
        GC_ZONE("gc.fastsincos.Update");
        ClientFastSinCos::Update();
    }

    ClientScopeSize::Update(); // the sniper scope's frame, "scope_size_fix" "0" turns it off (26 Dec 2026)
#if defined(CSGC_SCOPE_SIZE_TEST)
    ClientTestScopeSize::Update();
#endif

    // The player-ID trace run at most playerid_hz times a second instead of
    // every frame (client_playerid.cpp).
    {
        GC_ZONE("gc.playerid.Update");
        ClientPlayerId::Update();
    }

    // The operation pages: client.dll's active-season answer set to the
    // season inventory.txt's cs_operation block switches on
    // (client_operation.cpp).
    {
        GC_ZONE("gc.operation.Update");
        ClientOperation::Update();
    }

    // Other players' skins and sticker materials made in quiet moments,
    // before anyone sees them (client_item_prewarm.cpp, item_looks.h).
    {
        GC_ZONE("gc.itemprewarm.Update");
        if (!pictureWorkDone)
        {
            ClientItemPrewarm::Update();
        }
    }

    // The player's weapon-skin composites stored lossless and mip-mapped with
    // a proper filter (skin_quality.cpp, materialsystem.dll, same trigger as
    // the composite fix above).
    {
        GC_ZONE("gc.skinquality.Update");
        SkinQuality::Update();
    }

    // The player's own skins put back at once after a texture reload instead of
    // black until repainted (skin_refill.cpp, 22 Dec 2026).
    {
        GC_ZONE("gc.skinrefill.Update");
        SkinRefill::Update();
    }

    // A small dump in csgo_gc/freezes/ when the game draws no frame for
    // freeze_dump_seconds (client_freeze_watch.cpp, 5 Dec 2026). Once.
    ClientFreezeWatch::Update();

#if defined(CSGC_HITREG_PROBE)
    // Bot hitreg test build only: the client's own impact markers to a file.
    HitregProbe::Update();
#endif

    if (s_clientGC)
    {
        std::vector<EventData> events;
        {
            GC_ZONE("gc.host.Events");
            s_clientGC->m_gc.GetHostEvents(events);
        }

        // poll events
        bool runMicroTransactionResponse = false;

        for (EventData &event : events)
        {
            switch (static_cast<HostEvent>(event.type))
            {
            case HostEvent::Message:
                s_clientGC->m_messageQueue.AddMessage(static_cast<uint32_t>(event.id), std::move(event.buffer),
                    /*capped=*/false);
                break;

            case HostEvent::NetMessage:
                s_clientGC->m_networking.SendMessage(event.buffer.data(), static_cast<uint32_t>(event.buffer.size()));
                break;

            case HostEvent::MicroTransactionResponse:
                runMicroTransactionResponse = true;
                break;

            default:
                assert(false);
                break;
            }
        }

        // poll networking, throttled: polling GNS every frame contends with the
        // SDR service thread's lock (ThinkPingProbes) and can stall this thread
        static std::chrono::steady_clock::time_point s_nextClientPoll;
        if (auto now = std::chrono::steady_clock::now(); now >= s_nextClientPoll)
        {
            s_nextClientPoll = now + std::chrono::milliseconds{ 50 };
            GC_ZONE("gc.net.ClientUpdate");
            s_clientGC->m_networking.Update(&s_clientGC->m_gc);
        }

        // Phase 3 (flicker): publish "is there a game server to talk to" to the
        // GC worker, so it stops producing game-server copies of every SO delta
        // while the player is in the menu opening cases. Read and written on
        // this thread only; the worker sees it through an atomic.
        s_clientGC->m_gc.SetServerSessionActive(s_clientGC->m_networking.HasServerSession());

        // pick up items the launcher wrote to inventory.txt mid-session (admin
        // spawns, trades); the stat/parse runs on the GC worker thread
        //
        // B2: 500ms, not 2s. This poll is the ONLY launcher->game channel that
        // exists -- the GC has no socket of any kind -- so its period is a
        // straight addition to how long an admin grant takes to appear, and it
        // was the largest remaining term once the launcher's swallowed nudge
        // was fixed. What a tick actually costs: here, a steady_clock compare
        // and a queue post; on the worker, one last_write_time stat, which
        // short-circuits before the file is opened when the timestamp has not
        // moved. Four times as many of those is still nothing.
        static std::chrono::steady_clock::time_point s_nextInventoryRefresh;
        if (auto now = std::chrono::steady_clock::now(); now >= s_nextInventoryRefresh)
        {
            s_nextInventoryRefresh = now + std::chrono::milliseconds{ 500 };
            s_clientGC->m_gc.PostToGC(GCEvent::InventoryRefresh, 0, nullptr, 0);
        }

        // run client gc callbacks
        uint32_t messageSize;
        if (s_clientGC->m_messageQueue.IsMessageAvailable(messageSize))
        {
            GCMessageAvailable_t param{};
            param.m_nMessageSize = messageSize;
            const uint32_t messageType = s_clientGC->m_messageQueue.FrontType();
            const auto handing = std::chrono::steady_clock::now();
            HotspotSampler::Begin(); // 14 Nov 2026: samples the game while a message takes long
            {
                GC_ZONE("gc.steam.GCMessageCallback"); // the game's own SO-cache handling
                s_callbackHooks.RunCallback(false, GCMessageAvailable_t::k_iCallback, &param);
            }
            const double handledMs =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - handing).count();
            HotspotSampler::End(handledMs, messageType, messageSize);
            FrameWatch::GcHandled(messageType, messageSize, handledMs, s_clientGC->m_messageQueue.Size());
        }

        if (runMicroTransactionResponse)
        {
            Platform::Print("Running MicroTxnAuthorizationResponse_t\n");
            MicroTxnAuthorizationResponse_t response{};
            response.m_bAuthorized = 1; // only field the game cares about
            s_callbackHooks.RunCallback(false, MicroTxnAuthorizationResponse_t::k_iCallback, &response);
        }

        if (s_userStatsReceivedCallbacks.size())
        {
            for (UserStatsReceived_t &data : s_userStatsReceivedCallbacks)
            {
                s_callbackHooks.RunCallback(false, UserStatsReceived_t::k_iCallback, &data);
            }

            s_userStatsReceivedCallbacks.clear();
        }
    }
}

// S4: BLoggedOn() is an IPC round trip into the Steam client, and the pump
// below runs on EVERY engine frame -- 64 or 128 times a second, forever, to
// answer a question whose answer changes maybe twice in a server's lifetime.
// Cached for a second; a second of staleness on "are we logged on" costs
// nothing, because the queue behind it is drained the moment it flips.
//
// P-GC3: except while it is NOT logged on. Then the held welcome and every
// connecting player's cache wait on this answer (the S-H2 logon hold), and a
// one-second cache made them wait up to a second longer than the logon itself
// -- players on a freshly started listen server sat skinless for that long.
// Not logged on, it is asked ten times a second, which is still nothing next
// to the 64 or 128 frames it used to be asked on; logged on, once a second as
// before.
static bool CachedGameServerLoggedOn()
{
    static std::chrono::steady_clock::time_point s_checkedAt;
    static bool s_loggedOn;

    auto now = std::chrono::steady_clock::now();
    const auto recheckAfter = s_loggedOn ? std::chrono::milliseconds{ 1000 } : std::chrono::milliseconds{ 100 };
    if (now - s_checkedAt >= recheckAfter)
    {
        s_checkedAt = now;
        // null while the game server's Steam side is starting or shutting
        // down (a listen server being closed): read as "not logged on"
        ISteamGameServer *gameServer = SteamGameServer();
        s_loggedOn = gameServer && gameServer->BLoggedOn();
    }

    return s_loggedOn;
}

// S4: the one line an operator watches.
//
// Everything Appendix A needs to bucket a "my skins do not show" report is
// here: which clients are talking to us, how many handshakes never completed,
// how many caches were truncated at the 256-item cap, how many messages failed
// validation, how many were dropped by the rate limits, and how deep the
// not-logged-on queue is. One line a minute, so it can sit in a server log for
// a weekend and still be readable afterwards.
static void PrintServerStats()
{
    int interval = GetConfig().ServerStatsInterval();
    if (interval <= 0)
    {
        return;
    }

    static std::chrono::steady_clock::time_point s_nextPrint;

    auto now = std::chrono::steady_clock::now();
    if (now < s_nextPrint)
    {
        return;
    }

    s_nextPrint = now + std::chrono::seconds{ interval };

    Platform::Print("gc-server: clients=%u/%u pending=%u exhausted=%llu truncated=%llu "
                    "rejects=%llu dropped=%llu gifts_dropped=%llu queue=%u queue_dropped=%llu swept=%llu "
                    "voucher_failures=%llu\n",
        g_serverStats.gcClients.load(std::memory_order_relaxed),
        g_serverStats.sessionClients.load(std::memory_order_relaxed),
        g_serverStats.pendingHandshakes.load(std::memory_order_relaxed),
        static_cast<unsigned long long>(g_serverStats.handshakesExhausted.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(g_serverStats.cachesTruncated.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(g_serverStats.validationRejects.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(g_serverStats.budgetDrops.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(g_serverStats.giftDrops.load(std::memory_order_relaxed)),
        g_serverStats.queueDepth.load(std::memory_order_relaxed),
        static_cast<unsigned long long>(g_serverStats.queueDrops.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(g_serverStats.ghostsSwept.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(g_serverStats.voucherFailures.load(std::memory_order_relaxed)));
}

// S-H2: messages held while the gameserver is not logged on to Steam, delivered
// in arrival order the moment it is. Touched only from the game thread (the
// RunCallbacks hook and the proxy's destructor).
struct HeldGCMessage
{
    uint32_t type;
    std::vector<uint8_t> buffer;
};

static std::vector<HeldGCMessage> s_logonHold;
static size_t s_logonHoldBytes;

static void ClearLogonHold()
{
    // a hold belongs to the ServerGC that filled it: a cache from the last
    // match must not be delivered into the next one
    s_logonHold.clear();
    s_logonHold.shrink_to_fit();
    s_logonHoldBytes = 0;
}

// Runs our server side every time the game asks Steam for news.
static void Hk_SteamGameServer_RunCallbacks()
{
    GC_ZONE("gc.steam.ServerRunCallbacks"); // profiling build only
    Og_SteamGameServer_RunCallbacks();

#if !defined(__APPLE__)
    // 28 Oct 2026: always, see Hk_SteamAPI_RunCallbacks
    Refund::Update();
    // 7 Nov 2026: the buy fixes for CS2-mesh guns on the Linux dedicated
    // servers (cs2_items.h); does nothing after the first time, or on Windows
    Cs2Items::UpdateServer();
#endif

    if (s_serverGC)
    {
        // E2: host events are drained and dispatched UNCONDITIONALLY so
        // m_hostEvents can no longer grow unbounded while the server is not
        // logged on. Only the delivery of queued GC messages to the game (the
        // GCMessageAvailable callback) stays gated, mimicking a real GC being
        // unavailable until logon. A GSLT problem is now logged instead of silent.
        std::vector<EventData> events;
        s_serverGC->m_gc.GetHostEvents(events);

        // S-H1: the enqueue gate.
        //
        // E2 made the drain unconditional so m_hostEvents could not grow while
        // the server was not logged on -- but the drained payloads went
        // straight into m_messageQueue, which has no cap and whose DELIVERY is
        // still gated on BLoggedOn(). So a server with a broken or missing
        // GSLT that still accepts players accumulated every cache push and
        // every SO update forever: the leak moved one queue downstream, it did
        // not go away.
        //
        // S-H2 (2026-08): dropping outright was wrong, and it cost a player
        // their loadout. The gate's justification was "by the time the server
        // logs on, every client will have re-pushed its cache anyway (that is
        // what the connect handshake does)" -- but nothing in this GC re-pushes
        // it. A client sends its cache exactly once, from
        // ClientGC::HandleSOCacheRequest when the gameserver asks at connect,
        // and a listen server is typically NOT logged on for the first seconds
        // of its life, which is exactly when that push lands. The server then
        // ran the whole match with no inventory for that player, so every
        // loadout slot fell through to its generated base item: buying the
        // rifle5 wedge with an M4A4 equipped handed out the SCAR-20, and skins
        // silently did not apply. k_EMsgGCServerWelcome is dropped in the same
        // window and is never re-sent either (ServerGC::m_sentWelcome).
        //
        // So the connect-time messages are HELD instead of dropped, and handed
        // to the game the moment it logs on. The original anti-backlog concern
        // is answered by bounding the hold rather than by throwing the messages
        // away: the FIRST messages are the ones worth keeping (welcome, then
        // each client's cache), so the hold fills and then refuses -- it never
        // evicts, which would drop precisely the cache it exists to protect.
        const bool loggedOn = CachedGameServerLoggedOn();

        // Bounded hold for the not-logged-on window. Both caps are generous
        // for the real case (one welcome + one cache per connecting client)
        // and small enough that a server that never logs on cannot grow into
        // a leak.
        constexpr size_t MaxLogonHoldMessages = 64;
        constexpr size_t MaxLogonHoldBytes = 4 * 1024 * 1024;

        if (loggedOn && !s_logonHold.empty())
        {
            Platform::Print("ServerGC: logged on, delivering %zu message(s) held during logon (%zu bytes)\n",
                s_logonHold.size(), s_logonHoldBytes);

            for (HeldGCMessage &held : s_logonHold)
            {
                s_serverGC->m_messageQueue.AddMessage(held.type, std::move(held.buffer));
            }

            ClearLogonHold();
        }

        // poll events
        for (EventData &event : events)
        {
            switch ((HostEvent)event.type)
            {
            case HostEvent::Message:
                if (!loggedOn)
                {
                    if (s_logonHold.size() >= MaxLogonHoldMessages
                        || s_logonHoldBytes + event.buffer.size() > MaxLogonHoldBytes)
                    {
                        // hold is full: this one really is garbage
                        g_serverStats.queueDrops.fetch_add(1, std::memory_order_relaxed);
                        break;
                    }

                    s_logonHoldBytes += event.buffer.size();
                    HeldGCMessage &held = s_logonHold.emplace_back();
                    held.type = (uint32_t)event.id;
                    held.buffer = std::move(event.buffer);
                    break;
                }
                s_serverGC->m_messageQueue.AddMessage((uint32_t)event.id, std::move(event.buffer));
                break;

            case HostEvent::NetMessage:
                // event.id is the full 64 bit recipient steam id, don't truncate it
                s_serverGC->m_networking.SendMessage(event.id, event.buffer.data(), static_cast<uint32_t>(event.buffer.size()));
                break;

            default:
                assert(false);
                break;
            }
        }

        g_serverStats.queueDepth.store(static_cast<uint32_t>(s_serverGC->m_messageQueue.Size()),
            std::memory_order_relaxed);
        PrintServerStats();

        // only surface gc messages to the game when logged on as an attempt to
        // more accurately mimic real gc behaviour
        // FIXME: does csgo handle CMsgConnectionStatus?
        if (!loggedOn)
        {
            static std::chrono::steady_clock::time_point s_nextLogonWarning;
            if (auto now = std::chrono::steady_clock::now(); now >= s_nextLogonWarning)
            {
                s_nextLogonWarning = now + std::chrono::minutes{ 1 };
                Platform::Print("ServerGC: not logged on to Steam (GSLT problem?) - %zu gc message(s) "
                                "held, %llu dropped over the cap; players on this server have no "
                                "skins or loadouts until the server logs on\n",
                    s_logonHold.size(),
                    static_cast<unsigned long long>(g_serverStats.queueDrops.load(std::memory_order_relaxed)));
            }
            return;
        }

        // run server gc callbacks
        uint32_t messageSize;
        if (s_serverGC->m_messageQueue.IsMessageAvailable(messageSize))
        {
            GCMessageAvailable_t param{};
            param.m_nMessageSize = messageSize;
            s_callbackHooks.RunCallback(true, GCMessageAvailable_t::k_iCallback, &param);
        }

        // note: gc networking is polled on its own worker thread, never here
    }
}

// shows a message box and exits on failure
static void HookCreate(const char *name, void *target, void *hook, void **bridge)
{
    funchook_t *funchook = funchook_create();
    if (!funchook)
    {
        // unlikely (only allocates) but check anyway
        Platform::Error("funchook_create failed for %s", name);
    }

    void *temp = target;
    int result = funchook_prepare(funchook, &temp, hook);
    if (result != 0)
    {
        Platform::Error("funchook_prepare failed for %s: %s", name, funchook_error_message(funchook));
    }

    *bridge = temp;

    result = funchook_install(funchook, 0);
    if (result != 0)
    {
        Platform::Error("funchook_install failed for %s: %s", name, funchook_error_message(funchook));
    }
}

#define INLINE_HOOK(a) HookCreate(#a, reinterpret_cast<void *>(a), reinterpret_cast<void *>(Hk_##a), reinterpret_cast<void **>(&Og_##a));

static bool InitializeSteamAPI(bool dedicated)
{
    if (dedicated)
    {
        return SteamGameServer_Init(0, 0, STEAMGAMESERVER_QUERY_PORT_SHARED, eServerModeNoAuthentication, "1.38.8.1");
    }
    else
    {
        return SteamAPI_Init();
    }
}

static void ShutdownSteamAPI(bool dedicated)
{
    if (dedicated)
    {
        SteamGameServer_Shutdown();
    }
    else
    {
        SteamAPI_Shutdown();
    }
}

void SteamHookInstall(bool dedicated)
{
    s_dedicated = dedicated;

    // S-H6: says, in the log, which of the two behaviours this process is
    // running. Without it "the server stopped letting people in" and "the
    // server is running last week's binary" look identical from the console.
    Platform::Print("csgo_gc: role=%s, client-side steam proxies %s\n",
        dedicated ? "server" : "client",
        (dedicated && GetConfig().ServerStripClientProxies())
            ? "STRIPPED (server_strip_client_proxies 1)"
            : "installed");

    // thanks valve for ruining my life
    AppId::Init();

    // no need to write steam_appid.txt, the env var takes precedence
    Platform::SetEnvVar("SteamAppId", std::to_string(AppId::GetOverride()).c_str());

    // this is bit of a clusterfuck
    if (!InitializeSteamAPI(dedicated))
    {
        // 25 Oct 2026: the old last line told players to launch "app %u"
        // through Steam once, which is not what fixes this. What does: Steam
        // running and signed in, and CS:GO in their Steam library. #guides in
        // the Discord has the walk-through for anyone still stuck.
        Platform::Error("Steam could not be started for CS:GO Project. Please try the following:\n"
                        "- Make sure Steam is running and you are signed in.\n"
                        "- Make sure CS:GO is in your Steam library.\n"  // 8 Nov 2026: CS:GO only, no "Counter-Strike 2"
                        "- Restart Steam and try again.\n"
                        "\n"
                        "Still stuck? Check #guides in the CS:GO Project Discord.");
    }

    uint8_t steamClientPath[4096]; // NOTE: text encoding stored depends on the platform (wchar_t on windows)
    if (!Platform::SteamClientPath(steamClientPath, sizeof(steamClientPath)))
    {
        Platform::Error("Could not get steamclient module path");
    }

    // decrement reference count
    ShutdownSteamAPI(dedicated);

    // load steamclient
    void *CreateInterface = Platform::SteamClientFactory(steamClientPath);
    if (!CreateInterface)
    {
        Platform::Error("Could not get steamclient factory");
    }

    INLINE_HOOK(CreateInterface);

    // steam api hooks for gc callbacks
    //
    // S5: the REGISTER/UNREGISTER hooks stay on both sides. srcds registers its
    // GC callbacks through exactly these functions -- gameserver callbacks are
    // the same CCallbackBase with k_ECallbackFlagsGameServer set, dispatched by
    // CallbackHooks::RunCallback(server=true) -- so stripping them on a
    // dedicated server would silently stop every GC message reaching the game.
    // That was worth checking before touching anything here, and it is why the
    // work order said "if in doubt strip only the pump hook".
    INLINE_HOOK(SteamAPI_RegisterCallback);
    INLINE_HOOK(SteamAPI_UnregisterCallback);
    // C2: the call-result pair, for the cloud-file completions
    INLINE_HOOK(SteamAPI_RegisterCallResult);
    INLINE_HOOK(SteamAPI_UnregisterCallResult);

    // S-H6: same switch. Skipping the client pump on srcds was part of the
    // same tidy-up; it goes back with the rest of it so there is one thing to
    // turn on or off, not two.
    if (!dedicated || !GetConfig().ServerStripClientProxies())
    {
        // The CLIENT pump drains s_clientGC (never constructed on a server),
        // polls the client networking and re-reads inventory.txt, so on paper
        // a dedicated server has no use for it. Left installed anyway unless
        // the switch says otherwise: the body is already guarded by
        // "if (s_clientGC)" and costs a null check per frame, which is a
        // cheaper price than another difference between what the two roles
        // run.
        INLINE_HOOK(SteamAPI_RunCallbacks);
    }

    INLINE_HOOK(SteamGameServer_RunCallbacks);
}
