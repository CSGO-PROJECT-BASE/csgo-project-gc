// Reads config.txt (all switches) and holds the fixed case odds table. This
// file lists what other files may use from config.cpp.

#pragma once

#include "gc_const_csgo.h"
#include "item_schema.h" // rarity constants

struct RarityWeight
{
    uint32_t rarity;
    float weight;
};

// for Platform::Print calls
enum LogOutput
{
    LogOutputNone, // don't output anything
    LogOutputConsole, // game console
    LogOutputFile // game console and gc_log.txt
};

class GCConfig
{
public:
    GCConfig();

    // options used by platform layer (bruh)
    LogOutput GetLogOutput() const { return m_logOutput; }

    // 14 Nov 2026: whether the GC's own lines also go to the in-game console
    // on the Windows game. Off by default -- they all go to gc_log.txt, and
    // only the lines meant for the player (Platform::Tell) reach the console.
    // "log_console" "1" brings the old, very busy console back for testing.
    bool LogConsole() const { return m_logConsole; }

    // options used by steam hook
    uint32_t AppIdOverride() const { return m_appIdOverride; }
    bool ShowCsgoGCServersOnly() const { return m_showCsgoGCServersOnly; }

    RankId CompetitiveRank() const { return m_competitiveRank; }
    int CompetitiveWins() const { return m_competitiveWins; }
    RankId WingmanRank() const { return m_wingmanRank; }
    int WingmanWins() const { return m_wingmanWins; }
    DangerZoneRankId DangerZoneRank() const { return m_dangerZoneRank; }
    int DangerZoneWins() const { return m_dangerZoneWins; }

    bool DestroyUsedItems() const { return m_destroyUsedItems; }

    // The in-process weapon refund (refund.cpp). It hooks the server library's
    // vtables, which is the one thing in this DLL that can take the whole
    // server down if a slot is wrong on some build -- so it has an off switch
    // an operator can flip without a rebuild: "refund_enabled" "0".
    bool RefundEnabled() const { return m_refundEnabled; }

    // The buy period refund.cpp falls back to, in seconds from the end of
    // freeze time, when it cannot read mp_buytime off the server's own cvar
    // (a layout it could not calibrate, a build that renamed it). Refunds used
    // to shrink to the freeze period in that case -- "refunds limited to the
    // freeze period" in the console -- which read as the feature being half
    // broken. 20 is the competitive default; "refund_buytime" "20".
    float RefundBuyTime() const { return m_refundBuyTime; }

    // The buy menu's list of weapons you and your teammates dropped in spawn,
    // and picking one up from it (the "ground pickup" section of refund.cpp).
    // It rides on the refund's hooks, so it is off whenever the refund is.
    // Its own off switch: "ground_pickup_enabled" "0".
    bool GroundPickupEnabled() const { return m_groundPickupEnabled; }

    // CS2 extras (the "CS2 extras" section of refund.cpp). Both ride on the
    // refund's hooks, so both are off whenever the refund is.
    //
    // The jumping icon in the kill feed for a kill made in the air:
    // "inair_kill_icon" "0" turns it off.
    bool InAirKillIcon() const { return m_inAirKillIcon; }

    // CS2-style silent reload (silent_reload.cpp, 11 Dec 2026). Read on the
    // SERVER only: the players' games are sent the sound numbers with every
    // silent reload, so nothing here on a player's PC changes what they hear.
    // "silent_reload" "0" turns it off. "silent_reload_hold": how long R must
    // be held before the reload turns silent (seconds). "silent_reload_time":
    // how many times the normal reload a silent one takes (CS2 is about 1.9).
    // "silent_reload_volume": its sounds' volume (0 to 1).
    // "silent_reload_soundlevel": the loudest they may be, in dB (the game's
    // reload sounds are 65; 55 makes them fade out in a third of the
    // distance). "silent_reload_radius":
    // players further away than this (game units) are not sent them at all.
    // "silent_reload_log" "0" silences the line per silent reload.
    bool SilentReloadEnabled() const { return m_silentReload; }
    float SilentReloadHold() const { return m_silentReloadHold; }
    float SilentReloadTime() const { return m_silentReloadTime; }
    float SilentReloadVolume() const { return m_silentReloadVolume; }
    int SilentReloadSoundLevel() const { return m_silentReloadSoundLevel; }
    float SilentReloadRadius() const { return m_silentReloadRadius; }
    bool SilentReloadLog() const { return m_silentReloadLog; }

