// Part of client_stickers.cpp: Placing a sticker as it is applied. The mouse and the keys
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// --- placing a sticker as it is applied (14 Oct 2026) ---------------------------------
//
// A sticker's placement can only be chosen while it is being applied, in the
// game's apply-sticker view; once applied it stays where it was put.
//
// HOW THE GAME PREVIEWS A STICKER BEING APPLIED. InventoryAPI's
// PreviewStickerInModelPanel (0x105D0B60 here) puts the sticker on the
// inspected item in the chosen slot, has the preview panel (the one in a global,
// 0x1534D0AC) build its scene again -- through ApplyInitialConfiguration, so
// PrepareInspect and the copy are already in play -- and then writes down the
// slot (a global, 0x10DB9768) and the item's id (0x15349328, 64 bits). The
// apply itself checks the item and slot against those before it sends
// CMsgApplySticker to the GC (csgo_gc's Inventory::ApplySticker).
//
// SO, while an inspect view is open on the item those globals name, and that
// slot really has a sticker in it (the previewed one), and it has not just
// been applied, the editor is on for that one slot:
//
//   hold the right mouse button and drag   move it (as you look at it: right is
//                                          its right, up its up; shift: faster)
//   W A S D                                nudge it (1/8 unit, the finest the
//                                          item stores; shift: 1)
//   Q  E                                   turn it (2.8 degrees; shift: 45)
//   Z  X  (or - =)                         shrink / grow it (0.025; shift: 0.25)
//   R                                      put it back on the slot's spot
//   F                                      the grid on and off (GridMaterial)
//
// Keys are read only then. What it does is said in the game console (`). When the game's Apply goes through,
// Inventory::ApplySticker takes the placement (TakeApplyPlacement) and stores it
// on the item as attribute 280 + slot with the sticker; from then on the slot
// is locked here and only the host could change it.

using MsgFn = void(__cdecl *)(const char *, ...);
MsgFn s_consoleMsg; // tier0's Msg

void Say(const char *format, ...)
{
    char text[512];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    Platform::Print("stickers: editor: %s\n", text);
    if (s_consoleMsg)
    {
        s_consoleMsg("[stickers] %s\n", text);
    }
}

// The slot being applied on the open inspect view's item, or -1 (and why).
int ApplySlot(const char *&why)
{
    why = "no preview";
    if (!s_previewSlot || !s_previewItemId)
    {
        return -1;
    }
    why = "no inspect view is held";
    if (!InspectOpen())
    {
        return -1;
    }
    const int slot = *s_previewSlot;
    why = "no slot previewed";
    if (slot < 0 || slot >= StickerPlacement::Slots)
    {
        return -1;
    }
    const uint64_t id = ItemId(s_inspect.item);
    why = "the inspect view shows another item";
    if (!id || id != *s_previewItemId)
    {
        return -1;
    }
    why = "that slot was just applied";
    if (id == s_lockedItemId && slot == s_lockedSlot)
    {
        return -1;
    }
    // the inspect view held is the panel stickers are previewed in. (Not the
    // item's sticker list: the game rebuilds it just after the preview, so a
    // check on it turned the editor off one frame after it came on.)
    why = "the inspect view held is not the preview panel";
    if (!s_previewPanel || !s_inspect.panel || *s_previewPanel != s_inspect.panel)
    {
        return -1;
    }
    // ... and was set up with a sticker in that slot: the apply view's preview
    // (CUI_ItemPreviewPanel::ApplySticker puts the sticker's id on the item,
    // sets the scene up -- which is when the view is held -- and takes the id
    // off again). The game's "last previewed" slot and item stay as they are
    // when the apply view is closed without applying, and the preview panel
    // is simply the last one launched (every LaunchPanel sets it), so the
    // editor came on in the inventory's own inspect of that item, with the
    // grid, and an added slot's sticker shown as being placed (20 Oct
    // 2026). An inspect of the item finds the slot empty (or, once applied,
    // locked above).
    why = "the view was not set up with a sticker in that slot (not the apply view)";
    if (!(s_inspect.stickersAtHold & (1u << slot)))
    {
        return -1;
    }
    why = "";
    return slot;
}

// Held now: the system's async state, or this thread's own key state (one of
// the two may not see the game's input, depending on how it reads it).
bool KeyDown(int key)
{
    return ((GetAsyncKeyState(key) | GetKeyState(key)) & 0x8000) != 0;
}

