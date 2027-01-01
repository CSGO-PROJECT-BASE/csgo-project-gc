// Part of client_stickers.cpp: How far a charm can swing each way without going into the gun
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
struct CharmHang
{
    char model[128] = {};
    int body = 0;
    uint32_t id = 0;
    CharmPlacement::Value where;
    int bone = -1;          // the gun bone it hangs from (the model's own index)
    float local[12] = {};   // the charm's frame (x across, y out, z up, at the loop) in that bone's space
    Vec rest = { 0.0f, 0.0f, -1.0f };
    float length = 1.0f;
    bool ok = false;
    bool retry = false; // failed only for want of the sticker bones' axes: tried again once they are known
    bool retryLater = false;           // a first-person gun whose slot could not be read yet (7 Dec 2026):
    Clock::time_point retryAt = {};    // tried again a second later, up to 20 times
    bool under = false;                // hung under the gun (under a silencer or a barrel)
    float limits[24] = {};             // the most it can swing each way without going into the gun
    bool haveLimits = false;           // (CharmSwingLimits)
    Vec bodyPoints[12] = {};           // points spread over its body (its own frame, the loop at 0)...
    int bodyCount = 0;                 // ...kept out of the hands (13 Dec 2026, CharmHandsFrom)
    mutable int usedFrame = 0;         // the frame a draw last used it: the one unused longest goes when the list is full
};
std::vector<CharmHang> s_charmHangs;
std::unordered_map<std::string, int> s_charmFirstTries; // those tries, by gun model

// --- how far a charm can swing each way without going into the gun (7 Dec 2026) ---
// "Sometimes the slab can stick through the gun. This should not be able to happen." When a charm's hang
// is worked out, its swing is tried in 24 directions around its hang, a few degrees at a time, sweeping
// every point of its body (the clip at the top is meant to touch the gun and is left out) against the
// gun's triangles. The swing in that direction stops just before the first touch. The pendulum is held
// inside those limits every step, so the slab cannot go through the gun however hard it is thrown.
constexpr int kSwingSides = 24;
constexpr float kSwingMost = 1.309f; // 75 degrees, the most any charm swings

// The two ways at right angles to a charm's hang, which the 24 directions are measured from.
void CharmSwingBasis(Vec rest, Vec &e1, Vec &e2)
{
    e1 = Cross(rest, Vec{ 0.0f, 1.0f, 0.0f });
    if (!Normalize(e1))
    {
        e1 = Cross(rest, Vec{ 1.0f, 0.0f, 0.0f });
        Normalize(e1);
    }
    e2 = Cross(rest, e1);
    Normalize(e2);
}

// The turn taking the hang to dir (nine numbers, rows), the same turn the charm is drawn with.
void CharmTurn(Vec rest, Vec dir, float *m)
{
    m[0] = 1; m[1] = 0; m[2] = 0; m[3] = 0; m[4] = 1; m[5] = 0; m[6] = 0; m[7] = 0; m[8] = 1;
    Vec axis = Cross(rest, dir);
    const float sine = sqrtf(Dot(axis, axis));
    const float c = Dot(rest, dir);
    if (sine > 1.0e-5f)
    {
        axis = Scale(axis, 1.0f / sine);
        const float v = 1.0f - c;
        m[0] = c + axis.x * axis.x * v;          m[1] = axis.x * axis.y * v - axis.z * sine; m[2] = axis.x * axis.z * v + axis.y * sine;
        m[3] = axis.y * axis.x * v + axis.z * sine; m[4] = c + axis.y * axis.y * v;          m[5] = axis.y * axis.z * v - axis.x * sine;
        m[6] = axis.z * axis.x * v - axis.y * sine; m[7] = axis.z * axis.y * v + axis.x * sine; m[8] = c + axis.z * axis.z * v;
    }
    else if (c < 0.0f)
    {
        m[0] = -1; m[4] = -1; // turned right round (never used: swings stop at 75 degrees)
    }
}

Vec CharmTurned(const float *m, Vec v)
{
    return { m[0] * v.x + m[1] * v.y + m[2] * v.z, m[3] * v.x + m[4] * v.y + m[5] * v.z, m[6] * v.x + m[7] * v.y + m[8] * v.z };
}

// Whether the line from a to b passes through the triangle p0 p1 p2.
bool SegmentHitsTriangle(Vec a, Vec b, Vec p0, Vec p1, Vec p2)
{
    const Vec dir = Sub(b, a);
    const Vec e1 = Sub(p1, p0), e2 = Sub(p2, p0);
    const Vec p = Cross(dir, e2);
    const float det = Dot(e1, p);
    if (std::fabs(det) < 1e-12f)
    {
        return false;
    }
    const float inv = 1.0f / det;
    const Vec s = Sub(a, p0);
    const float u = Dot(s, p) * inv;
    if (u < 0.0f || u > 1.0f)
    {
        return false;
    }
    const Vec q = Cross(s, e1);
    const float v = Dot(dir, q) * inv;
    if (v < 0.0f || u + v > 1.0f)
    {
        return false;
    }
    const float t = Dot(e2, q) * inv;
    return t >= 0.0f && t <= 1.0f;
}

