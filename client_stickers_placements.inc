// Part of client_stickers.cpp: Where each sticker is placed. What was found in client.dll, the items that
// have stickers, the placement stored on the item and the exact ones from the GC
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// --- what was found in client.dll ---------------------------------------------

// C_BaseCombatWeapon::ApplyThirdPersonStickers(C_BaseAnimating *target), thiscall
using ApplyFn = void(__fastcall *)(void *weapon, void *edx, void *target);
// C_BaseEntity::AddStudioMaterialDecal(const Ray_t &, IMaterial *, Vector up), thiscall
using DecalFn = void(__fastcall *)(void *entity, void *edx, const void *ray, void *material, float upX, float upY,
    float upZ);

ApplyFn s_ogApply;
DecalFn s_ogDecal;

void *s_cvarModelDecals;     // r_drawmodeldecals (the ConVar object)
void **s_modelRenderGlobal;  // where client.dll keeps its IVModelRender*
uint32_t s_vtCreateInstance; // on the entity's IClientRenderable (entity + 4)
uint32_t s_vtBody;           // GetStudioBody, on the entity
uint32_t s_offInstance;      // C_BaseEntity::m_ModelInstance (unsigned short)
uint32_t s_vtAddDecal;       // IVModelRender::AddDecal
uint32_t s_vtRemoveAllDecals;
uint32_t s_offStickerList;   // CEconItemView: { first, third, slot } x count
uint32_t s_offStickerCount;
uint32_t s_offWorldFlag;     // C_BaseWeaponWorldModel: "stickers applied" byte

void *s_entityList; // VClientEntityList003

bool s_enabled;

// --- placement -------------------------------------------------------------------

struct Placement
{
    bool set = false;
    float across = 0.0f;
    float up = 0.0f;
    float rotate = 0.0f;
    float size = 1.0f;
};

Placement s_slot[kSlots];
Placement s_all;
bool s_spray = false;
float s_push = 0.0f; // with spray: units to move the ray's start into the gun
bool s_log = false;    // "log 1": a line per deploy and per inspect view
bool s_logAll = false; // "log 2": every sticker placed, with timings

bool s_inspectDirty; // a placement changed: redo the open inspect view on its next Paint

FILETIME s_fileTime;
DWORD s_fileSize;
Clock::time_point s_nextPoll;

// --- what has stickers ---------------------------------------------------------

struct Target
{
    uint32_t target; // the model the stickers go on
    uint32_t weapon; // the gun whose stickers they are
    bool worldFlag;  // a held gun's world model, with its "applied" flag
    uint64_t itemId = 0; // the item whose stickers went on last (PlaceDecal), for ReapplyItems
};

std::vector<Target> s_targets;

// set by DecalThunk from the game's edi; only the main thread draws
void *s_item;
void *s_passEntity;
void *s_passItem;
int s_passLastSlot = -1;

// --- game calls --------------------------------------------------------------------

template<typename Fn>
Fn VFunc(void *object, uint32_t byteOffset)
{
    return reinterpret_cast<Fn>(Read<void *>(Read<void *>(object, 0), byteOffset));
}

void *ModelRender()
{
    return s_modelRenderGlobal ? *s_modelRenderGlobal : nullptr;
}

bool ModelDecalsOn()
{
    return VFunc<int(__thiscall *)(void *)>(s_cvarModelDecals, 0x34)(s_cvarModelDecals) != 0;
}

uint32_t HandleOf(void *entity)
{
    // IHandleEntity::GetRefEHandle, third in every entity's first vtable
    const uint32_t *handle = VFunc<const uint32_t *(__thiscall *)(void *)>(entity, 2 * 4)(entity);
    return handle ? *handle : 0xFFFFFFFF;
}

void *EntityFromHandle(uint32_t handle)
{
    if (handle == 0xFFFFFFFF)
    {
        return nullptr;
    }
    // IClientEntityList::GetClientEntityFromHandle
    return VFunc<void *(__thiscall *)(void *, uint32_t)>(s_entityList, 4 * 4)(s_entityList, handle);
}