    // A grenade let go and then swapped away from inside its 0.1 second
    // throw is still thrown, like CS2 (grenade_swap.cpp, 13 Dec 2026). Read
    // on the SERVER only. "grenade_swap_throw" "0" turns it off,
    // "grenade_swap_log" "0" silences the line per saved throw.
    bool GrenadeSwapThrow() const { return m_grenadeSwapThrow; }
    bool GrenadeSwapLog() const { return m_grenadeSwapLog; }

    // --- server: inventory vouchers (voucher.h) ------------------------------
    //
    // The shared secret the host signs inventories with. Set on a GAME SERVER
    // only ("voucher_secret" "<the hex the host printed>"); a player's client
    // never needs it and must never have it. Empty means the server cannot
    // check vouchers at all and voucher_mode behaves as 0.
    const std::string &VoucherSecret() const { return m_voucherSecret; }

    // What the server does with a client whose equipped items are not
    // covered by a valid voucher:
    //   0  off: take the cache as before (no checks at all)
    //   1  log: take it, log every failure   -- the rollout setting
    //   2  strip: hold back the items the voucher does not cover (the rest of
    //            the loadout still goes through), so those show as defaults
    //   3  kick: strip, and kick the player off the server once the join
    //            grace (voucher_kick_grace) has passed
    //
    // A held-back cache is kept and re-checked the moment a better voucher
    // arrives (ServerGC::ReplayHeldCache), so a voucher that is merely late
    // costs a log line rather than a player's skins for the match.
    // Default 1, so a server whose players are still on old launchers keeps
    // working while the log shows who has not updated.
    int VoucherMode() const { return m_voucherSecret.empty() ? 0 : m_voucherMode; }
    // How long past its stamped expiry a voucher is still accepted, and how
    // long after a client's first message mode 3 waits before kicking it.
    // Both exist so a host hiccup costs a log line instead of everyone's
    // skins -- see ServerGC::HandleVoucher and ::VoucherFailed.
    int VoucherExpiryGrace() const { return m_voucherExpiryGrace; }
    int VoucherKickGrace() const { return m_voucherKickGrace; }

    // C2: answer Steam Cloud from csgo_gc/cloud/ on the client, so the game
    // can save the files it keeps there (the weapon-shuffle lists above all).
    // The real cloud refuses every write under the override app id.
    // "cloud_files_local" "0" hands the interface back to Steam untouched.
    bool CloudFilesLocal() const { return m_cloudFilesLocal; }

    // "stickers_enabled" "0" leaves the free sticker placement hooks out
    // (client_stickers.cpp), so the game draws every sticker its own way
    // (at the stock spots): the off switch, should the placed stickers ever
    // give a player trouble. On by default.
    bool StickersEnabled() const { return m_stickersEnabled; }

    // Engine perf (24 Oct 2026): how many times a second the game may run the
    // player-ID trace (C_CSPlayer::UpdateIDTarget, client_playerid.cpp), which
    // it otherwise runs every frame at ~7% of the game thread. Default 60
    // (the name label lags the crosshair by at most ~17 ms); "playerid_hz" "0"
    // leaves it to the game. Values from 1 to 19 are raised to 20, anything
    // above 1000 lowered to 1000.
    int PlayerIdHz() const { return m_playerIdHz; }

    // Engine perf (24 Oct 2026, client_item_prewarm.cpp): other players'
    // skins and sticker materials made in quiet moments before anyone sees
    // them, from the looks the server passes on (item_looks.h).
    //
    // OFF BY DEFAULT SINCE 19 NOV 2026: "item_prewarm" "1" turns it on. It
    // was running the game out of memory. The game is a 32-bit program with
    // 4 GB of room at most, and this made up to 192 skins a map (176 to 192
    // in the two games of 15 Nov) and kept every one, with the textures
    // each is built from, until the map ended. Two crash files from 7 and
    // 14 Nov both end in the game's own "OUT OF MEMORY" with 3,979 and
    // 4,011 MB of that room in use (the allocation that failed was a
    // texture both times). Players saw it as the game closing in the
    // middle of a match (Windows code 0xC0000409), 1 in 4 of the times a
    // game closed during a match , and three to four times
    // as often in 5v5 as in Wingman. Off, a skin is made the first time its
    // gun is seen, as the game always did. See client_error_note.cpp for
    // the memory figures now written to gc_log.txt.
    //
    // ON AGAIN SINCE 5 DEC 2026, per side: only each player's items for the
    // side they are on, let go at halftime and at the end of the map, and
    // nothing more made under 700 MB of free memory (client_item_prewarm.h).
    bool ItemPrewarm() const { return m_itemPrewarm; }

