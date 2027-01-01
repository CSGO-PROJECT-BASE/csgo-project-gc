// Part of client_stickers.cpp: CS2 skins' overlay model over the first-person gun (glitter, holo, chrome),
// and the hooks that swap the game's sticker models for ours
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// --- CS2-mesh skins: an overlay model over the first-person gun (26 Oct 2026) ---
//
// A CS2 skin ported onto CS2's own weapon mesh can have parts CS:GO's paint
// compositor cannot draw -- the holographic glitter of AK-47 | AUTOEXEC. Those
// are drawn by the glitter-sticker shader (weapondecal, $decalstyle 6) on a
// thin shell model of their own. The gun model itself must stay single-
// material: a second material on it stops the game compositing any finish
// onto it at all (tested 25 Oct 2026).
//
// The paint kit's items_game entry names the shell ("cs2_overlay_model") and
// its material ("cs2_overlay_material"); the GC hands the table over once
// (SetOverlays). While AddViewmodelStickers runs for a gun whose paint kit has
// one (ViewmodelStickersThunk -> OverlayBegin / OverlayEnd), the game is made
// to see one sticker slot more than the definition has: the item's sticker
// list is swapped for a copy holding one more entry -- that slot, with the
// overlay material -- and that slot's viewmodel_geometry is the shell. So the
// game itself makes it, bone-merges it onto the viewmodel, keeps it with the
// sticker models and takes it away with them when the gun changes; our
// PlaceFirstPerson walk never reaches it (it is past the last real slot).
// Nothing is different outside that one call. First person only: third
// person and the inspect view show the gun without it.
struct OverlayDef
{
    uint32_t paintKit = 0;
    std::string model;
    std::string material;
    void *found = nullptr; // the IMaterial, one reference held for good (game thread)
    int modelIndex = -1;   // in the engine's model list, once registered
    bool failed = false;   // the material is missing: said once, never tried again
    bool said = false;     // "drawn" said once
    Clock::time_point nudgedAt;
};
std::mutex s_overlayLock;
std::vector<OverlayDef> s_overlayIncoming; // from the GC (guarded by s_overlayLock)
bool s_overlayIncomingSet = false;          // (guarded by s_overlayLock)
std::vector<OverlayDef> s_overlays;         // the game thread's own copy
bool s_overlayActive;                       // only inside our AddViewmodelStickers call
int s_overlaySlot = -1;                     // the extra slot's number then (the first, when there are more)
char s_overlayPath[160];                    // and its model
constexpr int kMaxExtraSlots = 4;           // the extra slots a pass may add (an overlay takes one)
int s_extraCount;                           // slots added this pass (1 for an overlay alone)
char s_extraPaths[kMaxExtraSlots][160];     // their models, from s_overlaySlot on
bool s_overlayWaiting;                      // the gun in hand waits for its overlay model to load

// --- the game's sticker models swapped for ours --------------------------------
//
// AddViewmodelStickers asks the item definition for each slot's model
// (viewmodel_geometry) and makes a C_ViewmodelAttachmentModel of it with the
// slot's material. While it runs for a viewmodel, that lookup, replaced in
// the definitions' shared table, answers with the model generated for the
// slot's placement when there is one; the game then draws our patch with its
// own material, bone-merged by the bone's name, and PlaceFirstPerson leaves
// that slot alone (no hiding, no decal).
using GeometryFn = const char *(__thiscall *)(void *definition, int slot);
GeometryFn s_ogGeometry;
void **s_definitionVtable;
void *s_addonViewmodel; // the viewmodel whose sticker models the game is making now
ItemPlacements s_addonFromItem;
char s_geometryReturn[kSlots][128];
int s_swappedSlots; // this pass

