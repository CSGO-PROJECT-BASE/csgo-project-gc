// Part of client_stickers.cpp: Baking a placed sticker's shading for the spot it is on
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// The per-slot shading (the $aotexture of the slot's own vmt, e.g.
// rif_ak47_decal_a) is painted for where Valve's patch sits: the grooves and
// edges under it. On a moved sticker it lands somewhere else and draws those
// grooves across it ("the conformity of the position it is originally
// from"). A moved sticker gets shading baked for where it is instead
// (BakeStickerAo, StickerAo); when that is not possible, the flat map of the
// AK's 5th slot (rif_ak47_decal_E, made flat on purpose, in pak01), which is
// what this gives. A material is shared by every gun with the same sticker,
// wear and slot, so a sticker on the same slot of another gun of that kind,
// if left where it was, shows the moved one's shading too.
void *FlatAoTexture(); // below, with the baking
// Gives a sticker a plain shading texture, before its real one is ready.
void NeutralAo(void *material)
{
    static void *s_flat;
    static bool s_tried;
    void *white = FlatAoTexture(); // plain white, made here (a file's "flat" texture turned out not to be, 16 Oct 2026)
    if (!s_tried && s_materials && !white)
    {
        s_tried = true;
        static const char *const kFlat[] = { "models/weapons/customization/rif_ak47/rif_ak47_decal_e" };
        for (const char *name : kFlat)
        {
            void *source = VFunc<FindMaterialFn>(s_materials, kFindMaterial)(s_materials, name, "Model textures",
                false, nullptr);
            if (!source || VFunc<bool(__thiscall *)(void *)>(source, kMaterialIsError)(source))
            {
                continue;
            }
            bool found = false;
            void *var = VFunc<void *(__thiscall *)(void *, const char *, bool *, bool)>(source, kMaterialFindVar)(
                source, "$aotexture", &found, false);
            void *texture = found && var ? VFunc<void *(__thiscall *)(void *)>(var, kVarGetTexture)(var) : nullptr;
            if (texture)
            {
                VFunc<void(__thiscall *)(void *)>(source, kMaterialAddRef)(source); // keeps the texture loaded
                s_flat = texture;
                break;
            }
        }
        if (!s_flat)
        {
            Platform::Print("stickers: no flat shading texture found: moved stickers keep their slot's shading\n");
        }
    }
    void *const flat = white ? white : s_flat;
    if (!flat || !material || !s_aoFlat)
    {
        return;
    }
    bool found = false;
    void *var = VFunc<void *(__thiscall *)(void *, const char *, bool *, bool)>(material, kMaterialFindVar)(material,
        "$aotexture", &found, false);
    if (!found || !var || VFunc<void *(__thiscall *)(void *)>(var, kVarGetTexture)(var) == flat)
    {
        return;
    }
    VFunc<void(__thiscall *)(void *, void *)>(var, kVarSetTexture)(var, flat);
    if (s_log)
    {
        Platform::Print("stickers: a moved sticker's material now has %s shading\n", white ? "white" : "the file's flat");
    }
}
// --- baking a placed sticker's shading -------------------------------------------------
//
// The gun under the sticker is drawn into a height map in the sticker's own
// texture space -- each triangle projected exactly as studiorender projects
// the decal (the same U, V and N axes from the ray and up), the nearest
// surface winning -- and the shading is worked out from that: how much the
// surface around each point rises above it (a groove bottom or the foot of a
// step is shaded; a flat panel or a ridge is not), which is what Valve's
// per-slot maps show. Written as those maps are read by the sticker shader:
// green the occlusion, blue the occlusion again (the "blurred" one), red a
// cavity map for wear (ridges light, hollows dark).
//
// (The gun's own skin-workshop shading map was tried first, carried over by
// the gun's texture coordinates; but a gun's two sides share one texture
// layout, so a sticker on the left showed the right side's cut-outs, and
// where the map is black so was the sticker. 14 Oct 2026.)
constexpr int kAoSize = 128;