    // The in-game "Newest" sort by acquisition time (20 Oct 2026,
    // client_inventory_order.cpp). On by default; "inventory_order" "0"
    // leaves the game's own order (by item id). Added 14 Nov 2026 so the
    // black screen with big inventories can be measured with and without it.
    bool InventoryOrder() const { return m_inventoryOrder; }

    // Item lookups in the game's SO cache from an index instead of a walk
    // over every item (14 Nov 2026, client_so_index.cpp): the fix for the
    // long black screen with big inventories. On by default; "so_index" "0"
    // leaves the game's own walk.
    bool SoIndex() const { return m_soIndex; }

    // Skin quality (31 Oct 2026, skin_quality.cpp, docs/SKIN_QUALITY.md).
    // "skins_lossless": the player's own weapon-skin composites (1024 and
    // up) stored as uncompressed BGRA8888 instead of the fast runtime DXT5:
    // 0 off, 1 the diffuse map when gpu_mem_level is above Low (default), 2
    // every map, no memory gate. "skins_mip_filter" "1" (default) makes every
    // composite's mip chain with a Kaiser filter in linear light instead of
    // the game's box filter in sRGB space; "skins_mip_linear" "1" (default)
    // filters the diffuse in linear light, which keeps the mips as bright and
    // saturated as the full-size composite (the game's chain darkens and
    // desaturates them), "0" filters in the game's own sRGB space for the
    // Kaiser sharpness without that change in look; "skins_mip_sharpen" is
    // the unsharp amount on the diffuse's mips 1-3 (default 0.3, 0 off, above
    // 1 rings).
    // "skins_dump_composites" "1" writes the first 64 chains to
    // csgo_gc/composites/ as TGA for an offline look (test only).
    // "skins_lossless_max" (1 Dec 2026): the biggest composite stored
    // lossless, 1024 (default) or 2048. A 2048 lossless composite keeps about
    // 21 MB in the game's memory against about 5 MB as DXT5, and the game is a
    // 32-bit program that was running out of memory, so 2048s stay DXT5 (with
    // the sharper mips) unless this is 2048.
    int SkinsLossless() const { return m_skinsLossless; }
    int SkinsLosslessMax() const { return m_skinsLosslessMax; }
    // The game's model cache and sound cache limits in MB (2 Dec 2026,
    // client_cache_limits.cpp). 0 leaves the game's own limit (1024 MB for
    // models, 255 MB for sounds, as its own log line reads). Models default to 0: a smaller limit made
    // the cache throw out model data the engine was still using, which
    // crashed the game. Sounds default to 255, the game's own figure (22 Dec
    // 2026; it was 300 from 18 Dec and 128 before, which ran full a few minutes
    // into a match; with sounds given back at the menu a match holds about
    // 110 to 140 MB),
    // only ever lowered once the GC has fixed the engine's sound evictor (see
    // client_cache_limits.h).
    int ModelCacheMb() const { return m_modelCacheMb; }
    int SoundCacheMb() const { return m_soundCacheMb; }
    // 20 Dec 2026 (client_sound_shed.h): when the game has less than
    // SoundCacheShortFreeMb of its 4 GB free, the sound cache gives memory
    // back, a little at a time, down to SoundCacheShortMb, and gets its full
    // limit again once there is room. 0 free turns it off.
    int SoundCacheShortMb() const { return m_soundCacheShortMb; }
    int SoundCacheShortFreeMb() const { return m_soundCacheShortFreeMb; }
    // 22 Dec 2026 (client_sound_shed.h): back at the main menu after a match
    // the sound cache is brought down to this many MB, oldest sounds first.
    // 0 turns it off. Needs flush_models_at_menu on: it runs with that clear.
    int SoundCacheMenuMb() const { return m_soundCacheMenuMb; }
    // Test only (2 Dec 2026, client_memory_map.cpp): write
    // csgo_gc/memory_map.txt at each new memory high, with who asked for
    // each big block.
    bool MemoryMap() const { return m_memoryMap; }
    // 21 Dec 2026 (client_clean_exit.h): quitting ends the game itself once
    // everything is saved, before the stock material system tidy-up that can
    // crash. "clean_exit" "0" puts the stock shut down back.
    bool CleanExit() const { return m_cleanExit; }
    // 29 Dec 2026 (client_quit_timer.h): a quit that is still closing 5
    // seconds after everything is saved is ended. Only with "quit_timer" "1"
    // in config.txt; 0 or no line is off, with its wait for the last writes.
    bool QuitTimer() const { return m_quitTimer; }
    // 22 Dec 2026 (client_texture_reload_room.h): when the game loads every
    // texture again in a match (texture detail, screen size, window mode),
    // each texture's spare copy is released at once instead of all of them
    // being kept until the reload is over, which filled the game's 4 GB.
    // "texture_reload_room" "0" puts the stock behaviour back.
    bool TextureReloadRoom() const { return m_textureReloadRoom; }
    // 22 Dec 2026 (client_cache_limits_no_restore_at_load.inc): when the
    // graphics card's contents are restored in a match (screen size or window
    // mode changed), false leaves each model to be read when next drawn
    // instead of reading every known model in at once (264 MB measured).
    bool ModelRestoreInMatch() const { return m_modelRestoreInMatch; }
    // 22 Dec 2026 (client_tidy_and_highlights.h): only the main thread tidies
    // tier0's small-piece store (a tidy-up on panorama's small thread closed
    // the game), and a recording's highlight scan runs once per playback.
    bool TidyMainThreadOnly() const { return m_tidyMainThreadOnly; }
    bool HighlightScanOnce() const { return m_highlightScanOnce; }
    // 22 Dec 2026 (client_error_note.cpp): the listener for the game's own
    // fatal error message starts when the GC loads, before the engine, not
    // at the first frame. "early_error_note" "0" puts the first-frame start back.
    bool EarlyErrorNote() const { return m_earlyErrorNote; }
    // 22 Dec 2026 (networking_client.cpp, gc_link_rules.h): once the player
    // has left every game server, a game server's link request is turned
    // down at once and any link still open is closed by us, instead of being
    // left for Steam to time out at the menu. "gc_link_tidy" "0" puts the
    // old behaviour back.
    bool GcLinkTidy() const { return m_gcLinkTidy; }
    // 20 Dec 2026 (client_queued_buffers.h): MB set aside for each of the
    // multi-core renderer's four drawing buffers. The engine's own is 16.
    // 0 or 16 leaves it alone.
    int QueuedBuffersMb() const { return m_queuedBuffersMb; }
    // Models loaded only when first needed instead of all at map load
    // (2 Dec 2026, client_cache_limits.cpp): 1 (the default) sets the
    // engine's hidden mod_forcedata, mod_touchalldata and mod_forcetouchdata
    // to 0; 2 also mod_lock_mdls_on_load and mod_lock_meshes_on_load, which
    // crashed the game once the model cache was full, so do not use 2.
    // 0 is the old way.
    int ModelsOnDemand() const { return m_modelsOnDemand; }
    // 6 Dec 2026, client_cache_limits.cpp: 0 (the default) stops the engine
    // reading every precached model in full when a map loads (its own
    // TouchAllData pass, which ignores mod_forcetouchdata in this build), so
    // a model is read when it is first drawn. 1 is the game's own way.
    bool TouchModelsAtLoad() const { return m_touchModelsAtLoad; }
    // Test only: the engine's hidden mem_force_flush set to 1 (the model
    // cache throws out everything unlocked on every add), the worst case for
    // models_on_demand.
    bool ModelFlushTest() const { return m_modelFlushTest; }
    // Seconds the game must sit at the main menu, with a match played since
    // the last time, before the GC throws all model data out once (the
    // engine's r_flushlod), so the next match starts without what earlier
    // maps left behind. Never during a match (6 Dec 2026; during a match it
    // took the map's baked lighting away, froze and crashed the game).
    // client_cache_limits.cpp. 0 turns it off. The old
    // "flush_models_after_map" is no longer read.
    int FlushModelsAtMenu() const { return m_flushModelsAtMenu; }
    // Picture loading turned on again at the main menu when a map load that
    // did not finish left it paused (metal gloves, 24 Dec 2026).
    // client_cache_limits_menu_flush.inc. 0 turns it off.
    bool EndPicturePauseAtMenu() const { return m_endPicturePauseAtMenu; }
    // This PC's own server stopped at the main menu when a refused load left
    // it running, so the next map does not stick on the loading screen
    // (25 Dec 2026, client_leftover_server.cpp). 0 turns it off.
    bool StopLeftoverServer() const { return m_stopLeftoverServer; }
    // MB of the game's address space held back as a safety net and handed to
    // the game when its free memory is left only in small pieces (9 Dec 2026,
    // client_error_note.cpp). 0 turns it off.
    int MemorySafetyNetMb() const { return m_memorySafetyNetMb; }
    // The game's main thread kept on the processor's fastest cores: Intel's
    // fast cores, AMD X3D's half with the big cache (2 Dec 2026,
    // client_fast_cores.cpp). Nothing changes on a processor whose cores are
    // all alike.
    bool FastCores() const { return m_fastCores; }
    // 22 Dec 2026 (client_sound_device.h): the game's sound follows the
    // Windows playback device when the default moves to another device,
    // through the engine's own sound restart. A device that goes away is
    // left to the engine, which restarts its sound by itself for that.
    // "sound_device_follow" "0" puts the stock behaviour back.
    bool SoundDeviceFollow() const { return m_soundDeviceFollow; }
    // 22 Dec 2026 (client_fps_measure.h): how the game runs on this PC, one
    // line a map for the launcher. 1 (default) only when the launcher says
    // the player shares it, 0 never, 2 as 1 and times itself (tests only).
    int FpsReport() const { return m_fpsReport; }

