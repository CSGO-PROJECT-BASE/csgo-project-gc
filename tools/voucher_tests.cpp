// Inventory voucher tests (csgo_gc/voucher.cpp).
//
// The voucher is the only thing standing between a replaced csgc.dll and
// any skin in the game, and it is also the thing that decides whether an
// honest player's items reach the match. Both halves are tested here:
//
//   FORGERY   nothing without the secret verifies, no field can be edited
//             after signing, a voucher cannot be lent to another account or
//             used past its expiry.
//   FAIRNESS  the entry the HOST signs for an item and the entry the SERVER
//             derives from the same item as the game holds it are the same
//             line -- for every shape of item the launcher writes. A drift
//             here does not let anyone cheat; it deletes a real player's
//             skins, which is how this system actually failed in the field.
//
// The fairness half re-creates what the launcher writes into inventory.txt
// ("6"/"7" as "<int>.000000", "8" as "%.6f", sticker ids as integers) and
// reads it back the way csgo_gc does, so the two derivations meet in the
// middle exactly as they do on a live server.
//
//   csgo_gc/tools/run_voucher_tests.sh
#include "voucher.cpp"

#include <cstdio>
#include <cstdlib>
#include <string>

namespace
{

int g_failures = 0;
int g_checks = 0;

void Check(bool condition, const std::string &what)
{
    g_checks++;
    if (!condition)
    {
        g_failures++;
        std::printf("  FAIL %s\n", what.c_str());
    }
}

void CheckEqual(const std::string &got, const std::string &want, const std::string &what)
{
    g_checks++;
    if (got != want)
    {
        g_failures++;
        std::printf("  FAIL %s\n    got  %s\n    want %s\n", what.c_str(), got.c_str(), want.c_str());
    }
}

const std::string kSecret = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
constexpr uint64_t kSteamId = 76561198000000001ull;
constexpr uint64_t kNow = 1789000000ull;
constexpr uint64_t kTtl = 3 * 60 * 60;

// --- the game's side: an item as csgo_gc holds it after reading the file ----

// The launcher writes float attributes as text and csgo_gc parses them back
// with from_chars, so the test goes through the same text.
void AddFloatAttributeFromText(CSOEconItem &item, uint32_t defIndex, const char *text)
{
    const float value = std::strtof(text, nullptr);
    CSOEconItemAttribute *attribute = item.add_attribute();
    attribute->set_def_index(defIndex);
    attribute->set_value_bytes(&value, sizeof(value));
}

void AddUintAttribute(CSOEconItem &item, uint32_t defIndex, uint32_t value)
{
    CSOEconItemAttribute *attribute = item.add_attribute();
    attribute->set_def_index(defIndex);
    attribute->set_value_bytes(&value, sizeof(value));
}

// A painted weapon exactly as write_gc_inventory emits it and ReadItem parses
// it: paint kit and seed as "<int>.000000", wear as "%.6f".
CSOEconItem PaintedItem(uint32_t defIndex, int paintKit, int paintSeed, float wear)
{
    CSOEconItem item;
    item.set_def_index(defIndex);
    char text[64];
    std::snprintf(text, sizeof(text), "%d.000000", paintKit);
    AddFloatAttributeFromText(item, 6, text);
    std::snprintf(text, sizeof(text), "%d.000000", paintSeed);
    AddFloatAttributeFromText(item, 7, text);
    std::snprintf(text, sizeof(text), "%.6f", wear);
    AddFloatAttributeFromText(item, 8, text);
    return item;
}

// --- the host's side: the entry the launcher signs (gc_look_of's rules) -----

VoucherEntry HostEntryForPainted(uint32_t defIndex, int paintKit, int paintSeed, float wear)
{
    VoucherEntry entry;
    entry.defIndex = defIndex;
    entry.paintKit = static_cast<uint32_t>(paintKit);
    entry.seed = paintSeed > 0 ? paintSeed : VoucherEntry::AnySeed;
    char text[64];
    std::snprintf(text, sizeof(text), "%.6f", wear);
    const float rounded = std::strtof(text, nullptr);
    entry.hasWear = true;
    std::memcpy(&entry.wearBits, &rounded, sizeof(rounded));
    return entry;
}

std::string Sign(const std::vector<VoucherEntry> &entries, uint64_t steamId = kSteamId,
    uint64_t issued = kNow, uint64_t expires = kNow + kTtl)
{
    return Voucher::Build(steamId, issued, expires, 42, entries, kSecret);
}

// ---------------------------------------------------------------------------

void TestSignatureProtectsEverything()
{
    std::printf("== a voucher cannot be forged or edited ==\n");

    std::vector<VoucherEntry> entries{ HostEntryForPainted(7, 456, 624, 0.1234f) };
    const std::string voucher = Sign(entries);

    Voucher::Parsed parsed;
    Check(Voucher::Verify(voucher, kSecret, kSteamId, kNow, parsed) == Voucher::Result::Ok,
        "an untouched voucher verifies");
    Check(parsed.entries.size() == 1, "its entry survives the round trip");

    Check(Voucher::Verify(voucher, "not the secret", kSteamId, kNow, parsed) == Voucher::Result::BadSignature,
        "the wrong secret does not verify");

    // Edit each field of the body in turn: every one is under the signature.
    const char *edits[][2] = {
        { "\ti\t7\t456", "\ti\t7\t999" },      // a different paint kit
        { "\t624\t", "\t625\t" },               // a different pattern
        { "steamid\t76561198000000001", "steamid\t76561198000000002" },
        { "expires\t", "expires\t9" },
    };
    for (const auto &edit : edits)
    {
        std::string tampered = voucher;
        const size_t at = tampered.find(edit[0]);
        if (at == std::string::npos)
        {
            continue;
        }
        tampered.replace(at, std::strlen(edit[0]), edit[1]);
        Voucher::Parsed ignored;
        Check(Voucher::Verify(tampered, kSecret, kSteamId, kNow, ignored) != Voucher::Result::Ok,
            std::string("editing '") + edit[0] + "' invalidates it");
    }

    // A voucher made for someone else, or kept past its window.
    const std::string other = Sign(entries, kSteamId + 1);
    Voucher::Parsed ignored;
    Check(Voucher::Verify(other, kSecret, kSteamId, kNow, ignored) == Voucher::Result::WrongSteamId,
        "another account's voucher is refused");
    Check(Voucher::Verify(voucher, kSecret, kSteamId, kNow + kTtl + 1, ignored) == Voucher::Result::Expired,
        "an expired voucher is refused");
    Check(Voucher::Verify(voucher, kSecret, kSteamId, kNow + kTtl, ignored) == Voucher::Result::Ok,
        "a voucher is good up to its last second");

    // Nothing in an unsigned voucher is interpreted: a body with no signature
    // line, and one with a signature of the right shape but wrong value.
    Check(Voucher::Verify("CSVOUCHER\t1\n", kSecret, kSteamId, kNow, ignored) == Voucher::Result::Malformed,
        "a body with no signature is malformed");
    std::string zeroSig = voucher.substr(0, voucher.rfind("sig\t")) + "sig\t" + std::string(64, '0') + "\n";
    Check(Voucher::Verify(zeroSig, kSecret, kSteamId, kNow, ignored) == Voucher::Result::BadSignature,
        "a wrong signature of the right shape is refused");

    // The same inventory in a different order signs to the same bytes.
    std::vector<VoucherEntry> reordered{ HostEntryForPainted(9, 424, 243, 0.02f),
        HostEntryForPainted(7, 456, 624, 0.1234f) };
    std::vector<VoucherEntry> forward{ reordered[1], reordered[0] };
    CheckEqual(Sign(reordered), Sign(forward), "entry order does not change the signature");
}

void TestHostAndServerAgree()
{
    std::printf("== the host's entry and the server's entry are the same line ==\n");

    struct Case
    {
        const char *what;
        CSOEconItem item;
        VoucherEntry host;
    };
    std::vector<Case> cases;

    {
        // An ordinary skin.
        Case c{ "a painted rifle", PaintedItem(7, 456, 624, 0.1234567f),
            HostEntryForPainted(7, 456, 624, 0.1234567f) };
        cases.push_back(std::move(c));
    }
    {
        // A knife: same shape, a def index over 500.
        Case c{ "a knife", PaintedItem(507, 415, 12, 0.0079f), HostEntryForPainted(507, 415, 12, 0.0079f) };
        cases.push_back(std::move(c));
    }
    {
        // A wear whose float needs all six decimals, and a seed the host did
        // not pin (a legacy row with no stored pattern: the writer derives one
        // from the local id and the host signs a wildcard).
        CSOEconItem item = PaintedItem(60, 1102, 731, 0.567891f);
        VoucherEntry host = HostEntryForPainted(60, 1102, 0, 0.567891f);
        Case c{ "a legacy row with no stored pattern", std::move(item), host };
        cases.push_back(std::move(c));
    }
    {
        // StatTrak: the presence of attribute 80, never its value.
        CSOEconItem item = PaintedItem(7, 180, 678, 0.25f);
        AddUintAttribute(item, 80, 1337);
        AddUintAttribute(item, 81, 0);
        VoucherEntry host = HostEntryForPainted(7, 180, 678, 0.25f);
        host.statTrak = true;
        Case c{ "a StatTrak weapon mid-match", std::move(item), host };
        cases.push_back(std::move(c));
    }
    {
        // A name tag. The launcher sanitises the text the same way for the
        // file and for the voucher (gc_sanitized_name is sanitize_kv_value).
        CSOEconItem item = PaintedItem(7, 456, 624, 0.3f);
        item.set_custom_name("a player sold me weed");
        VoucherEntry host = HostEntryForPainted(7, 456, 624, 0.3f);
        host.customName = "a player sold me weed";
        Case c{ "a named weapon", std::move(item), host };
        cases.push_back(std::move(c));
    }
    {
        // Stickers, including a gap: slot 3 filled, the rest empty.
        CSOEconItem item = PaintedItem(7, 44, 531, 0.14f);
        AddUintAttribute(item, 113 + 3 * 4, 4747);
        AddFloatAttributeFromText(item, 114 + 3 * 4, "0.000000");
        VoucherEntry host = HostEntryForPainted(7, 44, 531, 0.14f);
        host.stickers[3] = 4747;
        Case c{ "a stickered weapon", std::move(item), host };
        cases.push_back(std::move(c));
    }
    {
        // All five slots.
        CSOEconItem item = PaintedItem(7, 1004, 12, 0.07f);
        VoucherEntry host = HostEntryForPainted(7, 1004, 12, 0.07f);
        for (int slot = 0; slot < 5; slot++)
        {
            AddUintAttribute(item, 113 + static_cast<uint32_t>(slot) * 4, 3048u + slot);
            host.stickers[slot] = 3048u + slot;
        }
        Case c{ "five stickers", std::move(item), host };
        cases.push_back(std::move(c));
    }
    {
        // A BASE item: a stock gun wearing a name tag. The writer emits no
        // 6/7/8 at all, so the server sees no paint kit, no pattern and no
        // wear -- and the host must say exactly that.
        CSOEconItem item;
        item.set_def_index(7);
        item.set_custom_name("my ak");
        VoucherEntry host;
        host.defIndex = 7;
        host.seed = 0;
        host.customName = "my ak";
        Case c{ "a base weapon with a name tag", std::move(item), host };
        cases.push_back(std::move(c));
    }
    {
        // A standalone sticker: the carrier item with the kit in slot 0.
        CSOEconItem item;
        item.set_def_index(1209);
        AddUintAttribute(item, 113, 6026);
        VoucherEntry host;
        host.defIndex = 1209;
        host.seed = 0;
        host.stickers[0] = 6026;
        Case c{ "a loose sticker", std::move(item), host };
        cases.push_back(std::move(c));
    }
    {
        // A case, a collectible, a name tag: def index and nothing else.
        CSOEconItem item;
        item.set_def_index(4880);
        VoucherEntry host;
        host.defIndex = 4880;
        host.seed = 0;
        Case c{ "a container", std::move(item), host };
        cases.push_back(std::move(c));
    }
    {
        // A storage-unit link (272/273) and the casket-id low half csgo_gc
        // stamps on load must not reach the entry: where an item is stored is
        // not what it looks like.
        CSOEconItem item = PaintedItem(7, 456, 624, 0.1234567f);
        AddUintAttribute(item, 272, 123456);
        AddUintAttribute(item, 273, 500001234);
        Case c{ "an item inside a storage unit", std::move(item),
            HostEntryForPainted(7, 456, 624, 0.1234567f) };
        cases.push_back(std::move(c));
    }
    {
        // A souvenir's tournament id (137) is not part of the look either.
        CSOEconItem item = PaintedItem(9, 422, 385, 0.09f);
        AddUintAttribute(item, 137, 21);
        Case c{ "a souvenir", std::move(item), HostEntryForPainted(9, 422, 385, 0.09f) };
        cases.push_back(std::move(c));
    }

    {
        // A CS2 port as the client shows it (6 Nov 2026): the CS2-mesh item
        // 9007 with its CS2 kit, while the host vouches the stock AK (7).
        CSOEconItem item = PaintedItem(9007, 1449, 525, 0.0001f);
        Case c{ "a CS2 port on its CS2-mesh item (9007 = AK-47 7)", std::move(item),
            HostEntryForPainted(7, 1449, 525, 0.0001f) };
        cases.push_back(std::move(c));
    }

    for (const Case &testCase : cases)
    {
        const VoucherEntry fromGame = Voucher::EntryFromItem(testCase.item);
        // The wildcard seed is the one field that is deliberately not equal:
        // it is compared by the matcher, not by the line.
        VoucherEntry hostCopy = testCase.host;
        const bool wildcard = hostCopy.seed == VoucherEntry::AnySeed;
        if (wildcard)
        {
            hostCopy.seed = fromGame.seed;
        }
        CheckEqual(fromGame.Canonical(), hostCopy.Canonical(), testCase.what);

        // And the whole point: a voucher holding the host's entry accepts the
        // game's item.
        std::vector<VoucherEntry> entries{ testCase.host };
        Voucher::Parsed parsed;
        Check(Voucher::Verify(Sign(entries), kSecret, kSteamId, kNow, parsed) == Voucher::Result::Ok,
            std::string("voucher for ") + testCase.what + " verifies");
        Voucher::Matcher matcher{ parsed.entries };
        Check(matcher.Take(fromGame), std::string("the voucher covers ") + testCase.what);
    }
}

void TestMatcherRules()
{
    std::printf("== matching: multiplicity, wildcards and what must NOT match ==\n");

    const VoucherEntry skin = HostEntryForPainted(7, 456, 624, 0.1234f);

    {
        // Two identical skins need two entries.
        std::vector<VoucherEntry> one{ skin };
        Voucher::Matcher matcher{ one };
        Check(matcher.Take(skin), "the first copy is covered");
        Check(!matcher.Take(skin), "a second copy is not covered by one entry");

        std::vector<VoucherEntry> two{ skin, skin };
        Voucher::Matcher both{ two };
        Check(both.Take(skin) && both.Take(skin), "two entries cover two copies");
    }

    {
        // A wildcard entry is kept for the item that needs it: an exact seed
        // is spent first, so one exact + one wildcard covers both items.
        VoucherEntry wildcard = skin;
        wildcard.seed = VoucherEntry::AnySeed;
        VoucherEntry otherSeed = skin;
        otherSeed.seed = 900;

        std::vector<VoucherEntry> entries{ wildcard, skin };
        Voucher::Matcher matcher{ entries };
        Check(matcher.Take(skin), "the exact entry takes the exact item");
        Check(matcher.Take(otherSeed), "the wildcard is still there for the other pattern");
    }

    {
        // Every signed field has to be a field that separates items.
        std::vector<VoucherEntry> entries{ skin };
        struct Variant { const char *what; VoucherEntry entry; };
        std::vector<Variant> variants;

        VoucherEntry differentKit = skin;
        differentKit.paintKit = 457;
        variants.push_back({ "a different paint kit", differentKit });

        VoucherEntry differentDef = skin;
        differentDef.defIndex = 60;
        variants.push_back({ "a different weapon", differentDef });

        VoucherEntry differentWear = skin;
        differentWear.wearBits ^= 1u;
        variants.push_back({ "a different wear", differentWear });

        VoucherEntry statTrak = skin;
        statTrak.statTrak = true;
        variants.push_back({ "StatTrak that was not signed", statTrak });

        VoucherEntry named = skin;
        named.customName = "free knife";
        variants.push_back({ "a name tag that was not signed", named });

        VoucherEntry stickered = skin;
        stickered.stickers[0] = 4747;
        variants.push_back({ "a sticker that was not signed", stickered });

        VoucherEntry differentSeed = skin;
        differentSeed.seed = 625;
        variants.push_back({ "a different pattern", differentSeed });

        for (const Variant &variant : variants)
        {
            Voucher::Matcher matcher{ entries };
            Check(!matcher.Take(variant.entry), std::string("not covered: ") + variant.what);
        }

        // ...and the item that WAS signed still matches, so the checks above
        // are not passing for the wrong reason.
        Voucher::Matcher matcher{ entries };
        Check(matcher.Take(skin), "the signed item itself still matches");
    }
}

void TestEncodingRoundTrips()
{
    std::printf("== base64 and the canonical line survive every byte ==\n");

    std::string bytes;
    for (int i = 0; i < 256; i++)
    {
        bytes.push_back(static_cast<char>(i));
    }
    for (size_t length = 0; length <= bytes.size(); length++)
    {
        const std::string slice = bytes.substr(0, length);
        std::string decoded;
        Check(Voucher::Base64Decode(Voucher::Base64Encode(slice), decoded) && decoded == slice,
            "base64 round trip at length " + std::to_string(length));
    }

    // A name tag with a tab, a newline and UTF-8 in it cannot break the line
    // format: names travel as hex.
    VoucherEntry entry = HostEntryForPainted(7, 456, 624, 0.1f);
    entry.customName = std::string("a\tb\nc\xc3\xb6");
    const std::string line = entry.Canonical();
    Check(line.find('\n') == std::string::npos, "a newline in a name cannot split the line");
    Check(std::count(line.begin(), line.end(), '\t') == 7, "a tab in a name cannot add a field");

    std::vector<VoucherEntry> entries{ entry };
    Voucher::Parsed parsed;
    Check(Voucher::Verify(Sign(entries), kSecret, kSteamId, kNow, parsed) == Voucher::Result::Ok,
        "a voucher carrying such a name verifies");
    Check(parsed.entries.size() == 1 && parsed.entries[0].customName == entry.customName,
        "and the name comes back byte for byte");
}

void TestKnownAnswers()
{
    std::printf("== the primitives are the real SHA-256 and HMAC ==\n");

    // FIPS 180-4 / RFC 4231 known answers: if these drift, every voucher in
    // the field stops verifying at once.
    CheckEqual(Voucher::Sha256Hex("", 0),
        "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", "sha256 of the empty string");
    CheckEqual(Voucher::Sha256Hex("abc", 3),
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "sha256 of 'abc'");
    CheckEqual(Voucher::HmacSha256Hex(std::string(20, '\x0b'), "Hi There", 8),
        "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7", "RFC 4231 case 1");
    CheckEqual(Voucher::HmacSha256Hex("Jefe", "what do ya want for nothing?", 28),
        "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843", "RFC 4231 case 2");
    // A key longer than the 64-byte block, which HMAC hashes first.
    CheckEqual(Voucher::HmacSha256Hex(std::string(131, '\xaa'), "Test Using Larger Than Block-Size Key - Hash Key First", 54),
        "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54", "RFC 4231 case 6");
}

} // namespace

int main()
{
    std::printf("csgo_gc voucher tests\n\n");
    TestKnownAnswers();
    TestSignatureProtectsEverything();
    TestHostAndServerAgree();
    TestMatcherRules();
    TestEncodingRoundTrips();
    std::printf("\n%d checks, %d failure(s)\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