const char *__fastcall GeometryHook(void *definition, void *, int slot)
{
    if (s_overlayActive && slot >= s_overlaySlot && slot < s_overlaySlot + s_extraCount)
    {
        // a CS2-mesh skin's overlay (see "an overlay model over the first-person gun")
        return s_extraPaths[slot - s_overlaySlot];
    }
    const char *stock = s_ogGeometry(definition, slot);
    if (!s_addonViewmodel || !s_genModels || slot < 0 || slot >= kSlots)
    {
        return stock;
    }
    Placement decoded;
    const Placement *placement = PlacementFor(slot, s_addonFromItem, decoded);
    const char *gunModel = EntityModelName(s_addonViewmodel);
    if (!placement || !gunModel)
    {
        return stock;
    }
    char gunPath[300];
    ModelPathOf(gunModel, gunPath, sizeof(gunPath));
    const int body = VFunc<int(__thiscall *)(void *)>(s_addonViewmodel, s_vtBody)(s_addonViewmodel);
    const GeneratedModel *made = GeneratedFor(gunPath, body, slot, *placement);
    if (!made)
    {
        return stock;
    }
    int type = -1;
    if (!GeneratedModelReady(made->modelIndex, type))
    {
        if (!made->notReadyLogged && s_log)
        {
            const_cast<GeneratedModel *>(made)->notReadyLogged = true;
            Platform::Print("stickers: slot %d: %s is not loaded by the engine yet (type %d); the game's model for now\n",
                slot + 1, made->path, type);
        }
        NudgeGeneratedModel(*const_cast<GeneratedModel *>(made));
        s_handOffWanted = true; // made again once it is
        s_handOffAt = Clock::now() + std::chrono::milliseconds{ 300 };
        return stock;
    }
    snprintf(s_geometryReturn[slot], sizeof(s_geometryReturn[slot]), "%s", made->path);
    s_swappedSlots++;
    return s_geometryReturn[slot];
}

// Points an item type's sticker layout at our copy, so more places can be used.
bool HookGeometry(void *definition)
{
    if (!definition || !Readable(definition, 4) || !s_vtStickerGeometry)
    {
        return false;
    }
    void **vtable = Read<void **>(definition, 0);
    if (s_definitionVtable)
    {
        return vtable == s_definitionVtable;
    }
    const uint32_t index = s_vtStickerGeometry / 4;
    if (!Readable(vtable, (index + 1) * sizeof(void *)))
    {
        return false;
    }
    DWORD oldProtect;
    if (!VirtualProtect(&vtable[index], sizeof(void *), PAGE_READWRITE, &oldProtect))
    {
        Platform::Print("stickers: the item definitions' table could not be opened; generated models not drawn\n");
        return false;
    }
    s_ogGeometry = reinterpret_cast<GeometryFn>(vtable[index]);
    vtable[index] = reinterpret_cast<void *>(&GeometryHook);
    VirtualProtect(&vtable[index], sizeof(void *), oldProtect, &oldProtect);
    s_definitionVtable = vtable;
    return true;
}

// --- CS2-mesh skin overlays: the parts (see "an overlay model over the first-person gun")

// The definitions' slot count, answering one more during our call.
using SlotCountFn = int(__thiscall *)(void *definition);
SlotCountFn s_ogSlotCount;

int __fastcall SlotCountHook(void *definition, void *)
{
    const int count = s_ogSlotCount(definition);
    return s_overlayActive && count == s_overlaySlot ? count + s_extraCount : count;
}

// Tells the game an item type has more sticker slots than it came with.
bool HookSlotCount(void *definition)
{
    if (!HookGeometry(definition)) // the same shared table (and sets s_definitionVtable)
    {
        return false;
    }
    if (s_ogSlotCount)
    {
        return true;
    }
    const uint32_t index = s_vtNumStickerSlots / 4;
    if (!s_vtNumStickerSlots || s_vtNumStickerSlots + 4 != s_vtStickerGeometry)
    {
        return false;
    }
    DWORD oldProtect;
    if (!VirtualProtect(&s_definitionVtable[index], sizeof(void *), PAGE_READWRITE, &oldProtect))
    {
        Platform::Print("overlays: the item definitions' table could not be opened; no overlays\n");
        return false;
    }
    s_ogSlotCount = reinterpret_cast<SlotCountFn>(s_definitionVtable[index]);
    s_definitionVtable[index] = reinterpret_cast<void *>(&SlotCountHook);
    VirtualProtect(&s_definitionVtable[index], sizeof(void *), oldProtect, &oldProtect);
    return true;
}

