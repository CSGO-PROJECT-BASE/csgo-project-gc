// Part of client_stickers.cpp: Getting the inspect view ready each time, CS2 overlays in it, and finding its
// code
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// The held view turns about the item's centre: written to the camera preset
// in use (the panel copies it to the renderer every frame) and the renderer.
void CentreView()
{
    if (!s_inspect.centreKnown || s_inspect.pivotSet || !Readable(s_heldRenderer, 0x3DC))
    {
        return;
    }
    s_inspect.pivotSet = true;
    const Vec centre = s_inspect.centre;
    Vec was = {};
    bool written = false;
    uint8_t *presets = Read<uint8_t *>(s_heldRenderer, 0x3C4);
    const int presetCount = Read<int>(s_heldRenderer, 0x3D0);
    const int preset = Read<int>(s_heldRenderer, 0x3D8);
    int bone = -1;
    if (presets && preset >= 0 && preset < presetCount && presetCount < 64 && Writable(presets + preset * 56, 56))
    {
        uint8_t *entry = presets + preset * 56;
        was = Read<Vec>(entry, kPresetPivot);
        bone = Read<int>(entry, kPresetPivotBone);
        memcpy(entry + kPresetPivot, &centre, sizeof(centre));
        memcpy(entry + kPresetPivotGiven, &centre, sizeof(centre));
        if (bone >= 0)
        {
            const int none = -1; // else the pivot is taken from that bone again every frame
            memcpy(entry + kPresetPivotBone, &none, sizeof(none));
        }
        written = true;
    }
    if (Writable(s_heldRenderer + kRendererPivot, 48))
    {
        float *pivot = reinterpret_cast<float *>(s_heldRenderer + kRendererPivot);
        if (!written)
        {
            was = { pivot[3], pivot[7], pivot[11] };
        }
        pivot[3] = centre.x;
        pivot[7] = centre.y;
        pivot[11] = centre.z;
        written = true;
    }
    s_heldRenderer[kRendererChanged] = 1;
    if (s_log || !written)
    {
        Platform::Print(written ? "stickers: inspect: turning about the item's centre (%.2f %.2f %.2f); the view's pivot was "
                                  "(%.2f %.2f %.2f)%s\n"
                                : "stickers: inspect: the view's pivot could not be written; it turns about the view's own\n",
            static_cast<double>(centre.x), static_cast<double>(centre.y), static_cast<double>(centre.z),
            static_cast<double>(was.x), static_cast<double>(was.y), static_cast<double>(was.z),
            bone >= 0 ? " (from a bone)" : "");
    }
}

