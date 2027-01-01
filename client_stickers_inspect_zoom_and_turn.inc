// Part of client_stickers.cpp: Zooming and turning the gun in the inspect view, about the item's centre
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// --- zooming the inspect view with the mouse wheel (14 Oct 2026) -------------
//
// The panel's renderer keeps the camera's field of view at +2C08h: set from
// the manifest's root_camera_fov when the scene is set up, read whenever the
// view is drawn. It draws again when its changed byte (+2E06h) is set. A
// low-level mouse hook, on the game's main thread (which pumps messages, so
// the hook is called), counts wheel turns over the game's own window; each
// notch scales the field of view by 0.85 (in) or 1/0.85 (out), between 3 and
// 100 degrees. Setting up a scene again (another slot previewed) puts it back.
constexpr uint32_t kRendererFov = 0x2C08;
HHOOK s_wheelHook;
volatile LONG s_wheelDelta; // in WHEEL_DELTA units, summed since last applied

// A hook on this thread's own mouse messages (WH_MOUSE), not a low-level
// one: a low-level hook has every mouse event in the system wait on the
// game's thread, and stayed in while playing (14 Oct 2026). This one costs
// nothing outside the game's own message loop, and is only in while a view
// that can be turned is held.
LRESULT CALLBACK WheelHook(int code, WPARAM wParam, LPARAM lParam)
{
    if (code == HC_ACTION && wParam == WM_MOUSEWHEEL && lParam)
    {
        const MOUSEHOOKSTRUCTEX *mouse = reinterpret_cast<const MOUSEHOOKSTRUCTEX *>(lParam);
        InterlockedExchangeAdd(&s_wheelDelta, static_cast<short>(HIWORD(mouse->mouseData)));
    }
    return CallNextHookEx(s_wheelHook, code, wParam, lParam);
}

void InstallWheelHook()
{
    if (s_wheelHook)
    {
        return;
    }
    HMODULE self = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<const char *>(&WheelHook), &self);
    s_wheelHook = SetWindowsHookExW(WH_MOUSE, &WheelHook, self, GetCurrentThreadId());
    if (s_log || !s_wheelHook)
    {
        Platform::Print(s_wheelHook ? "stickers: inspect: the mouse wheel zooms\n"
                                    : "stickers: inspect: no mouse wheel hook (error %lu)\n",
            static_cast<unsigned long>(GetLastError()));
    }
}

void RemoveWheelHook()
{
    if (s_wheelHook)
    {
        UnhookWindowsHookEx(s_wheelHook);
        s_wheelHook = nullptr;
        InterlockedExchange(&s_wheelDelta, 0);
    }
}

// Applies the wheel turns since last time to the held inspect view.
void ZoomInspect()
{
    const LONG delta = InterlockedExchange(&s_wheelDelta, 0);
    if (!delta || !InspectOpen() || !Readable(s_heldRenderer, kRendererFov + 4))
    {
        return;
    }
    float fov = Read<float>(s_heldRenderer, kRendererFov);
    if (!(fov > 0.5f && fov < 179.0f))
    {
        return;
    }
    fov *= std::pow(0.85f, static_cast<float>(delta) / WHEEL_DELTA);
    fov = fov < 3.0f ? 3.0f : (fov > 100.0f ? 100.0f : fov);
    memcpy(s_heldRenderer + kRendererFov, &fov, sizeof(fov));
    s_heldRenderer[kRendererChanged] = 1;
    // Every frame the panel copies the camera preset in use back over the
    // field (the preset blend's end state: pos, pivot and fov[] from
    // camera_preset_add), so a wheel turn lasted one frame (54 -> 45.9 -> 54,
    // 14 Oct 2026). The presets sit at renderer+3C4h, 56 bytes each, 3D0h of
    // them, 3D8h the one in use, its field of view at +34h: changed as well.
    if (Readable(s_heldRenderer, 0x3DC))
    {
        uint8_t *presets = Read<uint8_t *>(s_heldRenderer, 0x3C4);
        const int presetCount = Read<int>(s_heldRenderer, 0x3D0);
        const int preset = Read<int>(s_heldRenderer, 0x3D8);
        if (presets && preset >= 0 && preset < presetCount && presetCount < 64
            && Writable(presets + preset * 56, 56))
        {
            const float was = Read<float>(presets + preset * 56, 0x34);
            if (was > 0.5f && was < 179.0f)
            {
                memcpy(presets + preset * 56 + 0x34, &fov, sizeof(fov));
            }
        }
    }
    // The field at +2C08h alone changed nothing on screen (14 Oct 2026): the
    // panel hands it to the scene's camera when it sets the scene up, as
    // root_camera_fov is applied --
    //   mov eax,[panel+184h] ; cmp [eax+18h],0 ; mov eax,[eax+0D8h]
    //   mov ecx,[eax+20h] ; push fov ; call [[ecx]+134h]
    // -- so the same call is made here.
    const uint8_t *panel = static_cast<const uint8_t *>(s_inspect.panel);
    const uint8_t *sceneItem = panel && Readable(panel, 0x190) ? Read<const uint8_t *>(panel, 0x184) : nullptr;
    const uint8_t *holder = sceneItem && Readable(sceneItem, 0xE0) && Read<int>(sceneItem, 0x18)
        ? Read<const uint8_t *>(sceneItem, 0xD8) : nullptr;
    void *camera = holder && Readable(holder, 0x24) ? Read<void *>(holder, 0x20) : nullptr;
    const void *const *vtable = camera && Readable(camera, 4) ? Read<const void *const *>(camera, 0) : nullptr;
    if (vtable && Readable(vtable, 0x138) && Readable(vtable[0x134 / 4], 1))
    {
        VFunc<void(__thiscall *)(void *, float)>(camera, 0x134)(camera, fov);
    }
    if (s_log)
    {
        Platform::Print("stickers: inspect: field of view %.1f%s\n", static_cast<double>(fov),
            vtable ? "" : " (the camera was not found)");
    }
}

