// Part of client_stickers.cpp: Each placed sticker's own shading texture, made and set on its material
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// A placed sticker's shading: the flattest of the gun's own slot shading
// textures (Valve's bakes of each stock spot, in sticker space). A sticker
// moved elsewhere carries its slot's map with it, and a slot baked over ribs
// or a rivet would ghost those onto a flat panel; the flattest slot's map is
// right nearly everywhere. Flatness is read off each texture's low-res
// sample (the 16x16 thumbnail every VTF carries), once a gun (17 Oct 2026).
constexpr uint32_t kTextureLowResSample = 8 * 4; // ITexture::GetLowResColorSample(x, y, float rgb[3])

struct SlotAoChoice
{
    char gun[64];
    void *texture; // referenced; nullptr when none could be read
    int slot;
};
std::vector<SlotAoChoice> s_slotAoChoices;

void *FlattestSlotAoTexture(const char *gunPath)
{
    // "models/weapons/v_rif_ak47.mdl" -> "rif_ak47"
    const char *name = strrchr(gunPath, '/');
    name = name ? name + 1 : gunPath;
    if (strncmp(name, "v_", 2) == 0)
    {
        name += 2;
    }
    char gun[64];
    snprintf(gun, sizeof(gun), "%.63s", name);
    char *dot = strrchr(gun, '.');
    if (dot)
    {
        *dot = 0;
    }
    for (const SlotAoChoice &have : s_slotAoChoices)
    {
        if (_stricmp(have.gun, gun) == 0)
        {
            return have.texture;
        }
    }
    SlotAoChoice choice = {};
    snprintf(choice.gun, sizeof(choice.gun), "%s", gun);
    choice.slot = -1;
    float best = 1.0e9f;
    if (s_materials)
    {
        for (int slot = 0; slot < 5; slot++)
        {
            char path[200];
            snprintf(path, sizeof(path), "models/weapons/customization/%s/%s_decal_%c", gun, gun, 'a' + slot);
            void *material = VFunc<FindMaterialFn>(s_materials, kFindMaterial)(s_materials, path, "Model textures", false, nullptr);
            if (!material || !Readable(material, 4) || VFunc<bool(__thiscall *)(void *)>(material, kMaterialIsError)(material))
            {
                continue;
            }
            bool found = false;
            void *var = VFunc<void *(__thiscall *)(void *, const char *, bool *, bool)>(material, kMaterialFindVar)(material,
                "$aotexture", &found, false);
            void *texture = found && var ? VFunc<void *(__thiscall *)(void *)>(var, kVarGetTexture)(var) : nullptr;
            if (!texture || !Readable(texture, 4))
            {
                continue;
            }
            // the variance of the green channel (occlusion) over the thumbnail
            double sum = 0.0, sum2 = 0.0;
            int n = 0;
            for (int y = 0; y < 16; y++)
            {
                for (int x = 0; x < 16; x++)
                {
                    float rgb[3] = {};
                    VFunc<void(__thiscall *)(void *, int, int, float *)>(texture, kTextureLowResSample)(texture, x, y, rgb);
                    if (rgb[1] == rgb[1]) // not NaN
                    {
                        sum += rgb[1];
                        sum2 += static_cast<double>(rgb[1]) * rgb[1];
                        n++;
                    }
                }
            }
            if (n < 16)
            {
                continue;
            }
            const double mean = sum / n;
            const float variance = static_cast<float>(sum2 / n - mean * mean) + (mean < 0.05 ? 1.0f : 0.0f); // (all black: no thumbnail)
            if (s_log)
            {
                Platform::Print("stickers: %s slot %c shading: mean %.2f, variance %.4f\n", gun, 'a' + slot, mean,
                    static_cast<double>(variance));
            }
            if (variance < best)
            {
                best = variance;
                choice.texture = texture;
                choice.slot = slot;
            }
        }
    }
    if (choice.texture)
    {
        VFunc<void(__thiscall *)(void *)>(choice.texture, kTextureAddRef)(choice.texture);
        if (s_log)
        {
            Platform::Print("stickers: %s: placed stickers take slot %c's shading (the flattest)\n", gun, 'a' + choice.slot);
        }
    }
    s_slotAoChoices.push_back(choice);
    return choice.texture;
}