    // The player's own skins put back from a copy on disk after a texture reload
    // (skin_refill.cpp, 22 Dec 2026). 1 on (default), 0 the game's own way (black until repainted).
    bool SkinRefill() const { return m_skinRefill; }
    // The game's AngleQuaternion and AngleMatrix swapped for copies with faster
    // sines and cosines and the same results (3 Dec 2026, client_fast_sincos.cpp).
    bool FastSinCos() const { return m_fastSinCos; }
    // The sniper scope's frame kept as big as the screen (26 Dec 2026, client_scope_size.cpp).
    // Read once at game start. 1 on (default), 0 the game's own way.
    bool ScopeSizeFix() const { return m_scopeSizeFix; }
    // The first shot's effects made ready when the map has loaded (30 Dec 2026, client_first_shot_ready.cpp).
    // Read once at game start. 0 off (default until tested), 1 on, 2 for tests, one by one with log lines.
    int FirstShotReady() const { return m_firstShotReady; }
    // Panorama (menus and HUD) frame cap: panorama_max_fps set to this when
    // above 0 (3 Dec 2026, client_panorama_fps.cpp). 0 leaves the game's own.
    int PanoramaMaxFps() const { return m_panoramaMaxFps; }
    bool SkinsMipFilter() const { return m_skinsMipFilter; }
    // 5 Dec 2026 (the freezes when a player joins or a round starts): the
    // biggest composite our filter makes the mips for; bigger ones get the
    // game's own fast filter. 512, 1024 (default) or 2048.
    int SkinsMipMax() const { return m_skinsMipMax; }
    // ...and how many milliseconds of our filter a second at most. In a
    // burst of composites the rest get the game's own filter. 0 = no limit.
    int SkinsMipBudgetMs() const { return m_skinsMipBudgetMs; }
    // ...and how many extra threads share each skin's filter work (5 Dec
    // 2026, composite_mips.cpp): -1 automatic (half the processor's threads
    // less one, at most 3), 0 only the game's composite thread, up to 7.
    int SkinsMipThreads() const { return m_skinsMipThreads; }
    // A small dump in csgo_gc/freezes/ when the game has drawn no frame for
    // this many seconds (client_freeze_watch.cpp). 0 = off.
    int FreezeDumpSeconds() const { return m_freezeDumpSeconds; }
    bool SkinsMipLinear() const { return m_skinsMipLinear; }
    float SkinsMipSharpen() const { return m_skinsMipSharpen; }
    bool SkinsDumpComposites() const { return m_skinsDumpComposites; }
    // Skin reuse (6 Dec 2026, composite_fix.cpp): a finished skin that no gun
    // holds any more is kept for the next gun with the same look instead of
    // being freed and painted again. "skins_reuse" 1 on (default), 0 off;
    // "skins_reuse_keep" how many may be kept (default 128, 0 to 256);
    // "skins_reuse_mb" about how much memory they may hold (default 192).
    bool SkinsReuse() const { return m_skinsReuse; }
    int SkinsReuseKeep() const { return m_skinsReuseKeep; }
    int SkinsReuseMb() const { return m_skinsReuseMb; }