// --- turning the gun in the inspect view (14 Oct 2026) ----------------------
//
// The preview panel (CUI_ItemPreviewPanel) turns its item about the axes the
// manifest's item_rotate names, in that order: a count at +220h, the axis of
// each (0 x, 1 y, 2 z; 4 none) at +224h, its limits (min, max; max below min
// means none) at +230h, its direction (+-1) at +248h, and per axis a target
// angle at +1D0h (12 bytes apart) that the panel eases the shown angle (+1CCh)
// towards every frame, keeping it within the limits. The game's own mouse drag
// only ever reached the first axis here (dragging up or down did nothing,
// 14 Oct 2026), so: the middle mouse button dragged, or the arrow keys, turn
// the first axis by what moved sideways and the second by what moved up or
// down, straight into those targets. Half a degree a pixel, two a frame held.
bool KeyDown(int key);
uint8_t *s_turnRenderer; // the view whose up-and-down axis has been chosen
float s_turnSign = 1.0f; // which way round that axis is the camera's right

constexpr uint32_t kPanelTurnCount = 0x220;
constexpr uint32_t kPanelTurnAxis = 0x224;
constexpr uint32_t kPanelTurnLimits = 0x230;
constexpr uint32_t kPanelTurnDir = 0x248;
constexpr uint32_t kPanelTurnTarget = 0x1D0;
constexpr uint32_t kPanelTurnShown = 0x1CC;