// Called every frame (Update): applies a change to the open inspect view, and
// lets go of the renderer once inspect has closed.
void RefreshInspect()
{
    GC_ZONE("gc.stickers.RefreshInspect"); // profiling build only
    const auto now = Clock::now();
    while (!s_retiredLists.empty() && now - s_retiredLists.front().when > std::chrono::seconds{ 1 })
    {
        void **studioRender = s_studioRenderGlobal ? *s_studioRenderGlobal : nullptr;
        if (studioRender && s_retiredLists.front().handle)
        {
            VFunc<void(__thiscall *)(void *, uint32_t)>(studioRender, kStudioDestroyDecalList)(studioRender,
                s_retiredLists.front().handle);
        }
        s_retiredLists.erase(s_retiredLists.begin());
    }

    if (!s_heldRenderer)
    {
        RemoveWheelHook();
        s_centreWanted = false;
        return;
    }
    if (!InspectOpen())
    {
        if (s_log)
        {
            Platform::Print("stickers: inspect: closed\n");
        }
        RemoveWheelHook();
        ReleaseRenderer();
        s_centreWanted = false;
        return;
    }
    // zooming and turning, in the inventory's inspect view and the apply-
    // sticker view both (the latter keeps its own camera, which looks at the
    // slot; only the item's turning is freed) -- only in a view the mouse may
    // turn (mode 1) showing a gun or a knife (freeView: not the main menu's
    // character, which is mode 1 too, nor gloves -- the owner, 20 Oct 2026), and
    // not while playing: the menus' inspect view stays held behind a match,
    // and the wheel changing weapons zoomed it (14 Oct 2026)
    if (MouseTurnsView() && s_inspect.freeView && now >= s_inMatchUntil)
    {
        InstallWheelHook();
        ZoomInspect();
        TurnInspect();
    }
    else
    {
        RemoveWheelHook();
    }
    // ... and turned about the item's own centre, once that has been measured
    // from the bones the panel draws it with (MeasureCentre)
    if (s_inspect.freeView && !s_inspect.centreKnown && !s_inspect.centreFailed && !HookStudioRender())
    {
        s_inspect.centreFailed = true;
    }
    if (s_inspect.freeView && !s_inspect.centreKnown && !s_inspect.centreFailed
        && now - s_heldSince > std::chrono::seconds{ 3 })
    {
        s_inspect.centreFailed = true; // its draw never came: the view keeps its own pivot
        Platform::Print("stickers: inspect: the item's draw was not seen in 3 s (%u cameras set, the root drawn %u times "
                        "by others), so its centre is not known; it turns about the view's own pivot\n",
            s_viewsSet, s_itemDraws);
    }
    if (!s_centreWanted)
    {
        s_viewsSet = 0;
        s_itemDraws = 0;
    }
    s_centreWanted = s_inspect.freeView && !s_inspect.centreKnown && !s_inspect.centreFailed;
    if (s_inspect.freeView && now >= s_inMatchUntil)
    {
        CentreView();
    }
    // A moved sticker's patch stays hidden: the game sets a sticker's patch
    // material again once it has finished making it (just after a preview
    // appears), which brought a second copy back at the game's spot.
    void *hidden = HiddenMaterial();
    bool rehidden = false;
    for (int slot = 0; hidden && slot < kSlots; slot++)
    {
        if (!(s_menuWrapped & (1u << slot)) || s_patchHandles[slot] == 0xFFFF)
        {
            continue;
        }
        void *patch = s_findMerged(s_inspect.scene, nullptr, s_patchHandles[slot]);
        void *wearing = patch ? Read<void *>(patch, 0x30) : nullptr;
        if (patch && wearing != hidden)
        {
            if (wearing)
            {
                s_patchMaterial[slot] = wearing;
            }
            s_setOverride(patch, nullptr, hidden);
            rehidden = true;
        }
    }
    if (rehidden)
    {
        s_heldRenderer[kRendererChanged] = 1;
    }

    // The sticker being placed has been moved but is not drawn yet (its
    // material was not ready): try again, a few times a second.
    {
        std::lock_guard<std::mutex> lock(s_applyLock);
        if (s_apply.moved && s_apply.slot >= 0 && s_apply.slot < kSlots && !(s_menuWrapped & (1u << s_apply.slot))
            && now >= s_nextRefresh + std::chrono::milliseconds{ 200 })
        {
            s_inspectDirty = true;
        }
    }

    if (!s_inspectDirty || now < s_nextRefresh || s_inspect.copy == 0xFFFF)
    {
        return;
    }
    s_inspectDirty = false;
    s_nextRefresh = now + std::chrono::milliseconds{ 40 };

    void *merged = s_findMerged(s_inspect.scene, nullptr, s_inspect.copy);
    if (!merged)
    {
        return;
    }
    const uint32_t old = Read<uint32_t>(merged, 0x40);
    ApplyCopyDecals(s_inspect.item, s_inspect.scene, s_inspect.copy);
    if (old && old != Read<uint32_t>(merged, 0x40))
    {
        s_retiredLists.push_back({ old, now });
    }
    // the copy's own look: nothing
    if (void *wear = CopyMaterial())
    {
        if (Read<void *>(merged, 0x30) != wear)
        {
            s_setOverride(merged, nullptr, wear);
        }
    }
    AfterPatches();
    s_heldRenderer[kRendererChanged] = 1; // the panel draws the gun again
}