// A reference of our own on a texture we keep a pointer to. A map loading or
// unloading uncaches materials, which lets go of their textures, and frees
// any texture nothing holds: the shading textures of our packs were held
// only through their materials, and after the first match of the day the
// pointers kept here (GeneratedAoTexture, PlacementAoTexture, the flat one)
// were to freed textures, whose memory had gone to others -- the stickers
// drew black, or with another sticker's picture (20 Oct 2026; the
// flattest-slot textures, held this way, had always survived a match).
void HoldTexture(void *texture)
{
    if (texture && Readable(texture, 4))
    {
        VFunc<void(__thiscall *)(void *)>(texture, kTextureAddRef)(texture);
    }
}

// A generated model's own baked shading texture (the ao_<hash> material in
// its pack), once found; nullptr when the pack has none (made before bakes).
struct GeneratedAo
{
    char hash[24];
    void *texture;
};
std::vector<GeneratedAo> s_generatedAo;

void *GeneratedAoTexture(const char *modelPath)
{
    // "models/weapons/stickers/v_models/gen_<hash>.mdl"
    const char *gen = modelPath ? strstr(modelPath, "gen_") : nullptr;
    if (!gen || !s_materials)
    {
        return nullptr;
    }
    char hash[24];
    snprintf(hash, sizeof(hash), "%.16s", gen + 4);
    for (const GeneratedAo &have : s_generatedAo)
    {
        if (strcmp(have.hash, hash) == 0)
        {
            return have.texture;
        }
    }
    GeneratedAo found = {};
    snprintf(found.hash, sizeof(found.hash), "%s", hash);
    char path[120];
    snprintf(path, sizeof(path), "stickers/generated/ao_%s", hash);
    void *material = VFunc<FindMaterialFn>(s_materials, kFindMaterial)(s_materials, path, "Model textures", false, nullptr);
    if (material && Readable(material, 4) && !VFunc<bool(__thiscall *)(void *)>(material, kMaterialIsError)(material))
    {
        bool has = false;
        void *var = VFunc<void *(__thiscall *)(void *, const char *, bool *, bool)>(material, kMaterialFindVar)(material,
            "$aotexture", &has, false);
        void *texture = has && var ? VFunc<void *(__thiscall *)(void *)>(var, kVarGetTexture)(var) : nullptr;
        if (texture && Readable(texture, 4))
        {
            VFunc<void(__thiscall *)(void *)>(material, kMaterialAddRef)(material); // keeps the texture loaded...
            HoldTexture(texture);                                                   // ...across a map change too
            found.texture = texture;
        }
    }
    if (s_log)
    {
        Platform::Print("stickers: %s: its own baked shading %s\n", hash, found.texture ? "found" : "not found (the gun's flattest slot's instead)");
    }
    s_generatedAo.push_back(found);
    return found.texture;
}

void FlatSlotAo(void *material, const char *gunPath);
int s_aoSetTextures, s_aoDownloads; // counts, for the log

// Every change of a material's $aotexture goes through here, so that what
// the material had of its own (Valve's bake of the stock spot its game
// material is for) is remembered the first time, for OriginalAo.
struct AoOriginal
{
    void *material;
    void *texture; // referenced
};
std::vector<AoOriginal> s_aoOriginals;

// Swaps the shading texture of a material.
void SetAoTexture(void *material, void *texture)
{
    if (!material || !texture || !Readable(material, 4))
    {
        return;
    }
    bool found = false;
    void *var = VFunc<void *(__thiscall *)(void *, const char *, bool *, bool)>(material, kMaterialFindVar)(material,
        "$aotexture", &found, false);
    if (!found || !var)
    {
        return;
    }
    void *was = VFunc<void *(__thiscall *)(void *)>(var, kVarGetTexture)(var);
    if (was == texture)
    {
        return;
    }
    bool known = false;
    for (const AoOriginal &have : s_aoOriginals)
    {
        known = known || have.material == material;
    }
    if (!known && was && Readable(was, 4) && s_aoOriginals.size() < 4096)
    {
        VFunc<void(__thiscall *)(void *)>(was, kTextureAddRef)(was); // kept loaded for putting back
        s_aoOriginals.push_back({ material, was });
    }
    VFunc<void(__thiscall *)(void *, void *)>(var, kVarSetTexture)(var, texture);
    s_aoSetTextures++;
}

