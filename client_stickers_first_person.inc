// Part of client_stickers.cpp: First person. Placed stickers put on the gun in hand, and handed over to their
// generated models
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// True when the game's sticker model for a slot is one we generated.
bool AddonIsGenerated(void *addon)
{
    const char *name = EntityModelName(addon);
    return name && strstr(name, "/gen_") != nullptr;
}

// True when the material is a copy of ours (MaterialForSpot).
bool IsSpotMaterial(const void *material)
{
    for (const SpotMaterial &have : s_spotMaterials)
    {
        if (have.clone && have.clone == material)
        {
            return true;
        }
    }
    return false;
}

// The material the game draws a sticker model with (C_BaseAnimating's
// m_MaterialOverrides, a CMaterialReference: set as its Init does, the new
// one referenced and the old one let go). A generated model gets a material
// of its own this way, with its own bake on it: the game's is one per
// sticker, shared by every slot holding that sticker, and two models setting
// the one $aotexture in turn left one of them wearing the other's grooves
// (the owner's AK, slots 1 and 7 with the same holo, 20 Oct 2026).
constexpr uint32_t kMaterialRelease = 13 * 4; // IMaterial::DecrementReferenceCount
void SetAddonMaterial(void *addon, void *material)
{
    uint8_t *at = addon && s_offAttachMaterial ? static_cast<uint8_t *>(addon) + s_offAttachMaterial : nullptr;
    if (!at || !material || !Readable(material, 4) || !Writable(at, sizeof(void *)))
    {
        return;
    }
    void *was = Read<void *>(at, 0);
    if (was == material)
    {
        return;
    }
    VFunc<void(__thiscall *)(void *)>(material, kMaterialAddRef)(material);
    memcpy(at, &material, sizeof(material));
    if (was && Readable(was, 4))
    {
        VFunc<void(__thiscall *)(void *)>(was, kMaterialRelease)(was);
    }
}

// A few stickers a frame: ten at once was a frame dropped on every deploy
// (14 Oct 2026). The game's own sticker models are hidden at once and the
// decals follow over the next frames, while the gun is still swinging up.
constexpr int kDecalsPerFrame = 1; // ten frames at 144 Hz is 70 ms, inside the draw animation

const float *BindBonesOf(const char *gunPath, const uint8_t *&hdr, const char *&why);

