// Part of client_stickers.cpp: Giving a sticker texture a transparent edge, so it does not smear past its
// square
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// --- giving a sticker texture a transparent edge -----------------------------------
//
// Bytes per 4x4 block, or per pixel for the uncompressed formats; 0 for a
// format left alone.
int FormatBlockBytes(int format, bool &compressed)
{
    compressed = format == kFormatDXT1 || format == kFormatDXT5 || format == kFormatDXT1OneBitAlpha;
    switch (format)
    {
    case kFormatDXT1:
    case kFormatDXT1OneBitAlpha: return 8;
    case kFormatDXT5: return 16;
    case kFormatRGBA8888:
    case kFormatBGRA8888: return 4;
    default: return 0;
    }
}

// DXT5 alpha block: the texels flagged in `clear` become 0, the rest keep
// (about) their alpha. Rewritten in the six-value mode, which has an exact 0.
void ClearDxt5Alpha(uint8_t *block, uint16_t clear)
{
    const uint8_t a0 = block[0], a1 = block[1];
    uint8_t palette[8];
    palette[0] = a0;
    palette[1] = a1;
    if (a0 > a1)
    {
        for (int i = 1; i <= 6; i++)
        {
            palette[i + 1] = static_cast<uint8_t>(((7 - i) * a0 + i * a1) / 7);
        }
    }
    else
    {
        for (int i = 1; i <= 4; i++)
        {
            palette[i + 1] = static_cast<uint8_t>(((5 - i) * a0 + i * a1) / 5);
        }
        palette[6] = 0;
        palette[7] = 255;
    }
    uint64_t bits = 0;
    for (int i = 0; i < 6; i++)
    {
        bits |= static_cast<uint64_t>(block[2 + i]) << (8 * i);
    }
    uint8_t alpha[16];
    int lo = 255, hi = 0;
    for (int t = 0; t < 16; t++)
    {
        alpha[t] = (clear >> t) & 1 ? 0 : palette[(bits >> (3 * t)) & 7];
        if (!((clear >> t) & 1) && alpha[t] != 0 && alpha[t] != 255)
        {
            lo = alpha[t] < lo ? alpha[t] : lo;
            hi = alpha[t] > hi ? alpha[t] : hi;
        }
    }
    if (lo > hi)
    {
        lo = hi = 0;
    }
    uint8_t out[8] = { static_cast<uint8_t>(lo), static_cast<uint8_t>(hi), 0, 0, 0, 0, 0, 255 };
    for (int i = 1; i <= 4; i++)
    {
        out[i + 1] = static_cast<uint8_t>(((5 - i) * lo + i * hi) / 5);
    }
    uint64_t packed = 0;
    for (int t = 0; t < 16; t++)
    {
        int best = 6;
        if (alpha[t] == 255)
        {
            best = 7;
        }
        else if (alpha[t] != 0)
        {
            int bestError = 1 << 30;
            for (int k = 0; k < 6; k++)
            {
                const int error = std::abs(static_cast<int>(out[k]) - alpha[t]);
                if (error < bestError)
                {
                    bestError = error;
                    best = k;
                }
            }
        }
        packed |= static_cast<uint64_t>(best) << (3 * t);
    }
    block[0] = out[0];
    block[1] = out[1];
    for (int i = 0; i < 6; i++)
    {
        block[2 + i] = static_cast<uint8_t>(packed >> (8 * i));
    }
}

