// Part of client_stickers.cpp: The inspect view, live. The sticker being applied and the copy drawn last
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// --- the inspect view, part 3: live (14 Oct 2026) ------------------------------------
//
// The inspect panel (CUI_ItemPreviewPanel) keeps its scenes in a renderer
// (panel+180h; scene index +570h; scenes 840h bytes apart) that is reference
// counted (+4; released by 0x1075EF40: decrement, and at 0 vtable[1] then the
// deleting destructor vtable[0](1)). When inspect opens, PrepareInspect takes a
// reference of its own, so the scene cannot be freed while this file may still
// touch it -- a change from the editor or the preview file can then be applied
// to it at any time from Update (RefreshInspect):
//
//   * the copy's decals are made again (the game's decal function, as before);
//     the list they replace is destroyed a second later, once nothing can
//     still be drawing it;
//   * each slot's patch is shown (its sticker material) or hidden (the copy's
//     $no_draw material), so a slot can be moved, or put back, while you look;
//   * the renderer's "changed" byte (+2E06h, read by the panel's Paint) is
//     set, so the gun is drawn again.
//
// Inspect counts as open while someone besides us holds the renderer; when
// only our reference is left it has closed, and ours is released the same way
// the game releases its own.
//
// The patches are always added (AddPatch only notes which model each one is)
// and hidden afterwards (AfterPatches), instead of being refused.

struct InspectState
{
    void *scene;    // the inspected gun's scene (in s_heldRenderer)
    void *panel;    // its CUI_ItemPreviewPanel (only compared, never used)
    void *item;
    uint16_t copy;  // our invisible copy's model handle
    int passOn;     // the configure call's argument, passed on when the copy is added again
    // the view's kind (20 Oct 2026): only a gun or a knife is turned
    // freely, zoomed, and turned about its own centre (FreeViewRoot); the
    // main menu's character and gloves keep the game's own turning
    bool freeView;
    bool itemIsRoot;          // the item is the scene's root (a gun); else the knife merged onto its pedestal
    const uint8_t *rootHdr;   // the root model's studiohdr_t
    uint32_t stickersAtHold;  // the slots with a sticker in them as the view was set up (ApplySlot)
    bool centreKnown;         // the item's centre has been measured (MeasureCentre)...
    Vec centre;               // ...in the root's space...
    bool pivotSet;            // ...and the view turns about it now (CentreView)
    bool centreFailed;        // ...or could not be measured (said once)
};
InspectState s_inspect;
bool s_copyLast; // the copy is the last model the panel draws (MakeCopyLast)
uint8_t *s_heldRenderer; // the renderer we hold a reference on
Clock::time_point s_heldSince; // when it was taken hold of
Clock::time_point s_nextRefresh;
constexpr uint32_t kPanelRenderer = 0x180;
constexpr uint32_t kPanelSceneIndex = 0x570;
constexpr uint32_t kSceneSize = 0x840;
constexpr uint32_t kRendererChanged = 0x2E06;
constexpr uint32_t kStudioDestroyDecalList = 0x90; // between CreateDecalList (8Ch) and AddDecal (94h)
void ***s_studioRenderGlobal; // where client.dll keeps g_pStudioRender (the decal call's "mov eax,[...]")

struct RetiredList
{
    uint32_t handle;
    Clock::time_point when;
};
std::vector<RetiredList> s_retiredLists;

void ReleaseRenderer()
{
    uint8_t *renderer = s_heldRenderer;
    s_heldRenderer = nullptr;
    s_inspect = InspectState{};
    if (renderer && InterlockedDecrement(reinterpret_cast<volatile LONG *>(renderer + 4)) == 0
        && VFunc<bool(__thiscall *)(void *)>(renderer, 4)(renderer))
    {
        VFunc<void(__thiscall *)(void *, int)>(renderer, 0)(renderer, 1);
    }
}

bool InspectOpen()
{
    return s_heldRenderer && s_inspect.scene && Read<LONG>(s_heldRenderer, 4) > 1;
}