// A CS2-mesh skin's overlay (cs2_overlay_model) in the inventory's inspect
// view (26 Oct 2026): merged into the scene over the first-person gun the way
// the moved-sticker copy is, with its material as the override, and the
// gun's body (the USP-S silencer). Only where the root is the v_ model: the
// overlay is built on the v_ skeleton, so it would sit nowhere on a w_ root.
// (6 Nov 2026: "make any masks or special effect for cs2 skins show in
// inventory inspect as well": the CS2-mesh guns' roots are named with '/',
// which the v_ check did not take, so no overlay ever reached inspect.)
void InspectOverlay(void *item, void *scene, int passOn)
{
    OverlayDef *overlay = OverlayFor(item);
    if (!overlay || !s_ogAddSceneModel || !s_findMerged || !s_setOverride || !OverlayMaterial(*overlay))
    {
        return;
    }
    const uint16_t root = Read<uint16_t>(scene, 0x83C);
    const char *rootName = ModelName(root);
    char lower[65] = {};
    for (int i = 0; i < 64 && rootName[i]; i++)
    {
        // either separator: the CS2-mesh guns' models are named with '/' (weapons/v_rif_galilar_cs2.mdl), the
        // stock guns' with '\\' -- the '\\' alone kept every CS2 overlay off the inspect view (6 Nov 2026)
        lower[i] = rootName[i] == '/' ? '\\' : static_cast<char>(tolower(static_cast<unsigned char>(rootName[i])));
    }
    if (root == 0xFFFF || !strstr(lower, "weapons\\v_"))
    {
        if (s_log)
        {
            Platform::Print("overlays: inspect: paint kit %u: the view's gun is %s, not a first-person model; no overlay\n",
                overlay->paintKit, root == 0xFFFF ? "(none)" : rootName);
        }
        return;
    }
    const int index = s_ogAddSceneModel(scene, nullptr, overlay->model.c_str(), nullptr, nullptr, nullptr, 0, passOn);
    const uint8_t *models = Read<const uint8_t *>(scene, 0x770);
    if (index < 0 || index >= Read<int>(scene, 0x77C) || !Readable(models + index * 36, 36))
    {
        Platform::Print("overlays: inspect: the scene would not take %s\n", overlay->model.c_str());
        return;
    }
    const uint16_t handle = Read<uint16_t>(models + index * 36, 0x20);
    void *merged = handle != 0xFFFF ? s_findMerged(scene, nullptr, handle) : nullptr;
    if (!merged)
    {
        Platform::Print("overlays: inspect: %s did not merge\n", overlay->model.c_str());
        return;
    }
    s_setOverride(merged, nullptr, overlay->found);
    // the gun's body (bodygroups) onto it
    uint8_t *entries = Read<uint8_t *>(scene, kSceneMerged);
    const int count = Read<int>(scene, kSceneMergedCount);
    if (entries && count > 0 && count <= 256 && Readable(entries, static_cast<size_t>(count) * kMergedSize))
    {
        int body = 0;
        for (int i = 0; i < count; i++)
        {
            if (Read<uint16_t>(entries + static_cast<size_t>(i) * kMergedSize, 0x3C) == root)
            {
                body = Read<int>(entries + static_cast<size_t>(i) * kMergedSize, 0x50);
            }
        }
        for (int i = 0; i < count; i++)
        {
            if (Read<uint16_t>(entries + static_cast<size_t>(i) * kMergedSize, 0x3C) == handle)
            {
                *reinterpret_cast<int *>(entries + static_cast<size_t>(i) * kMergedSize + 0x50) = body;
            }
        }
    }
    if (s_log)
    {
        Platform::Print("overlays: inspect: %s over %s (handle %x)\n", overlay->model.c_str(), rootName, handle);
    }
}