// DXT1 block: the texels flagged in `clear` become transparent (the
// three-colour mode's fourth entry), the rest the nearest of its three colours.
void ClearDxt1(uint8_t *block, uint16_t clear)
{
    uint16_t c0 = static_cast<uint16_t>(block[0] | (block[1] << 8));
    uint16_t c1 = static_cast<uint16_t>(block[2] | (block[3] << 8));
    uint32_t bits = static_cast<uint32_t>(block[4]) | (static_cast<uint32_t>(block[5]) << 8)
        | (static_cast<uint32_t>(block[6]) << 16) | (static_cast<uint32_t>(block[7]) << 24);
    auto rgb = [](uint16_t c, int *out) {
        out[0] = ((c >> 11) & 31) * 255 / 31;
        out[1] = ((c >> 5) & 63) * 255 / 63;
        out[2] = (c & 31) * 255 / 31;
    };
    int p[4][3], a[3], b[3];
    rgb(c0, a);
    rgb(c1, b);
    bool transparent[4] = {};
    for (int k = 0; k < 3; k++)
    {
        p[0][k] = a[k];
        p[1][k] = b[k];
        if (c0 > c1)
        {
            p[2][k] = (2 * a[k] + b[k]) / 3;
            p[3][k] = (a[k] + 2 * b[k]) / 3;
        }
        else
        {
            p[2][k] = (a[k] + b[k]) / 2;
            p[3][k] = 0;
        }
    }
    transparent[3] = c0 <= c1;
    // three-colour mode needs c0 <= c1
    const uint16_t n0 = c0 <= c1 ? c0 : c1, n1 = c0 <= c1 ? c1 : c0;
    int q[3][3], na[3], nb[3];
    rgb(n0, na);
    rgb(n1, nb);
    for (int k = 0; k < 3; k++)
    {
        q[0][k] = na[k];
        q[1][k] = nb[k];
        q[2][k] = (na[k] + nb[k]) / 2;
    }
    uint32_t packed = 0;
    for (int t = 0; t < 16; t++)
    {
        const int old = (bits >> (2 * t)) & 3;
        int best = 3;
        if (!((clear >> t) & 1) && !transparent[old])
        {
            int bestError = 1 << 30;
            for (int k = 0; k < 3; k++)
            {
                const int dr = q[k][0] - p[old][0], dg = q[k][1] - p[old][1], db = q[k][2] - p[old][2];
                const int error = dr * dr + dg * dg + db * db;
                if (error < bestError)
                {
                    bestError = error;
                    best = k;
                }
            }
        }
        packed |= static_cast<uint32_t>(best) << (2 * t);
    }
    block[0] = static_cast<uint8_t>(n0);
    block[1] = static_cast<uint8_t>(n0 >> 8);
    block[2] = static_cast<uint8_t>(n1);
    block[3] = static_cast<uint8_t>(n1 >> 8);
    for (int i = 0; i < 4; i++)
    {
        block[4 + i] = static_cast<uint8_t>(packed >> (8 * i));
    }
}

// One mip level, in place: every texel on its outermost ring made transparent.
void ClearMipEdge(uint8_t *data, int format, int width, int height)
{
    bool compressed = false;
    const int unit = FormatBlockBytes(format, compressed);
    if (!compressed)
    {
        const int alphaByte = 3; // RGBA8888 and BGRA8888 both keep alpha last
        for (int y = 0; y < height; y++)
        {
            for (int x = 0; x < width; x++)
            {
                if (x == 0 || y == 0 || x == width - 1 || y == height - 1)
                {
                    data[(y * width + x) * unit + alphaByte] = 0;
                }
            }
        }
        return;
    }
    const int blocksWide = (width + 3) / 4, blocksHigh = (height + 3) / 4;
    for (int by = 0; by < blocksHigh; by++)
    {
        for (int bx = 0; bx < blocksWide; bx++)
        {
            if (bx != 0 && by != 0 && bx != blocksWide - 1 && by != blocksHigh - 1)
            {
                continue;
            }
            uint16_t clear = 0;
            for (int t = 0; t < 16; t++)
            {
                const int x = bx * 4 + (t & 3), y = by * 4 + (t >> 2);
                if (x >= width || y >= height || x == 0 || y == 0 || x == width - 1 || y == height - 1)
                {
                    clear = static_cast<uint16_t>(clear | (1u << t));
                }
            }
            uint8_t *block = data + (by * blocksWide + bx) * unit;
            if (format == kFormatDXT5)
            {
                ClearDxt5Alpha(block, clear);
            }
            else
            {
                ClearDxt1(block, clear);
            }
        }
    }
}

int MipBytes(int format, int width, int height)
{
    bool compressed = false;
    const int unit = FormatBlockBytes(format, compressed);
    return compressed ? ((width + 3) / 4) * ((height + 3) / 4) * unit : width * height * unit;
}

// A .vtf's layout: the top level's format and size, and where each level's
// bits are (smallest level first in the file).
struct VtfLayout
{
    int format = 0, width = 0, height = 0, mips = 0;
    std::vector<size_t> offsets; // per level, 0 = full size
};