// A generated model's shading: its own bake when it has one, else the gun's
// flattest slot's.
std::vector<GeneratedAo> s_aoSaid; // the models whose shading was read back and said (per map, for the log)

// Gives a finished sticker model its shading texture.
void GeneratedModelAo(void *material, const char *modelPath, const char *gunPath)
{
    if (!material || !Readable(material, 4))
    {
        return;
    }
    void *own = GeneratedAoTexture(modelPath);
    if (!own)
    {
        FlatSlotAo(material, gunPath);
        return;
    }
    SetAoTexture(material, own);
    // read back once per model (and again after a map change): what the
    // material draws with now, and whether that texture is a loaded one
    if (s_log)
    {
        const char *gen = modelPath ? strstr(modelPath, "gen_") : nullptr;
        char hash[24] = {};
        snprintf(hash, sizeof(hash), "%.16s", gen ? gen + 4 : "?");
        bool said = false;
        for (const GeneratedAo &have : s_aoSaid)
        {
            said = said || strcmp(have.hash, hash) == 0;
        }
        if (!said && s_aoSaid.size() < 256)
        {
            GeneratedAo entry = {};
            snprintf(entry.hash, sizeof(entry.hash), "%s", hash);
            entry.texture = own;
            s_aoSaid.push_back(entry);
            bool has = false;
            void *var = VFunc<void *(__thiscall *)(void *, const char *, bool *, bool)>(material, kMaterialFindVar)(
                material, "$aotexture", &has, false);
            void *now = has && var ? VFunc<void *(__thiscall *)(void *)>(var, kVarGetTexture)(var) : nullptr;
            const char *name = now && Readable(now, 4) ? VFunc<const char *(__thiscall *)(void *)>(now, kTextureGetName)(now) : nullptr;
            const int width = now && Readable(now, 4) ? VFunc<int(__thiscall *)(void *)>(now, kTextureActualWidth)(now) : -1;
            Platform::Print("stickers: %s: drawn with shading %s (%s, %d wide)%s\n", hash,
                now == own ? "of its own" : "NOT its own", name && Readable(name, 1) ? name : "?", width,
                now == own ? "" : " -- the material did not take it");
        }
    }
}

// Sets a placed sticker's material to the gun's flattest slot shading, or
// leaves it its own when none could be chosen. (Since 19 Oct 2026 only the
// last resort, when no texture of ours can be made: see PlacementAo.)
void FlatSlotAo(void *material, const char *gunPath)
{
    if (!material || !Readable(material, 4))
    {
        return;
    }
    void *flat = gunPath && gunPath[0] ? FlattestSlotAoTexture(gunPath) : nullptr;
    if (!flat)
    {
        OriginalAo(material);
        return;
    }
    SetAoTexture(material, flat);
}

// The material's own shading texture again, if ours replaced it. True when
// it is (or already was) its own.
bool OriginalAo(void *material)
{
    if (!material || !Readable(material, 4))
    {
        return false;
    }
    void *original = nullptr;
    for (const AoOriginal &have : s_aoOriginals)
    {
        if (have.material == material)
        {
            original = have.texture;
            break;
        }
    }
    for (AoTexture &have : s_aoTextures)
    {
        if (have.material == material)
        {
            original = original ? original : have.original;
            if (!original)
            {
                return false;
            }
        }
    }
    if (!original)
    {
        return true; // never touched
    }
    bool found = false;
    void *var = VFunc<void *(__thiscall *)(void *, const char *, bool *, bool)>(material, kMaterialFindVar)(material,
        "$aotexture", &found, false);
    if (found && var && VFunc<void *(__thiscall *)(void *)>(var, kVarGetTexture)(var) != original)
    {
        VFunc<void(__thiscall *)(void *, void *)>(var, kVarSetTexture)(var, original);
        s_aoSetTextures++;
    }
    return true;
}