// Gets the inspect view ready for a gun with stickers.
void __cdecl PrepareInspect(void *item, void *scene, int passOn, void *panel)
{
    if (!item || !scene || !Readable(scene, 0x840))
    {
        return;
    }
    InspectOverlay(item, scene, passOn);

    // only a gun with stickers on it. (Its list of sticker materials is
    // empty when the inventory's inspect view is set up -- the game makes
    // them later -- so the item's own sticker attributes are asked as well:
    // without that the inventory's inspect was never held, 14 Oct 2026.)
    void *definition = s_itemStaticData(item, nullptr);
    const int stickerCount = Read<int>(item, s_offStickerCount);
    ItemPlacements fromItem;
    uint32_t stickers = 0;
    const bool itemHasPlacement = ReadItemPlacements(item, fromItem, &stickers);
    if (!definition || (stickerCount <= 0 && !stickers)
        || VFunc<int(__thiscall *)(void *)>(definition, s_vtNumStickerSlots)(definition) <= 0)
    {
        // Nothing to copy, but the view is still held, for turning and zooming
        // (knives, gloves, a gun without stickers) -- unless its renderer is
        // the one held already: the inventory's inspect view sets up a second
        // item with no stickers right after the gun (15:47:14, 14 Oct 2026),
        // and letting the gun's view go for it lost the stickers every time.
        // (That second item is in a panel of its own, with its own renderer,
        // so "not the one held" was not enough: a view taken hold of in the
        // last two seconds is kept. An older one -- the main menu's display,
        // held at start-up -- gives way to a knife's inspect view.)
        uint8_t *renderer = panel ? Read<uint8_t *>(panel, kPanelRenderer) : nullptr;
        const int sceneIndex = panel ? Read<int>(panel, kPanelSceneIndex) : -1;
        const auto now = Clock::now();
        const bool justHeld = InspectOpen() && now - s_heldSince < std::chrono::seconds{ 2 };
        const uint16_t root = Read<uint16_t>(scene, 0x83C);
        const char *rootName = ModelName(root);
        if (renderer && renderer != s_heldRenderer && !justHeld && Readable(renderer, kRendererChanged + 1)
            && sceneIndex >= 0 && sceneIndex < Read<int>(renderer, 0x14)
            && Read<uint8_t *>(renderer, 8) + sceneIndex * kSceneSize == scene)
        {
            ReleaseRenderer();
            s_heldSince = now;
            InterlockedIncrement(reinterpret_cast<volatile LONG *>(renderer + 4));
            s_heldRenderer = renderer;
            s_inspect.scene = scene;
            s_inspect.panel = panel;
            s_inspect.item = item;
            s_inspect.copy = 0xFFFF;
            s_inspect.freeView = FreeViewRoot(rootName, &s_inspect.itemIsRoot);
            s_inspect.rootHdr = root != 0xFFFF
                ? VFunc<const uint8_t *(__thiscall *)(void *, int)>(s_mdlCache, kMdlStudioHdr)(s_mdlCache, root) : nullptr;
            s_inspect.stickersAtHold = stickers;
            s_inspectDirty = false;
            s_patchScene = nullptr;
            s_menuWrapped = 0;
        }
        if (s_log)
        {
            Platform::Print("stickers: inspect: %s: %s (materials %d, sticker slots %x, panel %p mode %d, root %s: %s)\n",
                renderer == s_heldRenderer ? "held for turning only" : "not held",
                !definition ? "no item definition" : "no stickers on the item", stickerCount, stickers, panel,
                panel && Readable(panel, 0x260) ? static_cast<const uint8_t *>(panel)[kPanelTurnMode] : -1, rootName,
                FreeViewRoot(rootName) ? "turned freely" : "the game's own turning");
        }
        return;
    }

    ReleaseRenderer(); // a new inspect view: the last one's renderer goes
    s_patchScene = scene; // AddPatch notes this scene's patches
    for (uint16_t &patch : s_patchHandles)
    {
        patch = 0xFFFF;
    }
    for (int slot = 0; slot < kSlots; slot++)
    {
        s_genHandles[slot] = 0xFFFF;
        s_genPaths[slot][0] = 0;
        s_menuModelPath[slot][0] = 0;
        s_menuModelMaterial[slot] = nullptr;
        s_patchArgs[slot] = {};
    }
    for (void *&material : s_patchMaterial)
    {
        material = nullptr;
    }
    s_menuWrapped = 0;

    // the copy is made when something is moved -- or could be: in the panel
    // stickers are previewed in while being applied (the editor), or with the
    // preview file there (a developer)
    FILETIME time;
    DWORD size;
    const bool previewPanel = s_previewPanel && panel && *s_previewPanel == panel;
    if (!itemHasPlacement && !AnyPlacement() && !previewPanel && !FileStamp(time, size))
    {
        return;
    }

    const uint16_t root = Read<uint16_t>(scene, 0x83C);
    const char *rootName = ModelName(root); // "weapons\v_rif_ak47.mdl"
    void *material = HiddenMaterial();
    if (root == 0xFFFF || rootName[0] == '(' || !material)
    {
        return;
    }

    char path[96];
    snprintf(path, sizeof(path), "models/%s", rootName);
    for (char *c = path; *c; c++)
    {
        *c = *c == '\\' ? '/' : *c;
    }

    // 1. the copy
    const int index = s_ogAddSceneModel(scene, nullptr, path, nullptr, nullptr, nullptr, 0, passOn);
    const uint8_t *models = Read<const uint8_t *>(scene, 0x770);
    if (index < 0 || index >= Read<int>(scene, 0x77C) || !Readable(models + index * 36, 36))
    {
        Platform::Print("stickers: inspect: could not add the copy of %s\n", path);
        return;
    }
    const uint16_t copy = Read<uint16_t>(models + index * 36, 0x20);
    void *merged = copy != 0xFFFF ? s_findMerged(scene, nullptr, copy) : nullptr;
    if (!merged)
    {
        Platform::Print("stickers: inspect: the copy of %s did not merge\n", path);
        return;
    }

    // 2. drawing nothing itself; 3. its decals
    s_setOverride(merged, nullptr, CopyMaterial());
    ApplyCopyDecals(item, scene, copy);

    // hold the renderer -- only if this scene really is the panel's
    uint8_t *renderer = panel ? Read<uint8_t *>(panel, kPanelRenderer) : nullptr;
    const int sceneIndex = panel ? Read<int>(panel, kPanelSceneIndex) : -1;
    if (renderer && Readable(renderer, kRendererChanged + 1) && sceneIndex >= 0
        && sceneIndex < Read<int>(renderer, 0x14) && Read<uint8_t *>(renderer, 8) + sceneIndex * kSceneSize == scene)
    {
        InterlockedIncrement(reinterpret_cast<volatile LONG *>(renderer + 4));
        s_heldRenderer = renderer;
        s_heldSince = Clock::now();
        s_inspect.scene = scene;
        s_inspect.panel = panel;
        s_inspect.item = item;
        s_inspect.copy = copy;
        s_inspect.passOn = passOn;
        s_inspect.freeView = FreeViewRoot(rootName, &s_inspect.itemIsRoot);
        s_inspect.rootHdr = VFunc<const uint8_t *(__thiscall *)(void *, int)>(s_mdlCache, kMdlStudioHdr)(s_mdlCache, root);
        s_inspect.stickersAtHold = stickers;
        s_copyLast = false; // the game's patches come after it
        s_inspectDirty = false;
    }
    else
    {
        Platform::Print("stickers: inspect: the panel's scene is not where expected, no live editing\n");
    }

    if (s_log)
    {
        Platform::Print("stickers: inspect: moved stickers on a copy of %s (slots %x; renderer held, %d refs; "
                        "sticker slots %x; %s)\n",
            path, s_menuWrapped, s_heldRenderer ? static_cast<int>(Read<LONG>(s_heldRenderer, 4)) : 0, stickers,
            s_inspect.freeView ? "turned freely" : "the game's own turning");
    }
}