// Lets the player turn the item further than the game's own view does.
void TurnInspect()
{
    uint8_t *panel = static_cast<uint8_t *>(s_inspect.panel);
    if (!InspectOpen() || !panel || !Readable(panel, 0x600))
    {
        return;
    }
    int count = Read<int>(panel, kPanelTurnCount);
    if (count < 0 || count > 3)
    {
        return;
    }

    // The inspect view's own script sets the axes itself when it opens
    // (SetSceneAngles "y[-50 50]": one axis, 50 degrees either way, whatever
    // the manifest says -- 14 Oct 2026), so they are set here instead, whenever
    // they are found otherwise: yaw and roll (about the barrel, which shows the
    // top and the underside; "free 2": pitch, the barrel up and down), both
    // without limits (max below min), the second axis started from nothing.
    const int second = s_freeTurn == 2 ? 0 : 2;
    if (s_freeTurn && Writable(panel, 0x260)
        && (count != 2 || Read<int>(panel, kPanelTurnAxis) != 1 || Read<int>(panel, kPanelTurnAxis + 4) != second
            || Read<float>(panel, kPanelTurnLimits + 4) >= Read<float>(panel, kPanelTurnLimits)
            || Read<float>(panel, kPanelTurnLimits + 12) >= Read<float>(panel, kPanelTurnLimits + 8)))
    {
        const float none[2] = { 360.0f, -360.0f };
        const float one = 1.0f, zero = 0.0f;
        const int yaw = 1;
        memcpy(panel + kPanelTurnAxis, &yaw, 4);
        memcpy(panel + kPanelTurnAxis + 4, &second, 4);
        memcpy(panel + kPanelTurnLimits, none, 8);
        memcpy(panel + kPanelTurnLimits + 8, none, 8);
        memcpy(panel + kPanelTurnDir, &one, 4);
        memcpy(panel + kPanelTurnDir + 4, &one, 4);
        if (count < 2)
        {
            memcpy(panel + kPanelTurnShown + 12, &zero, 4);  // shown
            memcpy(panel + kPanelTurnTarget + 12, &zero, 4); // target
            memcpy(panel + 0x1E8, &zero, 4);                  // speed now
            memcpy(panel + 0x1F4, &zero, 4);                  // speed wanted
            memcpy(panel + 0x200, &zero, 4);                  // drag (0: the convar)
        }
        count = 2;
        memcpy(panel + kPanelTurnCount, &count, 4);
        if (s_log)
        {
            Platform::Print("stickers: inspect: turning freed: yaw and %s, no limits\n", second ? "roll" : "pitch");
        }
    }
    if (count < 1)
    {
        return;
    }

    static bool s_dragging;
    static POINT s_last;
    POINT cursor;
    float dx = 0.0f, dy = 0.0f;
    if (KeyDown(VK_MBUTTON) && GetCursorPos(&cursor))
    {
        if (s_dragging)
        {
            dx = static_cast<float>(cursor.x - s_last.x) * 0.5f;
            dy = static_cast<float>(s_last.y - cursor.y) * 0.5f; // up is positive
        }
        s_dragging = true;
        s_last = cursor;
    }
    else
    {
        s_dragging = false;
    }
    if (KeyDown(VK_LEFT)) { dx -= 2.0f; }
    if (KeyDown(VK_RIGHT)) { dx += 2.0f; }
    if (KeyDown(VK_UP)) { dy += 2.0f; }
    if (KeyDown(VK_DOWN)) { dy -= 2.0f; }
    if (dx == 0.0f && dy == 0.0f)
    {
        return;
    }

    static bool s_said;
    if (s_log && !s_said)
    {
        s_said = true;
        Platform::Print("stickers: inspect: turning: %d axes (%d %d %d), limits (%.0f %.0f) (%.0f %.0f) (%.0f %.0f), "
                        "directions (%.0f %.0f %.0f), mode %d, targets (%.1f %.1f %.1f), shown (%.1f %.1f %.1f)\n",
            count, Read<int>(panel, kPanelTurnAxis), Read<int>(panel, kPanelTurnAxis + 4),
            Read<int>(panel, kPanelTurnAxis + 8), static_cast<double>(Read<float>(panel, kPanelTurnLimits)),
            static_cast<double>(Read<float>(panel, kPanelTurnLimits + 4)),
            static_cast<double>(Read<float>(panel, kPanelTurnLimits + 8)),
            static_cast<double>(Read<float>(panel, kPanelTurnLimits + 12)),
            static_cast<double>(Read<float>(panel, kPanelTurnLimits + 16)),
            static_cast<double>(Read<float>(panel, kPanelTurnLimits + 20)),
            static_cast<double>(Read<float>(panel, kPanelTurnDir)), static_cast<double>(Read<float>(panel, kPanelTurnDir + 4)),
            static_cast<double>(Read<float>(panel, kPanelTurnDir + 8)), panel[kPanelTurnMode],
            static_cast<double>(Read<float>(panel, kPanelTurnTarget)),
            static_cast<double>(Read<float>(panel, kPanelTurnTarget + 12)),
            static_cast<double>(Read<float>(panel, kPanelTurnTarget + 24)),
            static_cast<double>(Read<float>(panel, kPanelTurnShown)),
            static_cast<double>(Read<float>(panel, kPanelTurnShown + 12)),
            static_cast<double>(Read<float>(panel, kPanelTurnShown + 24)));
    }

    // Up and down: about the axis that runs across the screen, whichever of
    // the item's own that is. The camera's right, taken into the item's
    // space (its base angles, scene +784h, plus the first axis's turn so far),
    // picks the item's axis it lies closest to: forward (roll), left (pitch)
    // or up (yaw). Decided on the first up-or-down turn of a view, from the
    // camera the renderer last drew with (+2BFCh): a gun seen from the side
    // rolls about its barrel; a knife, shown from another direction, turns
    // about whichever of its axes faces across. Dragging up brings the top
    // round towards you ("invert 1": away).
    if (dy != 0.0f && s_freeTurn && count == 2 && s_turnRenderer != s_heldRenderer
        && Readable(s_heldRenderer, 0x2C08) && Readable(s_inspect.scene, 0x790))
    {
        const Vec camera = Read<Vec>(s_heldRenderer, 0x2BFC); // pitch yaw roll
        if (camera.x != 0.0f || camera.y != 0.0f || camera.z != 0.0f)
        {
            Vec angles = Read<Vec>(s_inspect.scene, 0x784);
            for (int axis = 0; axis < 2; axis++) // what has been turned so far
            {
                const int id = Read<int>(panel, kPanelTurnAxis + axis * 4);
                const float shown = Read<float>(panel, kPanelTurnShown + axis * 12);
                if (id == 0) { angles.x += shown; }
                if (id == 1) { angles.y += shown; }
                if (id == 2) { angles.z += shown; }
            }
            constexpr float kRad = 3.14159265f / 180.0f;
            const float sy = std::sin(camera.y * kRad), cy = std::cos(camera.y * kRad);
            const float sp = std::sin(camera.x * kRad), cp = std::cos(camera.x * kRad);
            const float sr = std::sin(camera.z * kRad), cr = std::cos(camera.z * kRad);
            const Vec right = { -sr * sp * cy + cr * sy, -sr * sp * sy - cr * cy, -sr * cp };
            const float msy = std::sin(angles.y * kRad), mcy = std::cos(angles.y * kRad);
            const float msp = std::sin(angles.x * kRad), mcp = std::cos(angles.x * kRad);
            const float msr = std::sin(angles.z * kRad), mcr = std::cos(angles.z * kRad);
            const Vec forward = { mcp * mcy, mcp * msy, -msp };
            const Vec left = { msr * msp * mcy - mcr * msy, msr * msp * msy + mcr * mcy, msr * mcp };
            const Vec up = { mcr * msp * mcy + msr * msy, mcr * msp * msy - msr * mcy, mcr * mcp };
            const float along[3] = { Dot(right, forward), Dot(right, left), Dot(right, up) };
            int best = 0;
            for (int k = 1; k < 3; k++)
            {
                best = std::fabs(along[k]) > std::fabs(along[best]) ? k : best;
            }
            const int ids[3] = { 2, 0, 1 }; // about forward: roll; left: pitch; up: yaw
            int nextAxis = ids[best];
            if (nextAxis == Read<int>(panel, kPanelTurnAxis)) // the first axis has it: the next best
            {
                int other = 0;
                for (int k = 1; k < 3; k++)
                {
                    other = k != best && (ids[other] == nextAxis || std::fabs(along[k]) > std::fabs(along[other])) ? k : other;
                }
                best = other;
                nextAxis = ids[best];
            }
            s_turnSign = along[best] < 0.0f ? -1.0f : 1.0f;
            if (Read<int>(panel, kPanelTurnAxis + 4) != nextAxis && Writable(panel, 0x260))
            {
                const float zero = 0.0f;
                memcpy(panel + kPanelTurnAxis + 4, &nextAxis, 4);
                memcpy(panel + kPanelTurnShown + 12, &zero, 4);
                memcpy(panel + kPanelTurnTarget + 12, &zero, 4);
            }
            s_turnRenderer = s_heldRenderer;
            if (s_log)
            {
                Platform::Print("stickers: inspect: up and down turn about the item's %s (camera %.0f %.0f %.0f, item %.0f %.0f %.0f, across %.2f %.2f %.2f)\n",
                    best == 0 ? "forward (roll)" : (best == 1 ? "left (pitch)" : "up (yaw)"), static_cast<double>(camera.x),
                    static_cast<double>(camera.y), static_cast<double>(camera.z), static_cast<double>(angles.x),
                    static_cast<double>(angles.y), static_cast<double>(angles.z), static_cast<double>(along[0]),
                    static_cast<double>(along[1]), static_cast<double>(along[2]));
            }
        }
    }

    const float moved[2] = { dx, dy * s_turnSign * (s_turnInvert ? -1.0f : 1.0f) };
    for (int axis = 0; axis < 2 && axis < count; axis++)
    {
        if (moved[axis] == 0.0f || Read<int>(panel, kPanelTurnAxis + axis * 4) > 2)
        {
            continue;
        }
        float dir = Read<float>(panel, kPanelTurnDir + axis * 4);
        dir = dir < 0.0f ? -1.0f : 1.0f;
        float target = Read<float>(panel, kPanelTurnTarget + axis * 12) + dir * moved[axis];
        const float low = Read<float>(panel, kPanelTurnLimits + axis * 8);
        const float high = Read<float>(panel, kPanelTurnLimits + axis * 8 + 4);
        if (high >= low)
        {
            target = target < low ? low : (target > high ? high : target);
        }
        else
        {
            target = std::fmod(target, 360.0f); // unlimited: kept small
        }
        memcpy(panel + kPanelTurnTarget + axis * 12, &target, sizeof(target));
    }
    s_heldRenderer[kRendererChanged] = 1;
}

