// Part of client_stickers.cpp: A CS2 charm's pattern changes its colours, as in CS2
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// --- charm patterns (8 Dec 2026, charm_patterns.h) --------------------------------------
//
// A CS2 charm's pattern (0 to 100000) changes its colours the way CS2's own
// material does. The pattern rides in attribute 321 (for a sticker slab that
// attribute is its sticker kit; a CS2 charm has no sticker, 8 Dec 2026), so it
// arrives here as the charm's `sticker` and keys its materials. The first time
// a gun shows a charm with a pattern, its colour picture is read, the pattern
// applied (CharmPatterns::Apply) and the result put in a generated pack as
// charms/generated/pat_<material>_<pattern>, a copy of the charm's own .vmt
// with that picture. The recipes and maps come from csgo\charms_cs2_patterns_dir.vpk;
// without it the charms are drawn as before, in their plain colours.

// Reads one file straight out of a single-file VPK (archive 0x7FFF, as
// make_charm_vpk.py and WritePack write them), for when the game's file
// system will not hand it over (the main menu before any match).
bool ReadFromPackFile(const char *packFile, const char *wanted, std::vector<uint8_t> &out)
{
    out.clear();
    FILE *file = fopen(packFile, "rb");
    if (!file)
    {
        return false;
    }
    std::vector<uint8_t> pack;
    fseek(file, 0, SEEK_END);
    const long size = ftell(file);
    fseek(file, 0, SEEK_SET);
    if (size > 28 && size < 512 * 1024 * 1024)
    {
        pack.resize(static_cast<size_t>(size));
        if (fread(pack.data(), 1, pack.size(), file) != pack.size())
        {
            pack.clear();
        }
    }
    fclose(file);
    if (pack.size() < 28 || Read<uint32_t>(pack.data(), 0) != 0x55AA1234)
    {
        return false;
    }
    const uint32_t version = Read<uint32_t>(pack.data(), 4);
    const size_t treeSize = Read<uint32_t>(pack.data(), 8);
    const size_t header = version == 2 ? 28 : 12;
    const size_t treeEnd = header + treeSize;
    if (treeEnd > pack.size())
    {
        return false;
    }
    std::string want = wanted;
    for (char &c : want)
    {
        c = c == '\\' ? '/' : static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    }
    size_t at = header;
    auto text = [&](std::string &s) {
        s.clear();
        while (at < treeEnd && pack[at])
        {
            s.push_back(static_cast<char>(pack[at++]));
        }
        at++;
        return !s.empty();
    };
    std::string ext, dir, name;
    while (at < treeEnd && text(ext))
    {
        while (at < treeEnd && text(dir))
        {
            while (at < treeEnd && text(name))
            {
                if (at + 18 > treeEnd)
                {
                    return false;
                }
                const uint16_t preload = Read<uint16_t>(pack.data(), at + 4);
                const uint16_t archive = Read<uint16_t>(pack.data(), at + 6);
                const uint32_t offset = Read<uint32_t>(pack.data(), at + 8);
                const uint32_t length = Read<uint32_t>(pack.data(), at + 12);
                const size_t preloadAt = at + 18;
                at = preloadAt + preload;
                std::string full = (dir == " " ? std::string() : dir + "/") + name + (ext == " " ? std::string() : "." + ext);
                for (char &c : full)
                {
                    c = static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
                }
                if (full != want)
                {
                    continue;
                }
                if (preloadAt + preload > treeEnd || (length && archive != 0x7FFF)
                    || treeEnd + static_cast<size_t>(offset) + length > pack.size())
                {
                    return false;
                }
                out.assign(pack.begin() + static_cast<std::ptrdiff_t>(preloadAt),
                           pack.begin() + static_cast<std::ptrdiff_t>(preloadAt + preload));
                out.insert(out.end(), pack.begin() + static_cast<std::ptrdiff_t>(treeEnd + offset),
                           pack.begin() + static_cast<std::ptrdiff_t>(treeEnd + offset + length));
                return true;
            }
        }
    }
    return false;
}

