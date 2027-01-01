// Part of client_stickers.cpp: The charm added to the gun in hand, and the AddViewmodelStickers thunk that
// starts it all
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
int CharmExtras(void *viewmodel, void *item, void *definition, void **materials, const char **paths, int room, bool &waiting)
{
    waiting = false;
    if (s_charmFirstDraw && s_charmThird)
    {
        return 0; // drawn after the gun instead (CharmDrawAfter), where it swings
    }
    CharmOnItem charm;
    if (!s_genModels || s_genOff || !viewmodel || !item || !definition || !CharmOf(item, charm))
    {
        return 0;
    }
    const std::shared_ptr<const CharmMesh> mesh = CharmMeshOf(charm.id);
    if (!mesh || mesh->parts.empty() || static_cast<int>(mesh->parts.size()) > room)
    {
        return 0;
    }
    const int slots = s_ogSlotCount ? s_ogSlotCount(definition) : 0;
    if (slots <= 0)
    {
        return 0; // a gun with no sticker slots (a knife) takes no charm either
    }
    CharmPlacement::Value where = charm.where;
    if (where.anchor >= slots)
    {
        where.anchor = 0;
    }
    const char *gunModel = EntityModelName(viewmodel);
    if (!gunModel)
    {
        return 0;
    }
    char gunPath[300];
    ModelPathOf(gunModel, gunPath, sizeof(gunPath));
    const int body = VFunc<int(__thiscall *)(void *)>(viewmodel, s_vtBody)(viewmodel);
    const bool log = s_charmFileLog || s_log;
    const uint64_t queueKey = CharmQueueKey(ItemId(item), charm, gunPath, body);

    // asked every frame: what was ready a moment ago is handed back as it was
    static uint64_t s_readyKey;
    static int s_readyCount;
    static void *s_readyMaterials[kCharmMaxParts];
    static char s_readyPaths[kCharmMaxParts][128];
    static Clock::time_point s_readyAt;
    if (queueKey == s_readyKey && s_readyCount > 0 && s_readyCount <= room && Clock::now() < s_readyAt + std::chrono::seconds{ 1 })
    {
        for (int e = 0; e < s_readyCount; e++)
        {
            materials[e] = s_readyMaterials[e];
            paths[e] = s_readyPaths[e];
        }
        return s_readyCount;
    }

    // every part's model, by its spot
    AoCacheKey keys[kCharmMaxParts] = {};
    const int parts = static_cast<int>(mesh->parts.size());
    int ready = 0;
    bool anyFailed = false;
    for (int p = 0; p < parts && p < kCharmMaxParts; p++)
    {
        AoCacheKey &key = keys[p];
        snprintf(key.model, sizeof(key.model), "%s", gunPath);
        key.body = body;
        key.slot = kCharmKeySlot + where.anchor * 8 + p;
        key.across = where.across;
        key.up = where.up;
        key.rotate = where.rotate;
        key.size = static_cast<float>(charm.id * 1000 + (kCharmMeshVersion * 2 + (s_charmSwing ? 1 : 0)) * 10)
            + std::round((where.out - 0.2f) * 10.0f);
        if (CharmFailed(key))
        {
            anyFailed = true;
            continue;
        }
        const GeneratedModel *made = FindGenerated(key);
        int type = -1;
        if (made && GeneratedModelReady(made->modelIndex, type))
        {
            ready++;
        }
        else if (made)
        {
            NudgeGeneratedModel(*const_cast<GeneratedModel *>(made));
        }
    }
    if (anyFailed)
    {
        return 0; // said when it failed
    }
    if (ready == parts)
    {
        // the materials (a slab's sticker can have none: that part is left out)
        int extras = 0;
        for (int p = 0; p < parts && extras < room; p++)
        {
            void *material = CharmMaterial(mesh->parts[static_cast<size_t>(p)], charm.sticker);
            const GeneratedModel *made = FindGenerated(keys[p]);
            if (!material || !made)
            {
                continue;
            }
            materials[extras] = material;
            snprintf(s_readyPaths[extras], sizeof(s_readyPaths[extras]), "%s", made->path);
            s_readyMaterials[extras] = material;
            paths[extras] = s_readyPaths[extras];
            extras++;
        }
        s_readyKey = queueKey;
        s_readyCount = extras;
        s_readyAt = Clock::now();
        CharmSwingSet(viewmodel, mesh, s_readyPaths, extras);
        const uint64_t itemId = ItemId(item);
        if (log && s_charmSaidFor != itemId + charm.id)
        {
            s_charmSaidFor = itemId + charm.id;
            Platform::Print("charms: charm %u on %s, %d part(s) drawn from slot %d's spot\n", charm.id, gunPath, extras,
                where.anchor + 1);
        }
        return extras;
    }

    // not made yet: asked for (once for this item, spot and gun; again after a while if nothing came)
    waiting = true;
    const Clock::time_point now = Clock::now();
    if (queueKey == s_charmQueuedFor && now < s_charmQueuedAt + std::chrono::seconds{ 10 })
    {
        return 0;
    }
    s_charmQueuedFor = queueKey;
    s_charmQueuedAt = now;

    // the slot's own spot on the gun as it is posed now (a left-handed gun: its bind pose, as PlacePendingSlots does)
    void *renderable = static_cast<uint8_t *>(viewmodel) + 4;
    const float curtime = s_globalsPointer && *s_globalsPointer ? Read<float>(*s_globalsPointer, 0x10) : 0.0f;
    using SetupBonesFn = bool(__thiscall *)(void *, void *, int, int, float);
    VFunc<SetupBonesFn>(renderable, kRenderableSetupBones)(renderable, nullptr, -1, kBoneUsedByAnything, curtime);
    const uint8_t *bindHdr = nullptr;
    const float *bindBones = nullptr;
    const char *why = "";
    {
        float probe[12] = {};
        s_getBoneTransform(viewmodel, nullptr, 0, probe);
        if (MatrixMirrored(probe))
        {
            bindBones = BindBonesOf(gunPath, bindHdr, why);
            if (!bindBones)
            {
                Platform::Print("charms: a left-handed gun's charm not made: %s\n", why);
                waiting = false;
                return 0;
            }
        }
    }
    const char *geometry = s_ogGeometry ? s_ogGeometry(definition, where.anchor)
                                        : VFunc<const char *(__thiscall *)(void *, int)>(definition, s_vtStickerGeometry)(
                                              definition, where.anchor);
    StockFrame frame;
    if (!(bindBones ? StockFrameOf(nullptr, geometry, frame, why, bindHdr, bindBones)
                    : StockFrameOf(viewmodel, geometry, frame, why)))
    {
        Platform::Print("charms: slot %d's spot could not be read (%s): %s\n", where.anchor + 1, geometry ? geometry : "?", why);
        waiting = false;
        return 0;
    }
    const Vec across = Cross(frame.up, frame.out);
    const Vec centre = Add(frame.centre, Add(Scale(across, where.across), Scale(frame.up, where.up)));
    GunBoneFn const boneOf = bindBones ? &MenuBone : &ViewmodelBone;
    void *const boneContext = bindBones ? const_cast<float *>(bindBones) : viewmodel;
    for (int p = 0; p < parts && p < kCharmMaxParts; p++)
    {
        const GeneratedModel *made = FindGenerated(keys[p]);
        if (made)
        {
            continue;
        }
        if (!GenerateCharmPart(keys[p], mesh, p, centre, frame.out, frame.up, where, body, boneOf, boneContext, why))
        {
            Platform::Print("charms: charm %u part %d could not be made: %s\n", charm.id, p + 1, why);
            s_generationFailed.push_back(keys[p]);
            waiting = false;
            return 0;
        }
    }
    if (log)
    {
        Platform::Print("charms: charm %u for %s being made (%d part(s), slot %d's spot, across %.2f, up %.2f)\n", charm.id,
            gunPath, parts, where.anchor + 1, static_cast<double>(where.across), static_cast<double>(where.up));
    }
    return 0;
}