// Remembers which weapon a sticker model belongs to, and forgets those that are
// gone.
void Remember(void *targetEntity, void *weaponEntity, bool worldFlag)
{
    const uint32_t target = HandleOf(targetEntity);
    const uint32_t weapon = HandleOf(weaponEntity);
    if (target == 0xFFFFFFFF || weapon == 0xFFFFFFFF)
    {
        return;
    }

    for (Target &known : s_targets)
    {
        if (known.target == target)
        {
            known.weapon = weapon;
            known.worldFlag = known.worldFlag || worldFlag;
            return;
        }
    }

    if (s_targets.size() >= 256)
    {
        // forget the ones that are gone
        std::vector<Target> alive;
        for (const Target &known : s_targets)
        {
            if (EntityFromHandle(known.target) && EntityFromHandle(known.weapon))
            {
                alive.push_back(known);
            }
        }
        s_targets.swap(alive);
    }

    if (s_targets.size() < 256)
    {
        s_targets.push_back({ target, weapon, worldFlag });
    }
}

// Which slot `material` is on, from the item's own list of sticker materials:
// { first-person material, third-person material, slot } per entry. Two slots
// with the same sticker share a material; the game goes through its slots in
// order, so within one pass the next slot up is the right one.
int SlotOf(void *entity, void *item, void *material)
{
    if (!item || !Readable(static_cast<uint8_t *>(item) + s_offStickerList, 4)
        || !Readable(static_cast<uint8_t *>(item) + s_offStickerCount, 4))
    {
        return -1;
    }

    const uint8_t *list = Read<const uint8_t *>(item, s_offStickerList);
    const int count = Read<int>(item, s_offStickerCount);
    if (!list || count <= 0 || count > 16 || !Readable(list, static_cast<size_t>(count) * 12))
    {
        return -1;
    }

    if (entity != s_passEntity || item != s_passItem)
    {
        s_passEntity = entity;
        s_passItem = item;
        s_passLastSlot = -1;
    }

    for (int round = 0; round < 2; round++)
    {
        for (int i = 0; i < count; i++)
        {
            const void *third = Read<const void *>(list, i * 12 + 4);
            const int slot = Read<int>(list, i * 12 + 8);
            if (third == material && slot > s_passLastSlot)
            {
                s_passLastSlot = slot;
                return slot;
            }
        }

        s_passLastSlot = -1; // nothing after the last one: a new pass
    }

    return -1;
}

// --- placement stored on the item ------------------------------------------------
//
// "sticker slot N placement" (attributes 280-284, sticker_placement.h). Read
// through the item's own IterateAttributes, the way the game's FindAttribute
// does it (client.dll: build a CAttributeIterator_GetTypedAttributeValue on the
// stack, call IEconItemInterface::IterateAttributes on it). That walks the
// item's GC data for your own items and, for everyone else's, the attributes
// the server networked with the weapon -- so a placement set on an item is
// seen by every player whose game has this hook.
//
// The iterator is ours: a five-entry vtable laid out like the game's
// IEconItemAttributeIterator as MSVC built it (destructor, then the four
// OnIterateAttributeValue overloads in reverse order of declaration, so the
// integer one -- which every stored_as_integer attribute comes through -- is
// the last; checked in Resolve against the game's own iterator).

bool s_attrEnabled;
uint32_t s_offItemInterface;   // CEconItemView -> its IEconItemInterface
uint32_t s_vtIterateAttributes;

struct AttrIterator
{
    void **vtable;
    uint32_t values[StickerPlacement::Slots];
    uint32_t found;
    uint32_t stickers; // slots with a sticker in them ("sticker slot N id", 113 + 4N)
};


void *__fastcall AttrIterDestroy(void *self, void *, int)
{
    return self;
}

bool __fastcall AttrIterIgnore(void *, void *, const void *, uint32_t)
{
    return true;
}