// The game's csgo folder, next to the exe ("" if it cannot be found).
std::string GameCsgoFolder()
{
    char dir[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, dir, MAX_PATH);
    char *slash = strrchr(dir, '\\');
    if (!slash)
    {
        return std::string();
    }
    *slash = 0;
    return std::string(dir) + "\\csgo";
}

// The patterns' pack, mounted like the charms' own (left out of a pure server's file checks).
bool MountCharmPatternPack()
{
    static int s_state; // 0 not tried, 1 mounted, -1 not there or failed
    if (s_state != 0)
    {
        return s_state > 0;
    }
    if (!ResolveFileSystem())
    {
        return false; // tried again later
    }
    const std::string csgo = GameCsgoFolder();
    const std::string file = csgo + "\\charms_cs2_patterns_dir.vpk";
    if (csgo.empty() || GetFileAttributesA(file.c_str()) == INVALID_FILE_ATTRIBUTES)
    {
        s_state = -1;
        Platform::Print("charms: %s is not there; charms are drawn without their patterns\n", file.c_str());
        return false;
    }
    const std::string mountName = csgo + "\\charms_cs2_patterns.vpk";
    if (!CallAddVpk(s_fileSystem, s_fsAddVpk, mountName.c_str(), 0 /* PATH_ADD_TO_HEAD */))
    {
        s_state = -1;
        Platform::Print("charms: mounting %s faulted; its files are read straight from it\n", mountName.c_str());
        return false;
    }
    NoteOwnPack("charms_cs2_patterns");
    s_state = 1;
    return true;
}

// A charm file: through the game, else straight out of the patterns' or the charms' pack.
bool ReadCharmData(const char *path, std::vector<uint8_t> &data)
{
    MountCs2CharmPack();
    MountCharmPatternPack();
    if (ReadGameFile(path, data) && !data.empty())
    {
        return true;
    }
    const std::string csgo = GameCsgoFolder();
    if (csgo.empty())
    {
        return false;
    }
    return ReadFromPackFile((csgo + "\\charms_cs2_patterns_dir.vpk").c_str(), path, data)
        || ReadFromPackFile((csgo + "\\charms_cs2_dir.vpk").c_str(), path, data);
}

std::unordered_map<std::string, CharmPatterns::Recipe> s_patternRecipes;
std::unordered_map<std::string, std::unordered_map<std::string, CharmPatterns::Map>> s_patternMaps;
bool s_patternsRead;

const CharmPatterns::Recipe *CharmPatternRecipe(const std::string &material)
{
    if (!s_patternsRead)
    {
        s_patternsRead = true;
        std::vector<uint8_t> text;
        if (ReadCharmData("models/weapons/charms/patterns.txt", text) && !text.empty())
        {
            CharmPatterns::Parse(std::string(text.begin(), text.end()), s_patternRecipes);
            if (s_log || s_charmFileLog)
            {
                Platform::Print("charms: %u charm materials have patterns\n", static_cast<unsigned>(s_patternRecipes.size()));
            }
        }
    }
    const auto found = s_patternRecipes.find(CharmPatterns::Lower(material));
    return found != s_patternRecipes.end() ? &found->second : nullptr;
}

