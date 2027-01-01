// Part of client_stickers.cpp: The inventory and inspect view. Placed stickers on an invisible copy of the
// gun
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// --- the inventory / inspect view (13 Oct 2026) ------------------------------------
//
// HOW THE GAME DRAWS STICKERS ON THE MENU GUN
//
// The item preview panel (CUI_ItemPreviewPanel: inventory, inspect, store)
// draws the gun as bare studio models, not entities, so none of the hooks
// above see it. For a gun it loads the FIRST-PERSON model (v_rif_ak47.mdl),
// then, in its ApplyInitialConfiguration:
//
//   * calls one function (0x10768CD0 in this build) that tries to wrap a
//     decal onto the gun for each slot, with IStudioRender::AddDecal(handle,
//     studiohdr, bones, ray, up, material, 1.2, body, false, all LODs, null,
//     0). The first-person model has no sticker_<slot> bones, so these rays
//     come from the schema's world-model positions and do not show;
//   * last, calls another (0x10768B70) that adds each slot's sticker patch
//     model (decal_A.. from the schema, the same ones first person uses) to
//     the scene and gives it the sticker's first-person material. Those
//     patches are what you see.
//
// WHAT THIS CHANGES -- the inspect view gets first person's treatment:
//
//   * The AddDecal call in the first function is rewritten, with the
//     instructions around it, as push esi / call MenuDecalThunk / nop (the
//     same seven bytes). For a slot with a placement, MenuPlaceDecal works out
//     where the slot's patch sits on the gun (StockFrameOf, from the patch
//     model's vertices and the gun's bone matrices, which are only valid
//     during that call), moves, turns and sizes it, and wraps the sticker onto
//     the gun from there with the same AddDecal. Other slots go through
//     unchanged.
//   * The call that adds a patch model in the second function goes to
//     PatchThunk, which refuses (-1, which the game already handles by
//     skipping the patch) for a slot whose sticker was just wrapped onto this
//     gun, and adds the rest as usual.
//
// The panel does this when it loads the model, so a change to the test file
// shows the next time the item is opened.

using StudioAddDecalFn = void(__thiscall *)(void *studioRender, uint32_t handle, void *studioHdr, void *bones,
    const void *ray, const void *up, void *material, float radius, int body, int noPokethru, int maxLod,
    void *userData, int flags);
constexpr uint32_t kStudioAddDecal = 0x94; // IStudioRender::AddDecal, checked in ResolveMenu

// the scene's "add a model" (thiscall, six arguments): index, or -1
using AddSceneModelFn = int(__fastcall *)(void *scene, void *edx, const char *path, void *a, void *b, void *c,
    int d, int e);
AddSceneModelFn s_ogAddSceneModel;

// The apply view's decals, added after the game's pass in the order they
// should stack: studiorender draws a model's decals material by material,
// the material made first drawn last (on top), so each moved sticker gets a
// material of its own and the one being placed goes first, then the slots
// from the highest down (the order first person draws the sticker models
// in, later slots on top). 16 Oct 2026.
struct MenuDecal
{
    int slot;
    bool placing;
    void *studioRender;
    uint32_t handle;
    void *studioHdr;
    std::vector<uint8_t> bones; // the pose, copied: the game's are gone by then
    uint8_t ray[kRaySize];      // copied onto a 16-aligned one to call with (Ray_t is)
    Vec up;
    void *material;
    float size;
    int body;
    int noPokethru;
    int maxLod;
    void *userData;
    int flags;
    StockFrame frame; // the slot's own spot (for the grid, drawn about it)
    bool hasFrame;
};
std::vector<MenuDecal> s_menuDeferred;