bool __fastcall AttrIterValue(AttrIterator *self, void *, const void *definition, uint32_t value)
{
    if (definition)
    {
        // IEconItemAttributeDefinition::GetDefinitionIndex, first in its vtable
        void *def = const_cast<void *>(definition);
        const uint16_t index = VFunc<uint16_t(__thiscall *)(void *)>(def, 0)(def);
        const uint32_t slot = static_cast<uint32_t>(index) - StickerPlacement::AttributeSlot0;
        if (slot < static_cast<uint32_t>(StickerPlacement::Slots))
        {
            self->values[slot] = value;
            self->found |= 1u << slot;
        }
        const int kitSlot = StickerPlacement::StickerSlotOfAttribute(index);
        if (kitSlot >= 0 && kitSlot < StickerPlacement::Slots && value)
        {
            self->stickers |= 1u << kitSlot;
        }
    }
    return true; // keep going: several slots may be set
}

void *s_attrIterVtable[5] = { reinterpret_cast<void *>(&AttrIterDestroy), reinterpret_cast<void *>(&AttrIterIgnore),
    reinterpret_cast<void *>(&AttrIterIgnore), reinterpret_cast<void *>(&AttrIterIgnore),
    reinterpret_cast<void *>(&AttrIterValue) };

// GetItemID sits 11 entries before IterateAttributes in IEconItemInterface
// (2017 econ_item_interface.h; IterateAttributes found at +64h here).
constexpr uint32_t kVtGetItemId = 0x38;

// The game's 64-bit id of a CEconItemView (csgo_gc: inventory.txt key << 32 | account).
uint64_t ItemId(void *item)
{
    if (!item || !s_attrEnabled || s_vtIterateAttributes != kVtGetItemId + 11 * 4)
    {
        return 0;
    }
    void *iface = static_cast<uint8_t *>(item) + s_offItemInterface;
    return VFunc<uint64_t(__thiscall *)(void *)>(iface, kVtGetItemId)(iface);
}

// --- the exact placements, from the GC (20 Oct 2026) -----------------------------
//
// A placement used to be exactly its packed attribute (sticker_placement.h:
// 1/8 of a unit, 2.8 degrees), because that was all the item carried. Now
// the GC keeps every placement as four floats, saved with the item through
// the launcher and the host (Inventory::ReadPlacements / WritePlacements),
// and hands them here (SetPlacement) -- so the editor can step as finely as
// it likes (ctrl). The packed attribute is still set on the item, as what a
// client falls back on for an item no GC has told it about (an older server
// or player).
//
// Since 21 Oct 2026 OTHER players' exact placements come here too: each
// player's GC sends the match a sheet of its equipped items' placements and
// the server passes it on (sticker_sheet.h, SetOthersPlacements), so another
// player's craft is drawn from the same four floats its owner's is -- not
// from the packed copy, which is an eighth of a unit and 2.8 degrees a step
// and may not even reach us (an item carries at most 32 attributes over the
// network; the server takes the packed copies off a gun that would carry
// more).
struct ItemPlacements
{
    uint32_t packed[StickerPlacement::Slots]; // attributes 280 + N, 0 for none
    Placement exact[StickerPlacement::Slots];  // the GC's own (or the owner's, for another player's), when set
};
std::mutex s_placementLock; // the GC's thread writes, the game's reads
std::unordered_map<uint64_t, std::array<Placement, StickerPlacement::Slots>> s_exactPlacements;
struct OthersPlacements
{
    uint64_t owner = 0; // the steam id whose sheet it came in
    std::array<Placement, StickerPlacement::Slots> placements;
};
std::unordered_map<uint64_t, OthersPlacements> s_othersPlacements; // by item id; guarded by s_placementLock
std::vector<uint64_t> s_othersMoved; // items a sheet moved stickers on: drawn again (Update); guarded by s_placementLock

