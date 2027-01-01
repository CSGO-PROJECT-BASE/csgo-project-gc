// The message numbers both sides of the link between the game and the server
// use.

#pragma once

#include <steam/isteamnetworkingmessages.h>

constexpr int NetMessageSendFlags = k_nSteamNetworkingSend_Reliable;
constexpr int NetMessageChannel = 7;

// NOTE: these are used as gc message types!
// if they overlap with the game's gc messages, we're doomed
enum ENetworkMsg : uint32_t
{
    // sent by the server to client when they connect, data is the auth ticket
    k_EMsgNetworkConnect = (1u << 31) - 1,

    // gift item delivery: client to server contains the gift def index and a batch of
    // rolled items, the server distributes them to the connected csgo_gc clients,
    // server to recipient contains the sender account id, gift def index and their items
    k_EMsgNetworkGiftDelivery = (1u << 31) - 2,

    // empty message sent periodically by the server so established sessions never
    // hit the GNS idle timeout: the destroy + later re-handshake happen with the
    // GNS global lock held, which stalls the game thread mid-match (sv spikes)
    k_EMsgNetworkKeepalive = (1u << 31) - 3,

    // gift usage handshake: the sender asks for the recipient roster before rolling
    // anything so it only rolls exactly what gets delivered
    // client to server: gift item id, gift def index
    k_EMsgNetworkGiftRequest = (1u << 31) - 4,

    // server to client: gift item id, gift def index, recipient count, account ids
    k_EMsgNetworkGiftRoster = (1u << 31) - 5,

    // server to client: confirms the SOCache arrived and validated. The client
    // re-sends its cache until it sees this, and the server re-sends
    // k_EMsgNetworkConnect until the cache arrives — the original handshake was
    // one-shot and raced GNS session establishment (E1). Old clients log this
    // once as unhandled and ignore it.
    k_EMsgNetworkCacheAck = (1u << 31) - 6,

    // client to server: the host-signed inventory voucher (voucher.h), sent
    // right before every SOCache the client publishes. Data is the voucher
    // text. The server keeps the latest valid one per client and checks the
    // cache, and every item update after it, against it. Old servers log it
    // once as unhandled and ignore it; old clients never send it.
    k_EMsgNetworkVoucher = (1u << 31) - 7,

    // client to server: the exact placement of every placed sticker on the
    // client's equipped items (sticker_sheet.h): version, then the entries.
    // Sent after the SOCache and whenever it changes. Old servers log it
    // once as unhandled and ignore it.
    k_EMsgNetworkStickerSheet = (1u << 31) - 8,

    // server to client: another player's sheet, as the server passes it on
    // (only entries for items that player is showing the match): version,
    // the owner's steam id, then the entries. An empty sheet says the owner
    // has none any more (or left). Old clients log it once and ignore it.
    k_EMsgNetworkStickerSheets = (1u << 31) - 9,

    // server to client: what another player's equipped items look like
    // (item_looks.h): version, the owner's steam id, then the looks -- each
    // item's paint and sticker attributes as the game is given them, so the
    // client can make its skins and sticker materials before it first sees
    // them. An empty list says the owner has none any more (or left). Old
    // clients log it once and ignore it. (24 Oct 2026)
    k_EMsgNetworkItemLooks = (1u << 31) - 10,

    // server to client: "I am holding your equipped items back because I have
    // no voucher that covers them" (10 Nov 2026). Sent when the voucher check
    // fails in strip mode, at most every 15 seconds and 8 times per player.
    // The client re-sends the voucher it has (the first one may have been
    // lost) and asks its launcher for a fresh one, so the held-back skins come
    // back within seconds instead of at the launcher's next half-hourly
    // refresh. No data. Old clients log it once and ignore it.
    k_EMsgNetworkVoucherNeeded = (1u << 31) - 11,

    // server to client: a player's reload has turned silent (silent_reload.h,
    // 11 Dec 2026): version, the player's entity index, milliseconds left
    // (0 = over, their sounds are normal again), volume scale x1000, the
    // loudest sound level in dB, the radius in game units. Old clients log it
    // once and ignore it (they still only get the sounds of silent reloads
    // close by, since the server decides who is sent those).
    k_EMsgNetworkSilentReload = (1u << 31) - 12,
};

// pallets of presents drop this many items per recipient, other gifts drop one
constexpr uint32_t PalletItemsPerRecipient = 3;

// how many items the gift sender rolls, also the relay cap on the server,
// enough to cover a full 64 player server with a pallet of presents
constexpr uint32_t MaxGiftRecipients = 64;
constexpr uint32_t MaxGiftDeliveryCount = MaxGiftRecipients * PalletItemsPerRecipient;
constexpr uint32_t MaxGiftDeliveryItemSize = 4096;