    // CS2-mesh skins (26 Oct 2026, client_stickers.cpp "overlay"): a paint
    // kit whose items_game entry names a "cs2_overlay_model" has that model
    // (e.g. AK-47 | AUTOEXEC's holographic glitter) drawn over the gun in
    // first person. On by default; "cs2_overlays" "0" leaves it out.
    bool Cs2Overlays() const { return m_cs2Overlays; }

    // Bot hitreg test only (hitreg_probe.cpp, built only with
    // -DCSGC_HITREG_PROBE=ON): "hitreg_probe" "1" logs the client's own
    // bullet impact markers to csgo_gc/hitreg_probe.tsv. Read only in that
    // build.
    bool HitregProbe() const { return m_hitregProbe; }

    // How long a newly acquired item keeps its "new" tag before the GC retires
    // it on the player's behalf. 0 (the default) means never: the tag stays
    // until the client drops it, which is what a player wants from it.
    //
    // This exists because the tag was, for a while, the prime suspect for items
    // that could not be put into a storage unit or a trade-up contract. It was
    // not -- see Inventory::NormalizePaintedItem -- so nothing needs the tag
    // retired and the default is off. Kept dormant as the one lever available
    // if a client build ever does gate on it.
    int NewItemAcknowledgeSeconds() const { return m_newItemAcknowledgeSeconds; }

