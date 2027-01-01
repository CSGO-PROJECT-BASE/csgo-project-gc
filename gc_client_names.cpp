// Name tags.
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

// Puts a name tag on an item.
void ClientGC::NameItem(GCMessageRead &messageRead)
{
    SetWaveTrigger("name-item");

    uint64_t nameTagId = messageRead.ReadUint64();
    uint64_t itemId = messageRead.ReadUint64();
    messageRead.ReadData(1); // skip the sentinel
    std::string_view name = messageRead.ReadString();

    if (!messageRead.IsValid())
    {
        Platform::Print("Parsing CMsgGCNameItem failed, ignoring\n");
        return;
    }

    CMsgSOSingleObject update, destroy;
    CMsgGCItemCustomizationNotification notification;
    if (m_inventory.NameItem(nameTagId, itemId, name, update, destroy, notification))
    {
        // The consumed name tag is removed and the renamed item updated. The
        // removal is added to the wave first (it used to be sent second), so
        // the cache never holds the tag alongside its own consumption.
        SOWave wave;
        wave.Remove(destroy);
        wave.Update(update);
        SendWave(wave, /*sendToGameServer=*/true);

        SendMessageToGame(false, k_EMsgGCItemCustomizationNotification, notification);

        m_inventory.WriteToFile();  // launcher adopts the rename live
        ReportConsumed(destroy, "nametag");  // M21: the tag itself
    }
    else
    {
        assert(false);
    }
}

// Puts a name tag on a plain gun, which makes it an item of its own.
void ClientGC::NameBaseItem(GCMessageRead &messageRead)
{
    SetWaveTrigger("name-base-item");

    uint64_t nameTagId = messageRead.ReadUint64();
    uint32_t defIndex = messageRead.ReadUint32();
    messageRead.ReadData(1); // skip the sentinel
    std::string_view name = messageRead.ReadString();

    if (!messageRead.IsValid())
    {
        Platform::Print("Parsing CMsgGCNameBaseItem failed, ignoring\n");
        return;
    }

    CMsgSOSingleObject create, destroy;
    CMsgGCItemCustomizationNotification notification;
    if (m_inventory.NameBaseItem(nameTagId, defIndex, name, create, destroy, notification))
    {
        SOWave wave;
        wave.Remove(destroy);
        wave.Create(create);
        SendWave(wave, /*sendToGameServer=*/true);

        SendMessageToGame(false, k_EMsgGCItemCustomizationNotification, notification);

        m_inventory.WriteToFile();
        ReportConsumed(destroy, "nametag");  // M21
    }
    else
    {
        assert(false);
    }
}

// Takes a name off an item.
void ClientGC::RemoveItemName(GCMessageRead &messageRead)
{
    SetWaveTrigger("remove-name");

    uint64_t itemId = messageRead.ReadUint64();
    if (!messageRead.IsValid())
    {
        Platform::Print("Parsing CMsgGCRemoveItemName failed, ignoring\n");
        return;
    }

    CMsgSOSingleObject update, destroy;
    CMsgGCItemCustomizationNotification notification;
    if (m_inventory.RemoveItemName(itemId, update, destroy, notification))
    {
        SOWave wave;
        wave.Remove(destroy);
        wave.Update(update);
        SendWave(wave, /*sendToGameServer=*/true);

        SendMessageToGame(false, k_EMsgGCItemCustomizationNotification, notification);

        m_inventory.WriteToFile();
        ReportConsumed(destroy, "remove_name");  // M21
    }
    else
    {
        assert(false);
    }
}