// Reads the head of a VTF picture: size, format and where the picture itself
// starts.
bool ParseVtf(const std::vector<uint8_t> &vtf, VtfLayout &out, const char *&why)
{
    why = "not a .vtf";
    if (vtf.size() < 0x50 || memcmp(vtf.data(), "VTF", 4) != 0)
    {
        return false;
    }
    const int major = Read<int>(vtf.data(), 4), minor = Read<int>(vtf.data(), 8);
    const int headerSize = Read<int>(vtf.data(), 12);
    out.width = Read<uint16_t>(vtf.data(), 16);
    out.height = Read<uint16_t>(vtf.data(), 18);
    const int vtfFrames = Read<uint16_t>(vtf.data(), 24);
    out.format = Read<int>(vtf.data(), 0x34);
    out.mips = vtf[0x38];
    const int lowFormat = Read<int>(vtf.data(), 0x39);
    const int lowWidth = vtf[0x3D], lowHeight = vtf[0x3E];
    const int depth = minor >= 2 ? Read<uint16_t>(vtf.data(), 0x3F) : 1;
    bool compressed = false;
    why = "a texture format left alone";
    if (major != 7 || vtfFrames != 1 || depth > 1 || out.mips < 1 || out.mips > 16 || out.width < 1 || out.height < 1
        || !FormatBlockBytes(out.format, compressed))
    {
        return false;
    }

    // where the full-size image data starts
    size_t data = 0;
    if (minor >= 3)
    {
        const int resources = Read<int>(vtf.data(), 0x44);
        for (int r = 0; r < resources && r < 32; r++)
        {
            const size_t entry = 0x50 + static_cast<size_t>(r) * 8;
            if (entry + 8 <= vtf.size() && vtf[entry] == 0x30 && vtf[entry + 1] == 0 && vtf[entry + 2] == 0)
            {
                data = Read<uint32_t>(vtf.data(), entry + 4);
            }
        }
    }
    else
    {
        bool lowCompressed = false;
        const int lowUnit = lowWidth ? FormatBlockBytes(lowFormat, lowCompressed) : 0;
        data = static_cast<size_t>(headerSize)
            + (lowWidth ? static_cast<size_t>(lowCompressed ? ((lowWidth + 3) / 4) * ((lowHeight + 3) / 4) * lowUnit
                                                            : lowWidth * lowHeight * lowUnit)
                        : 0);
    }
    why = "its .vtf is not laid out as expected";
    if (!data)
    {
        return false;
    }

    out.offsets.assign(static_cast<size_t>(out.mips), 0);
    size_t at = data;
    for (int m = out.mips - 1; m >= 0; m--)
    {
        const int w = out.width >> m > 0 ? out.width >> m : 1, h = out.height >> m > 0 ? out.height >> m : 1;
        out.offsets[static_cast<size_t>(m)] = at;
        at += static_cast<size_t>(MipBytes(out.format, w, h));
    }
    return at <= vtf.size();
}

