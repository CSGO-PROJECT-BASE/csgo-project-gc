#pragma once

// 7 Oct 2026: for MatchIndex below
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

// Inventory vouchers: the host's signed statement of what a player owns.
//
// The game server used to take a client's item list on trust: whatever the
// client's csgo_gc said the player had equipped, the server told every other
// player they had. A replaced csgc.dll -- or a hand-edited inventory.txt --
// was all it took to show up with any skin. No check the client performs on
// itself can close that, because the client is the thing being replaced.
//
// So the host (the community host that mints and stores every item) signs
// what it serves. The launcher writes the signed text into inventory.txt
// beside the items, the client's csgo_gc carries it to the game server
// unread, and the server checks every equipped item it is shown against the
// voucher before it tells anyone else about it. The client is a courier,
// not an authority.
//
// The signature is an HMAC-SHA256 under a secret only the host and the game
// servers hold ("voucher_secret" in the server's csgo_gc/config.txt, the
// host_settings row on the host). Players never see it, so they cannot make
// a voucher; they can only present the one they were given. A voucher names
// the steam id it is for and when it expires, so it cannot be lent to
// another account or kept past its window.
//
// WHAT IS SIGNED is the look of each item, not its id: the launcher and the
// game both re-key items freely, so ids never survive the trip. An entry is
// what other players would see -- definition, paint kit, pattern seed, wear,
// StatTrak or not, name tag, sticker kits -- in one canonical text line, and
// the server rebuilds the same line from each CSOEconItem it receives. Kill
// counts, sticker scrape wear, rarity/quality (the client normalises those
// from the paint kit) and storage-unit links are left out on purpose: they
// change in play or in transit and none of them changes what a skin is.
//
// This file is compiled into csgo_gc (client and server) AND into the host's
// csgo_gc_mint library, so both sides use one implementation of the
// canonical line and of the signature. It has no dependency beyond the
// standard library and the CSOEconItem protobuf.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

class CSOEconItem;

// One item as it looks to other players. See the file comment for what is
// deliberately not here.
struct VoucherEntry
{
    static constexpr int StickerSlots = 5;
    static constexpr int32_t AnySeed = -1;

    uint32_t defIndex{};
    uint32_t paintKit{};       // 0: no finish (a base item, a collectible, a tool)
    int32_t seed{ AnySeed };   // AnySeed: the host does not pin the pattern (see the launcher's effective_paint_seed)
    bool hasWear{};
    uint32_t wearBits{};       // the float's bit pattern, so no formatting can drift it
    bool statTrak{};
    std::string customName;    // the name tag exactly as the GC carries it, empty for none
    uint32_t stickers[StickerSlots]{};

    // The canonical line: "i\t<def>\t<kit>\t<seed|*>\t<wearhex|->\t<st>\t<namehex|->\t<k,k,k,k,k|->"
    std::string Canonical() const;

    // The same line with the seed replaced by "*": the key an item is matched
    // under, with the seed compared separately so a wildcard can match.
    std::string MatchKey() const;
};

namespace Voucher
{
    constexpr int FormatVersion = 1;

    // WHAT THE HOST MUST PUT IN THE HEADER, because the game server now
    // depends on both fields and not only on the signature:
    //
    //   issued / expires   the host's wall clock at signing, and the end of
    //                      the window it is good for. The server allows a
    //                      short grace past `expires` (voucher_expiry_grace)
    //                      and never more than `expires - issued`, so a host
    //                      that signs short-lived vouchers keeps its own
    //                      freshness guarantee.
    //   inventoryVersion   the player's monotonic inventory counter -- the
    //                      launcher's `players.inventory_version`, which the
    //                      host bumps on every write and never lowers.
    //
    // A server accepts a new voucher for a connected player only when it is
    // strictly newer in one of those two fields, which is what stops a client
    // going back to a voucher from before it traded something away. Neither
    // field may be derived from something that can repeat or decrease (an
    // item count, a hash): that would make a legitimate voucher look like a
    // replay of an older one.

    // --- primitives ----------------------------------------------------------
    std::string Sha256Hex(const void *data, size_t size);
    std::string HmacSha256Hex(const std::string &key, const void *data, size_t size);
    std::string Base64Encode(const std::string &bytes);
    bool Base64Decode(const std::string &text, std::string &bytesOut);

    // --- building (host) -----------------------------------------------------
    // The full voucher text, signature line included. `secret` is the shared
    // key as the operator wrote it (any string; hex is customary).
    std::string Build(uint64_t steamId,
        uint64_t issuedUnix,
        uint64_t expiresUnix,
        uint64_t inventoryVersion,
        const std::vector<VoucherEntry> &entries,
        const std::string &secret);

    // --- verifying (game server) ---------------------------------------------
    struct Parsed
    {
        uint64_t steamId{};
        uint64_t issued{};
        uint64_t expires{};
        uint64_t inventoryVersion{};
        std::vector<VoucherEntry> entries;
    };

    enum class Result
    {
        Ok,
        Malformed,
        BadSignature,
        WrongSteamId,
        Expired,
    };

    const char *ResultName(Result result);

    // Checks the signature FIRST, over the bytes as received, and only then
    // parses the body -- nothing in an unsigned voucher is ever interpreted.
    Result Verify(const std::string &text,
        const std::string &secret,
        uint64_t expectedSteamId,
        uint64_t nowUnix,
        Parsed &out);

    // Parses without checking anything. For tools and tests.
    bool Parse(const std::string &text, Parsed &out, std::string &signatureOut);

    // The look of a CSOEconItem, for the server to match against a voucher.
    VoucherEntry EntryFromItem(const CSOEconItem &item);

    // Matches items against a voucher's entries with multiplicity: two
    // identical skins need two entries. Take() consumes an entry; a copy of
    // the matcher per message is how repeated messages do not consume each
    // other's entries.
    // 7 Oct 2026: the entries of ONE voucher, sorted into buckets by match key
    // once, when the voucher arrives. The matcher used to rebuild its buckets
    // from the whole voucher for every message a client sent, finding each
    // bucket by walking a list and comparing strings -- for a player with a
    // thousand items that is around a million string compares per message,
    // on the game server's GC thread. Built once per voucher and looked up by
    // hash, a message now costs one lookup per item it shows.
    class MatchIndex
    {
    public:
        MatchIndex() = default;
        explicit MatchIndex(const std::vector<VoucherEntry> &entries);

    private:
        friend class Matcher;
        // match key -> the seeds of every entry with that key, in voucher order
        std::unordered_map<std::string, std::vector<int32_t>> m_buckets;
    };

    class Matcher
    {
    public:
        // builds an index of its own: for tests, tools and one-off checks
        explicit Matcher(const std::vector<VoucherEntry> &entries);

        // uses an index built earlier, which must outlive the matcher. This
        // is the one the game server uses for every message.
        explicit Matcher(const MatchIndex &index);

        bool Take(const VoucherEntry &item);

    private:
        const MatchIndex &Index() const { return m_external ? *m_external : m_own; }

        MatchIndex m_own;                      // filled by the first constructor only
        const MatchIndex *m_external{};        // set by the second
        // The seeds still free to be taken, per bucket. A bucket is copied
        // out of the index the first time something is taken from it, so the
        // index itself is never changed and can serve the next message.
        std::unordered_map<std::string, std::vector<int32_t>> m_remaining;
    };
}
