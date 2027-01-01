// Part of cs2_items.cpp, TEST BUILD ONLY (CSGC_TEST_SMALL_PICTURE, never set
// for players): which paint does the game make for a small inventory picture?
// 29 Dec 2026: small pictures of owned CS2 skins come out greenish. For the
// SSG 08 Dezastre gc_log shows a paint for BOTH gun shapes, for the Galil and
// MP9 only the CS2 one, but only the first of each kind is logged. This writes
// one line for EVERY paint the game asks for, 400 at most a game.
// Not built on its own: cs2_items.cpp includes it once. No change places.
#ifdef CSGC_TEST_SMALL_PICTURE

void TestLogPaint(const void *compare, const void *asked, const void *used)
{
    static volatile LONG s_lines;
    if (!compare || !asked || !used || InterlockedIncrement(&s_lines) > 400)
    {
        return;
    }
    __try
    {
        const uint8_t *c = static_cast<const uint8_t *>(compare);
        const char *a = static_cast<const char *>(asked);
        const char *u = static_cast<const char *>(used);
        // kit and seed are known (+4, +8); the words after them hold the wear
        // and the sizes, read by eye: 512 is the small picture, 1024 or 2048 the big view
        Platform::Print("test small picture: kit %u seed %u, gun files %.127s, own files %.127s, "
                        "words %08X %08X %08X %08X %08X %08X %08X %08X\n",
            U32(c + 4), U32(c + 8), a + kPaintableFolder, u + kPaintableName, U32(c + 12), U32(c + 16), U32(c + 20),
            U32(c + 24), U32(c + 28), U32(c + 32), U32(c + 36), U32(c + 40));
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        Platform::Print("test small picture: could not be read\n");
    }
}

#endif // CSGC_TEST_SMALL_PICTURE