// The 24 limits (radians) for a charm hung at origin with the given axes, its hang `rest`. False when
// the charm already touches the gun hanging still (then no limits are used rather than freezing it).
bool CharmSwingLimits(const GunMesh &gun, const CharmMesh &charm, Vec origin, Vec axisX, Vec axisY, Vec axisZ, Vec rest,
    float *limits, int &touches)
{
    constexpr float kClipTop = -0.16f; // above this is the clip (the loop and the ring), meant to touch the gun
    constexpr float kStep = 0.0436f;   // 2.5 degrees
    constexpr float kMargin = 0.04f;   // stops this far short of the gun
    constexpr float kCell = 0.35f;
    std::vector<Vec> points;
    size_t total = 0;
    for (const CharmPart &part : charm.parts)
    {
        for (const Vec &v : part.pos)
        {
            total += v.z < kClipTop ? 1 : 0;
        }
    }
    const size_t every = total > 400 ? total / 400 + 1 : 1;
    size_t counted = 0;
    float radius = 0.0f;
    for (const CharmPart &part : charm.parts)
    {
        for (const Vec &v : part.pos)
        {
            if (v.z < kClipTop && counted++ % every == 0)
            {
                points.push_back(v);
                const float r = sqrtf(Dot(v, v));
                radius = r > radius ? r : radius;
            }
        }
    }
    touches = 0;
    if (points.empty())
    {
        return false;
    }
    // the gun's triangles within reach, in a grid
    struct Tri
    {
        Vec p[3];
    };
    std::vector<Tri> tris;
    std::unordered_map<int64_t, std::vector<uint32_t>> grid;
    auto keyOf = [](int x, int y, int z) {
        return (static_cast<int64_t>(x & 0x1FFFFF) << 42) | (static_cast<int64_t>(y & 0x1FFFFF) << 21)
            | static_cast<int64_t>(z & 0x1FFFFF);
    };
    auto cellOf = [&](float f) { return static_cast<int>(std::floor(f / kCell)); };
    const float reach = radius + 0.5f;
    const size_t numCorners = gun.corners.size() - gun.corners.size() % 3;
    for (size_t t = 0; t < numCorners; t += 3)
    {
        const uint32_t a = gun.corners[t], b = gun.corners[t + 1], c = gun.corners[t + 2];
        if (a >= gun.pos.size() || b >= gun.pos.size() || c >= gun.pos.size() || !gun.placed[a] || !gun.placed[b]
            || !gun.placed[c])
        {
            continue;
        }
        Tri tri = { { gun.pos[a], gun.pos[b], gun.pos[c] } };
        Vec low = tri.p[0], high = tri.p[0];
        for (int k = 1; k < 3; k++)
        {
            low = { (std::min)(low.x, tri.p[k].x), (std::min)(low.y, tri.p[k].y), (std::min)(low.z, tri.p[k].z) };
            high = { (std::max)(high.x, tri.p[k].x), (std::max)(high.y, tri.p[k].y), (std::max)(high.z, tri.p[k].z) };
        }
        // the box against the ball the charm can reach
        const Vec nearest = { (std::max)(low.x, (std::min)(origin.x, high.x)), (std::max)(low.y, (std::min)(origin.y, high.y)),
                              (std::max)(low.z, (std::min)(origin.z, high.z)) };
        const Vec d = Sub(nearest, origin);
        if (Dot(d, d) > reach * reach)
        {
            continue;
        }
        const uint32_t index = static_cast<uint32_t>(tris.size());
        tris.push_back(tri);
        const int x0 = cellOf(low.x), y0 = cellOf(low.y), z0 = cellOf(low.z);
        const int x1 = cellOf(high.x), y1 = cellOf(high.y), z1 = cellOf(high.z);
        if ((x1 - x0 + 1) * (y1 - y0 + 1) * (z1 - z0 + 1) > 4096)
        {
            continue; // (a huge triangle: never so near a charm)
        }
        for (int x = x0; x <= x1; x++)
        {
            for (int y = y0; y <= y1; y++)
            {
                for (int z = z0; z <= z1; z++)
                {
                    grid[keyOf(x, y, z)].push_back(index);
                }
            }
        }
    }
    auto toModel = [&](Vec p) {
        return Add(origin, Add(Add(Scale(axisX, p.x), Scale(axisY, p.y)), Scale(axisZ, p.z)));
    };
    auto sweepHits = [&](Vec a, Vec b) {
        Vec along = Sub(b, a);
        if (Normalize(along))
        {
            b = Add(b, Scale(along, kMargin));
        }
        const int x0 = cellOf((std::min)(a.x, b.x)), x1 = cellOf((std::max)(a.x, b.x));
        const int y0 = cellOf((std::min)(a.y, b.y)), y1 = cellOf((std::max)(a.y, b.y));
        const int z0 = cellOf((std::min)(a.z, b.z)), z1 = cellOf((std::max)(a.z, b.z));
        for (int x = x0; x <= x1; x++)
        {
            for (int y = y0; y <= y1; y++)
            {
                for (int z = z0; z <= z1; z++)
                {
                    const auto found = grid.find(keyOf(x, y, z));
                    if (found == grid.end())
                    {
                        continue;
                    }
                    for (uint32_t i : found->second)
                    {
                        if (SegmentHitsTriangle(a, b, tris[i].p[0], tris[i].p[1], tris[i].p[2]))
                        {
                            return true;
                        }
                    }
                }
            }
        }
        return false;
    };
    Vec e1, e2;
    CharmSwingBasis(rest, e1, e2);
    int blockedAtOnce = 0;
    for (int j = 0; j < kSwingSides; j++)
    {
        const float around = 6.2831853f * static_cast<float>(j) / static_cast<float>(kSwingSides);
        const Vec side = Add(Scale(e1, std::cos(around)), Scale(e2, std::sin(around)));
        float before[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
        float limit = kSwingMost;
        for (float angle = kStep; angle <= kSwingMost + 1e-4f; angle += kStep)
        {
            float now[9];
            CharmTurn(rest, Add(Scale(rest, std::cos(angle)), Scale(side, std::sin(angle))), now);
            bool hit = false;
            for (const Vec &p : points)
            {
                if (sweepHits(toModel(CharmTurned(before, p)), toModel(CharmTurned(now, p))))
                {
                    hit = true;
                    break;
                }
            }
            if (hit)
            {
                limit = angle - kStep;
                touches++;
                break;
            }
            memcpy(before, now, sizeof(before));
        }
        limits[j] = limit;
        blockedAtOnce += limit < kStep ? 1 : 0;
    }
    // (7 Dec 2026, "it jitters back and forth during inspect with the gun not really moving") the limits are
    // smoothed so the edge has no narrow notches for the charm to rattle in: each direction may be no more
    // than 15 degrees a step above its neighbours. This only ever lowers a limit, so it stays clear of the gun.
    {
        constexpr float kMostRisePerSide = 0.2618f; // 15 degrees
        float smoothed[kSwingSides];
        for (int j = 0; j < kSwingSides; j++)
        {
            float lowest = limits[j];
            for (int k = 0; k < kSwingSides; k++)
            {
                const int apart = std::abs(j - k) < kSwingSides - std::abs(j - k) ? std::abs(j - k) : kSwingSides - std::abs(j - k);
                const float allowed = limits[k] + kMostRisePerSide * static_cast<float>(apart);
                lowest = allowed < lowest ? allowed : lowest;
            }
            smoothed[j] = lowest;
        }
        memcpy(limits, smoothed, sizeof(smoothed));
    }
    return blockedAtOnce < kSwingSides; // touching every way at once: it already sits in the gun
}

// The limit for a swing towards `side` (at right angles to the hang), from the 24.
float CharmSwingLimitFor(const float *limits, Vec rest, Vec side)
{
    Vec e1, e2;
    CharmSwingBasis(rest, e1, e2);
    float around = std::atan2(Dot(side, e2), Dot(side, e1));
    if (around < 0.0f)
    {
        around += 6.2831853f;
    }
    const float at = around / 6.2831853f * static_cast<float>(kSwingSides);
    const int i0 = static_cast<int>(at) % kSwingSides;
    const int i1 = (i0 + 1) % kSwingSides;
    const float part = at - std::floor(at);
    // the smaller of the two near ones counts more, so a narrow gap is not swung through
    const float a = limits[i0], b = limits[i1];
    const float blend = a + (b - a) * part;
    return (std::min)(blend, (std::min)(a, b) + 0.5f * std::fabs(b - a));
}

bool SamePlace(const CharmPlacement::Value &a, const CharmPlacement::Value &b)
{
    return a.anchor == b.anchor && std::fabs(a.across - b.across) < 0.001f && std::fabs(a.up - b.up) < 0.001f
        && std::fabs(a.rotate - b.rotate) < 0.01f && std::fabs(a.out - b.out) < 0.001f;
}

// The hang worked out already for this gun model, charm and spot (null when not yet, or when it could not be).
const CharmHang *CharmHangFind(const char *gunPath, int body, uint32_t id, const CharmPlacement::Value &where, bool &known)
{
    known = false;
    for (size_t i = 0; i < s_charmHangs.size(); i++)
    {
        const CharmHang &have = s_charmHangs[i];
        if (have.id == id && have.body == body && SamePlace(have.where, where) && strcmp(have.model, gunPath) == 0)
        {
            if ((have.retry && s_stickerOutAxis >= 0) || (have.retryLater && Clock::now() >= have.retryAt))
            {
                s_charmHangs.erase(s_charmHangs.begin() + static_cast<ptrdiff_t>(i));
                return nullptr; // not known: made again
            }
            known = true;
            return have.ok ? &have : nullptr;
        }
    }
    return nullptr;
}

// Where a charm hangs on a gun model, in that model's gun bone's space (once per model, charm and spot).
const CharmHang *CharmHangOn(const char *modelName, int body, void *definition, uint32_t id, const CharmPlacement::Value &where,
    const CharmMesh &mesh)
{
    char gunPath[300];
    ModelPathOf(modelName, gunPath, sizeof(gunPath));
    for (const CharmHang &have : s_charmHangs)
    {
        if (have.id == id && have.body == body && SamePlace(have.where, where) && strcmp(have.model, gunPath) == 0)
        {
            return have.ok ? &have : nullptr;
        }
    }
    if (s_charmHangs.size() > 256)
    {
        // Full: the one no draw has used for longest goes, not all of them (19 Dec 2026). Emptying the
        // list took the charm off every gun on screen until each was worked out again, and a gun out in
        // the world now waits for a quiet moment for that. (Nothing keeps a pointer into the list from
        // one frame to the next; this runs between frames.)
        size_t oldest = 0;
        for (size_t i = 1; i < s_charmHangs.size(); i++)
        {
            if (s_charmHangs[i].usedFrame < s_charmHangs[oldest].usedFrame)
            {
                oldest = i;
            }
        }
        s_charmHangs.erase(s_charmHangs.begin() + static_cast<ptrdiff_t>(oldest));
    }
    CharmHang hang;
    hang.usedFrame = RenderFrameCount();
    snprintf(hang.model, sizeof(hang.model), "%s", gunPath);
    hang.body = body;
    hang.id = id;
    hang.where = where;
    s_charmHangs.push_back(hang);
    CharmHang &made = s_charmHangs.back();
    const bool log = s_charmFileLog || s_log;
    const char *why = "";
    const uint8_t *hdr = nullptr;
    const float *bind = BindBonesOf(gunPath, hdr, why);
    std::shared_ptr<const GunMesh> gun;
    if (!bind || !hdr || !LoadGunMesh(gunPath, body, &MenuBone, const_cast<float *>(bind), gun, why) || !gun)
    {
        Platform::Print("charms: %s: the gun could not be read for its charm (%s)\n", gunPath, why);
        return nullptr;
    }
    if (s_charmFlip < 0)
    {
        // which way the game winds its triangles, by the gun's vote (as RunCharmJob does)
        double agree = 0.0;
        for (size_t t = 0; t + 2 < gun->corners.size(); t += 3)
        {
            const uint32_t i0 = gun->corners[t], i1 = gun->corners[t + 1], i2 = gun->corners[t + 2];
            if (i0 >= gun->pos.size() || i1 >= gun->pos.size() || i2 >= gun->pos.size())
            {
                continue;
            }
            const Vec face = Cross(Sub(gun->pos[i1], gun->pos[i0]), Sub(gun->pos[i2], gun->pos[i0]));
            agree += Dot(face, Add(Add(gun->nrm[i0], gun->nrm[i1]), gun->nrm[i2])) < 0.0f ? -1.0 : 1.0;
        }
        if (agree != 0.0)
        {
            s_charmFlip = agree < 0.0 ? 1 : 0;
        }
    }
    // the slot's own spot
    StockFrame frame = {};
    const bool firstPerson = strstr(gunPath, "/v_") != nullptr;
    bool haveFrame = false;
    int stickerBone = -1;  // a world model's sticker bone...
    bool byBoneOnly = false; // ...and the charm hung by its axes alone (the gun's shape said nothing there)
    if (firstPerson && definition && s_vtStickerGeometry)
    {
        const char *geometry = s_ogGeometry ? s_ogGeometry(definition, where.anchor)
                                            : VFunc<const char *(__thiscall *)(void *, int)>(definition, s_vtStickerGeometry)(
                                                  definition, where.anchor);
        haveFrame = geometry && StockFrameOf(nullptr, geometry, frame, why, hdr, bind);
        if (!haveFrame && log)
        {
            Platform::Print("charms: %s: its slot %d could not be read (%s)\n", gunPath, where.anchor,
                geometry ? why : "the game gave no sticker geometry for it");
        }
    }
    if (!haveFrame)
    {
        // a world model: its "sticker_<slot>" bone, the side of the gun it sits on found from the gun itself
        char boneName[16];
        snprintf(boneName, sizeof(boneName), "sticker_%c", static_cast<char>('a' + (where.anchor >= 0 && where.anchor < 5 ? where.anchor : 0)));
        int bone = MenuBoneIndex(hdr, boneName);
        if (bone < 0)
        {
            bone = MenuBoneIndex(hdr, "sticker_a");
        }
        if (bone < 0)
        {
            // A first-person gun has no sticker bones: its slot is read from the game's sticker geometry,
            // which was not ready once (7 Dec 2026: the USP-S drawn just after changing team never got its
            // charm). That is tried again a second later rather than given up on for the whole game.
            int &tries = s_charmFirstTries[gunPath];
            if (firstPerson && tries < 20)
            {
                tries++;
                made.retryLater = true;
                made.retryAt = Clock::now() + std::chrono::seconds{ 1 };
            }
            if (log)
            {
                Platform::Print("charms: %s has no sticker bone to hang a charm from%s\n", gunPath,
                    made.retryLater ? " (trying again in a second)" : "");
            }
            return nullptr;
        }
        // The sticker bone sits on the gun's surface. Which of its axes points out of the gun: the one
        // closest to the gun's own normals right there (the nearest weigh most). Of the other two, the
        // one along which the gun is longest runs along the barrel, and the last is the gun's up: the
        // way from the bone that the gun reaches the shorter distance (a sticker sits on the receiver
        // or the slide, above the middle, with the grip and the magazine below). In a world model's
        // bind pose the model's own +z says nothing about the gun's up (it is in a hand), so this is
        // worked out from the gun itself. (7 Dec 2026: with +z the charm hung edge on to the gun.)
        const float *m = bind + bone * 12;
        const Vec origin = { m[3], m[7], m[11] };
        Vec axes[3] = { { m[0], m[4], m[8] }, { m[1], m[5], m[9] }, { m[2], m[6], m[10] } };
        for (Vec &axis : axes)
        {
            Normalize(axis);
        }
        Vec around = {};
        for (size_t i = 0; i < gun->pos.size() && i < gun->nrm.size(); i++)
        {
            const Vec d = Sub(gun->pos[i], origin);
            const float dd = Dot(d, d);
            if (dd < 1.0f)
            {
                around = Add(around, Scale(gun->nrm[i], 1.0f / (sqrtf(dd) + 0.1f)));
            }
        }
        if (!Normalize(around))
        {
            // nothing within a unit: the nearest vertex's normal, within 3
            float nearestDistance = 9.0f;
            for (size_t i = 0; i < gun->pos.size() && i < gun->nrm.size(); i++)
            {
                const Vec d = Sub(gun->pos[i], origin);
                const float dd = Dot(d, d);
                Vec n = gun->nrm[i];
                if (dd < nearestDistance && Normalize(n))
                {
                    nearestDistance = dd;
                    around = n;
                }
            }
        }
        // 13 Dec 2026 ("charms still dont exactly attach and align to some weapon models"): Valve's sticker
        // bones sit just off the side of the gun (about 1.8 units on the AK-47), the gun's side straight along
        // the bone's +x and its top along +z: a sticker is laid along the bone's -x onto the gun. Read from
        // the AK-47's and the M4A1-S's world models. So the side the charm hangs on is the bone's own -x
        // whenever a ray that way meets the gun, facing it, a few units away. Only when it does not is the
        // side guessed from the gun's normals near the bone, which picked a corner's top or end face on the
        // AK-47 (its nearest vertices are on an edge) and hung the charm on the wrong face.
        bool byStickerAxes = false;
        {
            const Vec out = Scale(axes[0], -1.0f);
            SurfacePoint hit;
            const char *missed = "";
            if (SurfaceUnder(*gun, origin, out, 0.5f, hit, missed) && Dot(hit.normal, out) > 0.3f)
            {
                const float off = Dot(Sub(origin, hit.point), out);
                Vec up = Sub(axes[2], Scale(out, Dot(axes[2], out)));
                if (off > -0.5f && off < 4.0f && Normalize(up))
                {
                    frame.out = out;
                    frame.up = up;
                    frame.centre = origin;
                    frame.half = 1.2f;
                    byStickerAxes = true;
                    if (log)
                    {
                        Platform::Print("charms: %s: hung by its %s bone's axes, the gun's side %.2f in from it\n", gunPath,
                            boneName, static_cast<double>(off));
                    }
                }
            }
        }
        stickerBone = bone;
        if (byStickerAxes)
        {
            // the frame is set above
        }
        else if (Dot(around, around) < 0.5f && s_stickerOutAxis >= 0)
        {
            // hung by the sticker bone's own axes, as the other guns showed them
            frame.out = Scale(axes[s_stickerOutAxis], s_stickerOutSign);
            frame.up = Scale(axes[s_stickerUpAxis], s_stickerUpSign);
            frame.centre = origin;
            frame.half = 1.2f;
            byBoneOnly = true;
            if (log)
            {
                Platform::Print("charms: %s: hung by its %s bone's own axes (the gun says nothing there)\n", gunPath, boneName);
            }
        }
        else if (Dot(around, around) < 0.5f)
        {
            Vec low = { 1e30f, 1e30f, 1e30f }, high = { -1e30f, -1e30f, -1e30f };
            for (const Vec &v : gun->pos)
            {
                low = { v.x < low.x ? v.x : low.x, v.y < low.y ? v.y : low.y, v.z < low.z ? v.z : low.z };
                high = { v.x > high.x ? v.x : high.x, v.y > high.y ? v.y : high.y, v.z > high.z ? v.z : high.z };
            }
            Platform::Print("charms: %s: no side of the gun found at its %s bone (bone %d at %.1f %.1f %.1f; the gun's %zu "
                            "vertices from %.1f %.1f %.1f to %.1f %.1f %.1f)\n",
                gunPath, boneName, bone, static_cast<double>(origin.x), static_cast<double>(origin.y),
                static_cast<double>(origin.z), gun->pos.size(), static_cast<double>(low.x), static_cast<double>(low.y),
                static_cast<double>(low.z), static_cast<double>(high.x), static_cast<double>(high.y),
                static_cast<double>(high.z));
            made.retry = true;
            return nullptr;
        }
        else
        {
        int outAxis = 0;
        for (int axis = 1; axis < 3; axis++)
        {
            if (std::fabs(Dot(axes[axis], around)) > std::fabs(Dot(axes[outAxis], around)))
            {
                outAxis = axis;
            }
        }
        frame.out = Scale(axes[outAxis], Dot(axes[outAxis], around) < 0.0f ? -1.0f : 1.0f);
        float low[3] = { 1e30f, 1e30f, 1e30f }, high[3] = { -1e30f, -1e30f, -1e30f };
        for (const Vec &v : gun->pos)
        {
            for (int axis = 0; axis < 3; axis++)
            {
                const float along = Dot(Sub(v, origin), axes[axis]);
                low[axis] = along < low[axis] ? along : low[axis];
                high[axis] = along > high[axis] ? along : high[axis];
            }
        }
        const int first = outAxis == 0 ? 1 : 0;
        const int second = outAxis == 2 ? 1 : 2;
        const int upAxis = high[first] - low[first] < high[second] - low[second] ? first : second;
        // the bone is at 0 along each axis: up is the way the gun ends sooner
        frame.up = Scale(axes[upAxis], high[upAxis] < -low[upAxis] ? 1.0f : -1.0f);
        frame.centre = origin;
        frame.half = 1.2f;
        if (s_stickerOutAxis < 0)
        {
            s_stickerOutAxis = outAxis;
            s_stickerOutSign = Dot(axes[outAxis], around) < 0.0f ? -1.0f : 1.0f;
            s_stickerUpAxis = upAxis;
            s_stickerUpSign = high[upAxis] < -low[upAxis] ? 1.0f : -1.0f;
            if (log)
            {
                Platform::Print("charms: sticker bones point out along their axis %d (%+.0f) and up along %d (%+.0f), from %s\n",
                    s_stickerOutAxis, static_cast<double>(s_stickerOutSign), s_stickerUpAxis,
                    static_cast<double>(s_stickerUpSign), gunPath);
            }
        }
        }
    }
    // slid across and up, onto the surface, hung straight down the gun, turned, out, clear of the gun
    const Vec across = Cross(frame.up, frame.out);
    Vec point = Add(frame.centre, Add(Scale(across, where.across), Scale(frame.up, where.up)));
    Vec normal = frame.out;
    bool hungUnder = false; // clipped onto the underside of the part above it
    if (!byBoneOnly)
    {
        SurfacePoint surface;
        const char *ignore = "";
        const Vec gunUp = haveFrame ? Vec{ 0.0f, 0.0f, 1.0f } : frame.up;
        const bool onSurface = SurfaceUnder(*gun, point, frame.out, 0.5f, surface, ignore);
        if (onSurface)
        {
            point = surface.point;
            normal = surface.normal;
        }
        else
        {
            // Placed off the side of the gun, below a narrower part (under a silencer or a barrel): it clips
            // onto that part's underside straight above it and hangs from there (7 Dec 2026: from the
            // nearest point it hung off the silencer's side, pushed out a gap to clear it). The spot is
            // tried a little further in each time, as a silencer is narrower than the slide the slot is on.
            const Vec down = Scale(gunUp, -1.0f);
            for (int k = 0; k <= 6 && !hungUnder; k++)
            {
                SurfacePoint above;
                const char *missed = "";
                if (SurfaceUnder(*gun, Sub(point, Scale(frame.out, 0.25f * static_cast<float>(k))), down, 0.3f, above, missed))
                {
                    point = above.point;
                    normal = down;
                    hungUnder = true;
                }
            }
        }
        if (!onSurface && !hungUnder)
        {
            // placed off the side of the gun with nothing above it (past the end of a slide): its clip goes
            // onto the gun's surface nearest that spot, facing the way the gun's normal faces there, so
            // it hangs from the gun and not from the air (7 Dec 2026)
            float best = 25.0f; // within 5 units
            for (size_t i = 0; i < gun->pos.size() && i < gun->nrm.size(); i++)
            {
                const Vec d = Sub(gun->pos[i], point);
                const float dd = Dot(d, d);
                Vec n = gun->nrm[i];
                if (dd < best && Normalize(n))
                {
                    best = dd;
                    surface.point = gun->pos[i];
                    surface.normal = n;
                }
            }
            if (log)
            {
                Platform::Print("charms: %s: the spot (%.2f %.2f %.2f) is off the gun; nearest the gun at %.2f %.2f %.2f\n",
                    gunPath, static_cast<double>(point.x), static_cast<double>(point.y), static_cast<double>(point.z),
                    static_cast<double>(surface.point.x), static_cast<double>(surface.point.y),
                    static_cast<double>(surface.point.z));
            }
            if (best < 25.0f)
            {
                point = surface.point;
                normal = surface.normal;
            }
        }
        // On the lower half of a round part (a silencer, a barrel), or nearest one: clipped onto its
        // underside straight below that point and hung from there. On the side, the clip was pushed out
        // a gap to let the slab hang past the part's widest point (7 Dec 2026: "it's once again not
        // attached to the silencer"). The ray up is cast a little further in each time.
        Vec inward = Sub(Scale(normal, -1.0f), Scale(gunUp, -Dot(normal, gunUp)));
        if (!hungUnder && Dot(normal, gunUp) < (onSurface ? -0.2f : 0.3f) && Normalize(inward))
        {
            const Vec down = Scale(gunUp, -1.0f);
            const Vec from = point;
            for (int k = 1; k <= 12 && !hungUnder; k++)
            {
                SurfacePoint above;
                const char *missed = "";
                // (only the same part: not far below the spot, as a magazine or a trigger guard would be)
                if (SurfaceUnder(*gun, Add(from, Scale(inward, 0.1f * static_cast<float>(k))), down, 0.2f, above, missed)
                    && Dot(Sub(from, above.point), gunUp) > -0.2f && Dot(Sub(from, above.point), gunUp) < 1.5f)
                {
                    point = above.point;
                    normal = down;
                    hungUnder = true;
                }
            }
            if (log)
            {
                Platform::Print("charms: %s: on the underside of a round part: %s\n", gunPath,
                    hungUnder ? "clipped under it" : "nothing found under it, left on its side");
            }
        }
    }
    if (!Normalize(normal))
    {
        return nullptr;
    }
    // the gun's up: the model's +z for a first-person gun (as RunCharmJob), worked out above for a world model
    const Vec axisZ = haveFrame ? Vec{ 0.0f, 0.0f, 1.0f } : frame.up;
    // Hung under the gun (under a silencer or a barrel): its loop goes round the part above it, so it is
    // not pushed down until it clears the gun, and it faces the way the slot does, side on to the view
    // (7 Dec 2026: "it's once again not attached to the silencer" - it hung a gap below it).
    const bool under = hungUnder || Dot(normal, axisZ) < -0.5f;
    const Vec faceFrom = under ? frame.out : normal;
    Vec facing = Add(faceFrom, Scale(axisZ, -Dot(faceFrom, axisZ)));
    if (!Normalize(facing))
    {
        facing = Cross(axisZ, Cross(frame.out, axisZ));
        if (!Normalize(facing))
        {
            return nullptr;
        }
    }
    const Vec across0 = Cross(facing, axisZ);
    const float radians = where.rotate * 3.14159265f / 180.0f;
    Vec axisY = Add(Scale(facing, std::cos(radians)), Scale(across0, std::sin(radians)));
    Normalize(axisY);
    const Vec axisX = Cross(axisY, axisZ);
    // (7 Dec 2026) a charm always sits on the gun: the placement's old "distance off the gun" is not used any
    // more (the studio no longer sets it); the gun's own shape decides how far out it has to sit
    Vec origin = point;
    const float clearance = under ? 0.0f : CharmClearance(*gun, mesh, origin, normal, axisX, axisY, axisZ);
    origin = Add(origin, Scale(normal, clearance));
    if (under)
    {
        // only just below the part it hangs under: its ring goes up into it and the slab's top sits right under
        // it (7 Dec 2026, "silencer looks a little disconnected" at 0.12 below). The swing limits keep the
        // slab's top corners from going up into it when it swings along the barrel.
        origin = Add(origin, Scale(normal, 0.02f));
    }
    // the gun bone of the vertex nearest the loop (hung by its bone alone: that bone itself)
    int nearest = -1;
    float nearestDistance = 1e30f;
    for (size_t i = 0; i < gun->pos.size(); i++)
    {
        if (!gun->placed[i] || !gun->at[i])
        {
            continue;
        }
        const Vec d = Sub(gun->pos[i], point);
        const float dd = Dot(d, d);
        if (dd < nearestDistance)
        {
            nearestDistance = dd;
            nearest = static_cast<int>(i);
        }
    }
    if (nearest < 0 && !byBoneOnly)
    {
        return nullptr;
    }
    const int bone = byBoneOnly ? stickerBone : gun->at[static_cast<size_t>(nearest)][12];
    const int numBones = Read<int>(hdr, 0x9C);
    if (bone < 0 || bone >= numBones)
    {
        return nullptr;
    }
    // the charm's frame in that bone's space: the bone's model-to-bone times the frame
    const float *b = bind + bone * 12;
    float toBone[12];
    InvertRigid(b, toBone);
    const float charmToModel[12] = { axisX.x, axisY.x, axisZ.x, origin.x, axisX.y, axisY.y, axisZ.y, origin.y,
                                     axisX.z, axisY.z, axisZ.z, origin.z };
    for (int r = 0; r < 3; r++)
    {
        for (int c = 0; c < 4; c++)
        {
            made.local[r * 4 + c] = toBone[r * 4] * charmToModel[c] + toBone[r * 4 + 1] * charmToModel[4 + c]
                + toBone[r * 4 + 2] * charmToModel[8 + c] + (c == 3 ? toBone[r * 4 + 3] : 0.0f);
        }
    }
    made.bone = bone;
    // where its weight hangs, for the swing
    Vec sum = {};
    size_t n = 0;
    for (const CharmPart &part : mesh.parts)
    {
        for (const Vec &v : part.pos)
        {
            sum = Add(sum, v);
            n++;
        }
    }
    const Vec centre = n ? Scale(sum, 1.0f / static_cast<float>(n)) : Vec{ 0.0f, 0.0f, -1.0f };
    made.length = sqrtf(Dot(centre, centre)) < 0.3f ? 0.3f : sqrtf(Dot(centre, centre));
    made.rest = centre;
    if (!Normalize(made.rest))
    {
        made.rest = { 0.0f, 0.0f, -1.0f };
    }
    made.under = under;
    // Points spread over its body, to keep it out of the hands (13 Dec 2026): the vertex furthest from
    // the loop first, then each time the one furthest from every point already picked. The loop's own
    // ring (within 0.35 of it) is left out: it is meant to touch the gun, which the hand may be holding.
    {
        std::vector<Vec> all;
        for (const CharmPart &part : mesh.parts)
        {
            for (const Vec &v : part.pos)
            {
                if (Dot(v, v) > 0.35f * 0.35f)
                {
                    all.push_back(v);
                }
            }
        }
        made.bodyCount = 0;
        if (!all.empty())
        {
            std::vector<float> nearest(all.size(), 1e30f);
            size_t pick = 0;
            float best = -1.0f;
            for (size_t i = 0; i < all.size(); i++)
            {
                const float d = Dot(all[i], all[i]);
                if (d > best)
                {
                    best = d;
                    pick = i;
                }
            }
            while (made.bodyCount < 12)
            {
                const Vec chosen = all[pick];
                made.bodyPoints[made.bodyCount++] = chosen;
                best = -1.0f;
                for (size_t i = 0; i < all.size(); i++)
                {
                    const Vec d = Sub(all[i], chosen);
                    nearest[i] = (std::min)(nearest[i], Dot(d, d));
                    if (nearest[i] > best)
                    {
                        best = nearest[i];
                        pick = i;
                    }
                }
                if (best < 0.05f * 0.05f)
                {
                    break; // every vertex is already close to one picked
                }
            }
        }
    }
    int touches = 0;
    made.haveLimits = CharmSwingLimits(*gun, mesh, origin, axisX, axisY, axisZ, made.rest, made.limits, touches);
    if (log)
    {
        float least = kSwingMost, most = 0.0f;
        for (float limit : made.limits)
        {
            least = (std::min)(least, limit);
            most = (std::max)(most, limit);
        }
        Platform::Print("charms: charm %u on %s can swing %.0f to %.0f degrees before meeting the gun (%d of %d ways meet "
                        "it)%s\n", id, gunPath, static_cast<double>(least * 57.29578f), static_cast<double>(most * 57.29578f),
            touches, kSwingSides, made.haveLimits ? "" : "; it touches the gun hanging still, so no limits are used");
    }
    made.ok = true;
    if (log)
    {
        for (size_t p = 0; p < mesh.parts.size(); p++)
        {
            Vec low = { 1e30f, 1e30f, 1e30f }, high = { -1e30f, -1e30f, -1e30f };
            for (const Vec &v : mesh.parts[p].pos)
            {
                low = { v.x < low.x ? v.x : low.x, v.y < low.y ? v.y : low.y, v.z < low.z ? v.z : low.z };
                high = { v.x > high.x ? v.x : high.x, v.y > high.y ? v.y : high.y, v.z > high.z ? v.z : high.z };
            }
            Platform::Print("charms: charm %u part %zu runs %.2f to %.2f across, %.2f to %.2f out, %.2f to %.2f up\n", id, p,
                static_cast<double>(low.x), static_cast<double>(high.x), static_cast<double>(low.y),
                static_cast<double>(high.y), static_cast<double>(low.z), static_cast<double>(high.z));
        }
        Platform::Print("charms: charm %u hangs on %s from bone %d (%s spot), %s, moved out %.2f to clear the gun, "
                        "loop at %.2f %.2f %.2f facing %.2f %.2f %.2f\n",
            id, gunPath, bone, haveFrame ? "the slot's patch" : "the sticker bone's", under ? "under the gun" : "on its side",
            static_cast<double>(clearance), static_cast<double>(origin.x), static_cast<double>(origin.y),
            static_cast<double>(origin.z), static_cast<double>(normal.x), static_cast<double>(normal.y),
            static_cast<double>(normal.z));
    }
    return &made;
}