void *s_prepareInspect = reinterpret_cast<void *>(&PrepareInspect);

// Stands in for the call to 0x10768B70 (ecx item, edx scene, edi the panel,
// one argument on the stack that the caller pops): PrepareInspect, the game's
// patches, then AfterPatches to hide the ones under moved stickers.
__declspec(naked) void ConfigureThunk()
{
    __asm
    {
        push ecx
        push edx
        push edi
        push dword ptr [esp + 16]
        push edx
        push ecx
        call dword ptr [s_prepareInspect]
        add esp, 16
        pop edx
        pop ecx
        push dword ptr [esp + 4]
        call dword ptr [s_ogConfigure]
        add esp, 4
        call dword ptr [s_afterPatches]
        ret
    }
}

bool ResolveMenu(uintptr_t base)
{
    // From loading the renderer to the end of the loop: every push the
    // AddDecal call makes (so [esp+48h] in the thunk is the counter), the
    // vtable offset 94h, the 1.2 half-size, and the counter at [esp+14h].
    static const uint16_t kSite[] = { 0xA1, W, W, W, W, 0x6A, 0x00, 0x6A, 0x00, 0x6A, 0xFF, 0x8B, 0x00, 0x6A, 0x00,
        0x6A, 0x00, 0x51, 0x8B, 0x0D, W, W, W, W, 0x05, 0x94, 0x00, 0x00, 0x00, 0xC7, 0x04, 0x24, 0x9A, 0x99, 0x99,
        0x3F, 0xFF, 0x74, 0x24, 0x30, 0x89, 0x44, 0x24, 0x38, 0x8D, 0x84, 0x24, 0x80, 0x00, 0x00, 0x00, 0x50, 0x8D,
        0x84, 0x24, 0x80, 0x01, 0x00, 0x00, 0x50, 0x8B, 0x01, 0xFF, 0xB4, 0x24, 0xBC, 0x00, 0x00, 0x00, 0xFF, 0x75,
        0x08, 0x8B, 0x40, 0x38, 0xFF, 0xD0, 0x8B, 0x0D, W, W, W, W, 0x50, 0x8B, 0x44, 0x24, 0x48, 0x56, 0xFF, 0x10,
        0x8B, 0x54, 0x24, 0x14, 0x42, 0x89, 0x54, 0x24, 0x14 };
    constexpr size_t kCallAt = 84; // "mov eax,[esp+48h] / push esi / call [eax]"

    if (!s_fpEnabled)
    {
        Platform::Print("stickers: inspect view needs first person, left to the game\n");
        return false;
    }

    uint8_t *at = FindUnique(kSite, s_codeBegin, s_codeEnd);
    if (!at || at - s_codeBegin < 0x600)
    {
        Platform::Print("stickers: the inspect view's sticker code was not found, inspect left to the game\n");
        return false;
    }

    // edi = the item through that loop: mov edi,[esp+70h] / mov esi,[esp+1Ch] / mov byte ptr [esp+13h],0
    static const uint8_t kItem[] = { 0x8B, 0x7C, 0x24, 0x70, 0x8B, 0x74, 0x24, 0x1C, 0xC6, 0x44, 0x24, 0x13, 0x00 };
    if (!FindBytes(kItem, sizeof(kItem), at - 0x600, at))
    {
        Platform::Print("stickers: the inspect view's sticker loop is not the shape expected, inspect left to "
                        "the game\n");
        return false;
    }

    // Where the patches are added: mov eax,[ecx] / push esi /
    // call [eax+B4h] (the slot's patch model) / push [ebp+8] / mov ebx,[ebp-4]
    // / push 0 / push ecx / push 0 / push 0 / push eax / mov ecx,ebx / call
    // AddSceneModel / test eax,eax / js -- esi the slot, edi the item, from
    // the function's start: mov edi,ecx / mov ebx,edx / mov [ebp-4],ebx.
    static const uint16_t kPatch[] = { 0x8B, 0x01, 0x56, 0xFF, 0x90, 0xB4, 0x00, 0x00, 0x00, 0xFF, 0x75, 0x08, 0x8B,
        0x5D, 0xFC, 0x6A, 0x00, 0x51, 0x6A, 0x00, 0x6A, 0x00, 0x50, 0x8B, 0xCB, 0xE8, W, W, W, W, 0x85, 0xC0, 0x78 };
    static const uint8_t kPatchStart[] = { 0x8B, 0xF9, 0x8B, 0xDA, 0x89, 0x5D, 0xFC };
    uint8_t *patchAt = FindUnique(kPatch, s_codeBegin, s_codeEnd);
    if (!patchAt || patchAt - s_codeBegin < 0xC0 || !FindBytes(kPatchStart, sizeof(kPatchStart), patchAt - 0xC0, patchAt))
    {
        Platform::Print("stickers: the inspect view's sticker patches were not found, inspect left to the game\n");
        return false;
    }
    uint8_t *patchCall = patchAt + 25;
    s_ogAddSceneModel = reinterpret_cast<AddSceneModelFn>(CallTarget(patchCall));
    if (!InCode(reinterpret_cast<uint8_t *>(s_ogAddSceneModel)) || !RedirectCall(patchCall, reinterpret_cast<void *>(&PatchThunk)))
    {
        Platform::Print("stickers: could not open the inspect view's patch call, inspect left to the game\n");
        return false;
    }

    // The copy (PrepareInspect) needs: the decal function itself and its bone
    // table, the two helpers the patch loop calls, the material system, and
    // the one call to the patch function. Without them the patches stay as
    // the game makes them.
    static const uint16_t kDecalsStart[] = { 0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0, 0x81, 0xEC, W, W, 0x00, 0x00, 0x56,
        0x8B, 0xF2, 0x8B, 0xC1 };
    uint8_t *decalsFn = FindUnique(kDecalsStart, at - 0x600, at);
    static const uint16_t kTable[] = { 0x8B, 0x14, 0x95, W, W, W, W };
    uint8_t *tableLoad = decalsFn ? FindUnique(kTable, decalsFn, at) : nullptr;
    const char **table = nullptr;
    if (tableLoad)
    {
        memcpy(&table, tableLoad + 3, 4);
    }
    bool copyOk = table && Readable(table, 5 * sizeof(char *));
    for (int i = 0; copyOk && i < 5; i++)
    {
        char expected[] = "sticker_a";
        expected[8] = static_cast<char>('a' + i);
        copyOk = Readable(table[i], sizeof(expected)) && !strcmp(table[i], expected);
    }
    // the table load now reads our ten names (a sixth slot and beyond)
    if (copyOk)
    {
        const char **ours = s_boneNames;
        DWORD oldProtect;
        if (VirtualProtect(tableLoad + 3, 4, PAGE_EXECUTE_READWRITE, &oldProtect))
        {
            memcpy(tableLoad + 3, &ours, 4);
            VirtualProtect(tableLoad + 3, 4, oldProtect, &oldProtect);
            FlushInstructionCache(GetCurrentProcess(), tableLoad + 3, 4);
            s_boneTablePatched = true;
        }
        else
        {
            Platform::Print("stickers: the inspect view's bone table could not be changed: no sixth slot there\n");
        }
    }

    // in the patch loop: push eax / mov ecx,ebx / call FindMerged, and
    // mov ecx,ebx / push eax / call SetOverride
    static const uint8_t kFindMergedCall[] = { 0x50, 0x8B, 0xCB, 0xE8 };
    static const uint8_t kSetOverrideCall[] = { 0x8B, 0xCB, 0x50, 0xE8 };
    copyOk = copyOk && !memcmp(patchAt + 0x42, kFindMergedCall, 4) && !memcmp(patchAt + 0x8F, kSetOverrideCall, 4);

    // the patch function (mov edi,ecx sits 9 bytes in) and its one caller:
    // push [edi+28h] / mov ecx,[ebp+8] / mov edx,esi / call / add esp,4
    uint8_t *configureFn = FindBytes(kPatchStart, sizeof(kPatchStart), patchAt - 0xC0, patchAt) - 9;
    static const uint8_t kConfigureStart[] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x08, 0x53, 0x56, 0x57 };
    copyOk = copyOk && !memcmp(configureFn, kConfigureStart, sizeof(kConfigureStart));
    uint8_t *configureCall = nullptr;
    int configureCalls = 0;
    for (uint8_t *c = s_codeBegin; copyOk && c + 5 <= s_codeEnd; c++)
    {
        if (*c == 0xE8 && CallTarget(c) == configureFn)
        {
            configureCall = c;
            configureCalls++;
        }
    }
    static const uint8_t kConfigureBefore[] = { 0x8B, 0xD6 };
    static const uint8_t kConfigureAfter[] = { 0x83, 0xC4, 0x04 };
    copyOk = copyOk && configureCalls == 1 && !memcmp(configureCall - 2, kConfigureBefore, 2)
        && !memcmp(configureCall + 5, kConfigureAfter, 3);

    HMODULE materialSystem = GetModuleHandleA("materialsystem.dll");
    using CreateInterfaceFn = void *(*)(const char *, int *);
    auto materialFactory = materialSystem ? reinterpret_cast<CreateInterfaceFn>(
        reinterpret_cast<void *>(GetProcAddress(materialSystem, "CreateInterface"))) : nullptr;
    s_materials = materialFactory ? materialFactory("VMaterialSystem080", nullptr) : nullptr;
    copyOk = copyOk && s_materials;

    // the decal function's first call, mov ecx,esi / call GenerateStickerMaterials,
    // goes to GenerateForDecals (see "the sticker being placed, in the preview")
    if (copyOk && decalsFn[0x39] == 0x8B && decalsFn[0x3A] == 0xCE && decalsFn[0x3B] == 0xE8
        && InCode(CallTarget(decalsFn + 0x3B)))
    {
        s_generateStickerMaterials = reinterpret_cast<GenerateStickerMaterialsFn>(CallTarget(decalsFn + 0x3B));
        if (!RedirectCall(decalsFn + 0x3B, reinterpret_cast<void *>(&GenerateForDecals)))
        {
            s_generateStickerMaterials = nullptr;
        }
    }
    if (!s_generateStickerMaterials)
    {
        Platform::Print("stickers: the sticker preview cannot show a sticker being placed until it is applied\n");
    }
    if (copyOk)
    {
        s_menuDecals = decalsFn;
        s_boneTable = table;
        s_findMerged = reinterpret_cast<FindMergedFn>(CallTarget(patchAt + 0x45));
        s_setOverride = reinterpret_cast<SetOverrideFn>(CallTarget(patchAt + 0x92));
        s_ogConfigure = configureFn;
        copyOk = RedirectCall(configureCall, reinterpret_cast<void *>(&ConfigureThunk));
    }
    if (!copyOk)
    {
        Platform::Print("stickers: the inspect view's scene is not the shape expected (%d calls), moved stickers "
                        "stay off it\n", configureCalls);
        RedirectCall(patchCall, reinterpret_cast<void *>(s_ogAddSceneModel));
        return false;
    }

    memcpy(&s_studioRenderGlobal, at + 1, 4); // mov eax,[g_pStudioRender]

    // PreviewStickerInModelPanel's end: the preview panel, the slot and the
    // item it writes down (see "placing a sticker as it is applied")
    static const uint16_t kPreview[] = { 0x8B, 0x35, W, W, W, W, 0xDD, 0x5C, 0x24, 0x10, 0xF2, 0x0F, 0x2C, 0x7C, 0x24,
        0x10, 0x85, 0xF6, 0x74, W, 0x8B, 0x44, 0x24, 0x0C, 0x8B, 0x80, W, W, W, W, 0x85, 0xC0, 0x74, W, 0xF7, 0x40,
        0x10, 0x00, 0x00, 0x50, 0x00, 0x74, W, 0x8B, 0x03, 0x8B, 0xCB, 0x6A, 0x00, 0x6A, 0x00, 0x6A, 0x00, 0xFF, 0x50,
        0x14, 0x50, 0x57, 0x8B, 0xCE, 0xE8, W, W, W, W, 0x8B, 0xCE, 0x89, 0x3D, W, W, W, W, 0xE8, W, W, W, W, 0x8D,
        0x48, 0x0C, 0x8B, 0x01, 0x8B, 0x40, 0x38, 0xFF, 0xD0, 0xA3, W, W, W, W, 0x89, 0x15, W, W, W, W };
    if (uint8_t *preview = FindUnique(kPreview, s_codeBegin, s_codeEnd))
    {
        uint8_t *idLow = nullptr;
        uint8_t *idHigh = nullptr;
        memcpy(&s_previewPanel, preview + 2, 4);
        memcpy(&s_previewSlot, preview + 69, 4);
        memcpy(&idLow, preview + 89, 4);
        memcpy(&idHigh, preview + 95, 4);
        if (idHigh != idLow + 4 || !Readable(s_previewPanel, 4) || !Readable(s_previewSlot, 4) || !Readable(idLow, 8))
        {
            s_previewPanel = nullptr;
            s_previewSlot = nullptr;
        }
        else
        {
            s_previewItemId = reinterpret_cast<uint64_t *>(idLow);
        }
    }
    if (!s_previewSlot)
    {
        Platform::Print("stickers: the sticker preview was not found, stickers cannot be placed when applied\n");
    }
    uint8_t *site = at + kCallAt;
    uint8_t patch[7] = { 0x56, 0xE8, 0, 0, 0, 0, 0x90 }; // push esi / call MenuDecalThunk / nop
    const int32_t relative = static_cast<int32_t>(reinterpret_cast<uint8_t *>(&MenuDecalThunk) - (site + 6));
    memcpy(patch + 2, &relative, sizeof(relative));

    DWORD oldProtect;
    if (!VirtualProtect(site, sizeof(patch), PAGE_EXECUTE_READWRITE, &oldProtect))
    {
        RedirectCall(patchCall, reinterpret_cast<void *>(s_ogAddSceneModel)); // put them back
        RedirectCall(configureCall, configureFn);
        Platform::Print("stickers: could not open the inspect view's sticker call for writing\n");
        return false;
    }
    memcpy(site, patch, sizeof(patch));
    VirtualProtect(site, sizeof(patch), oldProtect, &oldProtect);
    FlushInstructionCache(GetCurrentProcess(), site, sizeof(patch));

    Platform::Print("stickers: inspect view on (decal +%x, patches +%x)\n",
        static_cast<unsigned>(reinterpret_cast<uintptr_t>(site) - base),
        static_cast<unsigned>(reinterpret_cast<uintptr_t>(patchCall) - base));
    return true;
}

