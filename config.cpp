// Reads config.txt (all switches) and holds the fixed case odds table.

#include "stdafx.h"
#include "config.h"
#include "keyvalue.h"
#include "random.h"

constexpr const char *ConfigFilePath = "csgo_gc/config.txt";

// The official CS:GO drop weights, and the only ones this build will ever use.
// Each grade weighs a fifth of the one below it, which is what produces the
// published case odds -- for a standard weapon case (blue through gold present,
// total 500480):
//
//     Mil-Spec (blue)                400000 / 500480 = 79.92327%
//     Restricted (purple)             80000 / 500480 = 15.98465%
//     Classified (pink)               16000 / 500480 =  3.19693%
//     Covert (red)                     3200 / 500480 =  0.63939%
//     Rare Special Item (knife/glove)  1280 / 500480 =  0.25575%
//
// which is the familiar 79.92 / 15.98 / 3.20 / 0.64 / 0.26 split.
//
// This table is deliberately not configurable. Two ways to tilt an unbox used
// to exist and both are gone: a "rarity_weights" block in config.txt that
// replaced this table wholesale, and a second "boosted" table toggled live from
// csgo_gc/case_odds.txt. Changing the odds now requires rebuilding the DLL.
constexpr RarityWeight RarityWeights[] = {
    { ItemSchema::RarityCommon, 10000000 },
    { ItemSchema::RarityUncommon, 2000000 },
    { ItemSchema::RarityRare, 400000 },
    { ItemSchema::RarityMythical, 80000 },
    { ItemSchema::RarityLegendary, 16000 },
    { ItemSchema::RarityAncient, 3200 },
    { ItemSchema::RarityUnusual, 1280 },
};

const GCConfig &GetConfig()
{
    static GCConfig instance;
    return instance;
}