// The item's paint kit: attribute 6 ("set item texture prefab"), stored as a
// float, so it comes through one of the overloads the placement iterator
// ignores. Every entry here takes it (only a float attribute has index 6);
// an integer would be taken as it is.
struct KitIterator
{
    void **vtable;
    uint32_t paintKit;
};
constexpr uint16_t kAttrPaintKit = 6;

void *__fastcall KitIterDestroy(void *self, void *, int)
{
    return self;
}

bool __fastcall KitIterValue(KitIterator *self, void *, const void *definition, uint32_t value)
{
    if (definition)
    {
        void *def = const_cast<void *>(definition);
        if (VFunc<uint16_t(__thiscall *)(void *)>(def, 0)(def) == kAttrPaintKit)
        {
            float asFloat;
            memcpy(&asFloat, &value, sizeof(asFloat));
            self->paintKit = asFloat >= 1.0f && asFloat < 100000.0f ? static_cast<uint32_t>(asFloat + 0.5f) : value;
        }
    }
    return true;
}

void *s_kitIterVtable[5] = { reinterpret_cast<void *>(&KitIterDestroy), reinterpret_cast<void *>(&KitIterValue),
    reinterpret_cast<void *>(&KitIterValue), reinterpret_cast<void *>(&KitIterValue),
    reinterpret_cast<void *>(&KitIterValue) };

uint32_t PaintKitOf(void *item)
{
    if (!s_attrEnabled || !item)
    {
        return 0;
    }
    void *iface = static_cast<uint8_t *>(item) + s_offItemInterface;
    if (!Readable(iface, 4))
    {
        return 0;
    }
    KitIterator iterator = { s_kitIterVtable, 0 };
    VFunc<void(__thiscall *)(void *, void *)>(iface, s_vtIterateAttributes)(iface, &iterator);
    return iterator.paintKit;
}

void TakeOverlays()
{
    std::lock_guard<std::mutex> lock(s_overlayLock);
    if (s_overlayIncomingSet)
    {
        s_overlayIncomingSet = false;
        s_overlays.swap(s_overlayIncoming); // (any old materials keep their reference: harmless)
        s_overlayIncoming.clear();
        if (!s_overlays.empty())
        {
            Platform::Print("overlays: %u CS2-mesh skin overlay(s) known\n", static_cast<unsigned>(s_overlays.size()));
        }
    }
}

// The material found and the model loaded by the engine. A model the server
// did not precache is registered as a dynamic one and referenced, so the
// engine loads it over the next frames (asked again every two seconds).
// The overlay's material, found once and kept (a reference held for good).
bool OverlayMaterial(OverlayDef &o)
{
    if (o.failed)
    {
        return false;
    }
    if (!o.found)
    {
        if (!s_materials)
        {
            return false;
        }
        void *material = VFunc<FindMaterialFn>(s_materials, kFindMaterial)(s_materials, o.material.c_str(),
            "Model textures", false, nullptr);
        if (!material || VFunc<bool(__thiscall *)(void *)>(material, kMaterialIsError)(material))
        {
            o.failed = true;
            Platform::Print("overlays: paint kit %u: material %s not found; no overlay for it\n", o.paintKit,
                o.material.c_str());
            return false;
        }
        VFunc<void(__thiscall *)(void *)>(material, 0x30)(material); // IncrementReferenceCount: kept
        o.found = material;
    }
    return true;
}