// Places up to kDecalsPerFrame of the slots a viewmodel still has pending.
void PlacePendingSlots(void *viewmodel, void *item, VmSeen *seen, void *modelRender, int instance)
{
    void *definition = s_itemStaticData(item, nullptr);
    const uint8_t *list = Read<const uint8_t *>(item, s_offStickerList);
    const int listCount = Read<int>(item, s_offStickerCount);
    if (!definition || !list || listCount <= 0 || listCount > 16 || !Readable(list, static_cast<size_t>(listCount) * 12))
    {
        seen->pending = 0;
        return;
    }
    ItemPlacements fromItem;
    ReadItemPlacements(item, fromItem);

    const Clock::time_point began = Clock::now();
    void *renderable = static_cast<uint8_t *>(viewmodel) + 4;
    const float curtime = s_globalsPointer && *s_globalsPointer ? Read<float>(*s_globalsPointer, 0x10) : 0.0f;
    using SetupBonesFn = bool(__thiscall *)(void *, void *, int, int, float);
    VFunc<SetupBonesFn>(renderable, kRenderableSetupBones)(renderable, nullptr, -1, kBoneUsedByAnything, curtime);
    const int body = VFunc<int(__thiscall *)(void *)>(viewmodel, s_vtBody)(viewmodel);

    // A left-handed player's gun (cl_righthand 0) is drawn mirrored: the game
    // mirrors every bone through the view, so the bones read here are mirror
    // images, and worked out on them a sticker's "across" (up x out) runs the
    // other way along the gun -- every placed sticker landed mirrored, off the
    // gun or on the stock (21 Oct 2026, a left-handed player holding a
    // crafted AK). So such a gun is worked out on its bind pose, exactly as
    // ahead of time (PrewarmStep): the model made is the same one, kept
    // under the same name, and the game mirrors it with the gun as it does
    // its own sticker models. No decal meanwhile (a ray from the bind pose
    // would miss the gun as it is drawn): such a slot shows once its model is
    // made, a frame or so later, or at once when it was made ahead of time.
    const char *const gunName = EntityModelName(viewmodel);
    const uint8_t *bindHdr = nullptr;
    const float *bindBones = nullptr;
    {
        float probe[12] = {};
        s_getBoneTransform(viewmodel, nullptr, 0, probe);
        if (MatrixMirrored(probe))
        {
            const char *poseWhy = "no model name";
            if (gunName)
            {
                char gunPath[300];
                ModelPathOf(gunName, gunPath, sizeof(gunPath));
                bindBones = BindBonesOf(gunPath, bindHdr, poseWhy);
            }
            if (!bindBones || !s_genModels || s_genOff)
            {
                // the game's own sticker models stay hidden: better none than mirrored
                Platform::Print("stickers: first person: a left-handed gun's stickers not placed: %s\n",
                    !bindBones ? poseWhy : "no models are made");
                seen->pending = 0;
                return;
            }
            if (s_log)
            {
                Platform::Print("stickers: first person: the gun is left-handed (mirrored): placed on its bind pose\n");
            }
        }
    }
    const bool mirrored = bindBones != nullptr;
    GunBoneFn const boneOf = mirrored ? &MenuBone : &ViewmodelBone;
    void *const boneContext = mirrored ? const_cast<float *>(bindBones) : viewmodel;

    const double setupMs = MsSince(began);
    double shapeTotal = 0.0, wrapTotal = 0.0, materialTotal = 0.0, decalTotal = 0.0;
    double borderTotal = 0.0, biasTotal = 0.0, aoTotal = 0.0;
    const int setTextures = s_aoSetTextures, downloads = s_aoDownloads;
    const int clamped = s_borderClamped, records = s_borderRecords;
    int placed = 0;
    for (int slot = 0; slot < kSlots && placed < kDecalsPerFrame; slot++)
    {
        if (!(seen->pending & (1u << slot)))
        {
            continue;
        }
        seen->pending &= ~(1u << slot);

        void *firstMaterial = nullptr;
        void *thirdMaterial = nullptr;
        for (int i = 0; i < listCount; i++)
        {
            if (Read<int>(list, i * 12 + 8) == slot)
            {
                firstMaterial = Read<void *>(list, i * 12);
                thirdMaterial = Read<void *>(list, i * 12 + 4);
                break;
            }
        }
        Placement decoded;
        const Placement *placement = PlacementFor(slot, fromItem, decoded);
        if (!firstMaterial || !placement)
        {
            continue;
        }

        const char *geometry = VFunc<const char *(__thiscall *)(void *, int)>(definition, s_vtStickerGeometry)(
            definition, slot);
        StockFrame frame;
        const char *why = "";
        const Clock::time_point slotBegan = Clock::now();
        if (!(mirrored ? StockFrameOf(nullptr, geometry, frame, why, bindHdr, bindBones)
                       : StockFrameOf(viewmodel, geometry, frame, why)))
        {
            Platform::Print("stickers: first person slot %d: could not read %s: %s\n", slot, geometry ? geometry : "?",
                why);
            continue;
        }
        const double shapeMs = MsSince(slotBegan);

        const float size = PlacedHalf(frame, *placement, LargestStockHalf(definition, viewmodel));

        // a ray from just off the gun's surface, into the gun
        const Clock::time_point wrapping = Clock::now();
        const Wrap wrap = WrapFor(frame, *placement, size, gunName, body, boneOf, boneContext, slot);
        const double wrapMs = MsSince(wrapping);
        const Vec centre = wrap.centre;
        const Vec decalUp = wrap.up;
        alignas(16) float ray[kRaySize / 4] = {};
        memcpy(&ray[0], &wrap.start, sizeof(wrap.start));
        memcpy(&ray[4], &wrap.delta, sizeof(wrap.delta));
        reinterpret_cast<uint8_t *>(ray)[68] = 1; // m_IsRay
        reinterpret_cast<uint8_t *>(ray)[69] = 1; // m_IsSwept

        using AddDecalFn = void(__thiscall *)(void *, int, const void *, const Vec *, int, int, int, int, void *,
            float, float, void *, int);
        void *const gameMaterial = s_fpThirdMaterial ? thirdMaterial : firstMaterial;
        // a slot the game draws from a generated model: the model draws with
        // a material of its own (a copy of the game's, SetAddonMaterial),
        // which gets the model's own bake below -- the game's is shared by
        // every slot with that sticker (20 Oct 2026)
        void *const addon = EntityFromHandle(seen->slotAddon[slot]);
        const bool generatedAddon = AddonIsGenerated(addon);
        void *const wrapMaterial = generatedAddon ? MaterialForSpot(gameMaterial, wrap.key, 0, true)
                                                  : MaterialForSpot(gameMaterial, wrap.key,
                                                        BucketFor(s_firstPersonBudgets, gameMaterial, wrap.indices));
        if (generatedAddon && wrapMaterial != gameMaterial)
        {
            SetAddonMaterial(addon, wrapMaterial);
        }
        const Clock::time_point materials = Clock::now();
        BorderStickerTexture(wrapMaterial);
        borderTotal += MsSince(materials);
        const Clock::time_point biasing = Clock::now();
        if (generatedAddon && !s_genDecalFlag)
        {
            ClearDecalBias(wrapMaterial);
        }
        else
        {
            DecalBias(wrapMaterial);
        }
        biasTotal += MsSince(biasing);
        const Clock::time_point shading = Clock::now();
        // (a wrapped model gets no baked shading: the bake is of the
        // projection, which is not where a wrapped sticker's texels lie --
        // it showed as dark bands through the sticker, 16 Oct 2026)
        // (a generated model keeps the slot's own shading texture, Valve's: every
        // shading texture of ours drew the models dark in first person while the
        // stock slots were fine, 17 Oct 2026 -- a bake of the projection is wrong
        // for them anyway)
        if (generatedAddon)
        {
            const GeneratedModel *made = FindGenerated(wrap.key);
            GeneratedModelAo(wrapMaterial, made ? made->path : nullptr, wrap.key.model);
        }
        else if (!mirrored)
        {
            // the decal drawn until the model is ready: the bake for its spot
            // when the material is the spot's own, else flat -- never the
            // stock spot's grooves (PlacementAo)
            PlacementAo(wrapMaterial, wrap, s_spotMaterialsOwn);
        }
        aoTotal += MsSince(shading);
        const Clock::time_point adding = Clock::now();
        if (!generatedAddon && !mirrored)
        {
            ScopedDecalRules rules(size);
            VFunc<AddDecalFn>(modelRender, s_vtAddDecal)(modelRender, instance, ray, &decalUp, -1, body,
                s_tight ? 1 : 0, -1, wrapMaterial, size, size, nullptr, 0);
            seen->decals++;
        }
        placed++;
        if (s_genModels && !s_genOff && !generatedAddon && !FindGenerated(wrap.key))
        {
            // once the spot is complete (its smoothed normals and shading are
            // the worker's), or at once when spots are not kept
            const Spot *spot = s_snap && s_tight ? FindSpot(wrap.key) : nullptr;
            const bool ready = !(s_snap && s_tight) || (spot && !spot->pending);
            if (ready)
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
                const char *genWhy = "";
                const size_t failures = s_generationFailed.size();
                if (!failedBefore
                    && !GeneratePatchModel(wrap, *placement, size, body, boneOf, boneContext,
                        spot ? &spot->normals : nullptr, genWhy))
                {
                    const bool thisSpotOnly = s_generationFailed.size() > failures;
                    Platform::Print("stickers: slot %d: no model generated: %s; %s\n", slot + 1, genWhy,
                        thisSpotOnly ? "a decal for this one" : "none more this session");
                    s_genOff = !thisSpotOnly;
                }
            }
        }
        shapeTotal += shapeMs;
        wrapTotal += wrapMs;
        materialTotal += MsSince(materials) - MsSince(adding);
        decalTotal += MsSince(adding);

        if (s_logAll)
        {
            Platform::Print("stickers: first person slot %d at (%.2f %.2f %.2f) facing (%.2f %.2f %.2f), half-size %.2f%s"
                " [shape %.1f ms, wrap %.1f ms, decal %.1f ms]\n",
                slot, static_cast<double>(centre.x), static_cast<double>(centre.y), static_cast<double>(centre.z),
                static_cast<double>(wrap.out.x), static_cast<double>(wrap.out.y), static_cast<double>(wrap.out.z),
                static_cast<double>(size), wrap.snapped ? " (on the surface)" : "", shapeMs, wrapMs, MsSince(adding));
        }
    }
    if (s_log)
    {
        int left = 0;
        for (uint32_t bits = seen->pending; bits; bits &= bits - 1)
        {
            left++;
        }
        Platform::Print("stickers: first person: %d placed in %.1f ms (bones %.1f, shape %.1f, wrap %.1f, material %.1f: "
            "edges %.1f (last lookup %.1f + checks %.1f, last check %.2f, last quick pass %.2f; %d flags and %d records set), decal flag %.1f, shading %.1f with "
            "%d textures set and %d downloaded; decal %.1f), %d to come\n",
            placed, MsSince(began), setupMs, shapeTotal, wrapTotal, materialTotal, borderTotal, s_borderFindMs,
            s_borderChecksMs, s_borderValidateMs, s_borderFastMs, s_borderClamped - clamped, s_borderRecords - records, biasTotal, aoTotal,
            s_aoSetTextures - setTextures, s_aoDownloads - downloads, decalTotal, left);
    }
}