// One 4x4 block of DXT1 (alpha = 255, or 0 for the 1-bit transparent colour) or DXT5, to RGBA.
void DecodeDxtBlock(const uint8_t *block, bool dxt5, uint8_t out[64])
{
    uint8_t alpha[16];
    if (dxt5)
    {
        const int a0 = block[0], a1 = block[1];
        int table[8] = { a0, a1 };
        if (a0 > a1)
        {
            for (int k = 1; k < 7; k++)
                table[k + 1] = ((7 - k) * a0 + k * a1) / 7;
        }
        else
        {
            for (int k = 1; k < 5; k++)
                table[k + 1] = ((5 - k) * a0 + k * a1) / 5;
            table[6] = 0;
            table[7] = 255;
        }
        uint64_t bits = 0;
        for (int k = 0; k < 6; k++)
            bits |= static_cast<uint64_t>(block[2 + k]) << (8 * k);
        for (int k = 0; k < 16; k++)
            alpha[k] = static_cast<uint8_t>(table[(bits >> (3 * k)) & 7]);
        block += 8;
    }
    const uint16_t c0 = static_cast<uint16_t>(block[0] | (block[1] << 8)), c1 = static_cast<uint16_t>(block[2] | (block[3] << 8));
    int colour[4][4];
    auto unpack = [](uint16_t c, int *rgb) {
        rgb[0] = ((c >> 11) & 31) * 255 / 31;
        rgb[1] = ((c >> 5) & 63) * 255 / 63;
        rgb[2] = (c & 31) * 255 / 31;
    };
    unpack(c0, colour[0]);
    unpack(c1, colour[1]);
    colour[0][3] = colour[1][3] = 255;
    if (c0 > c1 || dxt5)
    {
        for (int k = 0; k < 3; k++)
        {
            colour[2][k] = (2 * colour[0][k] + colour[1][k]) / 3;
            colour[3][k] = (colour[0][k] + 2 * colour[1][k]) / 3;
        }
        colour[2][3] = colour[3][3] = 255;
    }
    else
    {
        for (int k = 0; k < 3; k++)
        {
            colour[2][k] = (colour[0][k] + colour[1][k]) / 2;
            colour[3][k] = 0;
        }
        colour[2][3] = 255;
        colour[3][3] = 0;
    }
    const uint32_t bits = static_cast<uint32_t>(block[4] | (block[5] << 8) | (block[6] << 16) | (static_cast<uint32_t>(block[7]) << 24));
    for (int k = 0; k < 16; k++)
    {
        const int *c = colour[(bits >> (2 * k)) & 3];
        out[k * 4] = static_cast<uint8_t>(c[0]);
        out[k * 4 + 1] = static_cast<uint8_t>(c[1]);
        out[k * 4 + 2] = static_cast<uint8_t>(c[2]);
        out[k * 4 + 3] = dxt5 ? alpha[k] : static_cast<uint8_t>(c[3]);
    }
}

// A .vtf's full-size picture as RGBA (square, a power of two), or false.
bool DecodeVtfTop(const std::vector<uint8_t> &vtf, std::vector<uint8_t> &rgba, int &size)
{
    VtfLayout layout;
    const char *why = nullptr;
    if (!ParseVtf(vtf, layout, why) || layout.width != layout.height || layout.width < 4 || layout.width > 2048
        || (layout.width & (layout.width - 1)) != 0)
    {
        return false;
    }
    size = layout.width;
    const size_t at = layout.offsets[0];
    const size_t texels = static_cast<size_t>(size) * size;
    rgba.assign(texels * 4, 255);
    if (layout.format == kFormatDXT1 || layout.format == kFormatDXT1OneBitAlpha || layout.format == kFormatDXT5)
    {
        const bool dxt5 = layout.format == kFormatDXT5;
        const size_t blockBytes = dxt5 ? 16 : 8;
        const int blocks = size / 4;
        if (at + static_cast<size_t>(blocks) * blocks * blockBytes > vtf.size())
        {
            return false;
        }
        uint8_t px[64];
        for (int by = 0; by < blocks; by++)
        {
            for (int bx = 0; bx < blocks; bx++)
            {
                DecodeDxtBlock(&vtf[at + (static_cast<size_t>(by) * blocks + bx) * blockBytes], dxt5, px);
                for (int y = 0; y < 4; y++)
                {
                    memcpy(&rgba[((static_cast<size_t>(by) * 4 + y) * size + bx * 4) * 4], &px[y * 16], 16);
                }
            }
        }
        return true;
    }
    if (layout.format == kFormatBGRA8888 || layout.format == kFormatRGBA8888)
    {
        if (at + texels * 4 > vtf.size())
        {
            return false;
        }
        memcpy(rgba.data(), &vtf[at], texels * 4);
        if (layout.format == kFormatBGRA8888)
        {
            for (size_t i = 0; i < texels; i++)
            {
                std::swap(rgba[i * 4], rgba[i * 4 + 2]);
            }
        }
        return true;
    }
    return false;
}