// The overlay for an item's paint kit, or null
OverlayDef *OverlayFor(void *item)
{
    TakeOverlays();
    if (s_overlays.empty() || !item || !GetConfig().Cs2Overlays())
    {
        return nullptr;
    }
    const uint32_t kit = PaintKitOf(item);
    for (OverlayDef &o : s_overlays)
    {
        if (kit && o.paintKit == kit)
        {
            return &o;
        }
    }
    return nullptr;
}

// True when an overlay model for a gun is loaded and can be used.
bool OverlayReady(OverlayDef &o, void *viewmodel)
{
    if (!OverlayMaterial(o))
    {
        return false;
    }
    int type = -1;
    if (o.modelIndex != -1 && GeneratedModelReady(o.modelIndex, type))
    {
        return true;
    }
    const Clock::time_point now = Clock::now();
    if (now < o.nudgedAt + std::chrono::seconds{ 2 })
    {
        return false;
    }
    o.nudgedAt = now;
    if (o.modelIndex == -1)
    {
        const char *gunModel = EntityModelName(viewmodel);
        char gunPath[300];
        ModelPathOf(gunModel ? gunModel : "", gunPath, sizeof(gunPath));
        const char *why = "";
        int index = -1;
        if (RegisterGeneratedModel(o.model.c_str(), gunPath, index, why))
        {
            o.modelIndex = index;
        }
        else
        {
            Platform::Print("overlays: %s not taken by the engine yet: %s\n", o.model.c_str(), why);
        }
    }
    return o.modelIndex != -1 && GeneratedModelReady(o.modelIndex, type);
}

struct OverlaySwap
{
    void *item = nullptr;
    uint8_t *memory = nullptr;
    int count = 0;
};
OverlaySwap s_overlaySwap;
alignas(8) uint8_t s_overlayList[(kSlots + 2 + kMaxExtraSlots) * 12];
void *s_overlayItem;        // the item last looked at ...
uint64_t s_overlayItemId;   // ... and its id ...
uint32_t s_overlayItemKit;  // ... and its paint kit

// A charm's slots (see "charms and sticker slabs"): how many were added
int CharmExtras(void *viewmodel, void *item, void *definition, void **materials, const char **paths, int room, bool &waiting);
bool s_charmWaiting; // the gun in hand waits for its charm's models
extern bool s_charmFileLog; // "log 1" in the charm test file