// Generated models in the apply view (16 Oct 2026): a moved sticker whose
// model the engine has is shown as that model, added to the scene the way
// the game added the slot's patch (same arguments) and given the sticker's
// material, with the patch hidden -- exactly what first person draws, in the
// same order (later slots on top). A sticker being placed stays a decal.
struct PatchAdd
{
    void *a, *b, *c;
    int d, e;
    bool valid;
};
PatchAdd s_patchArgs[kSlots];
uint16_t s_genHandles[kSlots];     // the generated model merged in for the slot, or 0xFFFF
char s_genPaths[kSlots][128];      // which one
char s_menuModelPath[kSlots][128]; // the model wanted for the slot this pass (MenuPlaceDecal), or empty
void *s_menuModelMaterial[kSlots]; // ... and the material it draws with: one of its own, with its own bake (or null: the game's)
bool s_menuGeneratedThisPass;
StockFrame s_menuFrames[kSlots];   // each slot's own spot on the gun the apply view shows, once seen: the grid is
uint32_t s_menuFramesValid;        //  drawn about it even on a pass the slot being placed could not be (its
char s_menuFramesGun[65];          //  material not there yet)

void *s_menuItem;           // CEconItemView, written by MenuDecalThunk
int s_menuSlot;
void *s_patchItem;          // ... and by PatchThunk
int s_patchSlot;
bool s_menuForced;          // in PrepareInspect's call: our copy of the inspect gun
uint32_t s_menuWrapped;     // bit per slot wrapped onto our copy (ApplyCopyDecals), patch to hide
uint32_t s_menuReached;     // bit per slot the decal function handed to MenuPlaceDecal
using GenerateStickerMaterialsFn = void(__fastcall *)(void *item, void *edx); // CEconItemView, thiscall
GenerateStickerMaterialsFn s_generateStickerMaterials;
bool s_menuEnabled;