// true on the press, then repeating while held
bool Pressed(int key)
{
    struct KeyState
    {
        bool down;
        Clock::time_point next;
    };
    static KeyState s_keys[256];
    KeyState &state = s_keys[key & 0xFF];
    const bool down = KeyDown(key);
    const auto now = Clock::now();
    if (!down)
    {
        state.down = false;
        return false;
    }
    if (!state.down)
    {
        state.down = true;
        state.next = now + std::chrono::milliseconds{ 350 };
        return true;
    }
    if (now >= state.next)
    {
        state.next = now + std::chrono::milliseconds{ 50 };
        return true;
    }
    return false;
}

// both are always read, so each key's held state stays up to date
bool PressedEither(int key, int other)
{
    const bool first = Pressed(key);
    const bool second = Pressed(other);
    return first || second;
}

// true on the press only (a toggle)
bool Tapped(int key)
{
    static bool s_was[256];
    bool &was = s_was[key & 0xFF];
    const bool down = KeyDown(key);
    const bool tapped = down && !was;
    was = down;
    return tapped;
}

// --- the editor's state for the apply view's panel (19 Oct 2026) -------------
//
// The apply view (code.pbin, popup_capability_can_sticker, patched by
// tools/pbin_sticker_ui.py) shows the editor's controls and the placement as
// it is. It reads the client cvar cs_sticker_edit, which it makes itself
// with setinfo when it opens (Panorama can run console commands and read
// any cvar; a cvar of our own would mean an engine ConVar object of our
// own). This side finds it through the engine's ICvar (VEngineCvar007 and
// FindVar, as refund.cpp does on the server) and sets it through the
// ConVar's SetValue -- the slot after GetInt, which r_drawmodeldecals is
// read with (CollectBakes). The value is read back after the first set, and
// the panel is left to its controls if it did not take. The cvar's userinfo
// flag is cleared first: setinfo makes userinfo cvars, and the editor's
// state has no business in what is sent to servers.
//
//   "<state>;<slot>;<across>;<up>;<rotate>;<size>;<grid>;<size max>"
//   state 0: nothing being placed; 1 on the slot's own spot; 2 moved
constexpr const char *kHudCvar = "cs_sticker_edit";
constexpr uint32_t kCvarFindVar = 16 * 4;    // ICvar::FindVar (refund_sdk.h, confirmed there)
constexpr uint32_t kConVarSetValue = 14 * 4; // ConVar::SetValue(const char *): after GetInt (13)
constexpr int kFcvarUserInfo = 1 << 9;
void *s_cvarSystem;
void *s_hudVar;
int s_hudString = -1; // the ConVar's value string's offset, once calibrated
bool s_hudOff;
Clock::time_point s_hudNextFind;
char s_hudLast[160];

// Finds the console setting we use to pass sticker positions from the menu page.
bool FindHudVar()
{
    if (s_hudVar)
    {
        return true;
    }
    const auto now = Clock::now();
    if (s_hudOff || now < s_hudNextFind)
    {
        return false;
    }
    s_hudNextFind = now + std::chrono::seconds{ 2 };
    if (!s_cvarSystem)
    {
        HMODULE vstdlib = GetModuleHandleA("vstdlib.dll");
        using CreateInterfaceFn = void *(*)(const char *, int *);
        auto factory = vstdlib ? reinterpret_cast<CreateInterfaceFn>(reinterpret_cast<void *>(GetProcAddress(vstdlib, "CreateInterface")))
                               : nullptr;
        s_cvarSystem = factory ? factory("VEngineCvar007", nullptr) : nullptr;
        if (!s_cvarSystem)
        {
            Platform::Print("stickers: editor: no VEngineCvar007; the apply view shows the controls only\n");
            s_hudOff = true;
            return false;
        }
    }
    void *var = VFunc<void *(__thiscall *)(void *, const char *)>(s_cvarSystem, kCvarFindVar)(s_cvarSystem, kHudCvar);
    if (!var || !Readable(var, 0x50))
    {
        return false; // not made yet: the panel makes it as it opens
    }
    const char *name = Read<const char *>(var, 12);
    if (!name || !Readable(name, 32) || strcmp(name, kHudCvar) != 0)
    {
        Platform::Print("stickers: editor: FindVar gave something else for %s; the apply view shows the controls only\n", kHudCvar);
        s_hudOff = true;
        return false;
    }
    // m_pParent points at the cvar itself; m_pszDefaultValue, then the value
    // string, follow it (the layout refund.cpp calibrates the same way)
    for (int offset = 16; offset <= 72 && s_hudString < 0; offset += 4)
    {
        if (Read<void *>(var, offset) == var)
        {
            s_hudString = offset + 8;
        }
    }
    if (s_hudString < 0)
    {
        Platform::Print("stickers: editor: the ConVar's layout is not as expected; the apply view shows the controls only\n");
        s_hudOff = true;
        return false;
    }
    const int flags = Read<int>(var, 20);
    if (flags & kFcvarUserInfo)
    {
        *reinterpret_cast<int *>(static_cast<uint8_t *>(var) + 20) = flags & ~kFcvarUserInfo;
    }
    s_hudVar = var;
    return true;
}