// Puts the stickers on the gun in your hands, only again when something changed.
void PlaceFirstPerson(void *viewmodel, void *item)
{
    void *modelRender = ModelRender();
    if (!modelRender || !item)
    {
        return;
    }

    const int addonCount = Read<int>(viewmodel, s_offVmStickerCount);
    const uint32_t *addons = Read<const uint32_t *>(viewmodel, s_offVmStickerList);
    if (addonCount < 0 || addonCount > kSlots + 2 || (addonCount && !Readable(addons, addonCount * 4)))
    {
        return;
    }

    VmSeen *seen = SeenViewmodel(viewmodel);
    if (!seen)
    {
        return;
    }

    using HasDecalsFn = bool(__thiscall *)(void *, int);
    const char *reason = "new sticker models";
    if (seen->count == addonCount && !memcmp(seen->addons, addons, addonCount * sizeof(uint32_t)))
    {
        reason = "our decals were gone";
        // Nothing new from the game. Our decals are still there unless the
        // viewmodel's model instance was replaced (it is when the model
        // changes, which can come a moment after the stickers were made).
        if (seen->instance < 0)
        {
            return;
        }
        const int now = Read<uint16_t>(viewmodel, s_offInstance);
        if (now == seen->instance
            && (seen->decals == 0 || VFunc<HasDecalsFn>(modelRender, s_vtRemoveAllDecals + 4)(modelRender, now)))
        {
            if (seen->pending)
            {
                PlacePendingSlots(viewmodel, item, seen, modelRender, now);
            }
            return;
        }
    }

    if (seen->count > 0)
    {
        ForgetHidden(seen->addons, seen->count);
    }
    seen->count = addonCount;
    memcpy(seen->addons, addons, addonCount * sizeof(uint32_t));
    seen->instance = -1;
    seen->pending = 0;
    seen->decals = 0;
    ItemPlacements fromItem;
    const bool itemHasPlacement = ReadItemPlacements(item, fromItem);
    if (!addonCount || (!AnyPlacement() && !itemHasPlacement))
    {
        return;
    }

    void *definition = s_itemStaticData(item, nullptr);
    if (!definition)
    {
        return;
    }
    const int slots = VFunc<int(__thiscall *)(void *)>(definition, s_vtNumStickerSlots)(definition);

    const uint8_t *list = Read<const uint8_t *>(item, s_offStickerList);
    const int listCount = Read<int>(item, s_offStickerCount);
    if (!list || listCount <= 0 || listCount > 16 || !Readable(list, static_cast<size_t>(listCount) * 12))
    {
        return;
    }

    // what AddStudioMaterialDecal would do to make sure there is an instance
    void *renderable = static_cast<uint8_t *>(viewmodel) + 4;
    VFunc<void(__thiscall *)(void *)>(renderable, s_vtCreateInstance)(renderable);
    const int instance = Read<uint16_t>(viewmodel, s_offInstance);
    if (instance == 0xFFFF)
    {
        return;
    }

    using RemoveAllFn = void(__thiscall *)(void *, int);
    VFunc<RemoveAllFn>(modelRender, s_vtRemoveAllDecals)(modelRender, instance);
    s_firstPersonBudgets.clear();

    // the same walk AddViewmodelStickers does: a slot with a first-person
    // material got the next model in the list. Each with a placement is
    // hidden now and placed over the next frames.
    int next = 0;
    for (int slot = 0; slot < slots && slot < kSlots && next < addonCount; slot++)
    {
        void *firstMaterial = nullptr;
        for (int i = 0; i < listCount; i++)
        {
            if (Read<int>(list, i * 12 + 8) == slot)
            {
                firstMaterial = Read<void *>(list, i * 12);
                break;
            }
        }
        if (!firstMaterial)
        {
            continue;
        }
        const uint32_t handle = addons[next++];
        void *addon = EntityFromHandle(handle);
        Placement decoded;
        if (!addon || !PlacementFor(slot, fromItem, decoded))
        {
            continue;
        }
        void *wearing = Readable(static_cast<uint8_t *>(addon) + s_offAttachMaterial, 4)
            ? Read<void *>(addon, s_offAttachMaterial) : nullptr;
        if (wearing != firstMaterial && !IsSpotMaterial(wearing)) // (ours: given a generated model, SetAddonMaterial)
        {
            Platform::Print("stickers: first person slot %d: the game's sticker model is not the one expected\n", slot);
            continue;
        }
        if (!AddonIsGenerated(addon)) // else drawn by the game from the model made for it
        {
            HideAddon(addon);
        }
        else
        {
            HookAddonDraw(addon); // its draws counted
        }
        seen->slotAddon[slot] = handle;
        seen->pending |= 1u << slot;
    }
    if (!seen->pending)
    {
        return;
    }
    if (s_log)
    {
        Platform::Print("stickers: first person: placing (%s; the game's own sticker models took %.1f ms this frame)\n",
            reason, s_gameStickerMs);
    }

    // looked after every frame from now on (see the top of this function)
    seen->instance = instance;
    PlacePendingSlots(viewmodel, item, seen, modelRender, instance);
}