// --- a placed sticker's shading, baked for its spot (19 Oct 2026) ------------------
//
// the owner: "the black lines on stickers is the pre baked shadows of the default
// position": a placed sticker drawn as a decal (the one being placed in the
// apply view; any whose model is not ready) took the gun's flattest stock
// slot's shading texture, Valve's bake of THAT spot's grooves, which it then
// wore wherever it was put. Now it gets the shading the worker bakes for
// where it is (BakeStickerAo, in the decal's own projection space, kept in
// its Spot) -- as a texture FILE in a pack of its own, DXT1 with its mips,
// exactly as the models' bakes are (BakePatchAo): the one kind of shading
// texture seen to draw right; textures made in code, and a BGRA8888 file,
// drew the sticker dark (16-17 Oct 2026). Until the bake is in, and in first
// person (where a decal lasts only until the model is ready, and the
// material may be shared), a flat shading of our own, the same file way:
// the surface as level ground, never another spot's grooves.
//
// A bake is mounted only when a decal wants it (the spot being drawn with
// its bake in), so a drag mounts one for where it pauses, not for every
// step; at most kPlacementBakes of them a session, then flat.
struct PlacementBake
{
    uint64_t hash;
    void *texture; // referenced through its material; nullptr: could not be made
};
std::vector<PlacementBake> s_placementBakes;
constexpr size_t kPlacementBakes = 256;

// The $aotexture of material "stickers/generated/<stem>" (a pack of ours),
// referenced so it stays loaded; nullptr when the material system has no
// such material.
void *PackAoTexture(const char *stem)
{
    if (!s_materials)
    {
        return nullptr;
    }
    char path[120];
    snprintf(path, sizeof(path), "stickers/generated/%s", stem);
    void *material = VFunc<FindMaterialFn>(s_materials, kFindMaterial)(s_materials, path, "Model textures", false, nullptr);
    if (!material || !Readable(material, 4) || VFunc<bool(__thiscall *)(void *)>(material, kMaterialIsError)(material))
    {
        return nullptr;
    }
    bool has = false;
    void *var = VFunc<void *(__thiscall *)(void *, const char *, bool *, bool)>(material, kMaterialFindVar)(material,
        "$aotexture", &has, false);
    void *texture = has && var ? VFunc<void *(__thiscall *)(void *)>(var, kVarGetTexture)(var) : nullptr;
    if (!texture || !Readable(texture, 4))
    {
        return nullptr;
    }
    VFunc<void(__thiscall *)(void *)>(material, kMaterialAddRef)(material); // keeps the texture loaded...
    HoldTexture(texture);                                                   // ...across a map change too
    return texture;
}

// Writes <stem>.vtf (DXT1, mips) and <stem>.vmt naming it, mounts them, and
// finds the texture.
void *MountAoTexture(const char *stem, const std::vector<uint8_t> &bgra, int size)
{
    std::vector<PackFile> files(2);
    files[0].path = std::string("materials/stickers/generated/") + stem + ".vtf";
    files[0].data = WriteDxt1Vtf(bgra, size);
    char vmt[200];
    snprintf(vmt, sizeof(vmt), "\"WeaponDecal\"\n{\n\t\"$aotexture\" \"stickers/generated/%s\"\n}\n", stem);
    files[1].path = std::string("materials/stickers/generated/") + stem + ".vmt";
    files[1].data.assign(vmt, vmt + strlen(vmt));
    const char *why = "";
    if (!MountGenerated(files, why))
    {
        return nullptr;
    }
    return PackAoTexture(stem);
}

// No shading: the surface as level ground (as the bakes write it).
void *FlatFileAoTexture()
{
    static void *s_texture;
    static bool s_tried;
    if (s_texture || s_tried || !s_materials)
    {
        return s_texture;
    }
    s_tried = true;
    std::vector<uint8_t> bgra(static_cast<size_t>(kAoSize) * kAoSize * 4, 255);
    for (size_t i = 0; i < bgra.size(); i += 4)
    {
        bgra[i] = kAoBlue;
        bgra[i + 2] = kAoRed;
    }
    s_texture = MountAoTexture("ao_flat", bgra, kAoSize);
    Platform::Print("stickers: a flat shading texture %s for placed stickers' decals\n",
        s_texture ? "made" : "could NOT be made: they take the gun's flattest slot's");
    return s_texture;
}