// Before the gun in your hands is drawn: puts on the overlay that fits its skin.
void OverlayBegin(void *viewmodel, void *item)
{
    s_overlaySwap = OverlaySwap{};
    s_overlayActive = false;
    s_extraCount = 0;
    TakeOverlays();
    const bool overlaysOn = !s_overlays.empty() && GetConfig().Cs2Overlays();
    if (!viewmodel || !item)
    {
        return;
    }
    OverlayDef *overlay = nullptr;
    if (overlaysOn)
    {
        // runs every frame: the paint kit is read again only for another item
        const uint64_t itemId = ItemId(item);
        if (item != s_overlayItem || itemId != s_overlayItemId)
        {
            s_overlayItem = item;
            s_overlayItemId = itemId;
            s_overlayItemKit = PaintKitOf(item);
        }
        for (OverlayDef &o : s_overlays)
        {
            if (s_overlayItemKit && o.paintKit == s_overlayItemKit)
            {
                overlay = &o;
                break;
            }
        }
    }
    void *definition = s_itemStaticData(item, nullptr);
    if (!definition || !HookSlotCount(definition))
    {
        return;
    }
    // the extra slot: the overlay (when loaded)
    void *extraMaterials[kMaxExtraSlots] = {};
    const char *extraPaths[kMaxExtraSlots] = {};
    int extras = 0;
    bool waiting = false;
    if (overlay)
    {
        if (!OverlayReady(*overlay, viewmodel))
        {
            waiting = !overlay->failed;
            overlay = nullptr;
        }
        else
        {
            extraMaterials[extras] = overlay->found;
            extraPaths[extras] = overlay->model.c_str();
            extras++;
        }
    }
    bool remake = false;
    if (waiting)
    {
        s_overlayWaiting = true;
    }
    else if (s_overlayWaiting && extras)
    {
        // the gun's sticker models were made before the overlay
        // models were loaded: taken away, so the game makes them again, with them
        s_overlayWaiting = false;
        remake = true;
    }
    else if (!extras)
    {
        s_overlayWaiting = false; // nothing to wait for (a failed overlay, as before)
    }
    // a charm or sticker slab: its slots after the overlay's (6 Dec 2026)
    {
        bool charmWaiting = false;
        const int charms = CharmExtras(viewmodel, item, definition, extraMaterials + extras, extraPaths + extras,
            kMaxExtraSlots - extras, charmWaiting);
        extras += charms;
        if (charmWaiting)
        {
            s_charmWaiting = true;
        }
        else if (s_charmWaiting && charms)
        {
            s_charmWaiting = false; // made since the gun's sticker models were: made again, with it
            remake = true;
        }
        else if (!charms)
        {
            s_charmWaiting = false;
        }
    }
    if (remake)
    {
        s_removeVmStickers(viewmodel, nullptr);
    }
    if (!extras)
    {
        return;
    }
    const int slots = s_ogSlotCount(definition);
    uint8_t *memory = Read<uint8_t *>(item, s_offStickerList);
    const int count = Read<int>(item, s_offStickerCount);
    if (slots < 0 || slots > kSlots + 2 || count < 0 || count > kSlots + 2
        || (count && (!memory || !Readable(memory, static_cast<size_t>(count) * 12))))
    {
        return;
    }
    if (count)
    {
        memcpy(s_overlayList, memory, static_cast<size_t>(count) * 12);
    }
    for (int e = 0; e < extras; e++)
    {
        void **entry = reinterpret_cast<void **>(s_overlayList + (count + e) * 12);
        entry[0] = extraMaterials[e]; // first-person material (the attachment takes its own reference)
        entry[1] = extraMaterials[e];
        *reinterpret_cast<int *>(s_overlayList + (count + e) * 12 + 8) = slots + e;
        snprintf(s_extraPaths[e], sizeof(s_extraPaths[e]), "%s", extraPaths[e]);
    }
    s_overlaySwap.item = item;
    s_overlaySwap.memory = memory;
    s_overlaySwap.count = count;
    *reinterpret_cast<uint8_t **>(static_cast<uint8_t *>(item) + s_offStickerList) = s_overlayList;
    *reinterpret_cast<int *>(static_cast<uint8_t *>(item) + s_offStickerCount) = count + extras;
    s_overlaySlot = slots;
    s_extraCount = extras;
    snprintf(s_overlayPath, sizeof(s_overlayPath), "%s", overlay ? overlay->model.c_str() : "");
    s_overlayActive = true;
    if (s_charmFileLog)
    {
        static uint64_t s_saidExtras;
        const uint64_t said = Fnv64(s_extraPaths[extras - 1]) ^ (static_cast<uint64_t>(slots) << 40) ^ static_cast<uint64_t>(extras);
        if (said != s_saidExtras)
        {
            s_saidExtras = said;
            Platform::Print("charms: the game is shown %d extra slot(s) after its %d (sticker list %d long before)\n", extras, slots, count);
            for (int e = 0; e < extras; e++)
            {
                Platform::Print("charms:   slot %d: %s, material %p\n", slots + e + 1, s_extraPaths[e], extraMaterials[e]);
            }
        }
    }
    if (overlay && !overlay->said)
    {
        overlay->said = true;
        Platform::Print("overlays: paint kit %u: %s over the first-person gun (as slot %d)\n", overlay->paintKit,
            overlay->model.c_str(), slots + 1);
    }
}