// Places a sticker on the gun in the inspect view.
void __fastcall MenuPlaceDecal(void *studioRender, void *, uint32_t handle, void *studioHdr, void *bones,
    const uint8_t *ray, const Vec *up, void *material, float radius, int body, int noPokethru, int maxLod,
    void *userData, int flags)
{
    const StudioAddDecalFn addDecal = VFunc<StudioAddDecalFn>(studioRender, kStudioAddDecal);
    void *item = s_menuItem;
    const int slot = s_menuSlot;
    if (s_menuForced && slot >= 0 && slot < 32)
    {
        s_menuReached |= 1u << slot;
    }

    ItemPlacements fromItem;
    ReadItemPlacements(item, fromItem);
    Placement decoded;
    const Placement *placement = PlacementFor(slot, fromItem, decoded);
    bool placing = false;
    bool settled = false; // ... and held still a moment (its shading is baked for where it is then)
    bool under = false; // a sticker at the game's spot, under the one being placed for the while
    bool placingOnThisItem = false;
    if (s_menuForced)
    {
        // the sticker being applied, as the editor has it
        std::lock_guard<std::mutex> lock(s_applyLock);
        placingOnThisItem = item && s_apply.moved && ItemId(item) == s_apply.itemId;
        if (s_apply.moved && s_apply.slot == slot && ItemId(item) == s_apply.itemId)
        {
            decoded = s_apply.value;
            placement = &decoded;
            placing = true;
            settled = Clock::now() - s_apply.changed >= kSettle;
        }
        // While a sticker is being placed on this item, EVERY sticker on it is
        // drawn as a decal on the copy, in slot order (FlushMenuDecals), the
        // one being placed on top: a mix of decals and models does not stack
        // right, since the copy's decals draw over every model (the stock
        // stickers the placed one was dragged over turned into decals and
        // came out over the placed ones, which were models -- the owner, 19 Oct
        // 2026). Once applied, the models come back. (Before that, only a
        // stock sticker the one being placed was dragged over was wrapped.)
        if (!placement && item && (s_menuAllDecals || placingOnThisItem))
        {
            under = true;
            decoded = Placement{};
            decoded.set = true;
            placement = &decoded;
        }
    }

    void *definition = placement && item ? s_itemStaticData(item, nullptr) : nullptr;
    const uint8_t *list = item ? Read<const uint8_t *>(item, s_offStickerList) : nullptr;
    const int listCount = item ? Read<int>(item, s_offStickerCount) : 0;
    void *firstMaterial = nullptr;
    void *thirdMaterial = nullptr;
    if (definition && list && listCount > 0 && listCount <= 16 && Readable(list, static_cast<size_t>(listCount) * 12))
    {
        for (int i = 0; i < listCount; i++)
        {
            if (Read<int>(list, i * 12 + 8) == slot)
            {
                firstMaterial = Read<void *>(list, i * 12);
                thirdMaterial = Read<void *>(list, i * 12 + 4);
                break;
            }
        }
    }

    // the gun's own name, from its studiohdr_t ("weapons\v_rif_ak47.mdl")
    char gunName[65] = {};
    if (Readable(static_cast<const uint8_t *>(studioHdr) + 0x0C, 64))
    {
        memcpy(gunName, static_cast<const uint8_t *>(studioHdr) + 0x0C, 64);
    }

    // a placed sticker whose model the engine has: the model, no decal (not
    // one at the game's spot under the sticker being placed: that one is a
    // decal for the while, as the game's patch model comes back after; a
    // model made for it was not seen, 16 Oct 2026)
    if (s_menuForced && placement && !placing && !under && !placingOnThisItem && s_genModels && gunName[0] && slot >= 0
        && slot < kSlots)
    {
        char gunPath[300];
        ModelPathOf(gunName, gunPath, sizeof(gunPath));
        // (whether or not the engine has loaded it for a match: the panel
        // loads models itself, and kept models are only registered with the
        // engine in a match, so in the menus every placement was a decal on
        // the copy, under the game's patches, 16 Oct 2026)
        const GeneratedModel *made = GeneratedFor(gunPath, body, slot, *placement);
        if (made)
        {
            snprintf(s_menuModelPath[slot], sizeof(s_menuModelPath[slot]), "%s", made->path);
            // Its shading: the model's own bake, on a material of the
            // model's own. (The game's material is one per sticker, shared
            // by every slot that holds that sticker -- and, until now, the
            // model shown here was never given its bake at all: it drew with
            // the material's own, Valve's bake of the slot's stock spot, so
            // every placed sticker wore the grooves of where it would have
            // been, all alike -- the owner, 20 Oct 2026. With the game's shared
            // material, two models would set the one $aotexture in turn.)
            void *gameMaterial = s_fpThirdMaterial ? thirdMaterial : firstMaterial;
            if (gameMaterial)
            {
                void *own = MaterialForSpot(gameMaterial, made->key, 0, true);
                GeneratedModelAo(own, made->path, gunPath);
                s_menuModelMaterial[slot] = own != gameMaterial ? own : nullptr;
            }
            return;
        }
    }

    StockFrame frame{};
    const char *why = "no placement";
    bool ok = false;
    const Clock::time_point began = Clock::now();
    if (placement)
    {
        why = "no sticker material for the slot";
        if (firstMaterial && slot >= 0 && slot < kSlots)
        {
            const char *geometry = VFunc<const char *(__thiscall *)(void *, int)>(definition, s_vtStickerGeometry)(
                definition, slot);
            ok = StockFrameOf(nullptr, geometry, frame, why, static_cast<const uint8_t *>(studioHdr),
                static_cast<const float *>(bones));
        }
        if (!ok && s_menuForced && s_log)
        {
            Platform::Print("stickers: inspect slot %d: could not find where its patch sits (%s)\n", slot, why);
        }
    }

    if (s_menuForced)
    {
        // our copy of the inspect gun (PrepareInspect): only moved stickers
        if (!ok)
        {
            return;
        }
        if (slot >= 0 && slot < kSlots)
        {
            if (strcmp(s_menuFramesGun, gunName) != 0)
            {
                snprintf(s_menuFramesGun, sizeof(s_menuFramesGun), "%s", gunName);
                s_menuFramesValid = 0;
            }
            s_menuFrames[slot] = frame;
            s_menuFramesValid |= 1u << slot;
        }
    }
    else if (!ok)
    {
        // No patch (a world model with sticker_<slot> bones, whose decal is
        // what shows): move the game's own ray, as third person does.
        Vec gameStart = Read<Vec>(ray, 0);
        Vec into = Read<Vec>(ray, 16);
        Vec visualUp = *up; // straight to the renderer, so already the visual top
        bool move = placement && material && Normalize(into);
        if (move)
        {
            visualUp = Add(visualUp, Scale(into, -Dot(visualUp, into)));
            move = Normalize(visualUp);
        }
        if (!move)
        {
            addDecal(studioRender, handle, studioHdr, bones, ray, up, material, radius, body, noPokethru, maxLod,
                userData, flags);
            return;
        }
        const Vec right = Cross(visualUp, Scale(into, -1.0f));
        gameStart = Add(gameStart, Add(Scale(right, placement->across), Scale(visualUp, placement->up)));
        alignas(16) uint8_t moved[kRaySize];
        memcpy(moved, ray, kRaySize);
        memcpy(moved, &gameStart, sizeof(gameStart));
        const float turn = placement->rotate * 3.14159265f / 180.0f;
        const Vec movedUp = Add(Scale(visualUp, std::cos(turn)), Scale(right, std::sin(turn)));
        float half = radius * placement->size;
        half = half < 0.1f ? 0.1f : (half > 12.0f ? 12.0f : half);
        addDecal(studioRender, handle, studioHdr, bones, moved, &movedUp, material, half, body, noPokethru, maxLod,
            userData, flags);
        return;
    }

    // exactly as first person (PlaceFirstPerson)
    const float largestHalf = LargestStockHalf(definition, nullptr, static_cast<const uint8_t *>(studioHdr),
        static_cast<const float *>(bones));
    const float size = PlacedHalf(frame, *placement, largestHalf);
    if (placing)
    {
        // the editor grows the sticker no further than this
        std::lock_guard<std::mutex> lock(s_applyLock);
        if (s_apply.slot == slot && ItemId(item) == s_apply.itemId)
        {
            s_apply.sizeMax = ApplySizeMax(frame, largestHalf);
        }
    }
    const double shapeMs = MsSince(began);
    const Clock::time_point wrapping = Clock::now();
    const Wrap wrap = WrapFor(frame, *placement, size, gunName[0] ? gunName : nullptr, body, &MenuBone, bones, slot);
    const double wrapMs = MsSince(wrapping);
    const Vec centre = wrap.centre;
    const Vec decalUp = wrap.up;

    alignas(16) float wrapRay[kRaySize / 4] = {};
    memcpy(&wrapRay[0], &wrap.start, sizeof(wrap.start));
    memcpy(&wrapRay[4], &wrap.delta, sizeof(wrap.delta));
    reinterpret_cast<uint8_t *>(wrapRay)[68] = 1; // m_IsRay
    reinterpret_cast<uint8_t *>(wrapRay)[69] = 1; // m_IsSwept

    void *const gameMaterial = s_fpThirdMaterial ? thirdMaterial : firstMaterial;
    void *const wrapMaterial = MaterialForSpot(gameMaterial, wrap.key,
        BucketFor(s_inspectBudgets, gameMaterial, wrap.indices), s_menuForced && s_menuOwnMaterials /* a material of its own: the stacking */);
    BorderStickerTexture(wrapMaterial, s_menuForced);
    DecalBias(wrapMaterial);
    // Its shading: a placed sticker whose model exists takes the model's own
    // bake (the same picture, as the model is a projection too); a sticker
    // at its stock spot keeps its game material's own, Valve's bake of that
    // spot; the one being placed, and any other without a model yet, the
    // bake for its spot once the worker has it, flat meanwhile (PlacementAo;
    // the flattest stock slot's grooves before, 19 Oct 2026).
    {
        const GeneratedModel *made = !placing && !under ? FindGenerated(wrap.key) : nullptr;
        if (made)
        {
            GeneratedModelAo(wrapMaterial, made->path, wrap.key.model);
        }
        else if (under)
        {
            OriginalAo(wrapMaterial);
        }
        else
        {
            PlacementAo(wrapMaterial, wrap, s_menuForced && s_menuOwnMaterials && (!placing || settled));
        }
    }
    const Clock::time_point adding = Clock::now();
    if (s_menuForced)
    {
        // added after the game's pass, in stacking order (FlushMenuDecals)
        MenuDecal deferred = {};
        deferred.slot = slot;
        deferred.placing = placing;
        deferred.studioRender = studioRender;
        deferred.handle = handle;
        deferred.studioHdr = studioHdr;
        const int numBones = Readable(studioHdr, 0xA0) ? Read<int>(static_cast<const uint8_t *>(studioHdr), 0x9C) : 0;
        if (numBones > 0 && numBones <= 256 && Readable(bones, static_cast<size_t>(numBones) * 48))
        {
            deferred.bones.assign(static_cast<const uint8_t *>(bones), static_cast<const uint8_t *>(bones) + numBones * 48);
        }
        memcpy(deferred.ray, wrapRay, kRaySize);
        deferred.up = decalUp;
        deferred.material = wrapMaterial;
        deferred.size = size;
        deferred.body = body;
        deferred.noPokethru = s_tight ? 1 : noPokethru;
        deferred.maxLod = maxLod;
        deferred.userData = userData;
        deferred.flags = flags & ~kDecalFlagPlayerSpray;
        deferred.frame = frame;
        deferred.hasFrame = true;
        if (!deferred.bones.empty())
        {
            s_menuDeferred.push_back(std::move(deferred));
            s_menuWrapped |= 1u << slot;
        }

        // its model made here too (one a pass), so the apply view shows what
        // first person will, and a deploy finds it ready
        if (!placing && !under && s_genModels && !s_genOff && !s_menuGeneratedThisPass && !FindGenerated(wrap.key))
        {
            bool failedBefore = false;
            for (const AoCacheKey &failed : s_generationFailed)
            {
                if (memcmp(&failed, &wrap.key, sizeof(failed)) == 0)
                {
                    failedBefore = true;
                    break;
                }
            }
            const Spot *spot = s_snap && s_tight ? FindSpot(wrap.key) : nullptr;
            const bool ready = !(s_snap && s_tight) || (spot && !spot->pending);
            if (!failedBefore && ready)
            {
                s_menuGeneratedThisPass = true;
                const char *genWhy = "";
                const size_t failures = s_generationFailed.size();
                if (!GeneratePatchModel(wrap, *placement, size, body, &MenuBone, bones, spot ? &spot->normals : nullptr,
                        genWhy, GenFor::ApplyView))
                {
                    const bool thisSpotOnly = s_generationFailed.size() > failures;
                    Platform::Print("stickers: inspect slot %d: no model generated: %s; %s\n", slot + 1, genWhy,
                        thisSpotOnly ? "a decal for this one" : "none more this session");
                    s_genOff = !thisSpotOnly;
                }
            }
        }
    }
    else
    {
        ScopedDecalRules rules(size);
        addDecal(studioRender, handle, studioHdr, bones, wrapRay, &decalUp, wrapMaterial, size, body,
            s_tight ? 1 : noPokethru, maxLod, userData, flags & ~kDecalFlagPlayerSpray);
    }

    if (s_logAll)
    {
        Platform::Print("stickers: inspect slot %d at (%.2f %.2f %.2f) facing (%.2f %.2f %.2f), half-size %.2f%s"
            " [shape %.1f ms, wrap %.1f ms, decal %.1f ms]\n",
            slot, static_cast<double>(centre.x), static_cast<double>(centre.y), static_cast<double>(centre.z),
            static_cast<double>(wrap.out.x), static_cast<double>(wrap.out.y), static_cast<double>(wrap.out.z),
            static_cast<double>(size), wrap.snapped ? " (on the surface)" : "", shapeMs, wrapMs, MsSince(adding));
    }
}