void RedoFirstPerson();

// A moment after models were generated, and once the engine has them all
// loaded, the game's sticker models are taken away so that it makes them
// again, now from ours (GeometryHook): decals first, models from then on.
void HandOffToGenerated()
{
    GC_ZONE("gc.stickers.HandOff"); // profiling build only
    if (!s_handOffWanted)
    {
        return;
    }
    if (!LevelLoaded())
    {
        // in the menus the engine has no model for them yet (registered
        // once a level loads); the apply view draws them from their files,
        // so it is only drawn again -- which also makes the next one, as
        // the view makes one a pass (a craft opened with four placed got
        // one model and three projected decals, 16 Oct 2026)
        s_handOffWanted = false;
        s_inspectDirty = true;
        return;
    }
    if (Clock::now() < s_handOffAt)
    {
        return;
    }
    // the gun in hand, whose models are waited for; the rest are only nudged
    char gunPath[300] = {};
    if (!s_viewmodels.empty())
    {
        void *viewmodel = EntityFromHandle(s_viewmodels[0].viewmodel);
        const char *gunModel = viewmodel ? EntityModelName(viewmodel) : nullptr;
        if (gunModel)
        {
            ModelPathOf(gunModel, gunPath, sizeof(gunPath));
        }
    }
    bool waiting = false;
    for (GeneratedModel &g : s_generated)
    {
        int type = -1;
        if (GeneratedModelReady(g.modelIndex, type))
        {
            continue;
        }
        NudgeGeneratedModel(g);
        if (!gunPath[0] || _stricmp(g.key.model, gunPath) == 0)
        {
            waiting = true;
        }
    }
    if (waiting)
    {
        s_handOffAt = Clock::now() + std::chrono::milliseconds{ 300 }; // not yet: looked at again
        return;
    }
    s_handOffWanted = false;
    s_inspectDirty = true; // an open apply view shows them too
    if (s_viewmodels.empty())
    {
        return;
    }
    if (s_log)
    {
        Platform::Print("stickers: first person: generated models ready; the game's sticker models made again\n");
    }
    RedoFirstPerson();
}