// Works out the soft shadow in the gun's grooves under a sticker.
bool BakeStickerAo(const GunMesh &mesh, Vec start, Vec out, Vec up, float radius, std::vector<uint8_t> &bgra)
{
    Vec n = out;
    if (!Normalize(n))
    {
        return false;
    }
    Vec u = Cross(up, n);
    if (!Normalize(u))
    {
        return false;
    }
    const Vec v = Cross(u, n);
    const float scale = kAoSize * 0.5f / radius;      // pixels per unit
    const float unitsPerPixel = 2.0f * radius / kAoSize;

    // the height of the gun's surface along n at each pixel (nearest wins)
    constexpr float kNone = -1e30f;
    std::vector<float> height(static_cast<size_t>(kAoSize) * kAoSize, kNone);
    int covered = 0;
    const size_t numCorners = mesh.corners.size() - mesh.corners.size() % 3;
    for (size_t t = 0; t < numCorners; t += 3)
    {
        const uint32_t ia = mesh.corners[t], ib = mesh.corners[t + 1], ic = mesh.corners[t + 2];
        if (ia >= mesh.pos.size() || ib >= mesh.pos.size() || ic >= mesh.pos.size() || !mesh.placed[ia]
            || !mesh.placed[ib] || !mesh.placed[ic])
        {
            continue;
        }
        const Vec *corner[3] = { &mesh.pos[ia], &mesh.pos[ib], &mesh.pos[ic] };
        float px[3], py[3], pz[3];
        bool anyNear = false;
        for (int k = 0; k < 3; k++)
        {
            const Vec d = Add(*corner[k], Scale(start, -1.0f));
            px[k] = Dot(d, u) * scale + kAoSize * 0.5f;
            py[k] = Dot(d, v) * scale + kAoSize * 0.5f;
            pz[k] = Dot(d, n);
            anyNear = anyNear || std::fabs(pz[k]) < 2.0f * radius;
        }
        if (!anyNear)
        {
            continue;
        }
        const Vec e1 = Add(*corner[1], Scale(*corner[0], -1.0f));
        const Vec e2 = Add(*corner[2], Scale(*corner[0], -1.0f));
        Vec face = Cross(e1, e2);
        if (!Normalize(face) || Dot(face, n) <= 0.25f)
        {
            continue; // facing away, or a wall seen edge-on (its top and foot
                      // are in the faces either side of it)
        }
        const float minX = std::fmin(px[0], std::fmin(px[1], px[2])), maxX = std::fmax(px[0], std::fmax(px[1], px[2]));
        const float minY = std::fmin(py[0], std::fmin(py[1], py[2])), maxY = std::fmax(py[0], std::fmax(py[1], py[2]));
        if (maxX < 0.0f || maxY < 0.0f || minX >= kAoSize || minY >= kAoSize)
        {
            continue;
        }
        const float area = (px[1] - px[0]) * (py[2] - py[0]) - (px[2] - px[0]) * (py[1] - py[0]);
        if (std::fabs(area) < 1e-6f)
        {
            continue;
        }
        const float invArea = 1.0f / area;
        const int x0 = static_cast<int>(std::fmax(0.0f, std::floor(minX)));
        const int x1 = static_cast<int>(std::fmin(static_cast<float>(kAoSize - 1), std::ceil(maxX)));
        const int y0 = static_cast<int>(std::fmax(0.0f, std::floor(minY)));
        const int y1 = static_cast<int>(std::fmin(static_cast<float>(kAoSize - 1), std::ceil(maxY)));
        for (int y = y0; y <= y1; y++)
        {
            const float cy = y + 0.5f;
            for (int x = x0; x <= x1; x++)
            {
                const float cx = x + 0.5f;
                const float w0 = ((px[1] - cx) * (py[2] - cy) - (px[2] - cx) * (py[1] - cy)) * invArea;
                const float w1 = ((px[2] - cx) * (py[0] - cy) - (px[0] - cx) * (py[2] - cy)) * invArea;
                const float w2 = 1.0f - w0 - w1;
                const float slack = -1e-5f; // a wider one let a facet's plane run past its edge, as ridges
                if (w0 < slack || w1 < slack || w2 < slack)
                {
                    continue;
                }
                const float z = w0 * pz[0] + w1 * pz[1] + w2 * pz[2];
                float &best = height[static_cast<size_t>(y) * kAoSize + x];
                if (z <= best || z < -2.0f * radius || z > 2.0f * radius)
                {
                    continue;
                }
                covered += best == kNone ? 1 : 0;
                best = z;
            }
        }
    }
    if (covered < kAoSize * kAoSize / 20)
    {
        return false;
    }

    // Occlusion: in eight directions, how steeply the surface rises above
    // the point within a third of the sticker's half-size; the sines of
    // those horizon angles, averaged. Cavity: how far the point stands above
    // the surface around it.
    const int reach = kAoSize / 6;
    const int dirs[16][2] = { { 1, 0 }, { 2, 1 }, { 1, 1 }, { 1, 2 }, { 0, 1 }, { -1, 2 }, { -1, 1 }, { -2, 1 },
        { -1, 0 }, { -2, -1 }, { -1, -1 }, { -1, -2 }, { 0, -1 }, { 1, -2 }, { 1, -1 }, { 2, -1 } };
    std::vector<uint8_t> occlusion(static_cast<size_t>(kAoSize) * kAoSize, 0);
    std::vector<uint8_t> cavity(static_cast<size_t>(kAoSize) * kAoSize, 128);
    for (int y = 0; y < kAoSize; y++)
    {
        for (int x = 0; x < kAoSize; x++)
        {
            const float h = height[static_cast<size_t>(y) * kAoSize + x];
            if (h == kNone)
            {
                continue;
            }
            // the surface's own slope here, so a tilted or curved face reads
            // as flat and only what rises above it counts
            float slopeX = 0.0f, slopeY = 0.0f;
            {
                const float left = x > 0 ? height[static_cast<size_t>(y) * kAoSize + x - 1] : kNone;
                const float right = x + 1 < kAoSize ? height[static_cast<size_t>(y) * kAoSize + x + 1] : kNone;
                const float above = y > 0 ? height[static_cast<size_t>(y - 1) * kAoSize + x] : kNone;
                const float below = y + 1 < kAoSize ? height[static_cast<size_t>(y + 1) * kAoSize + x] : kNone;
                if (left != kNone && right != kNone)
                {
                    slopeX = 0.5f * (right - left);
                }
                if (above != kNone && below != kNone)
                {
                    slopeY = 0.5f * (below - above);
                }
                // a step right here is not a slope
                const float steep = 0.02f * radius;
                slopeX = std::fabs(slopeX) > steep ? 0.0f : slopeX;
                slopeY = std::fabs(slopeY) > steep ? 0.0f : slopeY;
            }
            float occluded = 0.0f;
            float around = 0.0f;
            int counted = 0;
            for (const int *dir : dirs)
            {
                float horizon = 0.0f; // the steepest rise, as a sine
                const float diagonal = std::sqrt(static_cast<float>(dir[0] * dir[0] + dir[1] * dir[1]));
                for (int s = 1; s * diagonal <= reach; s++)
                {
                    const int sx = x + dir[0] * s, sy = y + dir[1] * s;
                    if (sx < 0 || sy < 0 || sx >= kAoSize || sy >= kAoSize)
                    {
                        break;
                    }
                    const float there = height[static_cast<size_t>(sy) * kAoSize + sx];
                    if (there == kNone)
                    {
                        continue;
                    }
                    const float rise = there - h - (slopeX * dir[0] + slopeY * dir[1]) * s;
                    if (s * diagonal <= 3.5f)
                    {
                        around += h + rise;
                        counted++;
                    }
                    if (rise < 0.02f * radius)
                    {
                        continue; // the facets of a curved surface, not a step
                    }
                    const float across = s * diagonal * unitsPerPixel;
                    // the slope, less a little so the facets of a curved
                    // surface do not read as steps; nearer rises count in
                    // full, far ones fade
                    const float sine = (rise / std::sqrt(rise * rise + across * across) - 0.15f) / 0.85f;
                    const float weight = 1.0f - s * diagonal / (reach + 1);
                    horizon = std::fmax(horizon, sine * weight * weight);
                }
                occluded += horizon;
            }
            occluded /= 16.0f;
            // at most shade dark (0.45: a sticker hard against the Mac-10's
            // trigger guard went nearly black along that side at 0.72)
            const float ao = 1.0f - s_shade * std::fmin(occluded / 0.6f, 1.0f);
            occlusion[static_cast<size_t>(y) * kAoSize + x] = static_cast<uint8_t>(ao * 255.0f + 0.5f);
            if (counted)
            {
                // standing proud of the surroundings: light; sunk: dark
                float proud = (h - around / counted) / (0.08f * radius);
                proud = std::fabs(proud) < 0.15f ? 0.0f : proud - (proud > 0.0f ? 0.15f : -0.15f);
                // kept well short of white: the shader wears a sticker through
                // where this times the occlusion is high, and a full-strength
                // ridge line wore every edge into a transparent streak
                const float c = 0.45f + 0.3f * std::fmax(-1.0f, std::fmin(1.0f, proud));
                cavity[static_cast<size_t>(y) * kAoSize + x] = static_cast<uint8_t>(c * 255.0f + 0.5f);
            }
        }
    }

    // soften a little, as Valve's maps are, and write out (BGRA) as the
    // models' bakes are written (BakePatchAo: green the occlusion, red and
    // blue at the means of Valve's bakes -- the one layout seen to draw
    // right; this bake in both green and blue, with its cavity map in red,
    // drew the sticker dark, 17 Oct 2026)
    (void)cavity;
    bgra.assign(static_cast<size_t>(kAoSize) * kAoSize * 4, 255);
    for (int y = 0; y < kAoSize; y++)
    {
        for (int x = 0; x < kAoSize; x++)
        {
            int sumG = 0, count = 0;
            for (int dy = -1; dy <= 1; dy++)
            {
                for (int dx = -1; dx <= 1; dx++)
                {
                    const int sx = x + dx, sy = y + dy;
                    if (sx < 0 || sy < 0 || sx >= kAoSize || sy >= kAoSize
                        || height[static_cast<size_t>(sy) * kAoSize + sx] == kNone)
                    {
                        continue;
                    }
                    sumG += occlusion[static_cast<size_t>(sy) * kAoSize + sx];
                    count++;
                }
            }
            uint8_t *pixel = &bgra[(static_cast<size_t>(y) * kAoSize + x) * 4];
            pixel[0] = kAoBlue;
            pixel[1] = count ? static_cast<uint8_t>(sumG / count) : 255; // green: occlusion (none where no gun)
            pixel[2] = kAoRed;
            pixel[3] = 255;
        }
    }
    return true;
}