    // --- dedicated server limits (S1/S2/S4) -------------------------------
    //
    // Every one of these only does anything on a game server, and every one is
    // a CEILING, not a target: a legitimate client sends a cache push, a few
    // equips and the odd gift, which is nowhere near any of them. They exist so
    // that one hostile or broken client cannot pin the GC worker, flood the
    // console or grow the message queue until srcds dies -- and they are
    // config keys rather than constants so an operator can retune a busy
    // server without a rebuild.
    //
    // Keys live at the TOP LEVEL of config.txt (the parser silently ignores
    // anything nested inside an outer "config" block).

    // Inbound messages per second per client, averaged over a sliding second.
    // 0 disables the limit.
    int ServerClientMessageBudget() const { return m_serverClientMessageBudget; }

    // Inbound bytes per second per client. 0 disables the limit.
    int ServerClientByteBudget() const { return m_serverClientByteBudget; }

    // Gift requests + deliveries per minute per sender. A gift delivery fans
    // out to every other client on the server, so this is the one message
    // where a single sender costs everyone (S-H2). 0 disables the limit.
    int ServerGiftBudget() const { return m_serverGiftBudget; }

    // Hard cap on GC messages queued for a game that cannot receive them
    // (S-H1). Oldest are dropped past this.
    int ServerQueueMax() const { return m_serverQueueMax; }

    // Seconds between the one-line aggregate the operator watches. 0 = off.
    int ServerStatsInterval() const { return m_serverStatsInterval; }

    // Seconds between the ghost-client sweep (S-H4). 0 = off.
    int ServerSweepInterval() const { return m_serverSweepInterval; }

    // S5 / S-H6: on a dedicated server, skip the four CLIENT-side Steam
    // interface spoofs (SteamUtils, SteamUserStats, SteamUser,
    // SteamMatchmakingServers) and the client callback pump.
    //
    // OFF BY DEFAULT, and it stays that way until somebody proves srcds does
    // not need them. It was turned on as an attack-surface tidy-up with no bug
    // behind it, and it is the ONLY change in the 2026-08-26 build that alters
    // what srcds sees from Steam -- everything else in that build touches GC
    // message flow, which cannot stop a player connecting. SteamUtils in
    // particular is used by the dedicated server and its spoof is load-bearing:
    // CheckFileSignature is answered locally with
    // k_ECheckFileSignatureNoSignaturesFoundForThisApp because under the
    // override appid there are no signatures to find, and the real call does
    // not answer that way.
    bool ServerStripClientProxies() const { return m_serverStripClientProxies != 0; }

    // Logs one line for EVERY inbound client message. This was unconditional,
    // and on a busy server it was the noisiest line in the file by an order of
    // magnitude -- it buried the handshake, truncation and validation lines
    // that actually mean something (S-H5). Off by default; turn it on when
    // chasing one specific client.
    bool ServerLogEveryMessage() const { return m_serverLogEveryMessage != 0; }