// THE STICKER BEING PLACED, IN THE PREVIEW (14 Oct 2026). The decal function
// starts by generating the item's sticker materials -- which clears the sticker
// list and builds it again -- and only visits slots in that list with a
// third-person material. The sticker being previewed does not come out of that
// with one (it was not in the list, or had no material), so it never reached
// MenuPlaceDecal and did not move until applied. So the decal function's call
// to the generator goes to GenerateForDecals: it generates as usual, and, only
// in our own call (s_menuForced) while a sticker is being placed, makes sure
// the list holds that slot -- with the material its preview patch is wearing
// (noted by AfterPatches before ever hiding it). ApplyCopyDecals undoes it
// straight after, only if the list is still the same list and size.
struct Injection
{
    int kind = 0;          // 0 nothing, 1 an entry filled in, 2 an entry added
    uint8_t *list = nullptr;
    int count = 0;
    int index = -1;
    void *first = nullptr; // what the filled-in entry had
    void *third = nullptr;
};
Injection s_injected;
void *s_patchMaterial[kSlots]; // each slot's preview patch material, as the game set it

// Puts the sticker being placed into the item the inspect view shows.
void InjectApplySlot(void *item)
{
    s_injected = Injection{};
    int slot;
    {
        std::lock_guard<std::mutex> lock(s_applyLock);
        if (!s_apply.moved || s_apply.slot < 0 || s_apply.slot >= kSlots || ItemId(item) != s_apply.itemId)
        {
            return;
        }
        slot = s_apply.slot;
    }
    // the material the slot's preview patch wears -- read now if it was not
    // ready when the scene was built (the game makes it a moment later)
    void *material = s_patchMaterial[slot];
    if (!material && s_inspect.scene && s_patchHandles[slot] != 0xFFFF)
    {
        void *patch = s_findMerged(s_inspect.scene, nullptr, s_patchHandles[slot]);
        void *wearing = patch ? Read<void *>(patch, 0x30) : nullptr;
        if (wearing && wearing != HiddenMaterial())
        {
            material = s_patchMaterial[slot] = wearing;
        }
    }
    uint8_t *list = Read<uint8_t *>(item, s_offStickerList);
    const int allocated = Read<int>(item, s_offStickerList + 4); // CUtlVector: memory, allocated, grow, size
    const int count = Read<int>(item, s_offStickerCount);
    if (!material || count < 0 || count > 16 || allocated < count || allocated > 64
        || (count && (!list || !Readable(list, static_cast<size_t>(allocated) * 12))))
    {
        static Clock::time_point s_nextSay;
        if (s_log && Clock::now() >= s_nextSay)
        {
            s_nextSay = Clock::now() + std::chrono::seconds{ 2 };
            Platform::Print("stickers: inspect: slot %d being placed cannot be put in the list: %s (patch %s, list %d of %d)\n",
                slot, !material ? "no material (its patch was not seen wearing one)" : "the list is odd",
                s_patchHandles[slot] != 0xFFFF ? "noted" : "never added", count, allocated);
        }
        return;
    }
    for (int i = 0; i < count; i++)
    {
        void **entry = reinterpret_cast<void **>(list + i * 12);
        if (Read<int>(list, i * 12 + 8) != slot)
        {
            continue;
        }
        if (entry[0] && entry[1])
        {
            return; // there, with its materials: nothing to do
        }
        s_injected.kind = 1;
        s_injected.list = list;
        s_injected.count = count;
        s_injected.index = i;
        s_injected.first = entry[0];
        s_injected.third = entry[1];
        entry[0] = entry[0] ? entry[0] : material;
        entry[1] = entry[1] ? entry[1] : material;
        return;
    }
    if (count < allocated && list)
    {
        void **entry = reinterpret_cast<void **>(list + count * 12);
        entry[0] = material;
        entry[1] = material;
        *reinterpret_cast<int *>(list + count * 12 + 8) = slot;
        *reinterpret_cast<int *>(static_cast<uint8_t *>(item) + s_offStickerCount) = count + 1;
        s_injected.kind = 2;
        s_injected.list = list;
        s_injected.count = count + 1;
        s_injected.index = count;
    }
}

// Takes that sticker out again when the view closes.
void UndoInjection(void *item)
{
    const Injection done = s_injected;
    s_injected = Injection{};
    if (!done.kind || Read<uint8_t *>(item, s_offStickerList) != done.list
        || Read<int>(item, s_offStickerCount) != done.count)
    {
        return; // the list was built again since: nothing of ours is in it
    }
    if (done.kind == 2)
    {
        *reinterpret_cast<int *>(static_cast<uint8_t *>(item) + s_offStickerCount) = done.count - 1;
    }
    else
    {
        void **entry = reinterpret_cast<void **>(done.list + done.index * 12);
        entry[0] = done.first;
        entry[1] = done.third;
    }
}

void __fastcall GenerateForDecals(void *item, void *)
{
    s_generateStickerMaterials(item, nullptr);
    if (s_menuForced && item)
    {
        InjectApplySlot(item);
    }
}