// --- a shading texture of its own for each placed sticker's material ---------------------
//
// The sticker material's $aotexture is pointed at a procedural texture made
// here (one per material), filled through a regenerator the material system
// calls whenever the texture's bits are wanted (on creation, after a device
// reset, mat_reloadtextures), so the shading survives all of those. A
// material is shared by every item carrying the same sticker, wear and slot,
// so the latest bake for it is what all of them show.
constexpr uint32_t kCreateProceduralTexture = 93 * 4; // IMaterialSystem (ret 18h: name, group, w, h, format, flags)
constexpr uint32_t kTextureAddRef = 10 * 4;           // ITexture::IncrementReferenceCount
constexpr uint32_t kTextureSetRegenerator = 12 * 4;   // ITexture::SetTextureRegenerator(regen, releaseExisting)
constexpr uint32_t kTextureDownload = 13 * 4;         // ITexture::Download(rect, flags)
constexpr uint32_t kVtfWidth = 14 * 4;                // IVTFTexture::Width
constexpr uint32_t kVtfHeight = 15 * 4;
constexpr uint32_t kVtfFormat = 20 * 4;
constexpr uint32_t kVtfImageData = 38 * 4;            // ImageData(frame, face, mip), ret 0Ch
constexpr uint32_t kTextureFlagsForAo = 0x4 | 0x8 | 0x100 | 0x40000 | 0x1000000; // clamp S T, no mip, single copy, skip initial download

