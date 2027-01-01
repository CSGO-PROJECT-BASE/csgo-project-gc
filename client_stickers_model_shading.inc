// Part of client_stickers.cpp: Generated sticker models, the shading baked in and the textures written
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// --- the shading of a generated model, baked in its own texture space (17 Oct 2026) ---
//
// A stock sticker's slot shading texture ($aotexture) is Valve's bake of the
// gun around that stock spot, in the sticker's own texture space; it is what
// seats a sticker on the surface (the soft darkening along a groove, round a
// rivet). A placed sticker gets its own: hemisphere occlusion cast from each
// texel of the patch against the gun around it, written as a .vtf next to the
// model (a texture loaded from a file, as Valve's are: every texture made in
// code drew the models dark in first person). The red and blue channels are
// kept at the means of Valve's bakes; what they encode is not known, and
// white in either darkened the sticker.
constexpr int kBakeSize = 128;
constexpr int kBakeRays = 12;
constexpr float kBakeReach = 1.2f; // how far an occluder counts, in game units
constexpr uint8_t kAoRed = 134, kAoBlue = 185; // the means of Valve's bakes (every bake of ours: here, BakeStickerAo, the flat one)

void BakePatchAo(const GunMesh &mesh, const PatchMesh &patch, std::vector<uint8_t> &bgra)
{
    bgra.assign(static_cast<size_t>(kBakeSize) * kBakeSize * 4, 0);
    // every texel: its point on the patch and the surface normal there
    std::vector<Vec> at(static_cast<size_t>(kBakeSize) * kBakeSize), nrm(at.size());
    std::vector<uint8_t> on(at.size(), 0);
    auto edge = [](float ax, float ay, float bx, float by, float px, float py) {
        return (bx - ax) * (py - ay) - (by - ay) * (px - ax);
    };
    Vec lo = {}, hi = {};
    bool first = true;
    for (size_t t = 0; t + 2 < patch.indices.size(); t += 3)
    {
        const PatchVertex &a = patch.verts[patch.indices[t]], &b = patch.verts[patch.indices[t + 1]], &c = patch.verts[patch.indices[t + 2]];
        for (const PatchVertex *v : { &a, &b, &c })
        {
            if (first)
            {
                lo = hi = v->pos;
                first = false;
            }
            lo = { std::fmin(lo.x, v->pos.x), std::fmin(lo.y, v->pos.y), std::fmin(lo.z, v->pos.z) };
            hi = { std::fmax(hi.x, v->pos.x), std::fmax(hi.y, v->pos.y), std::fmax(hi.z, v->pos.z) };
        }
        const float ax = a.u * kBakeSize, ay = a.v * kBakeSize, bx = b.u * kBakeSize, by = b.v * kBakeSize;
        const float cx = c.u * kBakeSize, cy = c.v * kBakeSize;
        const float area = edge(ax, ay, bx, by, cx, cy);
        if (std::fabs(area) < 1.0e-6f)
        {
            continue;
        }
        int x0 = static_cast<int>(std::floor(std::fmin(ax, std::fmin(bx, cx)))), x1 = static_cast<int>(std::ceil(std::fmax(ax, std::fmax(bx, cx))));
        int y0 = static_cast<int>(std::floor(std::fmin(ay, std::fmin(by, cy)))), y1 = static_cast<int>(std::ceil(std::fmax(ay, std::fmax(by, cy))));
        x0 = x0 < 0 ? 0 : x0;
        y0 = y0 < 0 ? 0 : y0;
        x1 = x1 > kBakeSize - 1 ? kBakeSize - 1 : x1;
        y1 = y1 > kBakeSize - 1 ? kBakeSize - 1 : y1;
        for (int y = y0; y <= y1; y++)
        {
            for (int x = x0; x <= x1; x++)
            {
                const float px = static_cast<float>(x) + 0.5f, py = static_cast<float>(y) + 0.5f;
                const float w0 = edge(bx, by, cx, cy, px, py) / area, w1 = edge(cx, cy, ax, ay, px, py) / area;
                const float w2 = 1.0f - w0 - w1;
                if (w0 < -0.002f || w1 < -0.002f || w2 < -0.002f)
                {
                    continue;
                }
                const size_t i = static_cast<size_t>(y) * kBakeSize + x;
                at[i] = Add(Add(Scale(a.pos, w0), Scale(b.pos, w1)), Scale(c.pos, w2));
                Vec n = Add(Add(Scale(a.nrm, w0), Scale(b.nrm, w1)), Scale(c.nrm, w2));
                if (!Normalize(n))
                {
                    n = a.nrm;
                }
                nrm[i] = n;
                on[i] = 1;
            }
        }
    }
    // the gun's triangles around the patch, in cells
    constexpr float kCell = 0.4f;
    const size_t count = mesh.pos.size();
    std::unordered_map<uint64_t, std::vector<uint32_t>> cells;
    auto key = [](int x, int y, int z) {
        return (static_cast<uint64_t>(x & 0x1FFFFF) << 42) | (static_cast<uint64_t>(y & 0x1FFFFF) << 21) | static_cast<uint64_t>(z & 0x1FFFFF);
    };
    auto cellOf = [&](float v) { return static_cast<int>(std::floor(v / kCell)); };
    const Vec rlo = { lo.x - kBakeReach, lo.y - kBakeReach, lo.z - kBakeReach }, rhi = { hi.x + kBakeReach, hi.y + kBakeReach, hi.z + kBakeReach };
    for (size_t t = 0; t + 2 < mesh.corners.size(); t += 3)
    {
        const uint32_t i0 = mesh.corners[t], i1 = mesh.corners[t + 1], i2 = mesh.corners[t + 2];
        if (i0 >= count || i1 >= count || i2 >= count || !mesh.placed[i0] || !mesh.placed[i1] || !mesh.placed[i2])
        {
            continue;
        }
        Vec tlo = mesh.pos[i0], thi = mesh.pos[i0];
        for (uint32_t i : { i1, i2 })
        {
            tlo = { std::fmin(tlo.x, mesh.pos[i].x), std::fmin(tlo.y, mesh.pos[i].y), std::fmin(tlo.z, mesh.pos[i].z) };
            thi = { std::fmax(thi.x, mesh.pos[i].x), std::fmax(thi.y, mesh.pos[i].y), std::fmax(thi.z, mesh.pos[i].z) };
        }
        if (thi.x < rlo.x || tlo.x > rhi.x || thi.y < rlo.y || tlo.y > rhi.y || thi.z < rlo.z || tlo.z > rhi.z)
        {
            continue;
        }
        tlo = { std::fmax(tlo.x, rlo.x), std::fmax(tlo.y, rlo.y), std::fmax(tlo.z, rlo.z) };
        thi = { std::fmin(thi.x, rhi.x), std::fmin(thi.y, rhi.y), std::fmin(thi.z, rhi.z) };
        for (int z = cellOf(tlo.z); z <= cellOf(thi.z); z++)
        {
            for (int y = cellOf(tlo.y); y <= cellOf(thi.y); y++)
            {
                for (int x = cellOf(tlo.x); x <= cellOf(thi.x); x++)
                {
                    cells[key(x, y, z)].push_back(static_cast<uint32_t>(t));
                }
            }
        }
    }
    // a fixed set of directions over the hemisphere (cosine-weighted-ish:
    // stratified in elevation and azimuth)
    Vec dirs[kBakeRays];
    for (int k = 0; k < kBakeRays; k++)
    {
        const float ring = k < 4 ? 0.35f : (k < 8 ? 0.6f : 0.82f); // sine of the elevation above the surface
        const float az = (static_cast<float>(k % 4) + (k < 4 ? 0.0f : (k < 8 ? 0.5f : 0.25f))) * 1.5707963f;
        const float c = std::sqrt(1.0f - ring * ring);
        dirs[k] = { c * std::cos(az), c * std::sin(az), ring };
    }
    auto occluded = [&](const Vec &from, const Vec &dir) -> float {
        // the nearest hit along the ray within reach, through the cells it crosses
        float nearest = kBakeReach;
        int lx = 1 << 30, ly = 1 << 30, lz = 1 << 30;
        for (float d = 0.0f; d <= kBakeReach; d += kCell * 0.5f)
        {
            const Vec p = Add(from, Scale(dir, d));
            const int x = cellOf(p.x), y = cellOf(p.y), z = cellOf(p.z);
            if (x == lx && y == ly && z == lz)
            {
                continue;
            }
            lx = x;
            ly = y;
            lz = z;
            auto cell = cells.find(key(x, y, z));
            if (cell == cells.end())
            {
                continue;
            }
            for (uint32_t t : cell->second)
            {
                const Vec &p0 = mesh.pos[mesh.corners[t]], &p1 = mesh.pos[mesh.corners[t + 1]], &p2 = mesh.pos[mesh.corners[t + 2]];
                const Vec e1 = Sub(p1, p0), e2 = Sub(p2, p0);
                const Vec pv = Cross(dir, e2);
                const float det = Dot(e1, pv);
                if (det > -1.0e-9f && det < 1.0e-9f)
                {
                    continue;
                }
                const float inv = 1.0f / det;
                const Vec sv = Sub(from, p0);
                const float b1 = Dot(sv, pv) * inv;
                if (b1 < 0.0f || b1 > 1.0f)
                {
                    continue;
                }
                const Vec qv = Cross(sv, e1);
                const float b2 = Dot(dir, qv) * inv;
                if (b2 < 0.0f || b1 + b2 > 1.0f)
                {
                    continue;
                }
                const float tt = Dot(e2, qv) * inv;
                if (tt > 0.02f && tt < nearest)
                {
                    nearest = tt;
                }
            }
            if (nearest < d)
            {
                break;
            }
        }
        return nearest < kBakeReach ? 1.0f - nearest / kBakeReach : 0.0f;
    };
    std::vector<float> ao(at.size(), 1.0f);
    for (size_t i = 0; i < at.size(); i++)
    {
        if (!on[i])
        {
            continue;
        }
        const Vec n = nrm[i];
        Vec t = Cross(n, std::fabs(n.z) < 0.9f ? Vec{ 0.0f, 0.0f, 1.0f } : Vec{ 1.0f, 0.0f, 0.0f });
        Normalize(t);
        const Vec b = Cross(n, t);
        const Vec from = Add(at[i], Scale(n, 0.03f));
        float blocked = 0.0f;
        for (int k = 0; k < kBakeRays; k++)
        {
            const Vec dir = Add(Add(Scale(t, dirs[k].x), Scale(b, dirs[k].y)), Scale(n, dirs[k].z));
            blocked += occluded(from, dir);
        }
        ao[i] = 1.0f - blocked / kBakeRays;
    }
    // softened a little, as Valve's are, and written out: green the
    // occlusion, red and blue at the means of Valve's bakes
    for (int y = 0; y < kBakeSize; y++)
    {
        for (int x = 0; x < kBakeSize; x++)
        {
            float sum = 0.0f;
            int n = 0;
            for (int dy = -1; dy <= 1; dy++)
            {
                for (int dx = -1; dx <= 1; dx++)
                {
                    const int sx = x + dx, sy = y + dy;
                    if (sx < 0 || sy < 0 || sx >= kBakeSize || sy >= kBakeSize || !on[static_cast<size_t>(sy) * kBakeSize + sx])
                    {
                        continue;
                    }
                    sum += ao[static_cast<size_t>(sy) * kBakeSize + sx];
                    n++;
                }
            }
            const float value = n ? sum / static_cast<float>(n) : 1.0f;
            const float g = 0.5f + 0.5f * value; // never below half: Valve's grooves bottom out about there
            uint8_t *pixel = &bgra[(static_cast<size_t>(y) * kBakeSize + x) * 4];
            pixel[0] = kAoBlue;
            pixel[1] = static_cast<uint8_t>(g * 255.0f + 0.5f);
            pixel[2] = kAoRed;
            pixel[3] = 255;
        }
    }
}

