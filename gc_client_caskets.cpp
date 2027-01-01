// Storage units.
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

// Storage units ("caskets"): move an item into a unit. The item is removed
// from the client's inventory view but stays in the GC inventory tagged with
// the unit's id (attributes 272/273).
void ClientGC::CasketItemAdd(GCMessageRead &messageRead)
{
    CMsgCasketItem message;
    if (!messageRead.ReadProtobuf(message))
    {
        Platform::Print("Parsing CMsgCasketItem (add) failed, ignoring\n");
        return;
    }

    SetWaveTrigger("casket-add");
    Platform::Print("STORAGE UNIT add item %llu to casket %llu\n",
        message.item_item_id(), message.casket_item_id());

    CMsgSOSingleObject destroyItem, updateCasket;
    CMsgGCItemCustomizationNotification notification;

    if (m_inventory.CasketAdd(message.casket_item_id(), message.item_item_id(),
            destroyItem, updateCasket, notification))
    {
        SOWave wave;
        wave.Remove(destroyItem);
        wave.Update(updateCasket);
        SendWave(wave, /*sendToGameServer=*/true);

        if (notification.has_request())
        {
            SendMessageToGame(false, k_EMsgGCItemCustomizationNotification, notification);
        }

        // persist immediately so the launcher sees the storage change now,
        // not only at game exit
        m_inventory.WriteToFile();
    }
    else
    {
        Platform::Print("STORAGE UNIT add rejected\n");
    }
}

// Take an item back out of a storage unit.
void ClientGC::CasketItemExtract(GCMessageRead &messageRead)
{
    CMsgCasketItem message;
    if (!messageRead.ReadProtobuf(message))
    {
        Platform::Print("Parsing CMsgCasketItem (extract) failed, ignoring\n");
        return;
    }

    SetWaveTrigger("casket-extract");
    Platform::Print("STORAGE UNIT extract item %llu from casket %llu\n",
        message.item_item_id(), message.casket_item_id());

    CMsgSOSingleObject updateItem, updateCasket;
    CMsgGCItemCustomizationNotification notification;

    if (m_inventory.CasketExtract(message.casket_item_id(), message.item_item_id(),
            updateItem, updateCasket, notification))
    {
        SOWave wave;
        wave.Update(updateItem);
        wave.Update(updateCasket);
        SendWave(wave, /*sendToGameServer=*/true);

        if (notification.has_request())
        {
            SendMessageToGame(false, k_EMsgGCItemCustomizationNotification, notification);
        }

        // persist immediately (see CasketItemAdd)
        m_inventory.WriteToFile();
    }
    else
    {
        Platform::Print("STORAGE UNIT extract rejected\n");
    }
}

// Stream a unit's contents to the client (opening the storage unit UI).
void ClientGC::CasketItemLoadContents(GCMessageRead &messageRead)
{
    CMsgCasketItem message;
    if (!messageRead.ReadProtobuf(message))
    {
        Platform::Print("Parsing CMsgCasketItem (load contents) failed, ignoring\n");
        return;
    }

    SetWaveTrigger("casket-open");
    Platform::Print("STORAGE UNIT load contents of casket %llu\n", message.casket_item_id());

    // Opening a unit is the player saying "I am about to put something in
    // here", so it is a natural moment to retire outstanding "new" tags.
    //
    // This is NOT what unblocks the picker -- the tag never blocked anything;
    // quality did, see Inventory::NormalizePaintedItem. With
    // new_item_acknowledge_seconds at its default of 0 this call is a no-op and
    // the badge stays until the client clears it. The site is kept so raising
    // the setting still works.
    {
        CMsgSOMultipleObjects acknowledged;
        std::vector<CMsgItemAcknowledged> acknowledgements;
        if (m_inventory.AcknowledgeNewItems(/*agedOnly=*/false, acknowledged, acknowledgements))
        {
            SendAcknowledgements(acknowledgements);
            SendMessageToGame(true, k_ESOMsg_UpdateMultiple, acknowledged);
        }
    }

    std::vector<CMsgSOSingleObject> creates;
    CMsgGCItemCustomizationNotification notification;

    if (m_inventory.CasketLoadContents(message.casket_item_id(), creates, notification))
    {
        // The biggest wave in the game: one Create per stored item, and a full
        // storage unit holds a thousand. Client-only, as before.
        SOWave wave;
        for (const CMsgSOSingleObject &create : creates)
        {
            wave.Create(create);
        }
        SendWave(wave, /*sendToGameServer=*/false);

        SendMessageToGame(false, k_EMsgGCItemCustomizationNotification, notification);
    }
    else
    {
        Platform::Print("STORAGE UNIT load contents rejected\n");
    }
}