void *s_menuPlaceDecal = reinterpret_cast<void *>(&MenuPlaceDecal);

// The deferred decals of the apply view, top first; then the grid, about the
// spot of the slot being placed on the item.
void FlushMenuDecals(void *item)
{
    std::vector<size_t> order(s_menuDeferred.size());
    for (size_t i = 0; i < order.size(); i++)
    {
        order[i] = i;
    }
    std::stable_sort(order.begin(), order.end(), [](size_t ia, size_t ib) {
        const MenuDecal &a = s_menuDeferred[ia], &b = s_menuDeferred[ib];
        if (a.placing != b.placing)
        {
            return a.placing; // the one being placed on top of all
        }
        return a.slot > b.slot; // then the later slots on top
    });
    for (size_t i : order)
    {
        const MenuDecal &d = s_menuDeferred[i];
        alignas(16) uint8_t ray[kRaySize];
        memcpy(ray, d.ray, kRaySize);
        const StudioAddDecalFn addDecal = VFunc<StudioAddDecalFn>(d.studioRender, kStudioAddDecal);
        ScopedDecalRules rules(d.size);
        addDecal(d.studioRender, d.handle, d.studioHdr, const_cast<uint8_t *>(d.bones.data()), ray, &d.up,
            d.material, d.size, d.body, d.noPokethru, d.maxLod, d.userData, d.flags);
    }
    // the axes, then the grid, last (so under them all), about the spot of
    // the slot being placed: from its own entry, or, on a pass that could
    // not draw it (its material not there yet), from the spot last seen for
    // the slot, with any entry's renderer arguments
    const MenuDecal *placing = nullptr;
    for (const MenuDecal &d : s_menuDeferred)
    {
        if (d.placing && d.hasFrame && !d.bones.empty())
        {
            placing = &d;
            break;
        }
    }
    const MenuDecal *with = placing;
    StockFrame frame = {};
    bool haveFrame = false;
    const char *gridWhy = "";
    if (placing)
    {
        frame = placing->frame;
        haveFrame = true;
    }
    else
    {
        int slot = -1;
        {
            std::lock_guard<std::mutex> lock(s_applyLock);
            if (s_apply.moved && item && ItemId(item) == s_apply.itemId)
            {
                slot = s_apply.slot;
            }
        }
        for (const MenuDecal &d : s_menuDeferred)
        {
            if (!d.bones.empty())
            {
                with = &d;
                break;
            }
        }
        if (slot >= 0 && slot < kSlots && (s_menuFramesValid & (1u << slot)) && with)
        {
            frame = s_menuFrames[slot];
            haveFrame = true;
        }
        if (slot >= 0)
        {
            gridWhy = !with ? "no decal to borrow the renderer from" : "the slot's spot not seen yet";
        }
    }
    void *grid = nullptr, *axes = nullptr;
    if (s_grid && haveFrame && with && GridMaterials(grid, axes))
    {
        const MenuDecal &d = *with;
        Vec up = Add(frame.up, Scale(frame.out, -Dot(frame.up, frame.out)));
        if (!Normalize(up))
        {
            up = frame.up;
        }
        const Vec start = Add(frame.centre, Scale(frame.out, kGridStart));
        const Vec delta = Scale(frame.out, -4.0f);
        alignas(16) float ray[kRaySize / 4] = {};
        memcpy(&ray[0], &start, sizeof(start));
        memcpy(&ray[4], &delta, sizeof(delta));
        reinterpret_cast<uint8_t *>(ray)[68] = 1; // m_IsRay
        reinterpret_cast<uint8_t *>(ray)[69] = 1; // m_IsSwept
        const StudioAddDecalFn addDecal = VFunc<StudioAddDecalFn>(d.studioRender, kStudioAddDecal);
        ScopedDecalRules rules(kGridDepth, kGridFacing, true);
        addDecal(d.studioRender, d.handle, d.studioHdr, const_cast<uint8_t *>(d.bones.data()), ray, &up, axes,
            kAxesHalf, d.body, d.noPokethru, d.maxLod, d.userData, d.flags);
        addDecal(d.studioRender, d.handle, d.studioHdr, const_cast<uint8_t *>(d.bones.data()), ray, &up, grid,
            kGridHalf, d.body, d.noPokethru, d.maxLod, d.userData, d.flags);
        static bool s_said;
        if (s_log && !s_said)
        {
            s_said = true;
            Platform::Print("stickers: grid: drawn (faces within %.0f degrees of the slot's direction, %.0f deep)%s\n",
                std::acos(kGridFacing) * 180.0 / 3.14159265, static_cast<double>(kGridDepth),
                placing ? "" : " -- from the slot's spot as last seen");
        }
    }
    else if (s_grid && s_logAll && !haveFrame && gridWhy[0])
    {
        Platform::Print("stickers: grid: not drawn this pass (%s)\n", gridWhy);
    }
    s_menuDeferred.clear();
}

