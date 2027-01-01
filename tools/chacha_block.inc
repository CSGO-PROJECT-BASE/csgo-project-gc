inline uint32_t RotateLeft(uint32_t value, int bits)
{
    return (value << bits) | (value >> (32 - bits));
}

#define CHACHA_QUARTERROUND(a, b, c, d)          \
    a += b; d ^= a; d = RotateLeft(d, 16);       \
    c += d; b ^= c; b = RotateLeft(b, 12);       \
    a += b; d ^= a; d = RotateLeft(d, 8);        \
    c += d; b ^= c; b = RotateLeft(b, 7)

// One ChaCha20 block: 20 rounds (10 double rounds) over the 16-word state,
// then the feed-forward add. RFC 8439 section 2.3; verified against the
// section 2.3.2 test vector by tools/seed_prediction_tests.cpp.
void ChaChaBlock(const uint32_t state[16], uint32_t out[16])
{
    uint32_t x[16];
    for (int i = 0; i < 16; i++)
    {
        x[i] = state[i];
    }

    for (int round = 0; round < 10; round++)
    {
        // columns
        CHACHA_QUARTERROUND(x[0], x[4], x[8], x[12]);
        CHACHA_QUARTERROUND(x[1], x[5], x[9], x[13]);
        CHACHA_QUARTERROUND(x[2], x[6], x[10], x[14]);
        CHACHA_QUARTERROUND(x[3], x[7], x[11], x[15]);
        // diagonals
        CHACHA_QUARTERROUND(x[0], x[5], x[10], x[15]);
        CHACHA_QUARTERROUND(x[1], x[6], x[11], x[12]);
        CHACHA_QUARTERROUND(x[2], x[7], x[8], x[13]);
        CHACHA_QUARTERROUND(x[3], x[4], x[9], x[14]);
    }

    for (int i = 0; i < 16; i++)
    {
        out[i] = x[i] + state[i];
    }
}

#undef CHACHA_QUARTERROUND