// Re-uploads the texture's own levels (read from its .vtf) with a transparent
// outer ring through the shader API, for each of its frames' handles. False
// when the file or its format is not one handled here.
bool UploadClearEdges(void *texture, const char *name, const uint8_t *const *vtable, void *const *handles,
    int frames, const char *&why)
{
    static void **s_shaderApi;
    if (!s_shaderApi)
    {
        // CTexture::SetFilteringAndClampingMode reads g_pShaderAPI with mov ecx, [addr]
        const uint8_t *code = vtable[kTextureSetClamping / 4];
        for (int i = 0; i + 6 <= 0x40 && Readable(code + i, 6); i++)
        {
            if (code[i] == 0x8B && code[i + 1] == 0x0D)
            {
                void **global = Read<void **>(code, static_cast<size_t>(i + 2));
                if (Readable(global, 4) && Readable(*global, 4)
                    && Readable(Read<void *>(*global, 0), kShaderTexImage2D + 4))
                {
                    s_shaderApi = global;
                }
                break;
            }
        }
        if (!s_shaderApi)
        {
            why = "no shader API";
            return false;
        }
    }
    void *shaderApi = *s_shaderApi;

    std::vector<uint8_t> vtf;
    char path[320];
    snprintf(path, sizeof(path), "materials/%s.vtf", name);
    why = "its .vtf could not be read";
    VtfLayout layout;
    if (!ReadGameFile(path, vtf) || !ParseVtf(vtf, layout, why))
    {
        return false;
    }
    const int width = layout.width, height = layout.height, format = layout.format, mips = layout.mips;
    const std::vector<size_t> &offsets = layout.offsets;
    why = "its format is not the texture's";
    if (format != VFunc<int(__thiscall *)(void *)>(texture, kTextureImageFormat)(texture))
    {
        return false;
    }

    // the shader API texture may start a level or two down (texture quality)
    const int actualWidth = VFunc<int(__thiscall *)(void *)>(texture, kTextureActualWidth)(texture);
    int skip = 0;
    while (skip < mips && (width >> skip) > actualWidth)
    {
        skip++;
    }
    why = "its size does not match its file";
    if (skip >= mips || (width >> skip) != actualWidth)
    {
        return false;
    }

    using ModifyFn = void(__thiscall *)(void *, void *);
    using TexImageFn = void(__thiscall *)(void *, int, int, int, int, int, int, int, bool, void *);
    for (int f = 0; f < frames; f++)
    {
        const uint8_t *record = static_cast<const uint8_t *>(handles[f]);
        const int levels = Readable(record, 8) && record[6] ? record[6] : 1;
        VFunc<ModifyFn>(shaderApi, kShaderModifyTexture)(shaderApi, handles[f]);
        for (int level = 0; level < levels && skip + level < mips; level++)
        {
            const int m = skip + level;
            const int w = width >> m > 0 ? width >> m : 1, h = height >> m > 0 ? height >> m : 1;
            std::vector<uint8_t> bits(vtf.begin() + static_cast<std::ptrdiff_t>(offsets[static_cast<size_t>(m)]),
                vtf.begin() + static_cast<std::ptrdiff_t>(offsets[static_cast<size_t>(m)] + MipBytes(format, w, h)));
            ClearMipEdge(bits.data(), format, w, h);
            VFunc<TexImageFn>(shaderApi, kShaderTexImage2D)(shaderApi, level, 0, format, 0, w, h, format, false,
                bits.data());
        }
    }
    return true;
}

// Every shader API texture record given a transparent edge, so it is not done
// twice (a texture downloaded again gets a new record, and is done again).
std::vector<const void *> s_clearedRecords;

// Each sticker material's texture, once found: asking the material for it
// (FindVar, GetTextureValue) took 3.5 ms a sticker on every deploy, the
// whole of the deploy hitch by then (14 Oct 2026). Forgotten whenever the
// shading textures are regenerated (a device reset, mat_reloadtextures).
struct StickerTexture
{
    void *material;
    void *texture;
    char name[260];     // the texture's, for a later upload of its edges
    uint8_t head[16];   // the material object's first bytes (vtable, name), to check it is still the one
    const void *vtable; // the texture's, to check it is still a CTexture
    uint8_t flagsOffset; // where CTexture keeps its flags
    Clock::time_point validated; // when the texture was last checked to be one
};
std::vector<StickerTexture> s_stickerTextures;
double s_borderFindMs, s_borderChecksMs, s_borderFastMs, s_borderValidateMs; // the last passes, for the log
int s_borderClamped, s_borderRecords;    // flags and records set, for the log

// Sets the texture's flags and sampler records to clamp, without asking the
// system anything. True when its edges were cleared before (nothing to do).
bool ClampStickerTexture(StickerTexture &have)
{
    uint8_t *texture = static_cast<uint8_t *>(have.texture);
    const uint32_t flags = Read<uint32_t>(texture, have.flagsOffset);
    const uint32_t wanted = (flags & ~kTextureFlagBorder) | kTextureFlagClampS | kTextureFlagClampT;
    if (flags != wanted)
    {
        memcpy(texture + have.flagsOffset, &wanted, sizeof(wanted));
        s_borderClamped++;
    }
    const int frames = Read<uint16_t>(texture, kTextureFrameCount);
    uint8_t *const *handles = Read<uint8_t *const *>(texture, kTextureHandles);
    bool done = frames > 0 && frames <= 64 && handles != nullptr;
    for (int f = 0; done && f < frames; f++)
    {
        uint8_t *record = handles[f];
        if (!record)
        {
            return false;
        }
        // CShaderAPIDx8::TexWrap writes the record's first three bytes (U V W)
        if (record[0] != kAddressClamp || record[1] != kAddressClamp || record[2] != kAddressClamp)
        {
            record[0] = record[1] = record[2] = kAddressClamp;
            s_borderRecords++;
        }
        done = std::find(s_clearedRecords.begin(), s_clearedRecords.end(), static_cast<const void *>(record))
            != s_clearedRecords.end();
    }
    return done;
}