// Stands in for IStudioRender::AddDecal: called with the renderer in ecx and
// its twelve arguments on the stack, which MenuPlaceDecal (fastcall, edx
// unused) takes and removes the same way. [esp+48h] here is [esp+14h] in the
// caller before it pushed them: the slot it is on (checked in ResolveMenu).
__declspec(naked) void MenuDecalThunk()
{
    __asm
    {
        mov dword ptr [s_menuItem], edi
        mov eax, dword ptr [esp + 48h]
        mov dword ptr [s_menuSlot], eax
        jmp dword ptr [s_menuPlaceDecal]
    }
}

// A model's name ("weapons\v_rif_ak47.mdl") from its handle.
const char *ModelName(uint32_t handle)
{
    if (!s_mdlCache || handle == 0xFFFF)
    {
        return "(none)";
    }
    const uint8_t *hdr = VFunc<const uint8_t *(__thiscall *)(void *, int)>(s_mdlCache, kMdlStudioHdr)(s_mdlCache,
        static_cast<int>(handle));
    return hdr && Readable(hdr + 0x0C, 64) ? reinterpret_cast<const char *>(hdr + 0x0C) : "(unreadable)";
}

uint16_t s_patchHandles[kSlots]; // filled in by AddPatch, for the scene PrepareInspect last set up
void *s_patchScene;


