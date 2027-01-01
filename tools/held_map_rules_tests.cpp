// Tests for held_map_rules.h (25 Dec 2026).
// Build and run from the GC folder's tools folder:
//   g++ -std=c++17 -I.. held_map_rules_tests.cpp -o held_map_rules_tests && ./held_map_rules_tests
#include "held_map_rules.h"
#include <cstdio>

using namespace HeldMap;
using LeftoverServer::Facts;

namespace
{
int s_failed;
int s_run;

void Expect(bool ok, const char *what)
{
    s_run++;
    if (!ok)
    {
        s_failed++;
        std::printf("FAIL: %s\n", what);
    }
}

Facts Make(int server, int host, int next, int signon, bool inGame, bool loading, bool demo)
{
    Facts f;
    f.readable = true;
    f.serverState = server;
    f.hostState = host;
    f.hostNextState = next;
    f.signonState = signon;
    f.inGame = inGame;
    f.loadingScreen = loading;
    f.playingDemo = demo;
    return f;
}
} // namespace

int main()
{
    Expect(MustWait(Make(2, 4, 4, 0, false, false, false), false), "kept: a left-over server at the menu");
    Expect(MustWait(Make(2, 4, 4, 0, false, true, false), false), "kept: the loading screen is still up right after the refusal");
    Expect(MustWait(Make(2, 4, 5, 0, false, false, false), true), "kept: we have just told it to stop");
    Expect(MustWait(Make(0, 5, 5, 0, false, false, false), true), "kept: it is being stopped by us");

    Expect(!MustWait(Make(0, 4, 4, 0, false, false, false), false), "not kept: a normal menu");
    Expect(!MustWait(Make(0, 4, 4, 0, false, false, false), true), "not kept: it is gone already");
    Expect(!MustWait(Make(2, 4, 4, 6, true, false, false), false), "not kept: in a match on this PC");
    Expect(!MustWait(Make(2, 4, 4, 3, false, true, false), false), "not kept: a map that is loading");
    Expect(!MustWait(Make(1, 0, 4, 0, false, true, false), false), "not kept: a map that is starting");
    Expect(!MustWait(Make(2, 2, 4, 0, false, true, false), true), "not kept: a map change going on");
    Expect(!MustWait(Make(2, 4, 5, 0, false, false, false), false), "not kept: the player's own disconnect");
    Expect(!MustWait(Make(0, 4, 4, 1, false, false, false), false), "not kept: joining an online server");
    Expect(!MustWait(Make(0, 4, 4, 6, true, false, false), false), "not kept: in an online match");
    Expect(!MustWait(Make(2, 4, 4, 0, false, false, true), false), "not kept: watching a recording");
    Expect(!MustWait(Facts(), true), "not kept: nothing could be read");

    Expect(WhatNow(Make(2, 4, 4, 0, false, false, false), 100) == Next::Wait, "waits while the server runs");
    Expect(WhatNow(Make(0, 5, 5, 0, false, false, false), 100) == Next::Wait, "waits while it is being stopped");
    Expect(WhatNow(Make(0, 4, 4, 0, false, false, false), 100) == Next::Start, "starts once it is gone");
    Expect(WhatNow(Make(2, 4, 4, 0, false, false, false), 5000) == Next::StartLate, "handed over after 5 seconds");
    Expect(WhatNow(Make(0, 4, 4, 1, false, false, false), 100) == Next::Drop, "dropped when joining a server");
    Expect(WhatNow(Make(0, 4, 4, 0, false, false, true), 100) == Next::Drop, "dropped when a recording plays");
    Expect(WhatNow(Facts(), 100) == Next::Wait && WhatNow(Facts(), 5000) == Next::StartLate, "never kept for ever");

    std::printf("%d of %d checks passed\n", s_run - s_failed, s_run);
    return s_failed ? 1 : 0;
}