// Sets every setting to its normal value, then reads config.txt over it.
GCConfig::GCConfig()
{
    KeyValue config{ "config" };

    if (!config.ParseFromFile(ConfigFilePath))
    {
        return;
    }

    m_logOutput = config.GetNumber("log_output", m_logOutput);
    m_logConsole = config.GetNumber("log_console", m_logConsole);

    m_appIdOverride = config.GetNumber("appid_override", m_appIdOverride);
    m_newItemAcknowledgeSeconds =
        config.GetNumber("new_item_acknowledge_seconds", m_newItemAcknowledgeSeconds);
    m_showCsgoGCServersOnly = config.GetNumber("show_csgo_gc_servers_only", m_showCsgoGCServersOnly);

    // Dedicated-server limits. Read on every build because the config object is
    // shared, but only consulted by the server paths.
    m_serverClientMessageBudget = config.GetNumber("server_client_message_budget", m_serverClientMessageBudget);
    m_serverClientByteBudget = config.GetNumber("server_client_byte_budget", m_serverClientByteBudget);
    m_serverGiftBudget = config.GetNumber("server_gift_budget", m_serverGiftBudget);
    m_serverQueueMax = config.GetNumber("server_queue_max", m_serverQueueMax);
    m_serverStatsInterval = config.GetNumber("server_stats_interval", m_serverStatsInterval);
    m_serverSweepInterval = config.GetNumber("server_sweep_interval", m_serverSweepInterval);
    m_serverStripClientProxies = config.GetNumber("server_strip_client_proxies", m_serverStripClientProxies);
    m_serverLogEveryMessage = config.GetNumber("server_log_every_message", m_serverLogEveryMessage);

    m_soWaveBatch = config.GetNumber("so_wave_batch", m_soWaveBatch);
    m_mintTimeoutMs = config.GetNumber("mint_timeout_ms", m_mintTimeoutMs);
    if (m_mintTimeoutMs < 1000)
    {
        m_mintTimeoutMs = 1000;
    }
    else if (m_mintTimeoutMs > 60000)
    {
        m_mintTimeoutMs = 60000;
    }
    m_setPosEcho = config.GetNumber("setpos_echo", m_setPosEcho);

    const KeyValue *ranks = config.GetSubkey("ranks");
    if (ranks)
    {
        m_competitiveRank = ranks->GetNumber("competitive_rank", m_competitiveRank);
        m_competitiveWins = ranks->GetNumber("competitive_wins", m_competitiveWins);

        m_wingmanRank = ranks->GetNumber("wingman_rank", m_wingmanRank);
        m_wingmanWins = ranks->GetNumber("wingman_wins", m_wingmanWins);

        m_dangerZoneRank = ranks->GetNumber("dangerzone_rank", m_dangerZoneRank);
        m_dangerZoneWins = ranks->GetNumber("dangerzone_wins", m_dangerZoneWins);
    }

    // 7 Oct 2026 (round 2): "destroy_used_items" is deliberately NOT read any
    // more. config.txt is on
    // the player's PC. With the key set to 0 a sticker or a name tag went on
    // an item and was not used up, the result was written to inventory.txt,
    // and the launcher and the host took it in: unlimited stickers and name
    // tags from one line in a text file. Used items are always used up now.
    m_refundEnabled = config.GetNumber("refund_enabled", m_refundEnabled);
    m_refundBuyTime = static_cast<float>(config.GetNumber("refund_buytime", m_refundBuyTime));
    m_groundPickupEnabled = config.GetNumber("ground_pickup_enabled", m_groundPickupEnabled);
    m_inAirKillIcon = config.GetNumber("inair_kill_icon", m_inAirKillIcon);
    m_silentReload = config.GetNumber("silent_reload", m_silentReload);
    m_silentReloadHold = static_cast<float>(config.GetNumber("silent_reload_hold", m_silentReloadHold));
    m_silentReloadTime = static_cast<float>(config.GetNumber("silent_reload_time", m_silentReloadTime));
    m_silentReloadVolume = static_cast<float>(config.GetNumber("silent_reload_volume", m_silentReloadVolume));
    m_silentReloadSoundLevel = config.GetNumber("silent_reload_soundlevel", m_silentReloadSoundLevel);
    m_silentReloadRadius = static_cast<float>(config.GetNumber("silent_reload_radius", m_silentReloadRadius));
    m_silentReloadLog = config.GetNumber("silent_reload_log", m_silentReloadLog);
    m_grenadeSwapThrow = config.GetNumber("grenade_swap_throw", m_grenadeSwapThrow);
    m_grenadeSwapLog = config.GetNumber("grenade_swap_log", m_grenadeSwapLog);
    m_voucherSecret = std::string{ config.GetString("voucher_secret") };
    m_voucherMode = config.GetNumber("voucher_mode", m_voucherMode);
    m_voucherExpiryGrace = config.GetNumber("voucher_expiry_grace", m_voucherExpiryGrace);
    m_voucherKickGrace = config.GetNumber("voucher_kick_grace", m_voucherKickGrace);
    m_cloudFilesLocal = config.GetNumber("cloud_files_local", m_cloudFilesLocal);
    m_stickersEnabled = config.GetNumber("stickers_enabled", m_stickersEnabled);
    m_itemPrewarm = config.GetNumber("item_prewarm", m_itemPrewarm);
    m_inventoryOrder = config.GetNumber("inventory_order", m_inventoryOrder);
    m_soIndex = config.GetNumber("so_index", m_soIndex);
    m_skinsLossless = config.GetNumber("skins_lossless", m_skinsLossless);
    if (m_skinsLossless < 0)
    {
        m_skinsLossless = 0;
    }
    else if (m_skinsLossless > 2)
    {
        m_skinsLossless = 2;
    }
    m_skinsLosslessMax = config.GetNumber("skins_lossless_max", m_skinsLosslessMax);
    m_skinsLosslessMax = m_skinsLosslessMax >= 2048 ? 2048 : 1024; // only the two sizes the rule knows
    m_modelCacheMb = config.GetNumber("model_cache_mb", m_modelCacheMb);
    if (m_modelCacheMb > 0 && m_modelCacheMb < 192)
    {
        m_modelCacheMb = 192;
    }
    m_memoryMap = config.GetNumber("memory_map", m_memoryMap);
    m_cleanExit = config.GetNumber("clean_exit", m_cleanExit);
    m_quitTimer = config.GetNumber("quit_timer", m_quitTimer);
    m_tidyMainThreadOnly = config.GetNumber("tidy_main_thread_only", m_tidyMainThreadOnly);
    m_highlightScanOnce = config.GetNumber("highlight_scan_once", m_highlightScanOnce);
    m_earlyErrorNote = config.GetNumber("early_error_note", m_earlyErrorNote);
    m_gcLinkTidy = config.GetNumber("gc_link_tidy", m_gcLinkTidy);
    m_queuedBuffersMb = config.GetNumber("queued_buffers_mb", m_queuedBuffersMb);
    if (m_queuedBuffersMb < 0)
    {
        m_queuedBuffersMb = 0;
    }
    if (m_queuedBuffersMb > 16)
    {
        m_queuedBuffersMb = 16;
    }
    m_modelsOnDemand = config.GetNumber("models_on_demand", m_modelsOnDemand);
    m_touchModelsAtLoad = config.GetNumber("touch_models_at_load", m_touchModelsAtLoad ? 1 : 0) != 0;
    m_modelFlushTest = config.GetNumber("model_flush_test", m_modelFlushTest ? 1 : 0) != 0;
    m_flushModelsAtMenu = config.GetNumber("flush_models_at_menu", m_flushModelsAtMenu);
    m_endPicturePauseAtMenu = config.GetNumber("end_picture_pause_at_menu", 1) != 0;
    m_stopLeftoverServer = config.GetNumber("stop_leftover_server", 1) != 0;
    m_memorySafetyNetMb = config.GetNumber("memory_safety_net_mb", m_memorySafetyNetMb);
    if (m_memorySafetyNetMb < 0)
    {
        m_memorySafetyNetMb = 0;
    }
    if (m_memorySafetyNetMb > 512)
    {
        m_memorySafetyNetMb = 512;
    }
    m_fastCores = config.GetNumber("fast_cores", m_fastCores ? 1 : 0) != 0;
    m_soundDeviceFollow = config.GetNumber("sound_device_follow", m_soundDeviceFollow ? 1 : 0) != 0;
    m_fpsReport = config.GetNumber("fps_report", m_fpsReport);
    m_skinRefill = config.GetNumber("skin_refill", m_skinRefill ? 1 : 0) != 0;
    m_fastSinCos = config.GetNumber("fast_sincos", m_fastSinCos ? 1 : 0) != 0;
    m_scopeSizeFix = config.GetNumber("scope_size_fix", m_scopeSizeFix ? 1 : 0) != 0;
    m_firstShotReady = config.GetNumber("first_shot_ready", m_firstShotReady);
    m_panoramaMaxFps = config.GetNumber("panorama_max_fps", m_panoramaMaxFps);
    m_soundCacheMb = config.GetNumber("sound_cache_mb", m_soundCacheMb);
    if (m_soundCacheMb > 0 && m_soundCacheMb < 32)
    {
        m_soundCacheMb = 32;
    }
    m_soundCacheShortMb = config.GetNumber("sound_cache_short_mb", m_soundCacheShortMb);
    if (m_soundCacheShortMb < 32)
    {
        m_soundCacheShortMb = 32;
    }
    if (m_soundCacheShortMb > 1024)
    {
        m_soundCacheShortMb = 1024;
    }
    m_textureReloadRoom = config.GetNumber("texture_reload_room", m_textureReloadRoom ? 1 : 0) != 0;
    m_modelRestoreInMatch = config.GetNumber("model_restore_in_match", m_modelRestoreInMatch ? 1 : 0) != 0;
    m_soundCacheMenuMb = config.GetNumber("sound_cache_menu_mb", m_soundCacheMenuMb);
    if (m_soundCacheMenuMb < 0)
    {
        m_soundCacheMenuMb = 0;
    }
    if (m_soundCacheMenuMb > 0 && m_soundCacheMenuMb < 32)
    {
        m_soundCacheMenuMb = 32;
    }
    if (m_soundCacheMenuMb > 1024)
    {
        m_soundCacheMenuMb = 1024;
    }
    m_soundCacheShortFreeMb = config.GetNumber("sound_cache_short_free_mb", m_soundCacheShortFreeMb);
    if (m_soundCacheShortFreeMb < 0)
    {
        m_soundCacheShortFreeMb = 0;
    }
    if (m_soundCacheShortFreeMb > 2000)
    {
        m_soundCacheShortFreeMb = 2000;
    }
    m_skinsMipFilter = config.GetNumber("skins_mip_filter", m_skinsMipFilter);
    m_skinsMipMax = config.GetNumber("skins_mip_max", m_skinsMipMax);
    m_skinsMipMax = m_skinsMipMax >= 2048 ? 2048 : (m_skinsMipMax >= 1024 ? 1024 : 512);
    m_skinsMipBudgetMs = config.GetNumber("skins_mip_budget_ms", m_skinsMipBudgetMs);
    if (m_skinsMipBudgetMs < 0)
    {
        m_skinsMipBudgetMs = 0;
    }
    m_skinsMipThreads = config.GetNumber("skins_mip_threads", m_skinsMipThreads);
    m_skinsMipThreads = m_skinsMipThreads < 0 ? -1 : (m_skinsMipThreads > 7 ? 7 : m_skinsMipThreads);
    m_freezeDumpSeconds = config.GetNumber("freeze_dump_seconds", m_freezeDumpSeconds);
    if (m_freezeDumpSeconds > 0 && m_freezeDumpSeconds < 5)
    {
        m_freezeDumpSeconds = 5;
    }
    m_skinsMipLinear = config.GetNumber("skins_mip_linear", m_skinsMipLinear);
    m_skinsMipSharpen = config.GetNumber("skins_mip_sharpen", m_skinsMipSharpen);
    if (!(m_skinsMipSharpen >= 0.0f))
    {
        m_skinsMipSharpen = 0.0f;
    }
    else if (m_skinsMipSharpen > 2.0f)
    {
        m_skinsMipSharpen = 2.0f;
    }
    m_skinsDumpComposites = config.GetNumber("skins_dump_composites", m_skinsDumpComposites);
    m_skinsReuse = config.GetNumber("skins_reuse", m_skinsReuse);
    m_skinsReuseKeep = config.GetNumber("skins_reuse_keep", m_skinsReuseKeep);
    if (m_skinsReuseKeep < 0)
    {
        m_skinsReuseKeep = 0;
    }
    else if (m_skinsReuseKeep > 256)
    {
        m_skinsReuseKeep = 256;
    }
    m_skinsReuseMb = config.GetNumber("skins_reuse_mb", m_skinsReuseMb);
    if (m_skinsReuseMb < 0)
    {
        m_skinsReuseMb = 0;
    }
    else if (m_skinsReuseMb > 1024)
    {
        m_skinsReuseMb = 1024;
    }
    m_cs2Overlays = config.GetNumber("cs2_overlays", m_cs2Overlays);
    m_playerIdHz = config.GetNumber("playerid_hz", m_playerIdHz);
    if (m_playerIdHz < 0)
    {
        m_playerIdHz = 0;
    }
    else if (m_playerIdHz > 0 && m_playerIdHz < 20)
    {
        m_playerIdHz = 20;
    }
    else if (m_playerIdHz > 1000)
    {
        m_playerIdHz = 1000;
    }
#if defined(CSGC_HITREG_PROBE)
    m_hitregProbe = config.GetNumber("hitreg_probe", m_hitregProbe);
#endif

    // NOTE: there is deliberately no "rarity_weights" key here any more. It used
    // to replace the whole drop table from config.txt, which meant anyone with
    // write access to the game folder could set their own unbox odds.

    m_vacBanned = config.GetNumber("vac_banned", m_vacBanned);
    m_commendedFriendly = config.GetNumber("cmd_friendly", m_commendedFriendly);
    m_commendedTeaching = config.GetNumber("cmd_teaching", m_commendedTeaching);
    m_commendedLeader = config.GetNumber("cmd_leader", m_commendedLeader);
    m_level = config.GetNumber("player_level", m_level);
    m_xp = config.GetNumber("player_cur_xp", m_xp);
}

// Unbox odds. The weights are a fixed table compiled into the DLL (see
// config.cpp): not a member, not read from config.txt, and with no "boosted"
// alternative.
float GCConfig::GetRarityWeight(uint32_t rarity)
{
    for (const RarityWeight &weight : RarityWeights)
    {
        if (weight.rarity == rarity)
        {
            return weight.weight;
        }
    }

    // A rarity the table does not list (RarityDefault, RarityImmortal) simply
    // never drops, exactly as before.
    return 0;
}