// Adds the patch as the game would, and notes which model it is, so
// AfterPatches can hide it (and the editor show it again).
int __fastcall AddPatch(void *scene, void *, const char *path, void *a, void *b, void *c, int d, int e)
{
    const int index = s_ogAddSceneModel(scene, nullptr, path, a, b, c, d, e);
    if (scene == s_patchScene && s_patchSlot >= 0 && s_patchSlot < kSlots && index >= 0
        && index < Read<int>(scene, 0x77C))
    {
        s_patchHandles[s_patchSlot] = Read<uint16_t>(Read<const uint8_t *>(scene, 0x770) + index * 36, 0x20);
        s_patchArgs[s_patchSlot] = { a, b, c, d, e, true };
    }
    return index;
}

void *s_addPatch = reinterpret_cast<void *>(&AddPatch);

// Stands in for the scene's "add a model" where the sticker patches are
// added: esi is the slot and edi the item there (checked in ResolveMenu).
__declspec(naked) void PatchThunk()
{
    __asm
    {
        mov dword ptr [s_patchItem], edi
        mov dword ptr [s_patchSlot], esi
        jmp dword ptr [s_addPatch]
    }
}

// --- the inspect view, part 2: a copy of the gun that carries the moved stickers
//
// The inspect gun is the scene's ROOT model, and only the scene's merged
// models can carry decals (the 1744-byte merged entries have a decal list at
// +40h; the root has none). So, just before the game adds the patches
// (ConfigureThunk, at its call to 0x10768B70), for an item with a placement:
//
//   1. the root model is added again as a merged model -- it bone-merges onto
//      the root, so it sits exactly on the visible gun;
//   2. it is given a $no_draw material of the game's own (kHiddenMaterials)
//      as its material override, so it draws nothing itself -- studiorender still
//      draws a model's decals under an override (DrawDecal never looks at it);
//   3. the game's own decal function (0x10768CD0) is called on it, with its
//      "sticker_a".."sticker_e" bone-name table pointed at a bone the gun has
//      for the length of that call. That function makes the copy's decal
//      list and bones and calls AddDecal per slot; MenuPlaceDecal, seeing
//      s_menuForced, wraps each slot with a placement from where its patch
//      sits and adds nothing for the others;
//   4. the game then adds the patches, and PatchThunk leaves off the wrapped ones.