// The value of a .vmt key ("$basetexture"), or "".
std::string VmtValue(const std::string &vmt, const char *key)
{
    const std::string lower = CharmPatterns::Lower(vmt);
    const std::string quoted = std::string("\"") + key + "\"";
    size_t at = lower.find(quoted);
    if (at == std::string::npos)
    {
        return std::string();
    }
    at = vmt.find('"', at + quoted.size());
    if (at == std::string::npos)
    {
        return std::string();
    }
    const size_t end = vmt.find('"', at + 1);
    return end == std::string::npos ? std::string() : vmt.substr(at + 1, end - at - 1);
}

void *FindCharmMaterial(const std::string &name);

// A CS2 charm's material in its pattern: made the first time, then kept.
void *CharmPatternMaterial(const std::string &material, uint32_t pattern)
{
    const CharmPatterns::Recipe *recipe = CharmPatternRecipe(material);
    if (!recipe)
    {
        return FindCharmMaterial(material);
    }
    const uint32_t key = recipe->Seeded() ? (std::min)(pattern, CharmPatterns::kMaxPattern) : 0;
    const size_t slash = material.rfind('/');
    const std::string stem = slash == std::string::npos ? material : material.substr(slash + 1);
    char made[160];
    snprintf(made, sizeof(made), "charms/generated/pat_%s_%u", stem.c_str(), key);
    for (const CharmMaterialRef &have : s_charmMaterials)
    {
        if (have.name == made)
        {
            return have.failed ? nullptr : have.material;
        }
    }
    auto plain = [&](const char *why) {
        Platform::Print("charms: %s pattern %u not made (%s); drawn in its plain colours\n", stem.c_str(), key, why);
        CharmMaterialRef ref;
        ref.name = made;
        ref.material = FindCharmMaterial(material); // that entry holds the reference
        ref.failed = ref.material == nullptr;
        s_charmMaterials.push_back(ref);
        return ref.material;
    };
    std::vector<uint8_t> data;
    if (!ReadCharmData(("materials/" + material + ".vmt").c_str(), data) || data.empty())
    {
        return plain("its .vmt could not be read");
    }
    std::string vmt(data.begin(), data.end());
    const std::string texture = VmtValue(vmt, "$basetexture");
    if (texture.empty())
    {
        return plain("its .vmt has no $basetexture");
    }
    std::vector<uint8_t> rgba;
    int size = 0;
    if (!ReadCharmData(("materials/" + texture + ".vtf").c_str(), data) || !DecodeVtfTop(data, rgba, size))
    {
        return plain("its colour picture could not be read");
    }
    auto maps = s_patternMaps.find(recipe->material);
    if (maps == s_patternMaps.end())
    {
        std::unordered_map<std::string, CharmPatterns::Map> read;
        if (!recipe->maps.empty())
        {
            if (!ReadCharmData(("models/weapons/charms/" + stem + ".cspm").c_str(), data)
                || !CharmPatterns::ReadMaps(data, read))
            {
                return plain("its pattern maps could not be read");
            }
        }
        maps = s_patternMaps.emplace(recipe->material, std::move(read)).first;
    }
    CharmPatterns::Apply(*recipe, CharmPatterns::Evaluate(*recipe, key), maps->second, rgba, size);
    std::vector<uint8_t> bgra(rgba);
    for (size_t i = 0; i + 3 < bgra.size(); i += 4)
    {
        std::swap(bgra[i], bgra[i + 2]);
    }
    // its own .vmt with the new picture (everything else, shine and see-through, as the charm's)
    const std::string lower = CharmPatterns::Lower(vmt);
    const size_t keyAt = lower.find("\"$basetexture\"");
    const size_t open = vmt.find('"', keyAt + 14);
    const size_t close = open == std::string::npos ? std::string::npos : vmt.find('"', open + 1);
    if (keyAt == std::string::npos || close == std::string::npos)
    {
        return plain("its .vmt could not be changed");
    }
    vmt.replace(open + 1, close - open - 1, made);
    std::vector<PackFile> files;
    PackFile picture;
    picture.path = std::string("materials/") + made + ".vtf";
    picture.data = WriteBgraVtf(bgra, size, false);
    files.push_back(std::move(picture));
    PutText(files, (std::string("materials/") + made + ".vmt").c_str(), vmt.c_str());
    if (!MountGenerated(files, "a charm's pattern"))
    {
        return plain("its pack could not be written");
    }
    if (s_log || s_charmFileLog)
    {
        Platform::Print("charms: %s pattern %u made\n", stem.c_str(), key);
    }
    return FindCharmMaterial(made);
}