// The game's decal function on our copy, wrapping the moved slots (MenuPlaceDecal).
void ApplyCopyDecals(void *item, void *scene, uint16_t copy)
{
    const uint16_t root = Read<uint16_t>(scene, 0x83C);
    const uint8_t *rootHdr = root != 0xFFFF
        ? VFunc<const uint8_t *(__thiscall *)(void *, int)>(s_mdlCache, kMdlStudioHdr)(s_mdlCache, root)
        : nullptr;
    if (!rootHdr || Read<int>(rootHdr, 0x9C) <= 0)
    {
        return;
    }
    const uint8_t *bone0 = rootHdr + Read<int>(rootHdr, 0xA0);
    const char *bone0Name = reinterpret_cast<const char *>(bone0 + Read<int>(bone0, 0));

    // every slot finds bone 0 for the moment: in our own table, s_boneNames,
    // which the decal function reads since the sixth slot -- or, if that
    // could not be arranged, in the game's own five
    const char *saved[10];
    DWORD oldProtect = 0;
    memcpy(saved, s_boneNames, sizeof(saved));
    if (s_boneTablePatched)
    {
        for (const char *&name : s_boneNames)
        {
            name = bone0Name;
        }
    }
    else
    {
        memcpy(saved, s_boneTable, 5 * sizeof(char *));
        if (!VirtualProtect(s_boneTable, 5 * sizeof(char *), PAGE_READWRITE, &oldProtect))
        {
            return;
        }
        for (int i = 0; i < 5; i++)
        {
            s_boneTable[i] = bone0Name;
        }
    }
    s_menuForced = true;
    s_menuWrapped = 0; // a fresh count of what gets wrapped
    s_menuReached = 0;
    s_inspectBudgets.clear();
    s_menuDeferred.clear();
    s_menuGeneratedThisPass = false;
    for (int slot = 0; slot < kSlots; slot++)
    {
        s_menuModelPath[slot][0] = 0;
        s_menuModelMaterial[slot] = nullptr;
    }
    CallMenuDecals(item, scene, copy);
    FlushMenuDecals(item);
    s_menuForced = false;
    if (s_boneTablePatched)
    {
        memcpy(s_boneNames, saved, sizeof(saved));
    }
    else
    {
        memcpy(s_boneTable, saved, 5 * sizeof(char *));
        VirtualProtect(s_boneTable, 5 * sizeof(char *), oldProtect, &oldProtect);
    }

    const int added = s_injected.kind; // before the undo clears it
    UndoInjection(item);

    // what reached the hook, said when it changes (at most once a second)
    static uint32_t s_lastReached = 0xFFFFFFFF, s_lastWrapped = 0xFFFFFFFF;
    static Clock::time_point s_nextSay;
    if (s_log && (s_menuReached != s_lastReached || s_menuWrapped != s_lastWrapped) && Clock::now() >= s_nextSay)
    {
        s_lastReached = s_menuReached;
        s_lastWrapped = s_menuWrapped;
        s_nextSay = Clock::now() + std::chrono::seconds{ 1 };
        Platform::Print("stickers: inspect: slots reaching the decal hook %x, moved %x (added %d)\n",
            s_menuReached, s_menuWrapped, added);

        // the item's sticker list and the patches, for a slot that does not
        // reach the hook (the 5th slots, 14 Oct 2026)
        char detail[256] = {};
        size_t used = 0;
        const uint8_t *list = Read<const uint8_t *>(item, s_offStickerList);
        const int listCount = Read<int>(item, s_offStickerCount);
        if (list && listCount > 0 && listCount <= 16 && Readable(list, static_cast<size_t>(listCount) * 12))
        {
            for (int i = 0; i < listCount && used + 24 < sizeof(detail); i++)
            {
                used += static_cast<size_t>(snprintf(detail + used, sizeof(detail) - used, " %d:%c%c",
                    Read<int>(list, i * 12 + 8), Read<void *>(list, i * 12) ? '1' : '-',
                    Read<void *>(list, i * 12 + 4) ? '3' : '-'));
            }
        }
        char patches[64] = {};
        for (int slot = 0; slot < kSlots; slot++)
        {
            snprintf(patches + strlen(patches), sizeof(patches) - strlen(patches), "%c",
                s_patchHandles[slot] == 0xFFFF ? '-' : (s_patchMaterial[slot] ? 'm' : 'p'));
        }
        Platform::Print("stickers: inspect: list (slot:1st/3rd)%s; patches %s; being placed: slot %d%s\n",
            listCount > 0 ? detail : " empty", patches, s_apply.moved ? s_apply.slot : -1,
            s_apply.moved && ItemId(item) != s_apply.itemId ? " (another item)" : "");
    }
}