// Tells the menu page what the sticker editor is showing.
void PublishEditor(const char *text)
{
    if (s_hudOff || strcmp(text, s_hudLast) == 0)
    {
        return;
    }
    if (!FindHudVar())
    {
        return;
    }
    VFunc<void(__thiscall *)(void *, const char *)>(s_hudVar, kConVarSetValue)(s_hudVar, text);
    snprintf(s_hudLast, sizeof(s_hudLast), "%s", text);
    static bool s_checked;
    if (!s_checked)
    {
        s_checked = true;
        const char *back = Read<const char *>(s_hudVar, s_hudString);
        if (!back || !Readable(back, 160) || strcmp(back, text) != 0)
        {
            Platform::Print("stickers: editor: %s did not take the state (it reads \"%.40s\"); the apply view shows the controls only\n",
                kHudCvar, back && Readable(back, 40) ? back : "?");
            s_hudOff = true;
            return;
        }
        Platform::Print("stickers: editor: the apply view follows the placement (%s)\n", kHudCvar);
    }
}

void SayApply(const Placement &value)
{
    const char *limit = value.size >= s_apply.sizeMax - 0.001f ? " (the largest here)"
                                                                : (value.size <= StickerPlacement::SizeMin + 0.001f ? " (the smallest)" : "");
    Say("slot %d: across %.3f  up %.3f  rotate %.2f  size %.3f%s", s_apply.slot + 1,
        static_cast<double>(value.across), static_cast<double>(value.up), static_cast<double>(value.rotate),
        static_cast<double>(value.size), limit);
}