// A transparent outermost ring of texels on every level of the texture, so
// that what the clamp repeats past the sticker's edge is nothing at all.
void ClearStickerEdges(const StickerTexture &have)
{
    uint8_t *texture = static_cast<uint8_t *>(have.texture);
    const int frames = Read<uint16_t>(texture, kTextureFrameCount);
    void *const *handles = Read<void *const *>(texture, kTextureHandles);
    if (frames <= 0 || frames > 64 || !Readable(handles, static_cast<size_t>(frames) * sizeof(void *)))
    {
        return;
    }
    for (int f = 0; f < frames; f++)
    {
        if (!Readable(handles[f], 8))
        {
            return;
        }
    }
    const char *why = "";
    const bool cleared = UploadClearEdges(texture, have.name, static_cast<const uint8_t *const *>(have.vtable), handles,
        frames, why);
    for (int f = 0; f < frames; f++)
    {
        s_clearedRecords.push_back(handles[f]); // done, or not to be tried every frame
    }
    if (s_clearedRecords.size() > 4096)
    {
        s_clearedRecords.erase(s_clearedRecords.begin(), s_clearedRecords.begin() + 1024);
    }
    if (!cleared)
    {
        Platform::Print("stickers: %s: edge not cleared (%s)\n", have.name, why);
    }
    else if (s_log)
    {
        Platform::Print("stickers: %s now ends at its edge\n", have.name);
    }
}