// The copy carries the sticker being placed (and any other drawn as a decal),
// which should be on top of every placed sticker; the panel draws its merged
// models in the order they sit in its list (scene+6D4h, 6D0h bytes each,
// handle at 3Ch), and the sticker shader writes no depth, so once a model
// has been added after the copy (the game's patches, or a generated model),
// the copy's entry is moved to the end of the list. (Adding the gun again
// is refused -- a model can only be merged once -- and nothing removes a
// merged model; the list is rebuilt whenever the view is set up. Entries
// already move when the list grows, so nothing can hold on to one. 16 Oct
// 2026: the sticker being placed sat under the placed ones in the apply view.)
constexpr uint32_t kSceneMerged = 0x6D4;
constexpr uint32_t kSceneMergedCount = 0x6E0;
constexpr size_t kMergedSize = 0x6D0;
// Moves our copy of the gun to the end of the drawing list, so it is drawn on
// top.
void MakeCopyLast()
{
    void *scene = s_inspect.scene;
    if (!scene || s_inspect.copy == 0xFFFF || !Readable(scene, kSceneMergedCount + 4))
    {
        s_copyLast = true;
        return;
    }
    uint8_t *entries = Read<uint8_t *>(scene, kSceneMerged);
    const int count = Read<int>(scene, kSceneMergedCount);
    if (!entries || count <= 0 || count > 256 || !Readable(entries, static_cast<size_t>(count) * kMergedSize))
    {
        Platform::Print("stickers: inspect: the copy cannot be made last: %d merged models at %p\n", count, entries);
        s_copyLast = true;
        return;
    }
    int at = -1;
    for (int i = 0; i < count; i++)
    {
        if (Read<uint16_t>(entries + static_cast<size_t>(i) * kMergedSize, 0x3C) == s_inspect.copy)
        {
            at = i;
            break;
        }
    }
    if (at < 0)
    {
        Platform::Print("stickers: inspect: the copy (%x) is not among the %d merged models\n", s_inspect.copy, count);
        s_copyLast = true;
        return;
    }
    if (at < count - 1)
    {
        std::vector<uint8_t> copy(entries + static_cast<size_t>(at) * kMergedSize,
            entries + static_cast<size_t>(at + 1) * kMergedSize);
        memmove(entries + static_cast<size_t>(at) * kMergedSize, entries + static_cast<size_t>(at + 1) * kMergedSize,
            static_cast<size_t>(count - 1 - at) * kMergedSize);
        memcpy(entries + static_cast<size_t>(count - 1) * kMergedSize, copy.data(), kMergedSize);
        if (s_log)
        {
            Platform::Print("stickers: inspect: the copy is the last model again (was %d of %d)\n", at, count);
        }
    }
    s_copyLast = true;
}