// --- turning about the item's centre (20 Oct 2026) ----------------------
//
// The panel turns the scene's root about the view's pivot: the manifest's
// orbit_pivot, kept in the camera preset in use (+18h; +24h as the manifest
// gave it; a bone to take it from at +30h, or -1) and copied into the
// renderer's m_CameraPivot (+2C20h, a matrix3x4_t) every frame
// (UpdatePresetCamera; CUI_SceneItem::SetAnglesAndPosition then puts the
// root at pivot - R * pivot). For some models that pivot is not where the
// item is -- the M4A1-S's is set for one pose while the panel shows another,
// a knife's is on its pedestal, under the knife -- so the item swung about a
// point beside it ("knives and the M4A1-S rotate from their side", the owner).
//
// So the item's own centre is measured where the panel draws it: the bones
// it hands IStudioRender::DrawModel (+74h) for the item's model -- the root
// (a gun), or the knife merged onto the pedestal -- caught while the held
// view draws (its renderer's camera went to SetViewState, +5Ch, just before;
// the shadow pass and other panels set other cameras). Its vertices are
// skinned with those bones as the engine does (LoadGunMeshUncached, which
// leaves the arm bones out), the middle of their bounds taken back into the
// root's space, and written to the preset's pivot and the renderer's: the
// view turns about its middle from then on. (The camera is not moved: the
// preset's position and angles are left alone, so the view opens as before.)
constexpr uint32_t kStudioSetViewState = 0x5C;
constexpr uint32_t kStudioDrawModel = 0x74;
constexpr uint32_t kRendererCamera = 0x2BF0;      // m_Camera.m_origin (angles at +2BFCh, fov at +2C08h)
constexpr uint32_t kRendererPivot = 0x2C20;       // m_CameraPivot, a matrix3x4_t: its origin is column 3
constexpr uint32_t kPresetPivot = 0x18;           // in a camera preset (56 bytes, see ZoomInspect)
constexpr uint32_t kPresetPivotGiven = 0x24;
constexpr uint32_t kPresetPivotBone = 0x30;
using StudioDrawModelFn = void(__fastcall *)(void *self, void *edx, void *results, const uint8_t *info, float *bones,
    float *flex, float *flexDelayed, const float *origin, int flags);