    // --- client: SO wave batching (unbox flicker) --------------------------
    //
    // Whether an operation's shared-object MODIFICATIONS are folded into one
    // CMsgSOMultipleObjects before they reach the game client. The client
    // rebuilds its whole inventory grid when SO traffic arrives -- a completely
    // blank grid for 2-3 frames, plus a render hitch.
    //
    //   0 - one k_ESOMsg_Update per modified item (pre-2026-08-25 behaviour)
    //   1 - one k_ESOMsg_UpdateMultiple for all of them (default)
    //
    // Creates and destroys are NOT affected by this setting and cannot be:
    // CMsgSOMultipleObjects has only objects_modified in this protocol (see
    // protobufs/gcsdk_gcmessages.proto), so an unbox is three messages however
    // this is set. What the wave guarantees for those is ORDER -- removals
    // before additions, always.
    //
    // The copy sent to the GAME SERVER is never folded at either setting.
    int SOWaveBatch() const { return m_soWaveBatch; }

    // How long the GC waits for the launcher to answer a mint request before
    // telling the player the action failed. The client opens its reveal panel
    // optimistically on the click, so this is the length of the worst-case
    // stare at an empty panel -- and it must still be long enough for
    // launcher -> host HTTP (the host's own client timeout is 8000 ms) plus a
    // database transaction.
    //
    // M40 (2026-09-24): raised from 5000 to 20000. Five seconds was shorter
    // than a slow but healthy host answer (the launcher's own host call may
    // take 8 s, plus its window-thread hops), so the GC gave up on requests
    // that were about to succeed, re-sent them, and told the player the case
    // "could not be opened" while the launcher was opening it -- the commonest
    // mint support ticket. The key still exists so it can be tuned in the
    // field without a rebuild.
    // It can only make an action FAIL sooner or later -- it can never make one
    // succeed, so it is not an odds or economy setting.
    int MintTimeoutMs() const { return m_mintTimeoutMs; }

    // --- client: echo the positions the client already chose? --------------
    //
    // When the player dismisses an unbox reveal the client sends
    // SetItemPositions asking for a slot, the GC agrees ("honoured" in the
    // log), and sends the item straight back.
    //
    //   1 - always echo (default)
    //   0 - stay silent for a plain rearrange of an already-acknowledged item,
    //       which is the only case where the echo really is the client being
    //       told what it just told us.
    //
    // TWO cases are always sent whatever this says, and the second was learnt
    // the hard way:
    //
    //   * a position the GC OVERRODE - the client asked for one slot and got
    //     another, so it has to be told;
    //   * a FIRST placement - this message clears the item's "unacknowledged"
    //     bit and NOTHING ELSE does. Suppress it on a freshly unboxed item and
    //     the client's pending-reveal list never drains: after a few cases the
    //     reveal panel opens onto an item it no longer holds data for, shows
    //     the raw "item_description" placeholder, and stops sending unlock
    //     requests at all. The GC then sees nothing and cannot even answer.
    //     Twice on 2026-08-26; see the hardening register.
    int SetPosEcho() const { return m_setPosEcho; }

    bool VacBanned() const { return m_vacBanned; }
    int CommendedFriendly() const { return m_commendedFriendly; }
    int CommendedTeaching() const { return m_commendedTeaching; }
    int CommendedLeader() const { return m_commendedLeader; }
    int Level() const { return m_level; }
    int Xp() const { return m_xp; }

    // Unbox odds. The weights are a fixed table compiled into the DLL (see
    // config.cpp): not a member, not read from config.txt, and with no
    // "boosted" alternative. Nothing an operator can edit next to the game
    // changes what a case rolls. Static on purpose - there is no per-instance
    // state left for it to depend on.
    static float GetRarityWeight(uint32_t rarity);

private:
    LogOutput m_logOutput{ LogOutputConsole };
    bool m_logConsole{ false };

    // actually default to 4465480 instead of 730, people are going to use old configs
    // and then wonder why the game doesn't work and open an issue on github otherwise
    uint32_t m_appIdOverride{ 4465480 };
    bool m_showCsgoGCServersOnly{ true };

    RankId m_competitiveRank{ RankNone };
    int m_competitiveWins{ 0 };
    RankId m_wingmanRank{ RankNone };
    int m_wingmanWins{ 0 };
    DangerZoneRankId m_dangerZoneRank{ DangerZoneRankNone };
    int m_dangerZoneWins{ 0 };

