// Part of client_stickers.cpp: A material of its own for each sticker spot
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// --- a material of its own for each sticker spot (15 Oct 2026) -------------
//
// The game makes one material per sticker (kind, wear, slot's base), shared
// by every gun and slot that sticker is on. A moved sticker's shading
// texture hangs off that material, so the same sticker in two slots fought
// over it; and studiorender budgets decal indices per material on a model
// and retires the oldest when a new one would overflow (RaiseDecalBudget),
// so the same sticker in many slots lost its earlier copies. So each spot
// (sticker material, gun, slot) draws with a copy of the game's material:
// its shader and parameters written out as a .vmt under
// materials/stickers/generated/ (the material system only builds materials
// from files or KeyValues, and KeyValues is the engine's own class), found
// again through the material system, and kept referenced. The copy is
// marked a decal ($decal 1), as DecalBias tried to.
constexpr uint32_t kMaterialGetName = 0 * 4;
constexpr uint32_t kMaterialAddRef = 12 * 4;          // IMaterial::IncrementReferenceCount
constexpr uint32_t kMaterialShaderParamCount = 40 * 4;
constexpr uint32_t kMaterialShaderParams = 41 * 4;    // IMaterialVar **
constexpr uint32_t kMaterialShaderName = 49 * 4;
constexpr uint32_t kVarGetName = 2 * 4;               // IMaterialVar::GetName (1 is IsTextureValueInternalEnvCubemap here)
constexpr uint32_t kVarGetString = 7 * 4;             // IMaterialVar::GetStringValue
constexpr uint32_t kVarIntValue = 8;                  // IMaterialVar: m_intVal
constexpr uint32_t kVarVecValue = 12;                 //   m_VecVal (4 floats)
constexpr uint32_t kVarType = 28;                     //   one byte: m_Type : 4 (0 float, 1 string, 2 vector, 3 texture,
                                                      //   4 int), m_nNumVectorComps : 3, m_bFakeMaterialVar : 1

struct SpotMaterial
{
    void *source;
    char model[128];
    int slot;   // -1: a bucket copy, shared by all slots in it
    int bucket;
    void *clone;
};
std::vector<SpotMaterial> s_spotMaterials;
bool s_spotMaterialsOff; // something was not as expected: the game's own materials from then on
bool s_spotMaterialsOwn; // "ownmaterials 1": a material per spot (a draw per sticker, 20-40 fps on a ten-sticker gun)

// Stickers sharing a material are drawn in one batch, which is why the
// game's own material is kept where it can be. What forces a copy is the
// engine's index budget per material on a model (RaiseDecalBudget): as
// stickers are placed, each material's running total is kept, and when the
// next sticker would overflow it, that sticker and the ones after go on a
// copy ("bucket" 1, 2, ...). A pass over a gun starts the totals afresh.
struct MaterialBudget
{
    void *material;
    int indices;
    int bucket;
};
constexpr int kIndexBudget = 15000; // under studiorender's 16384 (RaiseDecalBudget), with room for the next

// Picks the group a sticker material is counted in.
int BucketFor(std::vector<MaterialBudget> &budgets, void *material, int indices)
{
    for (MaterialBudget &budget : budgets)
    {
        if (budget.material != material)
        {
            continue;
        }
        if (budget.indices + indices > kIndexBudget)
        {
            budget.bucket++;
            budget.indices = indices;
        }
        else
        {
            budget.indices += indices;
        }
        return budget.bucket;
    }
    budgets.push_back({ material, indices, 0 });
    return 0;
}
std::vector<MaterialBudget> s_firstPersonBudgets; // the viewmodel being placed (one at a time)
std::vector<MaterialBudget> s_inspectBudgets;     // the inspect copy's pass

// The game's folder ("...\csgo\"), from client.dll's place.
const char *GameDirectory()
{
    static char s_dir[MAX_PATH];
    if (!s_dir[0])
    {
        char path[MAX_PATH] = {};
        HMODULE client = GetModuleHandleA("client.dll");
        if (client && GetModuleFileNameA(client, path, sizeof(path)))
        {
            // ...\csgo\bin\client.dll -> ...\csgo\ (two names off)
            for (int cut = 0; cut < 2; cut++)
            {
                char *slash = strrchr(path, '\\');
                if (slash)
                {
                    *slash = 0;
                }
            }
            snprintf(s_dir, sizeof(s_dir), "%s\\", path);
        }
    }
    return s_dir;
}