using StudioSetViewStateFn = void(__fastcall *)(void *self, void *edx, const float *origin, const float *right,
    const float *up, const float *forward);
StudioDrawModelFn s_ogStudioDraw;
StudioSetViewStateFn s_ogStudioView;
void **s_studioVtable;  // hooked (once, as the first free view is held)
bool s_centreWanted;    // a free view is held whose centre is not known yet (checked on every model drawn)
bool s_drawingHeld;     // the models drawn now are the held view's (its camera was set last)
unsigned s_viewsSet;    // SetViewState calls seen while wanted (said when the item's draw never came)
unsigned s_itemDraws;   // ... and draws of the item's model, by other cameras
float s_lastViewOrigin[3];           // the last SetViewState origin seen while wanted (for the fallback's note)
Clock::time_point s_fallbackSaidFor; // the hold the fallback note was given for
Clock::time_point s_fallbackWhySaidFor; // ... and its "could not be measured" note

bool InModule(const void *address, HMODULE module)
{
    HMODULE owner = nullptr;
    return address && module
        && GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            static_cast<const char *>(address), &owner)
        && owner == module;
}

// The item's centre, from its vertices in the pose the panel draws (the
// bones handed to DrawModel), in the root's space.
char s_measureWhy[160]; // why the last MeasureCentre gave up early (the fallback's note, 28 Oct 2026)