// The exact sticker places of an item: from your own GC for your items, from the
// server's sheet for other players.
void ExactPlacementsOf(uint64_t itemId, Placement (&out)[StickerPlacement::Slots])
{
    for (Placement &p : out)
    {
        p = Placement{};
    }
    if (!itemId)
    {
        return;
    }
    std::lock_guard<std::mutex> lock(s_placementLock);
    const auto found = s_exactPlacements.find(itemId);
    if (found != s_exactPlacements.end())
    {
        for (int slot = 0; slot < StickerPlacement::Slots; slot++)
        {
            out[slot] = found->second[static_cast<size_t>(slot)];
        }
        return;
    }
    // another player's, from their sheet (the player's own GC wins: it is
    // the one that knows its own items)
    const auto other = s_othersPlacements.find(itemId);
    if (other != s_othersPlacements.end())
    {
        for (int slot = 0; slot < StickerPlacement::Slots; slot++)
        {
            out[slot] = other->second.placements[static_cast<size_t>(slot)];
        }
    }
}

// The placement of every slot on `item` (a CEconItemView): the packed
// attribute, and the exact one when the GC has it; and, if asked, which slots
// have a sticker in them at all. True when any slot has a placement.
bool ReadItemPlacements(void *item, ItemPlacements &out, uint32_t *stickers = nullptr)
{
    memset(out.packed, 0, sizeof(out.packed));
    for (Placement &p : out.exact)
    {
        p = Placement{};
    }
    if (stickers)
    {
        *stickers = 0;
    }
    if (!s_attrEnabled || !item)
    {
        return false;
    }

    void *iface = static_cast<uint8_t *>(item) + s_offItemInterface;
    if (!Readable(iface, 4))
    {
        return false;
    }

    AttrIterator iterator = {};
    iterator.vtable = s_attrIterVtable;
    VFunc<void(__thiscall *)(void *, void *)>(iface, s_vtIterateAttributes)(iface, &iterator);
    memcpy(out.packed, iterator.values, sizeof(out.packed));
    if (stickers)
    {
        *stickers = iterator.stickers;
    }
    bool any = iterator.found != 0;
    ExactPlacementsOf(ItemId(item), out.exact);
    for (const Placement &p : out.exact)
    {
        any = any || p.set;
    }
    return any;
}

// The sticker being applied (see "placing a sticker as it is applied").
struct ApplyEdit
{
    uint64_t itemId = 0;
    int slot = -1;
    Placement value;
    bool moved = false;
    float sizeMax = StickerPlacement::SizeMax; // the most the size may grow to here (set as the slot is drawn)
    Clock::time_point changed;     // when value last changed (the shading is baked for where it settles)
    bool settled = false;          // kSettle after that change: the view was drawn once more with the bake
};
constexpr std::chrono::milliseconds kSettle{ 250 };
ApplyEdit s_apply;                 // guarded by s_applyLock
uint64_t s_lockedItemId;           // the last applied (item, slot): not editable again
int s_lockedSlot = -1;
std::mutex s_applyLock;
int *s_previewSlot;          // the game's "last previewed in slot"
uint64_t *s_previewItemId;   // ... and "on item"
void **s_previewPanel;       // the panel stickers are previewed in

// Where a slot's sticker goes: a line for it in the test file wins (so the
// file can preview a change), then the item's own attribute, else nowhere
// (the game's spot). `storage` holds a value decoded from the item.
const Placement *PlacementFor(int slot, const ItemPlacements &fromItem, Placement &storage)
{
    if (slot < 0 || slot >= kSlots)
    {
        return nullptr;
    }
    if (s_slot[slot].set)
    {
        return &s_slot[slot];
    }
    if (s_all.set)
    {
        return &s_all;
    }
    if (slot < StickerPlacement::Slots && fromItem.exact[slot].set)
    {
        return &fromItem.exact[slot]; // the GC's own, exact
    }

    StickerPlacement::Value value;
    if (slot < StickerPlacement::Slots && StickerPlacement::Decode(fromItem.packed[slot], value))
    {
        storage.set = true;
        storage.across = value.across;
        storage.up = value.up;
        storage.rotate = value.rotate;
        storage.size = value.size;
        return &storage;
    }
    return nullptr;
}

