// Item changes sent to the game in one wave, and the log line for each.
// Part of the class in gc_client.h; split out of gc_client.cpp on 19 Dec 2026.

#include "stdafx.h"
#include "gc_client.h"
#include "game_stats.h"
#include "graffiti.h"
#include "keyvalue.h"
#include "mint_bridge.h"
#include "networking_shared.h"
#include "random.h"
#include "client_stickers.h"
#include "client_item_prewarm.h"
#include "client_progress.h" // the after-match coach for the stats screen (2 Nov 2026)
#include "cs2_items.h"
#include "item_looks.h"
#include "charm_placement.h" // the main menu's charm (PushMenuCharms, 7 Dec 2026)

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem> // 7 Oct 2026: the price sheet's "has it changed" check

namespace
{

// Short names for the wave log. MessageName() would do, but it asserts on
// anything outside its table and its names are long enough to make a wave line
// unreadable at a glance -- and this line's whole job is being readable at a
// glance next to a video timestamp.
const char *WaveTypeName(uint32_t type)
{
    switch (type)
    {
    case k_ESOMsg_Create: return "create";
    case k_ESOMsg_Update: return "update";
    case k_ESOMsg_Destroy: return "destroy";
    case k_ESOMsg_UpdateMultiple: return "multi";
    case k_ESOMsg_CacheSubscribed: return "cache";
    case k_EMsgGCItemAcknowledged: return "ack";
    case k_EMsgGCItemCustomizationNotification: return "notify";
    default: return nullptr;
    }
}

// Wall clock with milliseconds, so a wave line can be lined up against a frame
// number in a 60fps recording (one frame is 16.7ms; seconds resolution cannot
// tell two waves in the same second apart, and waves arriving in pairs
// 0.27s/0.67s apart is exactly what the flicker report is about).
std::string WaveClockStamp()
{
    const auto now = std::chrono::system_clock::now();
    const std::time_t seconds = std::chrono::system_clock::to_time_t(now);
    const auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(
        now.time_since_epoch()) % std::chrono::seconds{ 1 };

    std::tm parts{};
#if defined(_WIN32)
    localtime_s(&parts, &seconds);
#else
    localtime_r(&seconds, &parts);
#endif

    char buffer[32];
    snprintf(buffer, sizeof(buffer), "%02d:%02d:%02d.%03d",
        parts.tm_hour, parts.tm_min, parts.tm_sec,
        static_cast<int>(milliseconds.count()));
    return std::string{ buffer };
}

} // namespace

namespace
{

// Folds one modification into the batch.
//
// objects_modified is the ONLY repeated field CMsgSOMultipleObjects has in this
// protocol (protobufs/gcsdk_gcmessages.proto) -- there is no objects_added and
// no objects_removed -- so this is the only kind of delta that can ever share a
// message with another one.
void AppendToBatch(CMsgSOMultipleObjects &batch, const CMsgSOSingleObject &single)
{
    if (!batch.has_version())
    {
        batch.set_version(single.version());
        *batch.mutable_owner_soid() = single.owner_soid();
    }

    CMsgSOMultipleObjects_SingleObject *object = batch.add_objects_modified();
    object->set_type_id(single.type_id());
    object->set_object_data(single.object_data());
}

// Folds an already-built CMsgSOMultipleObjects (the acknowledge and equip paths
// build their own) into the batch.
void AppendToBatch(CMsgSOMultipleObjects &batch, const CMsgSOMultipleObjects &source)
{
    if (!batch.has_version())
    {
        batch.set_version(source.version());
        *batch.mutable_owner_soid() = source.owner_soid();
    }

    for (const CMsgSOMultipleObjects_SingleObject &object : source.objects_modified())
    {
        *batch.add_objects_modified() = object;
    }
}

// Collects every modification in the wave into one message.
//
// Free function on purpose: it is the whole of the batching decision, it
// touches no ClientGC state, and tools/run_wave_batch_tests.sh extracts it
// verbatim and runs it.
void BuildUpdateBatch(const SOWave &wave, CMsgSOMultipleObjects &batch)
{
    for (const SOWave::Entry &entry : wave.Entries())
    {
        switch (entry.kind)
        {
        case SOWave::Kind::Modified:
            AppendToBatch(batch, entry.single);
            break;
        case SOWave::Kind::ModifiedMultiple:
            AppendToBatch(batch, entry.multiple);
            break;
        default:
            break; // removals and additions cannot share a message
        }
    }
}

} // namespace