// Finds the middle of an item, so it turns round its own centre.
void MeasureCentre(const uint8_t *hdr, const float *bones)
{
    void *scene = s_inspect.scene;
    if (!s_inspect.freeView || s_inspect.centreKnown || s_inspect.centreFailed || !hdr || !bones || !scene
        || !Readable(hdr, 0xA0) || !Readable(scene, kSceneMergedCount + 4))
    {
        snprintf(s_measureWhy, sizeof(s_measureWhy), "not wanted or unreadable (scene %p)", scene);
        return;
    }
    const char *name = reinterpret_cast<const char *>(hdr + 0x0C); // "weapons\v_rif_ak47.mdl"
    if (s_inspect.itemIsRoot)
    {
        if (hdr != s_inspect.rootHdr)
        {
            snprintf(s_measureWhy, sizeof(s_measureWhy), "not the root's model");
            return;
        }
    }
    else
    {
        char lower[65] = {};
        for (int i = 0; i < 64 && name[i]; i++)
        {
            lower[i] = static_cast<char>(tolower(static_cast<unsigned char>(name[i])));
        }
        if (!strstr(lower, "v_knife"))
        {
            return;
        }
    }

    // its entry in the scene (for the body), and the root's transform
    const uint8_t *entries = Read<const uint8_t *>(scene, kSceneMerged);
    int count = Read<int>(scene, kSceneMergedCount);
    int body = 0;
    bool found = false;
    const uint16_t root = Read<uint16_t>(scene, 0x83C);
    // A CS2-mesh gun's panel scene lists NO merged models at all (count 0, 28 Oct 2026 -- the stock knife's lists
    // its root), so for an item that is the root the measure goes ahead without the list: body 0 and the root
    // where a root item's panel puts it, at the origin, unturned (the knife's log: "root at (0.0 0.0 0.0)").
    static const float kIdentity[12] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0 };
    const bool noEntries = !entries || count <= 0;
    if (noEntries && s_inspect.itemIsRoot)
    {
        count = 0;
        found = true;
    }
    else if (noEntries || count > 256 || !Readable(entries, static_cast<size_t>(count) * kMergedSize))
    {
        snprintf(s_measureWhy, sizeof(s_measureWhy), "the scene's entries are unreadable (%d)", count);
        return;
    }
    const float *rootToWorld = count ? reinterpret_cast<const float *>(entries + 0x69C) : kIdentity; // the root's entry comes first...
    for (int i = 0; i < count; i++)
    {
        const uint8_t *entry = entries + static_cast<size_t>(i) * kMergedSize;
        const uint16_t handle = Read<uint16_t>(entry, 0x3C);
        if (handle == root)
        {
            rootToWorld = reinterpret_cast<const float *>(entry + 0x69C); // ...wherever it is
        }
        if (!found && handle != 0xFFFF
            && VFunc<const uint8_t *(__thiscall *)(void *, int)>(s_mdlCache, kMdlStudioHdr)(s_mdlCache, handle) == hdr)
        {
            body = Read<int>(entry, 0x50);
            found = true;
        }
    }
    if (!found)
    {
        // another renderer's model of the same name
        snprintf(s_measureWhy, sizeof(s_measureWhy), "the drawn model (%s) is not among the scene's %d entries (root handle %u)",
            name, count, root);
        return;
    }
    const int numBones = Read<int>(hdr, 0x9C);
    if (numBones <= 0 || numBones > 256 || !Readable(bones, static_cast<size_t>(numBones) * 48))
    {
        snprintf(s_measureWhy, sizeof(s_measureWhy), "%d bones, unreadable", numBones);
        return;
    }
    s_measureWhy[0] = 0;

    const Clock::time_point began = Clock::now();
    struct BoneSource
    {
        const float *bones;
        int count;
    };
    BoneSource source = { bones, numBones };
    GunMesh mesh;
    const char *why = "";
    const bool ok = LoadGunMeshUncached(name, body,
        [](void *context, int bone, float *matrix) -> bool {
            const BoneSource *s = static_cast<const BoneSource *>(context);
            if (bone < 0 || bone >= s->count)
            {
                return false;
            }
            memcpy(matrix, s->bones + bone * 12, 48);
            return true;
        },
        &source, mesh, why);
    Vec low = { 1e9f, 1e9f, 1e9f }, high = { -1e9f, -1e9f, -1e9f };
    size_t counted = 0;
    for (size_t i = 0; ok && i < mesh.pos.size(); i++)
    {
        if (i < mesh.placed.size() && !mesh.placed[i])
        {
            continue;
        }
        const Vec &p = mesh.pos[i];
        low = { p.x < low.x ? p.x : low.x, p.y < low.y ? p.y : low.y, p.z < low.z ? p.z : low.z };
        high = { p.x > high.x ? p.x : high.x, p.y > high.y ? p.y : high.y, p.z > high.z ? p.z : high.z };
        counted++;
    }
    if (!ok || counted < 3)
    {
        s_inspect.centreFailed = true;
        Platform::Print("stickers: inspect: the item's centre could not be measured (%s; %u vertices placed); it turns "
                        "about the view's own pivot\n", ok ? "no vertices on its own bones" : why,
            static_cast<unsigned>(counted));
        return;
    }
    // the middle of its bounds, taken back into the root's space
    const Vec world = Scale(Add(low, high), 0.5f);
    const float *m = rootToWorld;
    const Vec moved = { world.x - m[3], world.y - m[7], world.z - m[11] };
    s_inspect.centre = { m[0] * moved.x + m[4] * moved.y + m[8] * moved.z,
                         m[1] * moved.x + m[5] * moved.y + m[9] * moved.z,
                         m[2] * moved.x + m[6] * moved.y + m[10] * moved.z };
    s_inspect.centreKnown = true;
    if (s_log)
    {
        Platform::Print("stickers: inspect: %s's centre is (%.2f %.2f %.2f), from %u of its %u vertices in %.1f ms "
                        "(its bounds (%.1f %.1f %.1f) to (%.1f %.1f %.1f), root at (%.1f %.1f %.1f))\n", name,
            static_cast<double>(s_inspect.centre.x), static_cast<double>(s_inspect.centre.y),
            static_cast<double>(s_inspect.centre.z), static_cast<unsigned>(counted),
            static_cast<unsigned>(mesh.pos.size()), MsSince(began), static_cast<double>(low.x),
            static_cast<double>(low.y), static_cast<double>(low.z), static_cast<double>(high.x),
            static_cast<double>(high.y), static_cast<double>(high.z), static_cast<double>(m[3]),
            static_cast<double>(m[7]), static_cast<double>(m[11]));
    }
}