// The material a part is drawn with; a slab's sticker part gets one made for its kit.
void *CharmMaterial(const CharmPart &part, uint32_t stickerKit)
{
    if (!MountCharmMaterials())
    {
        return nullptr;
    }
    if (!part.material.empty())
    {
        // a CS2 charm's own material, in its pattern (attribute 321 carries the pattern, 8 Dec 2026)
        return CharmPatternMaterial(part.material, stickerKit);
    }
    if (!stickerKit)
    {
        return nullptr;
    }
    char name[64];
    // "slab3p_" since 13 Dec 2026 (drawn in third-person mode, below): a new name, so a pack made with the
    // old material is never picked up again
    snprintf(name, sizeof(name), "charms/generated/slab3p_%u", stickerKit);
    for (const CharmMaterialRef &have : s_charmMaterials)
    {
        if (have.name == name)
        {
            return have.failed ? nullptr : have.material;
        }
    }
    // The sticker's own material (its WeaponDecal settings: paper, foil, holo,
    // gold, its normal map and shine), so a slab's sticker looks the way that
    // sticker looks on a gun -- the first slabs drew only its base picture with
    // an alpha cut, which lost a foil sticker's colours (6 Dec 2026). WeaponDecal
    // reads a shading sheet, so it is given a level one.
    ReadKitMaterials();
    const auto found = s_kitMaterials.find(stickerKit);
    std::string vmt;
    if (found != s_kitMaterials.end())
    {
        std::vector<uint8_t> text;
        const std::string from = "materials/models/weapons/customization/stickers/" + found->second + ".vmt";
        if (ReadGameFile(from.c_str(), text) && !text.empty())
        {
            vmt.assign(text.begin(), text.end());
        }
    }
    const size_t close = vmt.rfind('}');
    if (vmt.empty() || close == std::string::npos || vmt.find('{') == std::string::npos)
    {
        CharmMaterialRef failed;
        failed.name = name;
        failed.failed = true;
        s_charmMaterials.push_back(failed);
        Platform::Print("charms: sticker kit %u has no sticker material that could be read; the slab is empty\n", stickerKit);
        return nullptr;
    }
    // Drawn the way the game draws its own third-person sticker models (client.dll 0x107194FB: the
    // sticker's material with "$thirdperson" 1 and a 512 mapping size). Without it WeaponDecal draws
    // in its first-person decal mode, which reads texture positions a decal has and a model does not:
    // a foil sticker (decal style 4) still showed, but paper and holo stickers came out blank, so some
    // slabs looked empty (13 Dec 2026).
    vmt.insert(close, "\t\"$aotexture\" \"charms/generated/ao_flat\"\n\t\"$thirdperson\" \"1\"\n"
                      "\t\"$mappingwidth\" \"512\"\n\t\"$mappingheight\" \"512\"\n");
    char path[96];
    snprintf(path, sizeof(path), "materials/%s.vmt", name);
    std::vector<PackFile> files;
    PutText(files, path, vmt.c_str());
    if (!MountGenerated(files, "a sticker slab's material"))
    {
        CharmMaterialRef failed;
        failed.name = name;
        failed.failed = true;
        s_charmMaterials.push_back(failed);
        return nullptr;
    }
    return FindCharmMaterial(name);
}

