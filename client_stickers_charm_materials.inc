// Part of client_stickers.cpp: Charms and sticker slabs, their materials
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// --- their materials --------------------------------------------------------------

// The materials of the charms made here, in a pack of ours, written at the first use.
bool s_charmMaterialsMounted;
bool s_charmMaterialsFailed;

void PutText(std::vector<PackFile> &files, const char *path, const char *text)
{
    PackFile file;
    file.path = path;
    file.data.assign(text, text + strlen(text));
    files.push_back(std::move(file));
}

// Writes the material files for the charms and gives them to the game.
bool MountCharmMaterials()
{
    MountCs2CharmPack(); // the CS2 charms' own materials
    if (s_charmMaterialsMounted || s_charmMaterialsFailed)
    {
        return s_charmMaterialsMounted;
    }
    std::vector<PackFile> files;
    // a sticker slab's own sticker material needs a shading sheet (WeaponDecal reads
    // one): level ground, as the flat bakes write it
    {
        std::vector<uint8_t> bgra(16 * 16 * 4, 255);
        for (size_t i = 0; i < bgra.size(); i += 4)
        {
            bgra[i] = kAoBlue;
            bgra[i + 2] = kAoRed;
        }
        PackFile file;
        file.path = "materials/charms/generated/ao_flat.vtf";
        file.data = WriteBgraVtf(bgra, 16, true);
        files.push_back(std::move(file));
    }
    PutText(files, "materials/charms/generated/metal.vmt",
        "\"VertexLitGeneric\"\n{\n\t\"$basetexture\" \"vgui/white\"\n\t\"$color2\" \"[0.86 0.86 0.88]\"\n"
        "\t\"$envmap\" \"env_cubemap\"\n\t\"$envmaptint\" \"[0.75 0.75 0.78]\"\n\t\"$nocull\" \"1\"\n}\n");
    PutText(files, "materials/charms/generated/tag.vmt",
        "\"VertexLitGeneric\"\n{\n\t\"$basetexture\" \"vgui/white\"\n\t\"$color2\" \"[0.78 0.8 0.83]\"\n"
        "\t\"$envmap\" \"env_cubemap\"\n\t\"$envmaptint\" \"[0.55 0.55 0.58]\"\n\t\"$nocull\" \"1\"\n}\n");
    // clear plastic: barely tinted, mostly reflection (the back faces are left
    // out, so the slab is one layer thick wherever it is looked through)
    PutText(files, "materials/charms/generated/glass.vmt",
        "\"VertexLitGeneric\"\n{\n\t\"$basetexture\" \"vgui/white\"\n\t\"$color2\" \"[0.82 0.9 0.97]\"\n"
        "\t\"$alpha\" \"0.1\"\n\t\"$translucent\" \"1\"\n\t\"$envmap\" \"env_cubemap\"\n"
        "\t\"$envmaptint\" \"[0.7 0.72 0.78]\"\n}\n");
    if (!MountGenerated(files, "charm materials"))
    {
        s_charmMaterialsFailed = true;
        Platform::Print("charms: their materials could not be put in a pack; no charms this session\n");
        return false;
    }
    s_charmMaterialsMounted = true;
    return true;
}

// Sticker kit -> its sticker material ("cologne2016/sig_koosta"), from items_game, read once.
std::unordered_map<uint32_t, std::string> s_kitMaterials;
bool s_kitMaterialsRead;