uint64_t Fnv64(const char *text, uint64_t hash = 14695981039346656037ull)
{
    for (; *text; text++)
    {
        hash = (hash ^ static_cast<uint8_t>(*text)) * 1099511628211ull;
    }
    return hash;
}

// Gives each sticker place its own copy of the material, so two of the same
// sticker can be shaded differently.
void *MaterialForSpot(void *source, const AoCacheKey &key, int bucket, bool own = false)
{
    own = own || s_spotMaterialsOwn;
    if (s_spotMaterialsOff || !source || !s_materials || !key.model[0] || (!own && bucket == 0))
    {
        return source;
    }
    const int slot = own ? key.slot : -1;
    for (const SpotMaterial &have : s_spotMaterials)
    {
        if (have.source == source && have.slot == slot && have.bucket == bucket
            && (slot < 0 || strcmp(have.model, key.model) == 0))
        {
            return have.clone ? have.clone : source;
        }
    }

    // the game's material: its name, shader and parameters, checked to be
    // what the interface is thought to be
    const char *why = "";
    void *clone = nullptr;
    do
    {
        why = "the material cannot be read";
        if (!Readable(source, 4))
        {
            break;
        }
        const char *name = VFunc<const char *(__thiscall *)(void *)>(source, kMaterialGetName)(source);
        const char *shader = VFunc<const char *(__thiscall *)(void *)>(source, kMaterialShaderName)(source);
        why = "its name or shader is not as expected";
        if (!name || !Readable(name, 1) || !shader || !Readable(shader, 1) || strlen(shader) > 60
            || !strstr(shader, "eaponDecal"))
        {
            break;
        }
        const int count = VFunc<int(__thiscall *)(void *)>(source, kMaterialShaderParamCount)(source);
        void **params = VFunc<void **(__thiscall *)(void *)>(source, kMaterialShaderParams)(source);
        why = "its parameters are not as expected";
        if (count <= 0 || count > 256 || !params || !Readable(params, static_cast<size_t>(count) * sizeof(void *)))
        {
            break;
        }

        // the shader as a .vmt names it ("WeaponDecal", not the "WeaponDecal_dx9" it runs as)
        char shaderName[64];
        snprintf(shaderName, sizeof(shaderName), "%s", shader);
        if (char *suffix = strstr(shaderName, "_dx9"))
        {
            *suffix = 0;
        }
        else if (char *suffixUpper = strstr(shaderName, "_DX9"))
        {
            *suffixUpper = 0;
        }
        std::string vmt;
        vmt += "\"";
        vmt += shaderName;
        vmt += "\"\n{\n\t\"$decal\" \"1\"\n";
        bool odd = false;
        static char oddDetail[160];
        for (int i = 0; i < count && !odd; i++)
        {
            void *var = params[i];
            if (!var || !Readable(var, 40))
            {
                snprintf(oddDetail, sizeof(oddDetail), "parameter %d of %d unreadable", i, count);
                odd = true;
                break;
            }
            const char *varName = VFunc<const char *(__thiscall *)(void *)>(var, kVarGetName)(var);
            if (!varName || !Readable(varName, 1) || (varName[0] != '$' && varName[0] != '%') || strlen(varName) > 60)
            {
                snprintf(oddDetail, sizeof(oddDetail), "parameter %d of %d named \"%.24s\"", i, count,
                    varName && Readable(varName, 24) ? varName : "?");
                odd = true;
                break;
            }
            if (varName[0] == '%' || _strnicmp(varName, "$flags", 6) == 0 || _stricmp(varName, "$decal") == 0)
            {
                continue; // compile-time keys and the material's flag words, not parameters
            }
            char line[400] = {};
            const uint8_t packed = Read<uint8_t>(var, kVarType);
            const int type = packed & 0xF;
            switch (type)
            {
            case 0: // float
                snprintf(line, sizeof(line), "\t\"%s\" \"%g\"\n", varName, static_cast<double>(Read<float>(var, kVarVecValue)));
                break;
            case 4: // int
                snprintf(line, sizeof(line), "\t\"%s\" \"%d\"\n", varName, Read<int>(var, kVarIntValue));
                break;
            case 2: // vector
            {
                const int comps = (packed >> 4) & 7;
                const float *v = reinterpret_cast<const float *>(static_cast<const uint8_t *>(var) + kVarVecValue);
                if (comps == 2)
                {
                    snprintf(line, sizeof(line), "\t\"%s\" \"[%g %g]\"\n", varName, static_cast<double>(v[0]),
                        static_cast<double>(v[1]));
                }
                else if (comps == 4)
                {
                    snprintf(line, sizeof(line), "\t\"%s\" \"[%g %g %g %g]\"\n", varName, static_cast<double>(v[0]),
                        static_cast<double>(v[1]), static_cast<double>(v[2]), static_cast<double>(v[3]));
                }
                else
                {
                    snprintf(line, sizeof(line), "\t\"%s\" \"[%g %g %g]\"\n", varName, static_cast<double>(v[0]),
                        static_cast<double>(v[1]), static_cast<double>(v[2]));
                }
                break;
            }
            case 1: // string
            case 3: // texture (its name)
            {
                const char *value = VFunc<const char *(__thiscall *)(void *)>(var, kVarGetString)(var);
                if (!value || !Readable(value, 1) || !value[0] || strlen(value) > 250 || value[0] == '_'
                    || strchr(value, '"'))
                {
                    continue; // nothing, or a texture made at run time (ours): the shader's default
                }
                snprintf(line, sizeof(line), "\t\"%s\" \"%s\"\n", varName, value);
                break;
            }
            default: // undefined, matrix, material, fourcc: left to the shader
                continue;
            }
            vmt += line;
        }
        if (odd)
        {
            why = oddDetail;
            break;
        }
        vmt += "}\n";

        // written once (the name says what it is a copy of, for which gun and slot)
        char what[400];
        if (slot >= 0)
        {
            snprintf(what, sizeof(what), "%s|%s|%d|%d", name, key.model, key.slot, bucket);
        }
        else
        {
            snprintf(what, sizeof(what), "%s|bucket %d", name, bucket);
        }
        char stem[64];
        snprintf(stem, sizeof(stem), "s_%016llx", static_cast<unsigned long long>(Fnv64(what)));
        // into a pack of its own, mounted (loose files under materials\ are not loaded)
        PackFile packed;
        packed.path = std::string("materials/stickers/generated/") + stem + ".vmt";
        packed.data.assign(vmt.begin(), vmt.end());
        why = "the pack could not be written or mounted";
        if (!MountGenerated({ packed }, why))
        {
            break;
        }

        char materialName[128];
        snprintf(materialName, sizeof(materialName), "stickers/generated/%s", stem);
        void *found = VFunc<FindMaterialFn>(s_materials, kFindMaterial)(s_materials, materialName, "Model textures",
            false, nullptr);
        static char notTaken[200];
        {
            const char *foundName = found && Readable(found, 4)
                ? VFunc<const char *(__thiscall *)(void *)>(found, kMaterialGetName)(found) : "(null)";
            snprintf(notTaken, sizeof(notTaken), "the material system did not take %s from the pack (it gave \"%.40s\")",
                materialName, foundName && Readable(foundName, 1) ? foundName : "?");
        }
        why = notTaken;
        if (!found || !Readable(found, 4) || VFunc<bool(__thiscall *)(void *)>(found, kMaterialIsError)(found))
        {
            break;
        }
        VFunc<void(__thiscall *)(void *)>(found, kMaterialAddRef)(found);
        clone = found;
        if (s_log)
        {
            Platform::Print("stickers: %s has a copy for %s %d (%s)\n", name, slot >= 0 ? "slot" : "bucket",
                slot >= 0 ? key.slot + 1 : bucket, materialName);
        }
    } while (false);

    if (!clone)
    {
        Platform::Print("stickers: no material of its own for a sticker: %s; the game's shared one is used\n", why);
        s_spotMaterialsOff = true;
        return source;
    }
    if (s_spotMaterials.size() >= 512)
    {
        s_spotMaterials.erase(s_spotMaterials.begin()); // its material stays referenced; found again by name
    }
    SpotMaterial made = {};
    made.source = source;
    made.slot = slot;
    made.bucket = bucket;
    made.clone = clone;
    snprintf(made.model, sizeof(made.model), "%s", key.model);
    s_spotMaterials.push_back(made);
    return clone;
}