// What the inspect scene holds, for the log: each merged model with how it
// will draw (its material, level of detail, colour, placement), and each of
// ours with its bones looked up on the gun as the bone-merge does. (The
// P2000's generated sticker model drew nothing in the inspect view while the
// AK's drew, 18 Oct 2026, and nothing in the files told them apart.)
void LogMergedModels(void *scene)
{
    uint8_t *entries = Read<uint8_t *>(scene, kSceneMerged);
    const int count = Read<int>(scene, kSceneMergedCount);
    if (!entries || count <= 0 || count > 256 || !Readable(entries, static_cast<size_t>(count) * kMergedSize))
    {
        return;
    }
    const uint16_t root = Read<uint16_t>(scene, 0x83C);
    const uint8_t *rootHdr = root != 0xFFFF
        ? VFunc<const uint8_t *(__thiscall *)(void *, int)>(s_mdlCache, kMdlStudioHdr)(s_mdlCache, root)
        : nullptr;
    Platform::Print("stickers: inspect: the scene's root is %s (%d bones); %d merged models:\n", ModelName(root),
        rootHdr && Readable(rootHdr, 0xA0) ? Read<int>(rootHdr, 0x9C) : -1, count);
    for (int i = 0; i < count; i++)
    {
        const uint8_t *entry = entries + static_cast<size_t>(i) * kMergedSize;
        const uint16_t handle = Read<uint16_t>(entry, 0x3C);
        void *override = Read<void *>(entry, 0x30);
        const char *overrideName = "none";
        if (override && Readable(override, 8))
        {
            const char *name = VFunc<const char *(__thiscall *)(void *)>(override, 0)(override);
            overrideName = name && Readable(name, 64) ? name : "(unreadable)";
        }
        const float *toWorld = reinterpret_cast<const float *>(entry + 0x69C);
        const bool turned = std::fabs(toWorld[0] - 1.0f) > 0.001f || std::fabs(toWorld[5] - 1.0f) > 0.001f
            || std::fabs(toWorld[10] - 1.0f) > 0.001f;
        Platform::Print("stickers:   [%d] %s (handle %x): lod %d skin %d body %d sequence %d colour %02x%02x%02x%02x"
                        " takeover %d override %s, placed at (%.2f %.2f %.2f)%s\n",
            i, ModelName(handle), handle, Read<int>(entry, 0x58), Read<int>(entry, 0x4C), Read<int>(entry, 0x50),
            Read<int>(entry, 0x54), entry[0x46], entry[0x47], entry[0x48], entry[0x49], entry[0x6CC], overrideName,
            static_cast<double>(toWorld[3]), static_cast<double>(toWorld[7]), static_cast<double>(toWorld[11]),
            turned ? " turned" : "");
        const char *name = ModelName(handle);
        if (!strstr(name, "gen_"))
        {
            continue;
        }
        // ours: its bones on the gun
        const uint8_t *hdr = VFunc<const uint8_t *(__thiscall *)(void *, int)>(s_mdlCache, kMdlStudioHdr)(s_mdlCache, handle);
        const uint8_t *hw = VFunc<const uint8_t *(__thiscall *)(void *, int)>(s_mdlCache, kMdlHardwareData)(s_mdlCache, handle);
        if (!hdr || !Readable(hdr, 0xA4))
        {
            Platform::Print("stickers:     its header cannot be read\n");
            continue;
        }
        const int numBones = Read<int>(hdr, 0x9C);
        const int boneIndex = Read<int>(hdr, 0xA0);
        Platform::Print("stickers:     %d bones, version %d, flags %x, meshes %s (%d LODs)\n", numBones, Read<int>(hdr, 4),
            Read<int>(hdr, 0x98), hw && Readable(hw, 16) ? "built" : "NOT built", hw && Readable(hw, 16) ? Read<int>(hw, 4) : -1);
        for (int b = 0; b < numBones && b < 8 && Readable(hdr + boneIndex + b * 216, 216); b++)
        {
            const uint8_t *bone = hdr + boneIndex + b * 216;
            const char *boneName = reinterpret_cast<const char *>(bone + Read<int>(bone, 0));
            const int onRoot = rootHdr && Readable(boneName, 64) ? MenuBoneIndex(rootHdr, boneName) : -2;
            Platform::Print("stickers:     bone %d %s: parent %d flags %x -> the root's bone %d\n", b,
                Readable(boneName, 64) ? boneName : "?", Read<int>(bone, 4), Read<int>(bone, 160), onRoot);
        }
    }
}