// m_nBody's offset, from the entity's GetStudioBody (mov eax,[ecx+m_nBody] / ret)
int FindBodyOffset(void *entity)
{
    if (!entity || !s_vtBody || !Readable(entity, 4))
    {
        return 0;
    }
    void **vtable = Read<void **>(entity, 0);
    if (!Readable(vtable, s_vtBody + 4))
    {
        return 0;
    }
    const uint8_t *code = static_cast<const uint8_t *>(vtable[s_vtBody / 4]);
    if (!code || !InCode(const_cast<uint8_t *>(code)) || !Readable(code, 7) || code[0] != 0x8B || code[1] != 0x81
        || code[6] != 0xC3)
    {
        Platform::Print("overlays: GetStudioBody does not look as expected; overlays keep every bodygroup\n");
        return 0;
    }
    int offset;
    memcpy(&offset, code + 2, 4);
    return offset > 0x100 && offset < 0x4000 ? offset : 0;
}

uint32_t s_overlaySeenCount = 0xFFFFFFFF; // the viewmodel's sticker models when last looked through
uint32_t s_overlaySeenLast = 0xFFFFFFFF;

// After the gun in your hands is drawn: takes the overlay off again.
void OverlayEnd(void *viewmodel)
{
    s_overlayActive = false;
    if (!s_overlaySwap.item)
    {
        return;
    }
    uint8_t *item = static_cast<uint8_t *>(s_overlaySwap.item);
    *reinterpret_cast<uint8_t **>(item + s_offStickerList) = s_overlaySwap.memory;
    *reinterpret_cast<int *>(item + s_offStickerCount) = s_overlaySwap.count;
    s_overlaySwap = OverlaySwap{};

    // which of the viewmodel's sticker models is the overlay (looked for again only when they change)
    if (!viewmodel || !s_offVmStickerList)
    {
        return;
    }
    if (s_offBody < 0)
    {
        s_offBody = FindBodyOffset(viewmodel);
    }
    const int addonCount = Read<int>(viewmodel, s_offVmStickerCount);
    const uint32_t *addons = Read<const uint32_t *>(viewmodel, s_offVmStickerList);
    if (addonCount <= 0 || addonCount > kSlots + 4 || !Readable(addons, addonCount * 4))
    {
        return;
    }
    const uint32_t last = addons[addonCount - 1];
    if (static_cast<uint32_t>(addonCount) == s_overlaySeenCount && last == s_overlaySeenLast)
    {
        return;
    }
    s_overlaySeenCount = static_cast<uint32_t>(addonCount);
    if (s_charmFileLog)
    {
        Platform::Print("charms: the viewmodel now has %d sticker model(s):\n", addonCount);
        for (int i = 0; i < addonCount; i++)
        {
            void *addon = EntityFromHandle(addons[i]);
            const char *name = addon ? EntityModelName(addon) : nullptr;
            Platform::Print("charms:   %d: %s\n", i + 1, name ? name : (addon ? "(no model)" : "(gone)"));
        }
    }
    s_overlaySeenLast = last;
    s_overlayAddon = 0xFFFFFFFF;
    for (int i = addonCount - 1; i >= 0; i--)
    {
        void *addon = EntityFromHandle(addons[i]);
        const char *name = addon ? EntityModelName(addon) : nullptr;
        bool same = name != nullptr;
        for (size_t k = 0; same; k++)
        {
            char x = name[k], y = s_overlayPath[k];
            x = x == '\\' ? '/' : static_cast<char>(tolower(static_cast<unsigned char>(x)));
            y = y == '\\' ? '/' : static_cast<char>(tolower(static_cast<unsigned char>(y)));
            if (x != y)
            {
                same = false;
            }
            else if (!x)
            {
                break;
            }
        }
        if (same)
        {
            s_overlayAddon = addons[i];
            s_overlayAddonVm = HandleOf(viewmodel);
            HookAddonDraw(addon); // (installed once; usually already by the sticker placement)
            break;
        }
    }
}

