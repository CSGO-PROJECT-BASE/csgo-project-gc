#include "stdafx.h"
#include "voucher.h"

#include <algorithm>
#include <cstring>

// ---------------------------------------------------------------------------
// SHA-256 and HMAC-SHA256, self-contained.
//
// Written out here rather than taken from Crypto++ because this file is also
// compiled into the host's csgo_gc_mint library, which does not link
// Crypto++ (and should not have to: the host is a launcher build, and the
// only thing it needs from a crypto library is these two functions). FIPS
// 180-4 / RFC 2104, nothing clever.
// ---------------------------------------------------------------------------

namespace
{

struct Sha256
{
    uint32_t state[8];
    uint64_t bitLength;
    uint8_t buffer[64];
    size_t bufferLength;

    static constexpr uint32_t K[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
        0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
    };

    static uint32_t Rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

    Sha256()
    {
        Reset();
    }

    void Reset()
    {
        state[0] = 0x6a09e667; state[1] = 0xbb67ae85; state[2] = 0x3c6ef372; state[3] = 0xa54ff53a;
        state[4] = 0x510e527f; state[5] = 0x9b05688c; state[6] = 0x1f83d9ab; state[7] = 0x5be0cd19;
        bitLength = 0;
        bufferLength = 0;
    }

    void Block(const uint8_t *p)
    {
        uint32_t w[64];
        for (int i = 0; i < 16; i++)
        {
            w[i] = (uint32_t(p[i * 4]) << 24) | (uint32_t(p[i * 4 + 1]) << 16) | (uint32_t(p[i * 4 + 2]) << 8) | uint32_t(p[i * 4 + 3]);
        }
        for (int i = 16; i < 64; i++)
        {
            uint32_t s0 = Rotr(w[i - 15], 7) ^ Rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            uint32_t s1 = Rotr(w[i - 2], 17) ^ Rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }

        uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
        uint32_t e = state[4], f = state[5], g = state[6], h = state[7];
        for (int i = 0; i < 64; i++)
        {
            uint32_t S1 = Rotr(e, 6) ^ Rotr(e, 11) ^ Rotr(e, 25);
            uint32_t ch = (e & f) ^ (~e & g);
            uint32_t t1 = h + S1 + ch + K[i] + w[i];
            uint32_t S0 = Rotr(a, 2) ^ Rotr(a, 13) ^ Rotr(a, 22);
            uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t t2 = S0 + maj;
            h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        state[0] += a; state[1] += b; state[2] += c; state[3] += d;
        state[4] += e; state[5] += f; state[6] += g; state[7] += h;
    }

    void Update(const void *data, size_t size)
    {
        const uint8_t *p = static_cast<const uint8_t *>(data);
        bitLength += uint64_t(size) * 8;
        while (size > 0)
        {
            size_t take = std::min(size, size_t(64) - bufferLength);
            memcpy(buffer + bufferLength, p, take);
            bufferLength += take;
            p += take;
            size -= take;
            if (bufferLength == 64)
            {
                Block(buffer);
                bufferLength = 0;
            }
        }
    }

    void Final(uint8_t out[32])
    {
        uint64_t bits = bitLength;
        uint8_t pad = 0x80;
        Update(&pad, 1);
        uint8_t zero = 0;
        while (bufferLength != 56)
        {
            Update(&zero, 1);
        }
        uint8_t length[8];
        for (int i = 7; i >= 0; i--)
        {
            length[i] = uint8_t(bits & 0xff);
            bits >>= 8;
        }
        Update(length, 8);
        for (int i = 0; i < 8; i++)
        {
            out[i * 4] = uint8_t(state[i] >> 24);
            out[i * 4 + 1] = uint8_t(state[i] >> 16);
            out[i * 4 + 2] = uint8_t(state[i] >> 8);
            out[i * 4 + 3] = uint8_t(state[i]);
        }
    }
};

std::string HexOf(const uint8_t *bytes, size_t size)
{
    static const char *digits = "0123456789abcdef";
    std::string hex;
    hex.reserve(size * 2);
    for (size_t i = 0; i < size; i++)
    {
        hex.push_back(digits[bytes[i] >> 4]);
        hex.push_back(digits[bytes[i] & 0xf]);
    }
    return hex;
}

std::string HexOf(const std::string &bytes)
{
    return HexOf(reinterpret_cast<const uint8_t *>(bytes.data()), bytes.size());
}

// Turns hex text back into bytes.
bool UnhexInto(const std::string &hex, std::string &out)
{
    if (hex.size() % 2)
    {
        return false;
    }
    out.clear();
    out.reserve(hex.size() / 2);
    auto nibble = [](char c, int &value) {
        if (c >= '0' && c <= '9') { value = c - '0'; return true; }
        if (c >= 'a' && c <= 'f') { value = c - 'a' + 10; return true; }
        if (c >= 'A' && c <= 'F') { value = c - 'A' + 10; return true; }
        return false;
    };
    for (size_t i = 0; i < hex.size(); i += 2)
    {
        int hi, lo;
        if (!nibble(hex[i], hi) || !nibble(hex[i + 1], lo))
        {
            return false;
        }
        out.push_back(char((hi << 4) | lo));
    }
    return true;
}

// constant-time compare so the signature check cannot be timed
bool SameHex(const std::string &a, const std::string &b)
{
    if (a.size() != b.size())
    {
        return false;
    }
    unsigned diff = 0;
    for (size_t i = 0; i < a.size(); i++)
    {
        diff |= unsigned(a[i]) ^ unsigned(b[i]);
    }
    return diff == 0;
}

bool ParseU64(const std::string &text, uint64_t &out)
{
    if (text.empty() || text.size() > 20)
    {
        return false;
    }
    uint64_t value = 0;
    for (char c : text)
    {
        if (c < '0' || c > '9')
        {
            return false;
        }
        value = value * 10 + uint64_t(c - '0');
    }
    out = value;
    return true;
}

bool ParseU32(const std::string &text, uint32_t &out)
{
    uint64_t wide;
    if (!ParseU64(text, wide) || wide > 0xffffffffull)
    {
        return false;
    }
    out = uint32_t(wide);
    return true;
}

std::vector<std::string> SplitTabs(const std::string &line)
{
    std::vector<std::string> fields;
    size_t start = 0;
    while (true)
    {
        size_t tab = line.find('\t', start);
        if (tab == std::string::npos)
        {
            fields.push_back(line.substr(start));
            break;
        }
        fields.push_back(line.substr(start, tab - start));
        start = tab + 1;
    }
    return fields;
}

bool ParseEntry(const std::string &line, VoucherEntry &entry)
{
    // i <def> <kit> <seed|*> <wearhex|-> <st> <namehex|-> <stickers|->
    std::vector<std::string> f = SplitTabs(line);
    if (f.size() != 8 || f[0] != "i")
    {
        return false;
    }
    if (!ParseU32(f[1], entry.defIndex) || !ParseU32(f[2], entry.paintKit))
    {
        return false;
    }
    if (f[3] == "*")
    {
        entry.seed = VoucherEntry::AnySeed;
    }
    else
    {
        uint32_t seed;
        if (!ParseU32(f[3], seed) || seed > 0x7fffffffu)
        {
            return false;
        }
        entry.seed = int32_t(seed);
    }
    if (f[4] == "-")
    {
        entry.hasWear = false;
        entry.wearBits = 0;
    }
    else
    {
        std::string bytes;
        if (f[4].size() != 8 || !UnhexInto(f[4], bytes))
        {
            return false;
        }
        entry.hasWear = true;
        entry.wearBits = (uint32_t(uint8_t(bytes[0])) << 24) | (uint32_t(uint8_t(bytes[1])) << 16)
            | (uint32_t(uint8_t(bytes[2])) << 8) | uint32_t(uint8_t(bytes[3]));
    }
    if (f[5] != "0" && f[5] != "1")
    {
        return false;
    }
    entry.statTrak = f[5] == "1";
    if (f[6] == "-")
    {
        entry.customName.clear();
    }
    else if (!UnhexInto(f[6], entry.customName))
    {
        return false;
    }
    for (uint32_t &sticker : entry.stickers)
    {
        sticker = 0;
    }
    if (f[7] != "-")
    {
        std::vector<std::string> kits;
        size_t start = 0;
        while (true)
        {
            size_t comma = f[7].find(',', start);
            kits.push_back(f[7].substr(start, comma == std::string::npos ? std::string::npos : comma - start));
            if (comma == std::string::npos)
            {
                break;
            }
            start = comma + 1;
        }
        if (kits.size() != VoucherEntry::StickerSlots)
        {
            return false;
        }
        for (int slot = 0; slot < VoucherEntry::StickerSlots; slot++)
        {
            if (!ParseU32(kits[slot], entry.stickers[slot]))
            {
                return false;
            }
        }
    }
    return true;
}

} // namespace

// ---------------------------------------------------------------------------

// The canonical line:
// "i\t<def>\t<kit>\t<seed|*>\t<wearhex|->\t<st>\t<namehex|->\t<k,k,k,k,k|->".
std::string VoucherEntry::Canonical() const
{
    std::string line = "i\t" + std::to_string(defIndex) + '\t' + std::to_string(paintKit) + '\t';
    line += seed == AnySeed ? std::string("*") : std::to_string(seed);
    line += '\t';
    if (hasWear)
    {
        uint8_t bytes[4] = { uint8_t(wearBits >> 24), uint8_t(wearBits >> 16), uint8_t(wearBits >> 8), uint8_t(wearBits) };
        line += HexOf(bytes, 4);
    }
    else
    {
        line += '-';
    }
    line += '\t';
    line += statTrak ? '1' : '0';
    line += '\t';
    line += customName.empty() ? std::string("-") : HexOf(customName);
    line += '\t';
    bool anySticker = false;
    for (uint32_t sticker : stickers)
    {
        anySticker = anySticker || sticker != 0;
    }
    if (anySticker)
    {
        for (int slot = 0; slot < StickerSlots; slot++)
        {
            if (slot)
            {
                line += ',';
            }
            line += std::to_string(stickers[slot]);
        }
    }
    else
    {
        line += '-';
    }
    return line;
}

std::string VoucherEntry::MatchKey() const
{
    VoucherEntry copy = *this;
    copy.seed = AnySeed;
    return copy.Canonical();
}

namespace Voucher
{

std::string Sha256Hex(const void *data, size_t size)
{
    Sha256 sha;
    sha.Update(data, size);
    uint8_t digest[32];
    sha.Final(digest);
    return HexOf(digest, 32);
}

// Makes the signature of a text with a secret key (HMAC-SHA256).
std::string HmacSha256Hex(const std::string &key, const void *data, size_t size)
{
    uint8_t keyBlock[64] = {};
    if (key.size() > 64)
    {
        Sha256 sha;
        sha.Update(key.data(), key.size());
        uint8_t digest[32];
        sha.Final(digest);
        memcpy(keyBlock, digest, 32);
    }
    else
    {
        memcpy(keyBlock, key.data(), key.size());
    }

    uint8_t ipad[64], opad[64];
    for (int i = 0; i < 64; i++)
    {
        ipad[i] = keyBlock[i] ^ 0x36;
        opad[i] = keyBlock[i] ^ 0x5c;
    }

    Sha256 inner;
    inner.Update(ipad, 64);
    inner.Update(data, size);
    uint8_t innerDigest[32];
    inner.Final(innerDigest);

    Sha256 outer;
    outer.Update(opad, 64);
    outer.Update(innerDigest, 32);
    uint8_t digest[32];
    outer.Final(digest);
    return HexOf(digest, 32);
}

// Turns bytes into base64 text.
std::string Base64Encode(const std::string &bytes)
{
    static const char *alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((bytes.size() + 2) / 3 * 4);
    size_t i = 0;
    while (i + 2 < bytes.size())
    {
        uint32_t n = (uint32_t(uint8_t(bytes[i])) << 16) | (uint32_t(uint8_t(bytes[i + 1])) << 8) | uint32_t(uint8_t(bytes[i + 2]));
        out.push_back(alphabet[(n >> 18) & 63]);
        out.push_back(alphabet[(n >> 12) & 63]);
        out.push_back(alphabet[(n >> 6) & 63]);
        out.push_back(alphabet[n & 63]);
        i += 3;
    }
    if (i + 1 == bytes.size())
    {
        uint32_t n = uint32_t(uint8_t(bytes[i])) << 16;
        out.push_back(alphabet[(n >> 18) & 63]);
        out.push_back(alphabet[(n >> 12) & 63]);
        out += "==";
    }
    else if (i + 2 == bytes.size())
    {
        uint32_t n = (uint32_t(uint8_t(bytes[i])) << 16) | (uint32_t(uint8_t(bytes[i + 1])) << 8);
        out.push_back(alphabet[(n >> 18) & 63]);
        out.push_back(alphabet[(n >> 12) & 63]);
        out.push_back(alphabet[(n >> 6) & 63]);
        out.push_back('=');
    }
    return out;
}

// Turns base64 text back into bytes.
bool Base64Decode(const std::string &text, std::string &bytesOut)
{
    auto value = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    bytesOut.clear();
    bytesOut.reserve(text.size() / 4 * 3);
    uint32_t accumulator = 0;
    int bits = 0;
    for (char c : text)
    {
        if (c == '=' || c == '\r' || c == '\n')
        {
            continue;
        }
        int v = value(c);
        if (v < 0)
        {
            return false;
        }
        accumulator = (accumulator << 6) | uint32_t(v);
        bits += 6;
        if (bits >= 8)
        {
            bits -= 8;
            bytesOut.push_back(char((accumulator >> bits) & 0xff));
        }
    }
    return true;
}

// The body is every line before the signature line, newline-terminated, and
// that is exactly what is signed -- the server hashes the bytes it received,
// so nothing about the entries is interpreted before the signature is known
// to be good.
static std::string Body(uint64_t steamId,
    uint64_t issuedUnix,
    uint64_t expiresUnix,
    uint64_t inventoryVersion,
    const std::vector<VoucherEntry> &entries)
{
    std::string body = "CSVOUCHER\t" + std::to_string(FormatVersion) + '\n';
    body += "steamid\t" + std::to_string(steamId) + '\n';
    body += "issued\t" + std::to_string(issuedUnix) + '\n';
    body += "expires\t" + std::to_string(expiresUnix) + '\n';
    body += "version\t" + std::to_string(inventoryVersion) + '\n';
    body += "count\t" + std::to_string(entries.size()) + '\n';

    // sorted, so the same inventory always signs to the same bytes whatever
    // order the database returned it in
    std::vector<std::string> lines;
    lines.reserve(entries.size());
    for (const VoucherEntry &entry : entries)
    {
        lines.push_back(entry.Canonical());
    }
    std::sort(lines.begin(), lines.end());
    for (const std::string &line : lines)
    {
        body += line;
        body += '\n';
    }
    return body;
}

std::string Build(uint64_t steamId,
    uint64_t issuedUnix,
    uint64_t expiresUnix,
    uint64_t inventoryVersion,
    const std::vector<VoucherEntry> &entries,
    const std::string &secret)
{
    std::string body = Body(steamId, issuedUnix, expiresUnix, inventoryVersion, entries);
    return body + "sig\t" + HmacSha256Hex(secret, body.data(), body.size()) + '\n';
}

const char *ResultName(Result result)
{
    switch (result)
    {
    case Result::Ok: return "ok";
    case Result::Malformed: return "malformed";
    case Result::BadSignature: return "bad signature";
    case Result::WrongSteamId: return "wrong steam id";
    case Result::Expired: return "expired";
    }
    return "?";
}

// Splits off the trailing "sig\t<hex>\n" line. bodyOut is what was signed.
static bool SplitSignature(const std::string &text, std::string &bodyOut, std::string &signatureOut)
{
    // the body ends with '\n', then "sig\t...\n"
    if (text.size() < 5 || text.back() != '\n')
    {
        return false;
    }
    size_t lineStart = text.rfind('\n', text.size() - 2);
    lineStart = lineStart == std::string::npos ? 0 : lineStart + 1;
    std::string line = text.substr(lineStart, text.size() - 1 - lineStart);
    if (line.rfind("sig\t", 0) != 0)
    {
        return false;
    }
    signatureOut = line.substr(4);
    bodyOut = text.substr(0, lineStart);
    return signatureOut.size() == 64 && !bodyOut.empty();
}

// Reads a player's proof of their items, line by line.
static bool ParseBody(const std::string &body, Parsed &out)
{
    out = Parsed{};
    size_t start = 0;
    int lineNumber = 0;
    uint64_t count = 0;
    bool haveCount = false;
    while (start < body.size())
    {
        size_t end = body.find('\n', start);
        if (end == std::string::npos)
        {
            return false; // every line is newline-terminated
        }
        std::string line = body.substr(start, end - start);
        start = end + 1;

        if (lineNumber < 6)
        {
            std::vector<std::string> f = SplitTabs(line);
            if (f.size() != 2)
            {
                return false;
            }
            uint64_t value;
            if (!ParseU64(f[1], value))
            {
                return false;
            }
            switch (lineNumber)
            {
            case 0: if (f[0] != "CSVOUCHER" || value != uint64_t(FormatVersion)) return false; break;
            case 1: if (f[0] != "steamid") return false; out.steamId = value; break;
            case 2: if (f[0] != "issued") return false; out.issued = value; break;
            case 3: if (f[0] != "expires") return false; out.expires = value; break;
            case 4: if (f[0] != "version") return false; out.inventoryVersion = value; break;
            case 5: if (f[0] != "count") return false; count = value; haveCount = true; break;
            }
        }
        else
        {
            VoucherEntry entry;
            if (!ParseEntry(line, entry))
            {
                return false;
            }
            out.entries.push_back(std::move(entry));
        }
        lineNumber++;
    }
    return haveCount && out.entries.size() == count;
}

bool Parse(const std::string &text, Parsed &out, std::string &signatureOut)
{
    std::string body;
    return SplitSignature(text, body, signatureOut) && ParseBody(body, out);
}

// Checks the signature FIRST, over the bytes as received, and only then parses
// the body -- nothing in an unsigned voucher is ever interpreted.
Result Verify(const std::string &text,
    const std::string &secret,
    uint64_t expectedSteamId,
    uint64_t nowUnix,
    Parsed &out)
{
    std::string body, signature;
    if (!SplitSignature(text, body, signature))
    {
        return Result::Malformed;
    }
    if (!SameHex(signature, HmacSha256Hex(secret, body.data(), body.size())))
    {
        return Result::BadSignature;
    }
    if (!ParseBody(body, out))
    {
        return Result::Malformed;
    }
    if (out.steamId != expectedSteamId)
    {
        return Result::WrongSteamId;
    }
    if (nowUnix > out.expires)
    {
        return Result::Expired;
    }
    return Result::Ok;
}

// Attribute value bytes are the raw 4 bytes csgo_gc stores: a float for the
// "stored_as_integer 0" attributes (paint kit, seed, wear) and a uint32 for
// the integer ones (sticker ids, kill eater). Read as such, no schema needed.
static bool AttributeFloat(const CSOEconItem &item, uint32_t defIndex, float &out)
{
    for (const CSOEconItemAttribute &attribute : item.attribute())
    {
        if (attribute.def_index() == defIndex && attribute.value_bytes().size() == sizeof(float))
        {
            memcpy(&out, attribute.value_bytes().data(), sizeof(float));
            return true;
        }
    }
    return false;
}

static bool AttributeUint32(const CSOEconItem &item, uint32_t defIndex, uint32_t &out)
{
    for (const CSOEconItemAttribute &attribute : item.attribute())
    {
        if (attribute.def_index() == defIndex && attribute.value_bytes().size() == sizeof(uint32_t))
        {
            memcpy(&out, attribute.value_bytes().data(), sizeof(uint32_t));
            return true;
        }
    }
    return false;
}

static bool HasAttribute(const CSOEconItem &item, uint32_t defIndex)
{
    for (const CSOEconItemAttribute &attribute : item.attribute())
    {
        if (attribute.def_index() == defIndex)
        {
            return true;
        }
    }
    return false;
}

// The look of a CSOEconItem, for the server to match against a voucher.
VoucherEntry EntryFromItem(const CSOEconItem &item)
{
    constexpr uint32_t AttributeTexturePrefab = 6;
    constexpr uint32_t AttributeTextureSeed = 7;
    constexpr uint32_t AttributeTextureWear = 8;
    constexpr uint32_t AttributeKillEater = 80;
    constexpr uint32_t AttributeStickerId0 = 113;

    VoucherEntry entry;
    entry.defIndex = item.def_index();
    // CS2 ports (6 Nov 2026): the client hands the game a port's CS2-mesh item,
    // 9000 + N (ItemSchema::Cs2MeshDefIndex), so that is the def the server is
    // shown -- but the host stores and vouches the stock gun N. Matched as N:
    // the look (kit, seed, wear, stickers) is the same item either way. The
    // same range as refund.cpp's StockItemDef and cs2_items.cpp; the
    // operation's 99xx items are never equipped and keep their own def.
    if (entry.defIndex > 9000 && entry.defIndex < 9256)
    {
        entry.defIndex -= 9000;
    }

    float value;
    if (AttributeFloat(item, AttributeTexturePrefab, value) && value > 0.0f)
    {
        entry.paintKit = uint32_t(value);
    }
    if (AttributeFloat(item, AttributeTextureSeed, value) && value >= 0.0f)
    {
        entry.seed = int32_t(value);
    }
    else
    {
        // no pattern attribute at all (a base item): matched as seed 0, which
        // is what a base item's voucher entry says too
        entry.seed = 0;
    }
    if (AttributeFloat(item, AttributeTextureWear, value))
    {
        entry.hasWear = true;
        memcpy(&entry.wearBits, &value, sizeof(value));
    }
    entry.statTrak = HasAttribute(item, AttributeKillEater);
    entry.customName = item.custom_name();
    for (int slot = 0; slot < VoucherEntry::StickerSlots; slot++)
    {
        uint32_t kit;
        if (AttributeUint32(item, AttributeStickerId0 + uint32_t(slot) * 4, kit))
        {
            entry.stickers[slot] = kit;
        }
    }
    return entry;
}

// 7 Oct 2026: see MatchIndex in voucher.h for why this is built once and kept.
MatchIndex::MatchIndex(const std::vector<VoucherEntry> &entries)
{
    m_buckets.reserve(entries.size());
    for (const VoucherEntry &entry : entries)
    {
        m_buckets[entry.MatchKey()].push_back(entry.seed);
    }
}

Matcher::Matcher(const std::vector<VoucherEntry> &entries)
    : m_own{ entries }
{
}

Matcher::Matcher(const MatchIndex &index)
    : m_external{ &index }
{
}

// Uses up one line of the proof for an item. An exact line first, a loose one
// only when there is no exact one.
bool Matcher::Take(const VoucherEntry &item)
{
    std::string key = item.MatchKey();

    auto remaining = m_remaining.find(key);
    if (remaining == m_remaining.end())
    {
        const auto bucket = Index().m_buckets.find(key);
        if (bucket == Index().m_buckets.end())
        {
            return false;
        }
        remaining = m_remaining.emplace(std::move(key), bucket->second).first;
    }

    std::vector<int32_t> &seeds = remaining->second;
    // an exact seed first, so a wildcard entry is not spent on an item
    // that a seeded entry could have covered
    for (size_t i = 0; i < seeds.size(); i++)
    {
        if (seeds[i] == item.seed)
        {
            seeds.erase(seeds.begin() + i);
            return true;
        }
    }
    for (size_t i = 0; i < seeds.size(); i++)
    {
        if (seeds[i] == VoucherEntry::AnySeed)
        {
            seeds.erase(seeds.begin() + i);
            return true;
        }
    }
    return false;
}

} // namespace Voucher