    bool m_destroyUsedItems{ true };
    bool m_refundEnabled{ true };
    float m_refundBuyTime{ 20.0f };
    bool m_groundPickupEnabled{ true };
    bool m_inAirKillIcon{ true };
    bool m_silentReload{ true };
    float m_silentReloadHold{ 0.18f };
    float m_silentReloadTime{ 1.9f };
    float m_silentReloadVolume{ 0.33f }; // a third of the normal volume (owner, 11 Dec 2026)
    int m_silentReloadSoundLevel{ 55 };
    float m_silentReloadRadius{ 367.0f }; // a third of where a normal reload can really be heard, 1100 units (owner, 11 Dec 2026; was 500 = a third of the server's 1500 send distance, corrected 17 Dec 2026)
    bool m_silentReloadLog{ true };
    bool m_grenadeSwapThrow{ true };
    bool m_grenadeSwapLog{ true };
    std::string m_voucherSecret;
    int m_voucherMode{ 1 };
    int m_voucherExpiryGrace{ 900 };
    int m_voucherKickGrace{ 60 };
    bool m_cloudFilesLocal{ true };
    bool m_stickersEnabled{ true };
    int m_playerIdHz{ 60 };
    bool m_itemPrewarm{ false };
    bool m_inventoryOrder{ true };
    bool m_soIndex{ true };
    int m_skinsLossless{ 1 };
    int m_skinsLosslessMax{ 1024 };
    int m_modelCacheMb{ 0 };
    int m_soundCacheMb{ 255 };
    int m_soundCacheMenuMb{ 64 };
    bool m_textureReloadRoom{ true };
    bool m_modelRestoreInMatch{ false };
    int m_soundCacheShortMb{ 128 };
    int m_soundCacheShortFreeMb{ 600 };
    bool m_memoryMap{ false };
    bool m_cleanExit{ true };
    bool m_quitTimer{ false };
    bool m_tidyMainThreadOnly{ true };
    bool m_highlightScanOnce{ true };
    bool m_earlyErrorNote{ true };
    bool m_gcLinkTidy{ true };
    int m_queuedBuffersMb{ 8 };
    int m_modelsOnDemand{ 1 };
    bool m_touchModelsAtLoad{ false };
    bool m_modelFlushTest{ false };
    int m_flushModelsAtMenu{ 5 };
    bool m_endPicturePauseAtMenu{ true };
    bool m_stopLeftoverServer{ true };
    int m_memorySafetyNetMb{ 128 };
    bool m_fastCores{ true };
    bool m_soundDeviceFollow{ true };
    int m_fpsReport{ 1 };
    bool m_skinRefill{ true };
    bool m_fastSinCos{ true };
    bool m_scopeSizeFix{ true };
    int m_firstShotReady{ 0 };
    int m_panoramaMaxFps{ 0 };
    bool m_skinsMipFilter{ true };
    int m_skinsMipMax{ 1024 };
    int m_skinsMipBudgetMs{ 40 };
    int m_skinsMipThreads{ -1 };
    int m_freezeDumpSeconds{ 12 };
    bool m_skinsMipLinear{ true };
    float m_skinsMipSharpen{ 0.3f };
    bool m_skinsDumpComposites{ false };
    bool m_skinsReuse{ true };
    int m_skinsReuseKeep{ 128 };
    int m_skinsReuseMb{ 192 };
    bool m_cs2Overlays{ true };
    bool m_hitregProbe{ false };

    int m_newItemAcknowledgeSeconds{ 0 };

    int m_serverClientMessageBudget{ 60 };
    int m_serverClientByteBudget{ 1024 * 1024 };
    int m_serverGiftBudget{ 6 };
    int m_serverQueueMax{ 256 };
    int m_serverStatsInterval{ 60 };
    int m_serverSweepInterval{ 60 };
    int m_serverStripClientProxies{ 0 };
    int m_serverLogEveryMessage{ 0 };

    int m_soWaveBatch{ 1 };
    int m_mintTimeoutMs{ 20000 };  // M40: was 5000
    int m_setPosEcho{ 1 };

    bool m_vacBanned{ false };
    int m_commendedFriendly{ 0 };
    int m_commendedTeaching{ 0 };
    int m_commendedLeader{ 0 };
    int m_level{ 0 };
    int m_xp{ 0 };

    // No rarity weights live here. They are a compile-time constant in
    // config.cpp precisely so that they cannot be a member that some future
    // config key quietly rebinds.
};

const GCConfig &GetConfig();