// Reads what the player is doing in the apply view: which slot, where, how big
// and how turned.
void Editor()
{
    GC_ZONE("gc.stickers.Editor"); // profiling build only
    static bool s_dragging;
    static POINT s_lastCursor;
    static float s_dragAcross, s_dragUp;

    // The slot applied last stays locked until another slot or item is
    // previewed, or the GC says the sticker was scraped off (StickerScraped).
    // (It was let go when the apply view closed, but the "new item" view that
    // follows an apply previews the same slot on the same item, and the
    // sticker could be moved there, to no end; then it was let go when the
    // item's material list lacked the slot, which it does for a moment after
    // every apply -- 14 Oct 2026.)
    if (s_lockedSlot >= 0 && s_previewSlot && s_previewItemId
        && (*s_previewSlot != s_lockedSlot || *s_previewItemId != s_lockedItemId))
    {
        s_lockedSlot = -1;
        s_lockedItemId = 0;
    }

    const char *why = "";
    const int slot = ApplySlot(why);
    const uint64_t id = slot >= 0 ? ItemId(s_inspect.item) : 0;

    // in a match: no preview, nothing being placed, so no keys to read
    if (slot < 0 && s_apply.slot < 0 && !(s_previewItemId && *s_previewItemId))
    {
        s_dragging = false;
        return;
    }

    std::lock_guard<std::mutex> lock(s_applyLock);
    if (slot < 0)
    {
        if (s_apply.slot >= 0)
        {
            s_apply = ApplyEdit{}; // the apply view closed, or another one
            s_grid = s_gridDefault;
            s_inspectDirty = true;
        }
        if (s_hudLast[0] && strcmp(s_hudLast, "0") != 0)
        {
            PublishEditor("0");
        }
        s_dragging = false;
        // Right button held with a sticker previewed but nothing to place:
        // say why, once per press, so a dead right-click can be understood.
        static bool s_saidWhy;
        const bool previewing = s_previewSlot && s_previewItemId && *s_previewItemId && *s_previewSlot >= 0
            && *s_previewSlot < StickerPlacement::Slots;
        if (KeyDown(VK_RBUTTON))
        {
            // (not in a plain inspect of the item last previewed on: nothing
            // is wrong there, the right button just turns nothing)
            if (previewing && !s_saidWhy && !strstr(why, "not the apply view"))
            {
                s_saidWhy = true;
                Say("not placing slot %d: %s (held %p, preview panel %p, item %llx, inspect item %llx)",
                    *s_previewSlot + 1, why, static_cast<void *>(s_heldRenderer),
                    s_previewPanel ? *s_previewPanel : nullptr,
                    static_cast<unsigned long long>(*s_previewItemId),
                    static_cast<unsigned long long>(s_inspect.item ? ItemId(s_inspect.item) : 0));
            }
        }
        else
        {
            s_saidWhy = false;
        }
        return;
    }
    if (id != s_apply.itemId || slot != s_apply.slot)
    {
        s_apply = ApplyEdit{};
        s_apply.itemId = id;
        s_apply.slot = slot;
        s_apply.value.set = true;
        // An added slot has no spot of its own: its patch is a copy of another
        // slot's ("<that>_extraN.mdl" in the schema; or it is past the game's
        // own five). It is placed from the start, so what is applied always
        // carries a placement and the borrowed patch is never shown.
        void *definition = s_inspect.item ? s_itemStaticData(s_inspect.item, nullptr) : nullptr;
        const char *geometry = definition && s_vtStickerGeometry
            ? VFunc<const char *(__thiscall *)(void *, int)>(definition, s_vtStickerGeometry)(definition, slot) : nullptr;
        const bool added = slot >= kBoneSlots || (geometry && Readable(geometry, 8) && strstr(geometry, "_extra"));
        s_apply.moved = added;
        s_inspectDirty = true;
        s_hudLast[0] = 0; // the view makes its cvar afresh as it opens: say it all again
        Say("placing the sticker in slot %d: hold the right mouse button and drag to move it (shift fast, ctrl slow), "
            "W A S D nudge, Q E turn, Z X size, R resets, F the grid. Apply in the game to stick it there.%s", slot + 1,
            added ? " (An added slot: it starts on another slot's spot, move it.)" : "");
    }

    // Not checked against the window in front: in this setup the foreground
    // window's process never matched the game's (14 Oct 2026), so the keys
    // were never read. The keys are only read in the apply view anyway. Said
    // once, to see what the window in front was.
    static bool s_windowSaid;
    if (!s_windowSaid)
    {
        s_windowSaid = true;
        HWND window = GetForegroundWindow();
        DWORD process = 0;
        if (window)
        {
            GetWindowThreadProcessId(window, &process);
        }
        char title[64] = {};
        if (window)
        {
            GetWindowTextA(window, title, sizeof(title));
        }
        Platform::Print("stickers: editor: window in front: process %lu (the game is %lu), \"%s\"\n",
            static_cast<unsigned long>(process), static_cast<unsigned long>(GetCurrentProcessId()), title);
    }

    // shift: big steps; ctrl: very small ones (19 Oct 2026). The steps
    // are the editor's own: a placement is kept as floats since 20 Oct 2026
    // (the GC saves them with the item through the launcher and the host),
    // so nothing here has to land on what the packed attribute can hold.
    const bool big = KeyDown(VK_SHIFT);
    const bool fine = KeyDown(VK_CONTROL);
    Placement value = s_apply.value;
    bool changed = false;

    // dragging with the right mouse button: 1/64-unit steps of what moved
    POINT cursor;
    if (KeyDown(VK_RBUTTON) && GetCursorPos(&cursor))
    {
        if (!s_dragging)
        {
            s_dragging = true;
            s_lastCursor = cursor;
            s_dragAcross = 0.0f;
            s_dragUp = 0.0f;
        }
        constexpr float kDragStep = 1.0f / 64.0f;
        const float perPixel = big ? 0.025f : (fine ? 0.0015f : 0.006f);
        s_dragAcross += static_cast<float>(cursor.x - s_lastCursor.x) * perPixel;
        s_dragUp -= static_cast<float>(cursor.y - s_lastCursor.y) * perPixel;
        s_lastCursor = cursor;
        const int across = static_cast<int>(s_dragAcross / kDragStep);
        const int up = static_cast<int>(s_dragUp / kDragStep);
        if (across || up)
        {
            value.across += static_cast<float>(across) * kDragStep;
            value.up += static_cast<float>(up) * kDragStep;
            s_dragAcross -= static_cast<float>(across) * kDragStep;
            s_dragUp -= static_cast<float>(up) * kDragStep;
            changed = true;
        }
    }
    else if (s_dragging)
    {
        s_dragging = false;
        if (s_apply.moved)
        {
            SayApply(s_apply.value);
        }
    }

    const float step = big ? 1.0f : (fine ? 1.0f / 64.0f : 0.125f);
    bool keyed = false;
    if (Pressed('A')) { value.across -= step; keyed = true; }
    if (Pressed('D')) { value.across += step; keyed = true; }
    if (Pressed('W')) { value.up += step; keyed = true; }
    if (Pressed('S')) { value.up -= step; keyed = true; }
    const float turn = big ? 15.0f : (fine ? 0.25f : 2.0f);
    if (Pressed('Q')) { value.rotate -= turn; keyed = true; }
    if (Pressed('E')) { value.rotate += turn; keyed = true; }
    const float grow = big ? 0.25f : (fine ? 0.005f : 0.025f);
    if (PressedEither('Z', VK_OEM_MINUS)) { value.size -= grow; keyed = true; }
    if (PressedEither('X', VK_OEM_PLUS)) { value.size += grow; keyed = true; }
    // within half the slot's size and 110% of the gun's largest sticker
    // (PlacedHalf): the stored range is wider than any gun wants
    value.size = value.size < StickerPlacement::SizeMin ? StickerPlacement::SizeMin
                                                        : (value.size > s_apply.sizeMax ? s_apply.sizeMax : value.size);
    if (Pressed('R'))
    {
        value = Placement{};
        value.set = true;
        keyed = true;
    }
    if (Tapped('F'))
    {
        s_grid = !s_grid;
        s_inspectDirty = true;
        Say("grid %s", s_grid ? "on" : "off");
    }

    if (changed || keyed)
    {
        // kept inside what is storable (sticker_placement.h: the ranges,
        // not the steps), tidied to 1/1000, the turn to 0..360
        value.across = std::round(std::fmax(-StickerPlacement::AcrossMax, std::fmin(StickerPlacement::AcrossMax, value.across)) * 1000.0f) / 1000.0f;
        value.up = std::round(std::fmax(-StickerPlacement::UpMax, std::fmin(StickerPlacement::UpMax, value.up)) * 1000.0f) / 1000.0f;
        value.rotate = std::fmod(value.rotate, 360.0f);
        value.rotate = value.rotate < 0.0f ? value.rotate + 360.0f : value.rotate;
        value.rotate = std::round(value.rotate * 100.0f) / 100.0f;
        value.size = std::round(value.size * 1000.0f) / 1000.0f;
        value.set = true;
        s_apply.value = value;
        s_apply.moved = true;
        s_apply.changed = Clock::now();
        s_apply.settled = false;
        s_inspectDirty = true;
        if (keyed)
        {
            SayApply(value);
        }
    }
    else if (s_apply.moved && !s_apply.settled && Clock::now() - s_apply.changed >= kSettle)
    {
        // held still: drawn once more, with the shading baked for the spot
        // (PlacementAo takes a bake only once the sticker has settled, so a
        // drag does not mount a texture for every step it passes through)
        s_apply.settled = true;
        s_inspectDirty = true;
    }

    // the apply view's panel
    char state[160];
    snprintf(state, sizeof(state), "%d;%d;%.3f;%.3f;%.2f;%.3f;%d;%.3f", s_apply.moved ? 2 : 1, s_apply.slot + 1,
        static_cast<double>(s_apply.value.across), static_cast<double>(s_apply.value.up),
        static_cast<double>(s_apply.value.rotate), static_cast<double>(s_apply.value.size), s_grid ? 1 : 0,
        static_cast<double>(s_apply.sizeMax));
    PublishEditor(state);
}