// DXT1 blocks of BGRA pixels (size x size, size a multiple of 4): each 4x4
// block's two extreme colours as its endpoints and every texel the nearest
// of the four the block can show. Plain, as a shading map is smooth.
std::vector<uint8_t> EncodeDxt1(const std::vector<uint8_t> &bgra, int size)
{
    std::vector<uint8_t> out;
    out.reserve(static_cast<size_t>(size / 4) * (size / 4) * 8);
    auto to565 = [](int r, int g, int b) {
        return static_cast<uint16_t>(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
    };
    auto from565 = [](uint16_t c, int rgb[3]) {
        rgb[0] = ((c >> 11) & 31) * 255 / 31;
        rgb[1] = ((c >> 5) & 63) * 255 / 63;
        rgb[2] = (c & 31) * 255 / 31;
    };
    for (int by = 0; by < size; by += 4)
    {
        for (int bx = 0; bx < size; bx += 4)
        {
            int texel[16][3];
            int lum[16];
            int darkest = 0, brightest = 0;
            for (int k = 0; k < 16; k++)
            {
                const uint8_t *p = &bgra[(static_cast<size_t>(by + k / 4) * size + bx + k % 4) * 4];
                texel[k][0] = p[2];
                texel[k][1] = p[1];
                texel[k][2] = p[0];
                lum[k] = p[2] * 2 + p[1] * 4 + p[0];
                darkest = lum[k] < lum[darkest] ? k : darkest;
                brightest = lum[k] > lum[brightest] ? k : brightest;
            }
            uint16_t c0 = to565(texel[brightest][0], texel[brightest][1], texel[brightest][2]);
            uint16_t c1 = to565(texel[darkest][0], texel[darkest][1], texel[darkest][2]);
            if (c0 < c1)
            {
                const uint16_t t = c0;
                c0 = c1;
                c1 = t;
            }
            int palette[4][3];
            from565(c0, palette[0]);
            from565(c1, palette[1]);
            if (c0 == c1)
            {
                for (int c = 0; c < 3; c++)
                {
                    palette[2][c] = palette[0][c];
                    palette[3][c] = palette[0][c];
                }
            }
            else
            {
                for (int c = 0; c < 3; c++)
                {
                    palette[2][c] = (2 * palette[0][c] + palette[1][c]) / 3;
                    palette[3][c] = (palette[0][c] + 2 * palette[1][c]) / 3;
                }
            }
            uint32_t indices = 0;
            for (int k = 0; k < 16; k++)
            {
                int best = 0, bestDistance = 1 << 30;
                for (int i = 0; i < (c0 == c1 ? 1 : 4); i++)
                {
                    const int dr = texel[k][0] - palette[i][0], dg = texel[k][1] - palette[i][1], db = texel[k][2] - palette[i][2];
                    const int distance = dr * dr + dg * dg + db * db;
                    if (distance < bestDistance)
                    {
                        bestDistance = distance;
                        best = i;
                    }
                }
                indices |= static_cast<uint32_t>(best) << (2 * k);
            }
            PutLe<uint16_t>(out, c0);
            PutLe<uint16_t>(out, c1);
            PutLe<uint32_t>(out, indices);
        }
    }
    return out;
}

// The pixels halved (box filter).
std::vector<uint8_t> HalveBgra(const std::vector<uint8_t> &big, int size)
{
    const int half = size / 2;
    std::vector<uint8_t> next(static_cast<size_t>(half) * half * 4);
    for (int y = 0; y < half; y++)
    {
        for (int x = 0; x < half; x++)
        {
            for (int c = 0; c < 4; c++)
            {
                const int sum = big[((2 * y) * size + 2 * x) * 4 + c] + big[((2 * y) * size + 2 * x + 1) * 4 + c]
                    + big[((2 * y + 1) * size + 2 * x) * 4 + c] + big[((2 * y + 1) * size + 2 * x + 1) * 4 + c];
                next[(static_cast<size_t>(y) * half + x) * 4 + c] = static_cast<uint8_t>((sum + 2) / 4);
            }
        }
    }
    return next;
}

// A .vtf (7.2) with its alpha: BGRA8888, a full mip chain, a 16x16 DXT1
// low-res image, clamped both ways if asked (so a decal's texture ends at
// its edge: the outer ring of texels is made transparent by whoever draws
// it; else it repeats) and flagged as carrying alpha. For the apply view's
// grid (GridMaterials).
std::vector<uint8_t> WriteBgraVtf(const std::vector<uint8_t> &bgra, int size, bool clamp)
{
    std::vector<uint8_t> out;
    int mips = 1;
    for (int s = size; s > 1; s >>= 1)
    {
        mips++;
    }
    out.insert(out.end(), { 'V', 'T', 'F', 0 });
    PutLe<uint32_t>(out, 7);
    PutLe<uint32_t>(out, 2);
    PutLe<uint32_t>(out, 80); // header size
    PutLe<uint16_t>(out, static_cast<uint16_t>(size));
    PutLe<uint16_t>(out, static_cast<uint16_t>(size));
    PutLe<uint32_t>(out, (clamp ? 0x4 | 0x8 : 0) | 0x2000); // CLAMPS, CLAMPT (else it repeats), EIGHTBITALPHA
    PutLe<uint16_t>(out, 1); // frames
    PutLe<uint16_t>(out, 0); // first frame
    PutLe<uint32_t>(out, 0); // padding
    for (int k = 0; k < 3; k++)
    {
        PutLe<uint32_t>(out, 0x3F000000); // reflectivity 0.5
    }
    PutLe<uint32_t>(out, 0);          // padding
    PutLe<uint32_t>(out, 0x3F800000); // bump scale 1
    PutLe<uint32_t>(out, 12);         // BGRA8888
    out.push_back(static_cast<uint8_t>(mips));
    PutLe<uint32_t>(out, 13); // low-res image: DXT1, 16x16
    out.push_back(16);
    out.push_back(16);
    PutLe<uint16_t>(out, 1); // depth
    while (out.size() < 80)
    {
        out.push_back(0);
    }
    std::vector<std::vector<uint8_t>> levels;
    std::vector<uint8_t> level = bgra;
    int s = size;
    for (int k = 0; k < mips; k++)
    {
        levels.push_back(level);
        if (s > 1)
        {
            level = HalveBgra(level, s);
            s /= 2;
        }
    }
    std::vector<uint8_t> low = bgra;
    for (int ls = size; ls > 16; ls /= 2)
    {
        low = HalveBgra(low, ls);
    }
    const std::vector<uint8_t> lowBlocks = EncodeDxt1(low, 16);
    out.insert(out.end(), lowBlocks.begin(), lowBlocks.end());
    for (size_t k = levels.size(); k-- > 0;)
    {
        out.insert(out.end(), levels[k].begin(), levels[k].end());
    }
    return out;
}

// A .vtf (7.2) as Valve's slot shading textures are: DXT1, a full mip chain,
// a 16x16 DXT1 low-res image, no flags. (The same pixels as BGRA8888 drew
// dark streaks across the sticker, 17 Oct 2026.)
std::vector<uint8_t> WriteDxt1Vtf(const std::vector<uint8_t> &bgra, int size)
{
    std::vector<uint8_t> out;
    int mips = 1;
    for (int s = size; s > 1; s >>= 1)
    {
        mips++;
    }
    out.insert(out.end(), { 'V', 'T', 'F', 0 });
    PutLe<uint32_t>(out, 7);
    PutLe<uint32_t>(out, 2);
    PutLe<uint32_t>(out, 80); // header size
    PutLe<uint16_t>(out, static_cast<uint16_t>(size));
    PutLe<uint16_t>(out, static_cast<uint16_t>(size));
    PutLe<uint32_t>(out, 0); // flags, as Valve's slot bakes
    PutLe<uint16_t>(out, 1); // frames
    PutLe<uint16_t>(out, 0); // first frame
    PutLe<uint32_t>(out, 0); // padding
    for (int k = 0; k < 3; k++)
    {
        PutLe<uint32_t>(out, 0x3F000000); // reflectivity 0.5
    }
    PutLe<uint32_t>(out, 0);          // padding
    PutLe<uint32_t>(out, 0x3F800000); // bump scale 1
    PutLe<uint32_t>(out, 13);         // DXT1
    out.push_back(static_cast<uint8_t>(mips));
    PutLe<uint32_t>(out, 13); // low-res image: DXT1, 16x16
    out.push_back(16);
    out.push_back(16);
    PutLe<uint16_t>(out, 1); // depth
    while (out.size() < 80)
    {
        out.push_back(0);
    }
    // the levels, from the full size down to 1x1 (DXT1 blocks are 4x4: the
    // tiny levels are one block)
    std::vector<std::vector<uint8_t>> levels;
    std::vector<uint8_t> level = bgra;
    int s = size;
    for (int k = 0; k < mips; k++)
    {
        if (s >= 4)
        {
            levels.push_back(EncodeDxt1(level, s));
        }
        else
        {
            // padded up to one 4x4 block
            std::vector<uint8_t> block(4 * 4 * 4);
            for (int y = 0; y < 4; y++)
            {
                for (int x = 0; x < 4; x++)
                {
                    memcpy(&block[(static_cast<size_t>(y) * 4 + x) * 4], &level[(static_cast<size_t>(y % s) * s + x % s) * 4], 4);
                }
            }
            levels.push_back(EncodeDxt1(block, 4));
        }
        if (s > 1)
        {
            level = HalveBgra(level, s);
            s /= 2;
        }
    }
    // the low-res image first, then the mips smallest first
    std::vector<uint8_t> low = bgra;
    for (int ls = size; ls > 16; ls /= 2)
    {
        low = HalveBgra(low, ls);
    }
    const std::vector<uint8_t> lowBlocks = EncodeDxt1(low, 16);
    out.insert(out.end(), lowBlocks.begin(), lowBlocks.end());
    for (size_t k = levels.size(); k-- > 0;)
    {
        out.insert(out.end(), levels[k].begin(), levels[k].end());
    }
    return out;
}

