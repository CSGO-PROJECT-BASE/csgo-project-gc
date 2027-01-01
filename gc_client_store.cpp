// The in-game store.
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

// A store purchase mints real items on the host and debits a real wallet, so
// the size of one is bounded here as well as there. Nothing legitimate buys
// more than a handful at once.
constexpr uint32_t MaxStorePurchaseUnits = 32;

// Sends the in-game shop its price list.
void ClientGC::StoreGetUserData(GCMessageRead &messageRead)
{
    CMsgStoreGetUserData message;
    if (!messageRead.ReadProtobuf(message))
    {
        Platform::Print("Parsing CMsgStoreGetUserData failed, ignoring\n");
        return;
    }

    // 7 Oct 2026: the price sheet (about 200 KB of text) was read from disk,
    // parsed and packed again every time the game asked for it. The packed
    // form is now kept and only rebuilt when the file's date changes.
    constexpr const char *PriceSheetPath = "csgo_gc/price_sheet.txt";
    std::error_code sheetError;
    const auto sheetTime = std::filesystem::last_write_time(PriceSheetPath, sheetError);
    const int64_t sheetStamp = sheetError ? 0 : static_cast<int64_t>(sheetTime.time_since_epoch().count());
    if (m_priceSheetBinary.empty() || sheetStamp != m_priceSheetStamp)
    {
        KeyValue priceSheet{ "price_sheet" };
        if (!priceSheet.ParseFromFile(PriceSheetPath))
        {
            m_priceSheetBinary.clear();
            return;
        }

        m_priceSheetBinary.clear();
        m_priceSheetBinary.reserve(1 << 17);
        priceSheet.BinaryWriteToString(m_priceSheetBinary);
        m_priceSheetStamp = sheetStamp;
    }

    std::string binaryString = m_priceSheetBinary;

    // fuck you idiot
    CMsgStoreGetUserDataResponse response;
    response.set_result(1);
    response.set_price_sheet_version(1729); // what
    *response.mutable_price_sheet() = std::move(binaryString);

    SendMessageToGame(false, k_EMsgGCStoreGetUserDataResponse, response);
}

// The player presses buy: asks the host, which owns the wallet.
void ClientGC::StorePurchaseInit(GCMessageRead &messageRead)
{
    SetWaveTrigger("store-purchase-request");

    CMsgGCStorePurchaseInit message;
    if (!messageRead.ReadProtobuf(message))
    {
        Platform::Print("Parsing CMsgGCStorePurchaseInit failed, ignoring\n");
        return;
    }

    if (m_transactionId)
    {
        Platform::Print("StorePurchaseInit: a transaction is already in flight, refusing\n");
        CMsgGCStorePurchaseInitResponse response;
        response.set_result(0);
        SendMessageToGame(false, k_EMsgGCStorePurchaseInitResponse, response, messageRead.JobId());
        return;
    }

    // The WALLET is the host's now (D4). This message no longer creates
    // anything: it asks the host to debit the price it holds and mint the
    // items, and the response the client is waiting on is sent from the mint
    // callback, once that transaction has committed.
    std::string body;
    uint32_t units = 0;
    for (const auto &lineItem : message.line_items())
    {
        const uint32_t quantity = lineItem.quantity();
        if (!quantity || quantity > MaxStorePurchaseUnits)
        {
            Platform::Print("StorePurchaseInit: implausible quantity %u, refusing\n", quantity);
            CMsgGCStorePurchaseInitResponse response;
            response.set_result(0);
            SendMessageToGame(false, k_EMsgGCStorePurchaseInitResponse, response, messageRead.JobId());
            return;
        }

        for (uint32_t i = 0; i < quantity; i++)
        {
            if (++units > MaxStorePurchaseUnits)
            {
                Platform::Print("StorePurchaseInit: too many units in one purchase, refusing\n");
                CMsgGCStorePurchaseInitResponse response;
                response.set_result(0);
                SendMessageToGame(false, k_EMsgGCStorePurchaseInitResponse, response, messageRead.JobId());
                return;
            }

            body += "def=" + std::to_string(lineItem.item_def_id()) + "\n";
            body += "uid=" + NewClientUid() + "\n";
        }
    }

    if (!units)
    {
        CMsgGCStorePurchaseInitResponse response;
        response.set_result(0);
        SendMessageToGame(false, k_EMsgGCStorePurchaseInitResponse, response, messageRead.JobId());
        return;
    }

    PendingMint pending;
    pending.kind = PendingMint::Kind::StorePurchase;
    pending.trigger = "store-purchase";
    pending.jobId = messageRead.JobId();
    // The value never mattered to anything but the client's own bookkeeping;
    // it is drawn from the hardened generator rather than a fresh mt19937.
    pending.transactionId = Random{}.Integer<uint64_t>();

    if (!BeginMint("mint_purchase", body, std::move(pending)))
    {
        CMsgGCStorePurchaseInitResponse response;
        response.set_result(0);
        SendMessageToGame(false, k_EMsgGCStorePurchaseInitResponse, response, messageRead.JobId());
        TellPlayer("The store is unavailable - the launcher is not reachable, so nothing was "
                   "charged. Press ESC and try again once CS:GO Project is running.");
    }
}

// The purchase is done: hands the new items to the game.
void ClientGC::StorePurchaseFinalize(GCMessageRead &messageRead)
{
    CMsgGCStorePurchaseFinalize message;
    if (!messageRead.ReadProtobuf(message))
    {
        Platform::Print("Parsing CMsgGCStorePurchaseFinalize failed, ignoring\n");
        return;
    }

    // The items already exist -- the host minted them before the Init response
    // was sent -- so this is pure acknowledgement. A finalize with no
    // transaction in flight answers failure rather than asserting: the purchase
    // it refers to was refused.
    CMsgGCStorePurchaseFinalizeResponse response;
    response.set_result(m_transactionId ? 1 : 0);
    response.mutable_item_ids()->Assign(m_transactionItemIds.begin(), m_transactionItemIds.end());
    SendMessageToGame(false, k_EMsgGCStorePurchaseFinalizeResponse, response, messageRead.JobId());

    m_transactionId = 0;
    m_transactionItemIds.clear();
}