// Clears the outer edge of a sticker picture, so its last row is not smeared
// over the gun.
void BorderStickerTexture(void *material, bool fresh = false)
{
    if (!s_border || !material)
    {
        return;
    }
    // The apply view makes its sticker materials anew each time it opens, often
    // at the addresses the old ones had, with the texture elsewhere: what is
    // known of a material is dropped there and found again (an ask of the
    // material, a few ms, which the apply view can afford; the game's deploy
    // cannot) -- the white streaks of a stale, uncleared texture, 16 Oct 2026.
    if (fresh)
    {
        for (size_t i = 0; i < s_stickerTextures.size(); i++)
        {
            if (s_stickerTextures[i].material == material)
            {
                s_stickerTextures.erase(s_stickerTextures.begin() + static_cast<std::ptrdiff_t>(i));
                break;
            }
        }
    }

    // Known, and checked lately: nothing here asks the system anything --
    // not even whether memory is readable (VirtualQuery), which with the
    // rest came to 3-4 ms a sticker on every deploy (14 Oct 2026).
    const Clock::time_point began = Clock::now();
    StickerTexture *have = nullptr;
    for (StickerTexture &known : s_stickerTextures)
    {
        if (known.material == material)
        {
            have = &known;
            break;
        }
    }
    if (have && began - have->validated >= std::chrono::seconds{ 30 })
    {
        // Still the material at that address, and its texture still one? (A
        // map change can free materials; the address may then hold another.
        // Asking the material system by name took the same locks as before,
        // so the objects' own bytes are what is compared.)
        const bool same = Readable(material, sizeof(have->head)) && memcmp(material, have->head, sizeof(have->head)) == 0
            && Readable(have->texture, 4) && Read<const void *>(have->texture, 0) == have->vtable;
        if (!same)
        {
            s_stickerTextures.erase(s_stickerTextures.begin() + (have - &s_stickerTextures[0]));
            have = nullptr;
        }
        else
        {
            have->validated = Clock::now();
        }
        s_borderValidateMs = MsSince(began);
    }
    if (have)
    {
        const bool done = ClampStickerTexture(*have);
        s_borderFastMs = MsSince(began);
        if (!done)
        {
            ClearStickerEdges(*have); // new records (a reload)
        }
        return;
    }

    // a material seen for the first time: its texture, checked to be one
    if (!Readable(material, 4))
    {
        return;
    }
    const Clock::time_point finding = Clock::now();
    bool found = false;
    void *var = VFunc<void *(__thiscall *)(void *, const char *, bool *, bool)>(material, kMaterialFindVar)(material,
        "$basetexture", &found, false);
    if (!found || !var || !Readable(var, 4))
    {
        return;
    }
    void *texture = VFunc<void *(__thiscall *)(void *)>(var, kVarGetTexture)(var);
    s_borderFindMs = MsSince(finding);
    if (!texture || !Readable(texture, 4))
    {
        return;
    }

    // make sure this is materialsystem's CTexture as read on 14 Oct 2026
    const uint8_t *const *vtable = Read<const uint8_t *const *>(texture, 0);
    if (!Readable(vtable, kTextureSetClamping + 4))
    {
        return;
    }
    static const uint8_t getName[] = { 0x83, 0xC1, 0x10, 0xE9 };
    static const uint8_t getFlagsHead[] = { 0x8B, 0x41 };
    static const uint8_t setClamping[] = { 0x56, 0x8B, 0xF1, 0x8B, 0x06, 0x8B, 0x80 };
    static const uint8_t getWidth[] = { 0x0F, 0xB7, 0x41, 0x36, 0xC3 };
    static const uint8_t getFormat[] = { 0x8B, 0x41, 0x2C, 0xC3 };
    const uint8_t *getFlags = vtable[kTextureGetFlags / 4];
    if (!CodeStartsWith(vtable[kTextureGetName / 4], getName, sizeof(getName))
        || !CodeStartsWith(getFlags, getFlagsHead, sizeof(getFlagsHead)) || !Readable(getFlags, 4)
        || getFlags[3] != 0xC3 || !CodeStartsWith(vtable[kTextureSetClamping / 4], setClamping, sizeof(setClamping))
        || !CodeStartsWith(vtable[kTextureActualWidth / 4], getWidth, sizeof(getWidth))
        || !CodeStartsWith(vtable[kTextureImageFormat / 4], getFormat, sizeof(getFormat)))
    {
        static bool warned;
        if (!warned)
        {
            warned = true;
            Platform::Print("stickers: sticker texture is not the CTexture expected; edges left as they are\n");
        }
        return;
    }
    const uint8_t flagsOffset = getFlags[2];
    if (!Readable(static_cast<uint8_t *>(texture) + flagsOffset, 4))
    {
        return;
    }

    // (Its name only this once: GetName goes through the texture name table,
    // shared with the render thread, and waited on it -- 3-4 ms a sticker on
    // every deploy, 14 Oct 2026.)
    const char *name = VFunc<const char *(__thiscall *)(void *)>(texture, kTextureGetName)(texture);
    if (!name || !Readable(name, 1))
    {
        return;
    }
    char lower[260] = {};
    for (size_t i = 0; i + 1 < sizeof(lower) && name[i]; i++)
    {
        lower[i] = static_cast<char>(name[i] >= 'A' && name[i] <= 'Z' ? name[i] + 32 : name[i]);
    }
    if (!strstr(lower, "sticker") || strstr(lower, "error"))
    {
        return;
    }
    if (s_stickerTextures.size() >= 256)
    {
        s_stickerTextures.erase(s_stickerTextures.begin());
    }
    StickerTexture remember = {};
    remember.material = material;
    remember.texture = texture;
    remember.flagsOffset = flagsOffset;
    remember.vtable = vtable;
    remember.validated = Clock::now();
    snprintf(remember.name, sizeof(remember.name), "%s", name);
    if (Readable(material, sizeof(remember.head)))
    {
        memcpy(remember.head, material, sizeof(remember.head));
    }
    s_stickerTextures.push_back(remember);
    s_borderChecksMs = MsSince(finding) - s_borderFindMs;

    // clamp at the edge (TEXTUREFLAGS_CLAMPS | CLAMPT, not BORDER: the border
    // colour turned out opaque black here -- the dark lines and bars of
    // 14 Oct 2026), kept in the texture's flags for any later download; the
    // wrap state straight into the records, as SetFilteringAndClampingMode
    // would (which went to the shader API, 3-4 ms a sticker)
    StickerTexture &known = s_stickerTextures.back();
    if (!ClampStickerTexture(known))
    {
        ClearStickerEdges(known);
    }
}