// Emits one operation's SO traffic.
void ClientGC::SendWave(const SOWave &wave, bool sendToGameServer)
{
    if (wave.Empty())
    {
        return;
    }

    // --- the game server: byte-for-byte what it got before -----------------
    //
    // Deliberately never batched, even where it could be. A dedicated server
    // has no inventory UI to rebuild, so folding buys it nothing -- and the
    // srcds-side econ cache mirror is what makes skins render in a live match.
    if (sendToGameServer && ServerSessionActive())
    {
        for (const SOWave::Entry &entry : wave.Entries())
        {
            switch (entry.kind)
            {
            case SOWave::Kind::Removed:
                PostToGameServer(k_ESOMsg_Destroy, entry.single);
                break;
            case SOWave::Kind::Added:
                PostToGameServer(k_ESOMsg_Create, entry.single);
                break;
            case SOWave::Kind::Modified:
                PostToGameServer(k_ESOMsg_Update, entry.single);
                break;
            case SOWave::Kind::ModifiedMultiple:
                PostToGameServer(k_ESOMsg_UpdateMultiple, entry.multiple);
                break;
            }
        }
    }

    // --- the client --------------------------------------------------------
    //
    // Removals first, then modifications, then additions. Every message here
    // lands in the same host-event batch and therefore the same frame, so the
    // ordering costs nothing and buys the destroy-before-create guarantee for
    // every operation, not just the refresh path.
    const bool batchUpdates = GetConfig().SOWaveBatch() != 0;

    for (const SOWave::Entry &entry : wave.Entries())
    {
        if (entry.kind == SOWave::Kind::Removed)
        {
            PostToClient(k_ESOMsg_Destroy, entry.single);
        }
    }

    if (batchUpdates)
    {
        CMsgSOMultipleObjects batch;
        BuildUpdateBatch(wave, batch);
        if (batch.objects_modified_size())
        {
            PostToClient(k_ESOMsg_UpdateMultiple, batch);
        }
    }
    else
    {
        for (const SOWave::Entry &entry : wave.Entries())
        {
            if (entry.kind == SOWave::Kind::Modified)
            {
                PostToClient(k_ESOMsg_Update, entry.single);
            }
            else if (entry.kind == SOWave::Kind::ModifiedMultiple)
            {
                PostToClient(k_ESOMsg_UpdateMultiple, entry.multiple);
            }
        }
    }

    for (const SOWave::Entry &entry : wave.Entries())
    {
        if (entry.kind == SOWave::Kind::Added)
        {
            PostToClient(k_ESOMsg_Create, entry.single);
        }
    }
}

void ClientGC::BeginWave(const char *trigger)
{
    m_waveTrigger = trigger;
    m_waveClientMessages = 0;
    m_waveServerMessages = 0;
    m_waveTypes.clear();
    m_waveNote.clear();
}

void ClientGC::NoteWave(const std::string &note)
{
    if (!m_waveNote.empty())
    {
        m_waveNote += ' ';
    }
    m_waveNote += note;
}

// Counts the messages sent to the game for one action, for the log.
void ClientGC::CountWaveMessage(bool toGameServer, uint32_t type)
{
    if (toGameServer)
    {
        m_waveServerMessages++;
        return;
    }

    m_waveClientMessages++;

    // Types are recorded for the CLIENT copy only: that is the copy that
    // rebuilds a UI, and the server copy is always the same set anyway.
    if (m_waveTypes.size() > 120)
    {
        return; // a casket with 200 items does not need 200 names
    }

    if (!m_waveTypes.empty())
    {
        m_waveTypes += ',';
    }

    if (const char *name = WaveTypeName(type))
    {
        m_waveTypes += name;
    }
    else
    {
        m_waveTypes += std::to_string(type);
    }
}

// One line per wave, and ONLY when the wave actually sent something.
//
// Silence is the signal here: a 500ms inventory refresh that finds a
// byte-stable launcher rewrite must produce no line at all. If the log is
// quiet while the player is idle and the grid still flashes, the model in
// OPUS5_UNBOX_FLICKER_PROMPT.md Part 2 is wrong and the cause is elsewhere.
namespace
{

// Triggers that are a PLAYER doing something. A wave from one of these that
// sends nothing is a failure with no other symptom, so it gets a line even
// though it is empty -- the flicker instrumentation's rule ("silence means no
// traffic") is right for the refresh tick and exactly wrong here.
bool IsPlayerAction(const char *trigger)
{
    static const char *kActions[] = {
        "unlock", "tradeup", "tradeup-red", "sticker-apply", "sticker-scrape",
        "casket-add", "casket-extract", "casket-open", "use-item", "gift-use",
        "name-item", "name-base-item", "remove-name", "delete-item",
        "store-purchase",
    };

    if (!trigger)
    {
        return false;
    }

    for (const char *action : kActions)
    {
        if (strcmp(trigger, action) == 0)
        {
            return true;
        }
    }

    return false;
}

} // namespace

// Ends one action of the player: sends what is left and writes a line when
// nothing happened.
void ClientGC::EndWave()
{
    if (!m_waveClientMessages && !m_waveServerMessages)
    {
        if (IsPlayerAction(m_waveTrigger))
        {
            // "The player asked for something and the GC did nothing." The
            // client has usually opened a modal panel by this point and is
            // waiting for a reply that will never come, so this is never
            // harmless.
            Platform::Print("gc-wave: %s %s SENT NOTHING - the client is waiting on a reply "
                            "it will not get\n",
                WaveClockStamp().c_str(), m_waveTrigger);
        }

        m_waveTrigger = nullptr;
        return;
    }

    Platform::Print("gc-wave: %s %s client=%d [%s] server=%d%s%s\n",
        WaveClockStamp().c_str(),
        m_waveTrigger ? m_waveTrigger : "?",
        m_waveClientMessages,
        m_waveTypes.c_str(),
        m_waveServerMessages,
        m_waveNote.empty() ? "" : " ",
        m_waveNote.c_str());

    m_waveTrigger = nullptr;
}