// The shading baked for the spot, as a texture: made and mounted on first
// asking, found again after.
void *PlacementAoTexture(const AoCacheKey &key, const std::vector<uint8_t> &bgra)
{
    if (bgra.size() != static_cast<size_t>(kAoSize) * kAoSize * 4 || !s_materials)
    {
        return nullptr;
    }
    char what[300];
    snprintf(what, sizeof(what), "%s|%d|%d|%.4f|%.4f|%.3f|%.4f|ao", key.model, key.body, key.slot,
        static_cast<double>(key.across), static_cast<double>(key.up), static_cast<double>(key.rotate),
        static_cast<double>(key.size));
    const uint64_t hash = Fnv64(what);
    for (const PlacementBake &have : s_placementBakes)
    {
        if (have.hash == hash)
        {
            return have.texture;
        }
    }
    if (s_placementBakes.size() >= kPlacementBakes)
    {
        return nullptr;
    }
    char stem[48];
    snprintf(stem, sizeof(stem), "ao_p_%016llx", static_cast<unsigned long long>(hash));
    PlacementBake made = { hash, MountAoTexture(stem, bgra, kAoSize) };
    s_placementBakes.push_back(made);
    if (s_log)
    {
        Platform::Print("stickers: slot %d: the shading baked for its spot is %s (%s)\n", key.slot,
            made.texture ? "on" : "NOT on: the texture could not be made", stem);
    }
    return made.texture;
}

// A placed sticker's decal: the bake for its spot when it is in and the
// material is the spot's own, else flat; "flatao 0" keeps the material's own.
void PlacementAo(void *material, const Wrap &wrap, bool ownMaterial)
{
    if (!material || !Readable(material, 4))
    {
        return;
    }
    if (!s_aoFlat)
    {
        OriginalAo(material);
        return;
    }
    void *texture = ownMaterial && !wrap.ao.empty() ? PlacementAoTexture(wrap.key, wrap.ao) : nullptr;
    if (!texture)
    {
        texture = FlatFileAoTexture();
    }
    if (!texture)
    {
        FlatSlotAo(material, wrap.key.model); // as before 19 Oct 2026
        return;
    }
    SetAoTexture(material, texture);
}

// Gives the material the baked shading (pixels, BGRA kAoSize square), or the
// flat one when pixels is empty.
//
// A material is one per sticker (kind and wear), shared by every slot and
// gun that sticker is on, and can carry one shading texture: the first slot
// on the first gun to shade it owns it from then on, and the others draw
// with that shading rather than fighting over it (the same sticker in five
// slots re-uploaded the texture five times on every deploy, 15 Oct 2026).
// A white shading texture of our own, once: no shading at all.
void *FlatAoTexture()
{
    static void *s_white;
    static int s_failed;
    if (s_white || !s_materials || s_aoFlatOnly || s_failed >= 20)
    {
        return s_white;
    }
    using CreateFn = void *(__thiscall *)(void *, const char *, const char *, int, int, int, int);
    void *texture = VFunc<CreateFn>(s_materials, kCreateProceduralTexture)(s_materials, "_stickerao_flat", "Other textures",
        kAoSize, kAoSize, kFormatBGRA8888, static_cast<int>(kTextureFlagsForAo));
    if (!texture || !Readable(texture, 4))
    {
        s_failed++;
        if (s_log && s_failed == 1)
        {
            Platform::Print("stickers: no white shading texture could be made (%p); tried again later\n", texture);
        }
        return nullptr;
    }
    AoRegenerator *regenerator = new AoRegenerator;
    // not white: the shader reads green and blue as occlusion but red as a
    // cavity map it wears the sticker through where high, so white wore
    // every sticker to dark streaks (16 Oct 2026); unoccluded and flat, as
    // the bake writes for level ground
    regenerator->pixels.assign(static_cast<size_t>(kAoSize) * kAoSize * 4, 0xFF);
    for (size_t i = 2; i < regenerator->pixels.size(); i += 4)
    {
        regenerator->pixels[i] = 115; // red: cavity 0.45, the bake's baseline
    }
    VFunc<void(__thiscall *)(void *)>(texture, kTextureAddRef)(texture);
    VFunc<void(__thiscall *)(void *, void *, bool)>(texture, kTextureSetRegenerator)(texture, regenerator, false);
    InterlockedIncrement(&s_aoDownloadsAsked);
    VFunc<void(__thiscall *)(void *, void *, int)>(texture, kTextureDownload)(texture, nullptr, 0);
    s_white = texture;
    if (s_log)
    {
        Platform::Print("stickers: a flat shading texture made for the generated models\n");
    }
    return s_white;
}