// Reads the list of charm looks from its text file.
void ReadKitMaterials()
{
    if (s_kitMaterialsRead)
    {
        return;
    }
    s_kitMaterialsRead = true;
    std::vector<uint8_t> text;
    if (!ReadGameFile("scripts/items/items_game.txt", text) || text.empty())
    {
        Platform::Print("charms: items_game.txt could not be read; sticker slabs show no sticker\n");
        return;
    }
    // tokens: quoted strings and braces, nothing else matters here
    const char *at = reinterpret_cast<const char *>(text.data());
    const char *const end = at + text.size();
    auto next = [&](std::string &token) -> int {
        for (;;)
        {
            while (at < end && (*at == ' ' || *at == '\t' || *at == '\r' || *at == '\n'))
            {
                at++;
            }
            if (at >= end)
            {
                return 0;
            }
            if (at + 1 < end && at[0] == '/' && at[1] == '/')
            {
                while (at < end && *at != '\n')
                {
                    at++;
                }
                continue;
            }
            break;
        }
        if (*at == '{' || *at == '}')
        {
            return *at++;
        }
        token.clear();
        if (*at == '"')
        {
            at++;
            while (at < end && *at != '"')
            {
                token.push_back(*at++);
            }
            at += at < end ? 1 : 0;
        }
        else
        {
            while (at < end && *at != ' ' && *at != '\t' && *at != '\r' && *at != '\n' && *at != '{' && *at != '}')
            {
                token.push_back(*at++);
            }
        }
        return 's';
    };
    std::string token, key;
    int depth = 0, kitsDepth = -1;
    uint32_t kit = 0;
    bool haveKey = false;
    for (int kind; (kind = next(token)) != 0;)
    {
        if (kind == '{')
        {
            if (haveKey && depth == 1 && _stricmp(key.c_str(), "sticker_kits") == 0)
            {
                kitsDepth = depth + 1;
            }
            else if (kitsDepth != -1 && depth == kitsDepth && haveKey)
            {
                kit = static_cast<uint32_t>(strtoul(key.c_str(), nullptr, 10));
            }
            depth++;
            haveKey = false;
            continue;
        }
        if (kind == '}')
        {
            depth--;
            if (kitsDepth != -1 && depth < kitsDepth)
            {
                kitsDepth = -1; // the block ended (there may be another further on)
            }
            haveKey = false;
            continue;
        }
        if (!haveKey)
        {
            key = token;
            haveKey = true;
            continue;
        }
        if (kitsDepth != -1 && depth == kitsDepth + 1 && kit && _stricmp(key.c_str(), "sticker_material") == 0)
        {
            s_kitMaterials[kit] = token;
        }
        haveKey = false;
    }
    Platform::Print("charms: %u sticker kits known for sticker slabs\n", static_cast<unsigned>(s_kitMaterials.size()));
}

// A sticker material's picture: the $basetexture in its .vmt file.
// NOT CONNECTED: nothing in this release calls this. It is here if you need it.
std::string StickerTextureOf(const std::string &stickerMaterial)
{
    std::vector<uint8_t> vmt;
    const std::string path = "materials/models/weapons/customization/stickers/" + stickerMaterial + ".vmt";
    if (!ReadGameFile(path.c_str(), vmt) || vmt.empty())
    {
        return std::string();
    }
    std::string text(vmt.begin(), vmt.end());
    std::string lower = text;
    for (char &c : lower)
    {
        c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    }
    const size_t key = lower.find("$basetexture");
    if (key == std::string::npos)
    {
        return std::string();
    }
    size_t at = key + strlen("$basetexture");
    if (at < text.size() && text[at] == '"')
    {
        at++;
    }
    while (at < text.size() && (text[at] == ' ' || text[at] == '\t'))
    {
        at++;
    }
    std::string value;
    const bool quoted = at < text.size() && text[at] == '"';
    at += quoted ? 1 : 0;
    while (at < text.size() && text[at] != '\r' && text[at] != '\n' && (quoted ? text[at] != '"' : text[at] != ' ' && text[at] != '\t'))
    {
        const char c = text[at++];
        value.push_back(c == '\\' ? '/' : c);
    }
    return value;
}

struct CharmMaterialRef
{
    std::string name;
    void *material = nullptr; // a reference held for good
    bool failed = false;
};
std::vector<CharmMaterialRef> s_charmMaterials;

// Finds a charm's material in the game, and says so in the log when it is
// missing.
void *FindCharmMaterial(const std::string &name)
{
    for (CharmMaterialRef &have : s_charmMaterials)
    {
        if (have.name == name)
        {
            return have.failed ? nullptr : have.material;
        }
    }
    CharmMaterialRef made;
    made.name = name;
    void *material = s_materials ? VFunc<FindMaterialFn>(s_materials, kFindMaterial)(s_materials, name.c_str(),
                                       "Model textures", false, nullptr)
                                 : nullptr;
    if (!material || VFunc<bool(__thiscall *)(void *)>(material, kMaterialIsError)(material))
    {
        made.failed = true;
        Platform::Print("charms: material %s not found\n", name.c_str());
    }
    else
    {
        VFunc<void(__thiscall *)(void *)>(material, 0x30)(material); // IncrementReferenceCount: kept
        made.material = material;
    }
    s_charmMaterials.push_back(made);
    return made.material;
}