// Runs when the game sets the camera of the inspect view: applies our zoom and
// turn.
void __fastcall StudioSetViewState(void *self, void *, const float *origin, const float *right, const float *up,
    const float *forward)
{
    if (s_centreWanted)
    {
        s_drawingHeld = false;
        s_viewsSet++;
        if (origin && s_heldRenderer && Readable(origin, 12) && Readable(s_heldRenderer, kRendererCamera + 12))
        {
            const float *camera = reinterpret_cast<const float *>(s_heldRenderer + kRendererCamera);
            memcpy(s_lastViewOrigin, origin, sizeof(s_lastViewOrigin));
            s_drawingHeld = std::fabs(origin[0] - camera[0]) < 0.05f && std::fabs(origin[1] - camera[1]) < 0.05f
                && std::fabs(origin[2] - camera[2]) < 0.05f;
        }
    }
    s_charmHeldView = false;
    if (s_charmHeldOn && origin && s_heldRenderer && Readable(origin, 12) && Readable(s_heldRenderer, kRendererCamera + 12))
    {
        const float *camera = reinterpret_cast<const float *>(s_heldRenderer + kRendererCamera);
        s_charmHeldView = std::fabs(origin[0] - camera[0]) < 0.05f && std::fabs(origin[1] - camera[1]) < 0.05f
            && std::fabs(origin[2] - camera[2]) < 0.05f;
        s_charmHeldViews += s_charmHeldView ? 1 : 0;
    }
    s_ogStudioView(self, nullptr, origin, right, up, forward);
}