// Makes the shading texture of one sticker on one gun.
[[maybe_unused]] // kept: the bake, should the shader's reading of it be worked out (17 Oct 2026)
void StickerAo(void *material, const std::vector<uint8_t> &pixels, const AoCacheKey *spot)
{
    if (!material || !Readable(material, 4))
    {
        return;
    }
    AoTexture *slot = nullptr;
    for (AoTexture &have : s_aoTextures)
    {
        if (have.material == material)
        {
            slot = &have;
        }
    }
    if (slot && slot->owned && spot
        && (slot->ownerSlot != spot->slot || strcmp(slot->ownerModel, spot->model) != 0))
    {
        return; // another slot's: left as it is
    }
    if (pixels.empty() || !s_materials || !s_aoFlat)
    {
        NeutralAo(material);
        return;
    }
    if (!slot)
    {
        if (s_aoTextures.size() >= 256)
        {
            NeutralAo(material); // enough procedural textures made (64 KB each)
            return;
        }
        char name[64];
        snprintf(name, sizeof(name), "_stickerao_%u", static_cast<unsigned>(s_aoTextures.size()));
        using CreateFn = void *(__thiscall *)(void *, const char *, const char *, int, int, int, int);
        void *texture = VFunc<CreateFn>(s_materials, kCreateProceduralTexture)(s_materials, name, "Other textures",
            kAoSize, kAoSize, kFormatBGRA8888, static_cast<int>(kTextureFlagsForAo));
        if (!texture || !Readable(texture, 4))
        {
            Platform::Print("stickers: could not make a shading texture; placed stickers get flat shading\n");
            s_aoFlatOnly = true;
            NeutralAo(material);
            return;
        }
        AoRegenerator *regenerator = new AoRegenerator;
        VFunc<void(__thiscall *)(void *)>(texture, kTextureAddRef)(texture);
        VFunc<void(__thiscall *)(void *, void *, bool)>(texture, kTextureSetRegenerator)(texture, regenerator, false);
        s_aoTextures.push_back({ material, texture, regenerator, {}, false, {}, -1, nullptr });
        slot = &s_aoTextures.back();
        if (s_log)
        {
            Platform::Print("stickers: shading texture %s made for a placed sticker\n", name);
        }
    }

    if (spot && !slot->owned)
    {
        slot->owned = true;
        slot->ownerSlot = spot->slot;
        snprintf(slot->ownerModel, sizeof(slot->ownerModel), "%s", spot->model);
    }
    bool changed = slot->regenerator->pixels != pixels;
    if (changed && slot->before == pixels)
    {
        changed = false;
    }
    else if (changed)
    {
        slot->before = slot->regenerator->pixels;
        slot->regenerator->pixels = pixels;
    }

    bool found = false;
    void *var = VFunc<void *(__thiscall *)(void *, const char *, bool *, bool)>(material, kMaterialFindVar)(material,
        "$aotexture", &found, false);
    if (found && var && VFunc<void *(__thiscall *)(void *)>(var, kVarGetTexture)(var) != slot->texture)
    {
        void *was = VFunc<void *(__thiscall *)(void *)>(var, kVarGetTexture)(var);
        if (!slot->original && was && was != FlatAoTexture())
        {
            bool ours = false;
            for (const AoTexture &other : s_aoTextures)
            {
                ours = ours || other.texture == was;
            }
            if (!ours)
            {
                VFunc<void(__thiscall *)(void *)>(was, kTextureAddRef)(was); // kept loaded for putting back
                slot->original = was;
            }
        }
        VFunc<void(__thiscall *)(void *, void *)>(var, kVarSetTexture)(var, slot->texture);
        s_aoSetTextures++;
    }
    if (changed)
    {
        InterlockedIncrement(&s_aoDownloadsAsked);
        VFunc<void(__thiscall *)(void *, void *, int)>(slot->texture, kTextureDownload)(slot->texture, nullptr, 0);
        s_aoDownloads++;
    }
}


