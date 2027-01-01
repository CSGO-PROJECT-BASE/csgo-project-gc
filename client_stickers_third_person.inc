// Part of client_stickers.cpp: Third person. The decal call inside ApplyThirdPersonStickers, moved to the
// chosen spot
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
struct Vec
{
    float x, y, z;
};

Vec Add(Vec a, Vec b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
Vec Scale(Vec a, float s) { return { a.x * s, a.y * s, a.z * s }; }
Vec Sub(Vec a, Vec b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
float Dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec Cross(Vec a, Vec b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }

bool Normalize(Vec &v)
{
    float length = std::sqrt(Dot(v, v));
    if (length < 1e-6f)
    {
        return false;
    }
    v = Scale(v, 1.0f / length);
    return true;
}

void CharmNoteItem(void *item, void *weapon); // charms in third person: where a gun keeps its item (6 Dec 2026)

void __fastcall PlaceDecal(void *entity, void *, const uint8_t *ray, void *material, float upX, float upY, float upZ)
{
    const int slot = SlotOf(entity, s_item, material);
    // which item's stickers this model wears, so a sheet that moves them
    // redoes this model only (ReapplyItems)
    {
        const uint32_t handle = HandleOf(entity);
        for (Target &known : s_targets)
        {
            if (known.target == handle)
            {
                known.itemId = ItemId(s_item);
                CharmNoteItem(s_item, EntityFromHandle(known.weapon));
                break;
            }
        }
    }

    ItemPlacements fromItem;
    ReadItemPlacements(s_item, fromItem);
    Placement decoded;
    const Placement *placement = PlacementFor(slot, fromItem, decoded);

    void *modelRender = ModelRender();
    if (!placement || !modelRender)
    {
        s_ogDecal(entity, nullptr, ray, material, upX, upY, upZ);
        return;
    }

    if (!material || !ModelDecalsOn())
    {
        return;
    }

    alignas(16) uint8_t moved[kRaySize];
    memcpy(moved, ray, kRaySize);

    Vec start = Read<Vec>(ray, 0);
    Vec into = Read<Vec>(ray, 16);
    Vec up = { upX, upY, upZ };
    if (!Normalize(into))
    {
        s_ogDecal(entity, nullptr, ray, material, upX, upY, upZ);
        return;
    }

    up = Add(up, Scale(into, -Dot(up, into))); // flat on the surface
    if (!Normalize(up))
    {
        s_ogDecal(entity, nullptr, ray, material, upX, upY, upZ);
        return;
    }

    // The "up" the game passes here is the sticker's visual DOWN:
    // AddStudioMaterialDecal hands the engine -up, and the engine lays the
    // texture's top along the up it is given. Work in what you see, the same
    // as first person does: across = towards the sticker's right, up = towards
    // its top. (The first version moved along the game's up and so slid third
    // person the opposite way to first person on both axes -- 13 Oct 2026.)
    const Vec visualUp = Scale(up, -1.0f);
    const Vec out = Scale(into, -1.0f);
    const Vec right = Cross(visualUp, out); // the texture's right, as the engine lays it out
    start = Add(start, Add(Scale(right, placement->across), Scale(visualUp, placement->up)));
    if (s_spray)
    {
        start = Add(start, Scale(into, s_push));
    }
    memcpy(moved, &start, sizeof(start));

    // turning: positive = clockwise as you look at the sticker, in both views
    const float radians = placement->rotate * 3.14159265f / 180.0f;
    Vec decalUp = Add(Scale(visualUp, std::cos(radians)), Scale(right, std::sin(radians)));

    float size = kGameHalfSize * placement->size;
    if (size < 0.1f)
    {
        size = 0.1f;
    }
    if (size > 12.0f)
    {
        size = 12.0f;
    }

    // what AddStudioMaterialDecal does, with our size and flags
    void *renderable = static_cast<uint8_t *>(entity) + 4;
    VFunc<void(__thiscall *)(void *)>(renderable, s_vtCreateInstance)(renderable);
    const int body = VFunc<int(__thiscall *)(void *)>(entity, s_vtBody)(entity);
    const int instance = Read<uint16_t>(entity, s_offInstance);

    using AddDecalFn = void(__thiscall *)(void *, int, const void *, const Vec *, int, int, int, int, void *, float,
        float, void *, int);
    VFunc<AddDecalFn>(modelRender, s_vtAddDecal)(modelRender, instance, moved, &decalUp, -1, body, 0, -1, material,
        size, size, nullptr, s_spray ? kDecalFlagPlayerSpray : 0);

    if (s_log)
    {
        Platform::Print("stickers: slot %d moved %.2f across %.2f up, turned %.0f, half-size %.2f\n", slot,
            static_cast<double>(placement->across), static_cast<double>(placement->up),
            static_cast<double>(placement->rotate), static_cast<double>(size));
    }
}

void *s_placeDecal = reinterpret_cast<void *>(&PlaceDecal);

// Stands in for the call to AddStudioMaterialDecal. Same arguments, same
// stack; edi is the game's CEconItemView at this point (checked in Resolve).
__declspec(naked) void DecalThunk()
{
    __asm
    {
        mov dword ptr [s_item], edi
        jmp dword ptr [s_placeDecal]
    }
}

// Stand in for the game's calls to ApplyThirdPersonStickers (thiscall, one
// argument, so the same stack as these fastcalls). The first is the held
// gun's one-off call, behind the world model's "applied" flag.
void __fastcall WorldFlagApplyThunk(void *weapon, void *, void *target)
{
    GC_ZONE("gc.stickers.ThirdPersonApply"); // profiling build only
    if (weapon && target)
    {
        Remember(target, weapon, true);
    }
    s_ogApply(weapon, nullptr, target);
}

void __fastcall ApplyThunk(void *weapon, void *, void *target)
{
    GC_ZONE("gc.stickers.ThirdPersonApply"); // profiling build only
    if (weapon)
    {
        Remember(target ? target : weapon, weapon, false);
    }
    s_ogApply(weapon, nullptr, target);
}