using FindMergedFn = void *(__fastcall *)(void *scene, void *edx, int handle);           // ret 4
using SetOverrideFn = void(__fastcall *)(void *merged, void *edx, void *material);      // ret 4
constexpr int kMaterialVarNoDraw = 1 << 2;       // MATERIAL_VAR_NO_DRAW
// One of the game's own materials that is $no_draw (in pak01; checked when
// found). This build does not read loose material files: a .vmt of our own
// next to the game was not found (14 Oct 2026).
const char *const kHiddenMaterials[] = { "vgui/gfx/vgui/defaultweapon" };

FindMergedFn s_findMerged;
SetOverrideFn s_setOverride;
void *s_menuDecals;          // 0x10768CD0: edx item, ecx scene, [esp+4] model handle, caller pops
void *s_ogConfigure;         // 0x10768B70: ecx item, edx scene, [esp+4] a value passed on, caller pops
const char **s_boneTable;    // its "sticker_a".."sticker_e"
bool s_boneTablePatched;     // the decal function reads s_boneNames instead
void *s_materials;           // VMaterialSystem080

// cdecl stand-in for 0x10768CD0, which takes its first two in edx/ecx and
// leaves the third for the caller to pop (and keeps ebx, esi, edi, ebp).
__declspec(naked) void __cdecl CallMenuDecals(void * /*item*/, void * /*scene*/, int /*handle*/)
{
    __asm
    {
        push ebx
        push esi
        push edi
        mov edx, dword ptr [esp + 16]
        mov ecx, dword ptr [esp + 20]
        push dword ptr [esp + 24]
        call dword ptr [s_menuDecals]
        add esp, 4
        pop edi
        pop esi
        pop ebx
        ret
    }
}

