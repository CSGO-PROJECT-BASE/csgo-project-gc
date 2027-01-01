// The pass page's numbers (20 Dec 2026, the new track): the cs_operation block
// the launcher writes, read by ClientOperation::FromBlock, and what csgo_gc
// packs into SO 40 for pbin_operation_battle_pass.py's _ReadHost.
// Run: tools/run_operation_pack_tests.sh
#include "stdafx.h"
#include "client_operation.h"
#include "keyvalue.h"

#include <cstdio>

static int failures = 0;
static void check(bool ok, const char *what)
{
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    failures += ok ? 0 : 1;
}

static ClientOperation::State Read(const char *text)
{
    // as inventory.txt: the file's root holds "inventory", which holds the block
    KeyValue root{ "root" };
    const KeyValue *inventory = root.ParseFromString(text) ? root.GetSubkey("inventory") : nullptr;
    check(inventory != nullptr, "the test text parses");
    return ClientOperation::FromBlock(inventory ? inventory->GetSubkey("cs_operation") : nullptr, "test");
}

// What the page's JavaScript does with the numbers (_ReadHost), in C++.
static uint32_t PageSlot(uint32_t packed10) { return packed10 >= 1019 ? 0 : (packed10 ? 4000 + packed10 : 0); }

int main()
{
    using namespace ClientOperation;
    const State oldTrack = Read("\"inventory\" { \"cs_operation\" { \"season\" \"10\" \"earned\" \"12\" \"lap\" \"0\" "
                                "\"claimed\" \"5\" \"cases\" \"4001 4003 4004 4007 4010 4011\" \"host\" \"1\" } }");
    check(oldTrack.On() && oldTrack.host && oldTrack.track == 0 && oldTrack.cs2Cases[0] == 0, "a block with no track is the old track");
    check(PassPremiumTiers(oldTrack) == (1u | 5u << 1), "the old track packs exactly as before");

    const State fresh = Read("\"inventory\" { \"cs_operation\" { \"season\" \"10\" \"claimed\" \"1048575\" "
                             "\"cases\" \"4001 4904 7007 5176 5181 4011\" \"host\" \"1\" \"track\" \"2\" "
                             "\"cs2cases\" \"4904 5176 5181\" } }");
    check(fresh.track == 2 && fresh.cs2Cases[0] == 4904 && fresh.cs2Cases[1] == 5176 && fresh.cs2Cases[2] == 5181,
        "track 2 and the three CS2 cases are read");
    check(fresh != oldTrack, "a change of track is a change (SO 40 is sent again)");
    const uint32_t premium = PassPremiumTiers(fresh);
    check((premium & 1u) == 1u && ((premium >> 1) & 0xFFFFFu) == 0xFFFFFu, "claimed keeps its twenty bits");
    check(((premium >> 21) & 1u) == 1u, "bit 21 says the new track");
    check(((premium >> 22) & 7u) == 1u && ((premium >> 25) & 7u) == 4u && ((premium >> 28) & 7u) == 5u,
        "the CS2 slots: Kilowatt 1, Genesis 4, Dead Hand 5");
    check(premium < 0x80000000u, "below 2^31, so the page's >>> and & read it whole");

    check(PackPassCase(4001) == 1 && PackPassCase(4904) == 904 && PackPassCase(5018) == 1018, "CS:GO era cases as before");
    check(PackPassCase(7007) == 1020 && PackPassCase(7003) == 1021 && PackPassCase(5176) == 1022 &&
              PackPassCase(5181) == 1023,
        "Fever, Gallery, Genesis and Dead Hand (defs that do not fit) get 1020-1023");
    check(PageSlot(PackPassCase(4010)) == 4010 && PageSlot(PackPassCase(7007)) == 0, "the page reads plain slots as before");
    check(PackPassCase(6000) == 0 && Cs2CaseIndex(4001) == 0, "anything else is 0, the schema's case");

    const State badCs2 = Read("\"inventory\" { \"cs_operation\" { \"season\" \"10\" \"host\" \"1\" \"track\" \"2\" "
                              "\"cs2cases\" \"4904 x\" } }");
    check(badCs2.track == 2 && badCs2.cs2Cases[0] == 0 && ((PassPremiumTiers(badCs2) >> 22) & 0777u) == 0,
        "a bad cs2cases line is read as unknown, the track stays");

    const State off = Read("\"inventory\" { \"cs_operation\" { \"season\" \"0\" \"host\" \"1\" \"track\" \"2\" } }");
    check(!off.On() && off.track == 0, "an off block keeps no track");

    std::printf("%d failure(s)\n", failures);
    return failures != 0;
}