// Each slot's patch: hidden when its sticker is wrapped onto the copy, else
// its own sticker material, as the game set it.
void AfterPatches()
{
    void *scene = s_inspect.scene;
    void *item = s_inspect.item;
    void *hidden = HiddenMaterial();
    if (!scene || !item || !hidden)
    {
        return;
    }
    bool added = false;
    const uint8_t *list = Read<const uint8_t *>(item, s_offStickerList);
    const int listCount = Read<int>(item, s_offStickerCount);
    if (!list || listCount <= 0 || listCount > 16 || !Readable(list, static_cast<size_t>(listCount) * 12))
    {
        return;
    }
    // the generated models wanted this pass, added to the scene as their
    // slot's patch was (once each)
    for (int slot = 0; slot < kSlots; slot++)
    {
        const char *want = s_menuModelPath[slot];
        if (!want[0] || !s_patchArgs[slot].valid || (s_genHandles[slot] != 0xFFFF && strcmp(s_genPaths[slot], want) == 0))
        {
            continue;
        }
        const PatchAdd &how = s_patchArgs[slot];
        const int index = s_ogAddSceneModel(scene, nullptr, want, how.a, how.b, how.c, how.d, how.e);
        if (index < 0 || index >= Read<int>(scene, 0x77C))
        {
            Platform::Print("stickers: inspect: slot %d: the scene would not take %s\n", slot + 1, want);
            s_menuModelPath[slot][0] = 0;
            s_menuModelMaterial[slot] = nullptr;
            continue;
        }
        if (s_genHandles[slot] != 0xFFFF)
        {
            void *old = s_findMerged(scene, nullptr, s_genHandles[slot]);
            if (old)
            {
                s_setOverride(old, nullptr, hidden); // the model of an earlier placement
            }
        }
        s_genHandles[slot] = Read<uint16_t>(Read<const uint8_t *>(scene, 0x770) + index * 36, 0x20);
        snprintf(s_genPaths[slot], sizeof(s_genPaths[slot]), "%s", want);
        s_copyLast = false;
        added = true;
        if (s_log)
        {
            Platform::Print("stickers: inspect: slot %d shown as %s\n", slot + 1, want);
        }
    }
    // the sticker being placed, and any other drawn as a decal, on top
    if (!s_copyLast && s_menuWrapped)
    {
        MakeCopyLast();
    }
    for (int slot = 0; slot < kSlots; slot++)
    {
        void *patch = s_patchHandles[slot] != 0xFFFF ? s_findMerged(scene, nullptr, s_patchHandles[slot]) : nullptr;
        void *gen = s_genHandles[slot] != 0xFFFF ? s_findMerged(scene, nullptr, s_genHandles[slot]) : nullptr;
        if (!patch && !gen)
        {
            continue;
        }
        void *own = nullptr;
        for (int i = 0; i < listCount; i++)
        {
            if (Read<int>(list, i * 12 + 8) == slot)
            {
                own = Read<void *>(list, i * 12);
                break;
            }
        }
        // what the patch wears now, unless we hid it: the sticker's material
        // as the game set it (the one a sticker being placed borrows)
        void *wearing = patch ? Read<void *>(patch, 0x30) : nullptr;
        if (wearing && wearing != hidden)
        {
            s_patchMaterial[slot] = wearing;
        }
        own = own ? own : s_patchMaterial[slot];
        const bool wrapped = (s_menuWrapped & (1u << slot)) != 0;
        const bool useGen = gen && s_menuModelPath[slot][0] && strcmp(s_genPaths[slot], s_menuModelPath[slot]) == 0
            && !wrapped && own;
        if (gen)
        {
            // the model's own material (its bake on it), when it has one
            void *genMaterial = s_menuModelMaterial[slot] ? s_menuModelMaterial[slot] : own;
            s_setOverride(gen, nullptr, useGen ? genMaterial : hidden);
        }
        if (patch && (wrapped || useGen || own))
        {
            s_setOverride(patch, nullptr, wrapped || useGen ? hidden : own);
        }
    }
    if (s_log && added)
    {
        LogMergedModels(scene);
    }
}

void *s_afterPatches = reinterpret_cast<void *>(&AfterPatches);

// The held view's panel is one the mouse may turn (its mouse_rotate property
// set: mode 1 at +254h; the main menu's display, which turns by itself, is
// FFh, and a still one 0).
constexpr uint32_t kPanelTurnMode = 0x254;
bool MouseTurnsView()
{
    const uint8_t *panel = static_cast<const uint8_t *>(s_inspect.panel);
    return InspectOpen() && panel && Readable(panel, 0x260) && panel[kPanelTurnMode] == 1;
}

// A view whose item is turned freely and zoomed (20 Oct 2026): its root
// is a gun's view model ("weapons\v_rif_ak47.mdl"; not the arms, which gloves
// are) or the knives' pedestal ("weapons\pedestal_knives_panorama.mdl", the
// knife merged onto it). Not the main menu's character (a player model:
// mode 1 as well, so it was being zoomed and rolled), not gloves (on
// "weapons\pedestal_gloves.mdl"), not a sticker, patch, case or music kit.
bool FreeViewRoot(const char *root, bool *itemIsRoot = nullptr)
{
    if (itemIsRoot)
    {
        *itemIsRoot = false;
    }
    if (!root || !Readable(root, 64))
    {
        return false;
    }
    char lower[65] = {};
    for (int i = 0; i < 64 && root[i]; i++)
    {
        lower[i] = root[i] == '/' ? '\\' : static_cast<char>(tolower(static_cast<unsigned char>(root[i])));
    }
    if (strncmp(lower, "weapons\\v_", 10) == 0)
    {
        if (strstr(lower, "\\arms\\") || strstr(lower, "glove"))
        {
            return false;
        }
        if (itemIsRoot)
        {
            *itemIsRoot = true;
        }
        return true;
    }
    return strstr(lower, "pedestal_knives") != nullptr;
}