// A material that draws nothing, for hiding the copy.
void *HiddenMaterial()
{
    static void *s_material;
    static bool s_tried;
    if (s_tried)
    {
        return s_material;
    }
    s_tried = true;
    if (!s_materials)
    {
        Platform::Print("stickers: inspect: no material system, moved stickers stay off the inspect view\n");
        return nullptr;
    }
    for (const char *name : kHiddenMaterials)
    {
        void *material = VFunc<FindMaterialFn>(s_materials, kFindMaterial)(s_materials, name, "Model textures",
            false, nullptr);
        if (!material || VFunc<bool(__thiscall *)(void *)>(material, kMaterialIsError)(material))
        {
            continue;
        }
        // never a material that would draw the copy (a second gun on top)
        if (!VFunc<bool(__thiscall *)(void *, int)>(material, kMaterialVarFlag)(material, kMaterialVarNoDraw))
        {
            Platform::Print("stickers: inspect: %s is not $no_draw, not used\n", name);
            continue;
        }
        VFunc<void(__thiscall *)(void *)>(material, kMaterialAddRef)(material);
        s_material = material;
        if (s_log)
        {
            Platform::Print("stickers: inspect: the copy draws with %s\n", name);
        }
        return material;
    }
    Platform::Print("stickers: inspect: no $no_draw material found, moved stickers stay off the inspect view\n");
    return nullptr;
}

// The copy of the gun in the apply view that carries the moved stickers
// draws nothing itself; its decals draw as before.
// what the copy wears: nothing (its decals draw as before)
void *CopyMaterial()
{
    return HiddenMaterial();
}