// ITextureRegenerator, as the material system calls it (thiscall virtuals in
// this order, nothing else virtual).
bool s_texturesRegenerated; // the material system asked for a texture's bits again: textures reloaded?
volatile LONG s_aoDownloadsAsked; // Download calls of ours still to be answered by the regenerator

struct AoRegenerator
{
    virtual void RegenerateTextureBits(void * /*texture*/, void *vtf, void * /*rect*/)
    {
        // asked for by nobody here: a reload of everything
        if (InterlockedDecrement(&s_aoDownloadsAsked) < 0)
        {
            InterlockedIncrement(&s_aoDownloadsAsked);
            s_texturesRegenerated = true;
        }
        if (!vtf || !Readable(vtf, 4) || pixels.size() != static_cast<size_t>(kAoSize) * kAoSize * 4)
        {
            return;
        }
        const int width = VFunc<int(__thiscall *)(void *)>(vtf, kVtfWidth)(vtf);
        const int height = VFunc<int(__thiscall *)(void *)>(vtf, kVtfHeight)(vtf);
        const int format = VFunc<int(__thiscall *)(void *)>(vtf, kVtfFormat)(vtf);
        uint8_t *bits = VFunc<uint8_t *(__thiscall *)(void *, int, int, int)>(vtf, kVtfImageData)(vtf, 0, 0, 0);
        if (width != kAoSize || height != kAoSize || !bits || (format != kFormatBGRA8888 && format != kFormatRGBA8888))
        {
            static bool warned;
            if (!warned)
            {
                warned = true;
                Platform::Print("stickers: the shading texture came back as %dx%d format %d; left blank\n", width,
                    height, format);
            }
            return;
        }
        if (format == kFormatBGRA8888)
        {
            memcpy(bits, pixels.data(), pixels.size());
        }
        else
        {
            for (size_t i = 0; i < pixels.size(); i += 4)
            {
                bits[i] = pixels[i + 2];
                bits[i + 1] = pixels[i + 1];
                bits[i + 2] = pixels[i];
                bits[i + 3] = pixels[i + 3];
            }
        }
    }
    virtual void Release() {}
    virtual bool HasPreallocatedScratchTexture() const { return false; }
    virtual void *GetPreallocatedScratchTexture() { return nullptr; }

    std::vector<uint8_t> pixels;
};

struct AoTexture
{
    void *material;
    void *texture;
    AoRegenerator *regenerator; // never freed: the material system may call it any time
    std::vector<uint8_t> before; // the pixels the regenerator had before these
    bool owned;                  // one slot on one gun owns the texture (below)
    char ownerModel[128];
    int ownerSlot;
    void *original; // the material's own $aotexture before ours (Valve's bake for the slot), to put back
};
std::vector<AoTexture> s_aoTextures;