uint64_t s_fpItemId; // the item whose stickers first person made last (the gun in hand, or the one spectated)
void *s_fpItem;       // ...that item itself (7 Dec 2026: its charm drawn on the viewmodel, CharmThirdUpdate)
uint32_t s_fpViewmodel = 0xFFFFFFFF; // ...and the viewmodel it is on (handle)

// Runs when the game puts stickers on the gun in your hands: adds ours and the
// charm.
void __fastcall ViewmodelStickersThunk(void *viewmodel, void *, void *item, int weaponId)
{
    GC_ZONE("gc.stickers.ViewmodelPatch"); // profiling build only
    const Clock::time_point began = Clock::now();
    s_fpItemId = item ? ItemId(item) : 0;
    s_fpItem = item;
    s_fpViewmodel = viewmodel ? HandleOf(viewmodel) : 0xFFFFFFFF;
    CharmNoteItem(item, nullptr);
    s_swappedSlots = 0;
    if (s_genModels && viewmodel && item && !s_generated.empty() && HookGeometry(s_itemStaticData(item, nullptr)))
    {
        ReadItemPlacements(item, s_addonFromItem);
        s_addonViewmodel = viewmodel;
    }
    OverlayBegin(viewmodel, item); // a CS2-mesh skin's overlay: one slot more, for this call only
    s_ogAddVmStickers(viewmodel, nullptr, item, weaponId);
    OverlayEnd(viewmodel);
    s_addonViewmodel = nullptr;
    s_gameStickerMs = MsSince(began);
    s_frameCost.stickers += s_gameStickerMs;
    if (s_swappedSlots && s_log)
    {
        Platform::Print("stickers: first person: %d of the game's sticker models are generated ones\n", s_swappedSlots);
    }
    s_inMatchUntil = began + std::chrono::seconds{ 1 };
    if (viewmodel && s_firstPerson)
    {
        PlaceFirstPerson(viewmodel, item);
    }
}

// Takes the game's first-person stickers away, so that it makes them again on
// the next frame and PlaceFirstPerson sees the new placement.
void RedoFirstPerson()
{
    for (const VmSeen &seen : s_viewmodels)
    {
        void *viewmodel = EntityFromHandle(seen.viewmodel);
        if (viewmodel)
        {
            s_removeVmStickers(viewmodel, nullptr);
        }
    }
    s_viewmodels.clear();
    s_hiddenAddons.clear();
}

