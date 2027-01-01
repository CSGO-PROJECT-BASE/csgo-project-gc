// Part of client_stickers.cpp: Keeping a charm out of the hands
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// A pendulum for one drawn gun, kept per gun. Made again on 7 Dec 2026 after "the movement such as front,
// back, side to side and jumping flies about too much" and then (16:55) "there are still some issues when
// pulling out (the gun) of it flying all over the place and when shooting, it all just needs smoothed a
// bit, and sometimes the slab can stick through the gun". The charm's weight is kept as an offset from
// its loop, and everything that moves the loop reaches it as a push, smoothed and held to a most:
//  - the gun moving against the player (the inspect, the draw, the recoil, turning the view): smoothed
//    over 0.08 s and held to about one g, so the slow sweeps of the inspect come through but the sudden
//    kick of a shot or the snap of the draw do not throw it about
//  - the player's own movement, from a smoothed speed: air pushing on it (leans back running forward,
//    the bottom lifts falling), and speeding up and slowing down (stopping swings it on, landing drops it)
//  - damping at the loop, so it jiggles a little and settles
// It is held inside the limits worked out for it (CharmSwingLimits), so it never goes into the gun.
// --- keeping a charm out of the hands (13 Dec 2026) ---
// "make sticker slabs and charms interact with hands so they dont go inside of them". A first-person
// gun model carries the arms' bones (v_weapon.Bip01_L_Hand, its fingers, the forearm; the CS2-model guns
// the same), which the arms model is bone-merged onto, so the hands are drawn where those bones are.
// Each hand is kept as rods with round ends: the forearm, the palm (the wrist to each knuckle) and the
// three joints of each finger, sized from the game's own arms (a palm about 3.9 units long, the fingers
// about 0.8 apart). Every pendulum step, points spread over the charm's body (CharmHang::bodyPoints) are kept
// out of those rods: a point inside one turns the charm away from it, about its loop, and the gun's own
// limits are then applied again. A rod the loop itself sits in (a charm hung where the fingers hold the
// gun) is left out, as nothing could keep the charm out of it.
struct CharmRod
{
    Vec a, b;
    float radius;
};
struct CharmHands
{
    CharmRod rods[48];
    int count = 0;
};
struct CharmHandBones
{
    std::string model;
    int numBones = 0;
    struct Link
    {
        int a, b;
        float radius;
        bool tip; // the rod runs on past b, as far again as 0.85 of a to b (a fingertip)
    };
    std::vector<Link> links;
};
std::vector<CharmHandBones> s_charmHandBones;

const CharmHandBones &CharmHandBonesOf(const uint8_t *hdr)
{
    char name[65];
    memcpy(name, hdr + 0xC, 64);
    name[64] = 0;
    const int numBones = Read<int>(hdr, 0x9C);
    for (const CharmHandBones &have : s_charmHandBones)
    {
        if (have.numBones == numBones && have.model == name)
        {
            return have;
        }
    }
    if (s_charmHandBones.size() > 64)
    {
        s_charmHandBones.clear();
    }
    CharmHandBones made;
    made.model = name;
    made.numBones = numBones;
    const int boneIndex = Read<int>(hdr, 0xA0);
    const bool bonesOk = numBones > 0 && numBones < 256 && Readable(hdr + boneIndex, static_cast<size_t>(numBones) * 216);
    auto find = [&](const char *side, const char *what) -> int {
        if (!bonesOk)
        {
            return -1;
        }
        char suffix[32];
        snprintf(suffix, sizeof(suffix), "_%s_%s", side, what);
        const size_t want = strlen(suffix);
        for (int i = 0; i < numBones; i++)
        {
            const uint8_t *bone = hdr + boneIndex + i * 216;
            const char *boneName = reinterpret_cast<const char *>(bone + Read<int>(bone, 0));
            if (!Readable(boneName, 1))
            {
                continue;
            }
            const size_t len = strnlen(boneName, 96);
            if (len >= want && strcmp(boneName + len - want, suffix) == 0)
            {
                return i;
            }
        }
        return -1;
    };
    auto link = [&](int a, int b, float radius, bool tip) {
        if (a >= 0 && b >= 0 && a != b)
        {
            made.links.push_back({ a, b, radius, tip });
        }
    };
    for (const char *side : { "L", "R" })
    {
        const int hand = find(side, "Hand");
        if (hand < 0)
        {
            continue;
        }
        link(find(side, "Forearm"), hand, 1.35f, false);
        for (int f = 0; f < 5; f++)
        {
            char k0[16], k1[16], k2[16];
            snprintf(k0, sizeof(k0), "Finger%d", f);
            snprintf(k1, sizeof(k1), "Finger%d1", f);
            snprintf(k2, sizeof(k2), "Finger%d2", f);
            const int b0 = find(side, k0), b1 = find(side, k1), b2 = find(side, k2);
            const float r = f == 0 ? 0.45f : 0.42f;
            link(hand, b0, f == 0 ? 0.7f : 0.75f, false); // the palm, out to the knuckle
            link(b0, b1, r, false);
            link(b1, b2, r - 0.03f, false);
            link(b1, b2, r - 0.06f, true); // the fingertip, past the last joint
        }
    }
    if (s_log || s_charmFileLog)
    {
        Platform::Print("charms: %s: %zu hand rods to keep charms out of\n", name, made.links.size());
    }
    s_charmHandBones.push_back(std::move(made));
    return s_charmHandBones.back();
}

// The hands' rods where `bones` (the model's bones as drawn) put them this frame.
void CharmHandsFrom(const uint8_t *hdr, const float *bones, CharmHands &out)
{
    out.count = 0;
    const CharmHandBones &hand = CharmHandBonesOf(hdr);
    if (hand.links.empty() || !Readable(bones, static_cast<size_t>(hand.numBones) * 12 * sizeof(float)))
    {
        return;
    }
    for (const CharmHandBones::Link &l : hand.links)
    {
        if (out.count >= 48)
        {
            break;
        }
        const float *a = bones + l.a * 12;
        const float *b = bones + l.b * 12;
        Vec pa = { a[3], a[7], a[11] }, pb = { b[3], b[7], b[11] };
        if (l.tip)
        {
            const Vec past = Add(pb, Scale(Sub(pb, pa), 0.85f));
            pa = pb;
            pb = past;
        }
        out.rods[out.count++] = { pa, pb, l.radius };
    }
}

// How far `p` is from the rod's middle line, and the nearest point on it.
float CharmRodDistance(const CharmRod &rod, Vec p, Vec &nearest)
{
    const Vec ab = Sub(rod.b, rod.a);
    const float len2 = Dot(ab, ab);
    float t = len2 > 1e-8f ? Dot(Sub(p, rod.a), ab) / len2 : 0.0f;
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    nearest = Add(rod.a, Scale(ab, t));
    const Vec d = Sub(p, nearest);
    return sqrtf(Dot(d, d));
}

// `v` turned the way that takes `rest` to `dir` (both unit length).
Vec CharmTurnLike(Vec rest, Vec dir, Vec v)
{
    Vec axis = Cross(rest, dir);
    const float sine = sqrtf(Dot(axis, axis));
    const float c = Dot(rest, dir);
    if (sine < 1.0e-5f)
    {
        return c > 0.0f ? v : Scale(v, -1.0f);
    }
    axis = Scale(axis, 1.0f / sine);
    // Rodrigues: v cos + (axis x v) sin + axis (axis . v)(1 - cos)
    return Add(Add(Scale(v, c), Scale(Cross(axis, v), sine)), Scale(axis, Dot(axis, v) * (1.0f - c)));
}

