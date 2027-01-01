// Part of client_stickers.cpp: The sticker models the game makes itself. Hiding them, and working out where
// each one sat
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// Defined with the inspect code (it needs the material system found there).
void NeutralAo(void *material);
struct AoCacheKey;
void StickerAo(void *material, const std::vector<uint8_t> &pixels, const AoCacheKey *spot);
bool OriginalAo(void *material);
void FlatSlotAo(void *material, const char *gunPath);
void GeneratedModelAo(void *material, const char *modelPath, const char *gunPath);
struct Wrap;
void PlacementAo(void *material, const Wrap &wrap, bool ownMaterial);

// Our sticker materials drawn as decals proper: the DECAL material flag gives
// them the engine's decal depth bias (mat_depthbias_decal), so they sit on
// the gun without the 0.1 stand-off that opened gaps along hard edges.
constexpr uint32_t kMaterialSetVarFlag = 29 * 4; // IMaterial::SetMaterialVarFlag(flag, on)
constexpr uint32_t kMaterialVarFlag = 0x78;      // IMaterial::GetMaterialVarFlag (30)
constexpr int kMaterialVarDecal = 1 << 16;       // MATERIAL_VAR_DECAL

void DecalBias(void *material)
{
    if (!material || !Readable(material, 4))
    {
        return;
    }
    if (!VFunc<bool(__thiscall *)(void *, int)>(material, kMaterialVarFlag)(material, kMaterialVarDecal))
    {
        VFunc<void(__thiscall *)(void *, int, bool)>(material, kMaterialSetVarFlag)(material, kMaterialVarDecal, true);
        if (s_log)
        {
            Platform::Print("stickers: a sticker material is a decal now (flag %d)\n",
                VFunc<bool(__thiscall *)(void *, int)>(material, kMaterialVarFlag)(material, kMaterialVarDecal) ? 1 : 0);
        }
    }
}

void ClearDecalBias(void *material)
{
    if (!material || !Readable(material, 4))
    {
        return;
    }
    if (VFunc<bool(__thiscall *)(void *, int)>(material, kMaterialVarFlag)(material, kMaterialVarDecal))
    {
        VFunc<void(__thiscall *)(void *, int, bool)>(material, kMaterialSetVarFlag)(material, kMaterialVarDecal, false);
        if (s_log)
        {
            Platform::Print("stickers: a sticker material is not a decal any more (gendecalflag 0)\n");
        }
    }
}

struct VmSeen
{
    uint32_t viewmodel; // handle
    uint32_t addons[kSlots + 2]; // one sticker model per slot (ten now; 8 here kept first person off a
                                 // gun with nine or ten stickers, 14 Oct 2026)
    int count;
    int instance; // the model instance our decals went on, or -1
    uint32_t pending;          // slots hidden but not yet placed (a few a frame)
    uint32_t slotAddon[kSlots]; // the game's sticker model for each slot (handle)
    int decals;                 // slots placed as decals (the generated-model ones are not): with none, there is
                                // nothing to find gone and place again (that was every frame, 16 Oct 2026)
};
std::vector<VmSeen> s_viewmodels;
double s_gameStickerMs; // the game's own AddViewmodelStickers, last call
Clock::time_point s_inMatchUntil; // a viewmodel was seen this recently: playing, not in the menus

struct StockFrame
{
    Vec centre;
    Vec out;  // which way the patch faces
    Vec up;   // which way is up on the sticker
    float half;
};

// The viewmodel draws its sticker models itself (C_BaseViewModel's draw loop
// calls each one's IClientRenderable::DrawModel directly), so EF_NODRAW does
// not hide them. Instead that DrawModel, in the vtable all
// C_ViewmodelAttachmentModels share, is replaced by AddonDrawModel, which draws
// nothing for the ones in s_hiddenAddons and hands the rest (arms, gloves,
// StatTrak, name tag, unmoved stickers) to the game.
using DrawModelFn = int(__fastcall *)(void *renderable, void *edx, int flags, const void *instance);
DrawModelFn s_ogAddonDraw;
// Charms swing (6 Dec 2026, see CharmSwingBeforeDraw): on while a charm is on the gun in hand.
bool s_charmSwing = true;        // "charmswing 0" in the file: charms are fixed to the gun, as before
bool s_charmSwingActive = false;
constexpr uint8_t kCharmSwingBone = 255;               // marks a vertex on the swing bone (PatchMesh::gunBones)
constexpr const char *kCharmSwingBoneName = "cs_charm_swing";
void CharmSwingBeforeDraw(void *addon);
void **s_addonVtable;
std::vector<uint32_t> s_hiddenAddons; // handles


bool AddonIsGenerated(void *addon);
// A CS2-mesh skin's overlay model follows the viewmodel's bodygroups (the USP-S
// silencer): set by OverlayEnd, its body copied from the viewmodel's as it is drawn.
uint32_t s_overlayAddon = 0xFFFFFFFF;   // the overlay's sticker model (handle)
uint32_t s_overlayAddonVm = 0xFFFFFFFF; // the viewmodel it is on
int s_offBody = -1;                     // C_BaseAnimating::m_nBody (-1 not looked for yet, 0 not found)

// The overlay's body from the viewmodel's, as it is drawn.
void CopyOverlayBody(uint8_t *overlay)
{
    if (s_offBody <= 0)
    {
        return;
    }
    const uint8_t *viewmodel = static_cast<const uint8_t *>(EntityFromHandle(s_overlayAddonVm));
    if (viewmodel)
    {
        *reinterpret_cast<int *>(overlay + s_offBody) = *reinterpret_cast<const int *>(viewmodel + s_offBody);
    }
}

// The overlay under the stickers (6 Nov 2026: "on skins with an extra layer stickers appear benath them").
// The overlay is the last of the viewmodel's sticker models, and the viewmodel's draw loop draws them in that
// order, so the overlay went on after the stickers, over them. Now, when the loop reaches the first sticker model
// of the overlay's viewmodel, the overlay is drawn there, first; its own turn at the end of the loop is skipped.
// (Stickers drawn as decals on the gun itself, the placement editor's, are under it either way.)
bool s_overlayDrawnEarly = false;

// True when a sticker model in your hands belongs to one of our overlays.
bool IsOverlayVmSticker(uint32_t handle)
{
    if (s_overlayAddon == 0xFFFFFFFF || handle == s_overlayAddon || !s_offVmStickerList)
    {
        return false;
    }
    const uint8_t *viewmodel = static_cast<const uint8_t *>(EntityFromHandle(s_overlayAddonVm));
    if (!viewmodel)
    {
        return false;
    }
    const int count = Read<int>(viewmodel, s_offVmStickerCount);
    const uint32_t *addons = Read<const uint32_t *>(viewmodel, s_offVmStickerList);
    if (count <= 0 || count > kSlots + 4 || !Readable(addons, static_cast<size_t>(count) * 4))
    {
        return false;
    }
    for (int i = 0; i < count; i++)
    {
        if (addons[i] == handle)
        {
            return true;
        }
    }
    return false;
}

// Runs when one of the game's own sticker models is drawn: skips it when ours is
// there.
int __fastcall AddonDrawModel(void *renderable, void *, int flags, const void *instance)
{
    if (s_overlayAddon != 0xFFFFFFFF && renderable)
    {
        uint8_t *addon = static_cast<uint8_t *>(renderable) - 4;
        const uint32_t handle = HandleOf(addon);
        if (handle == s_overlayAddon)
        {
            if (s_overlayDrawnEarly)
            {
                s_overlayDrawnEarly = false;
                return 1; // drawn already, under the stickers
            }
            CopyOverlayBody(addon);
        }
        else if (!s_overlayDrawnEarly && IsOverlayVmSticker(handle))
        {
            if (uint8_t *overlay = static_cast<uint8_t *>(EntityFromHandle(s_overlayAddon)))
            {
                CopyOverlayBody(overlay);
                s_overlayDrawnEarly = true;
                s_ogAddonDraw(overlay + 4, nullptr, flags, instance);
            }
        }
    }
#if defined(CSGC_TRACY)
    s_tracyDraws.fetch_add(1, std::memory_order_relaxed);
#endif
    if (!s_hiddenAddons.empty() && renderable)
    {
        const uint32_t handle = HandleOf(static_cast<uint8_t *>(renderable) - 4);
        for (uint32_t hidden : s_hiddenAddons)
        {
            if (hidden == handle)
            {
                return 0;
            }
        }
    }
    if (s_charmSwingActive && renderable)
    {
        CharmSwingBeforeDraw(static_cast<uint8_t *>(renderable) - 4);
    }
    const Clock::time_point began = Clock::now();
    // what the draw cost, and (with the log on) whose it was
    auto count = [&]() {
        const double ms = MsSince(began);
        s_frameCost.draws += ms;
        s_frameCost.drawn++;
        if (s_log)
        {
            if (renderable && AddonIsGenerated(static_cast<uint8_t *>(renderable) - 4))
            {
                s_frameCost.genDraws += ms;
                s_frameCost.genDrawn++;
            }
        }
    };
    const int drawn = s_ogAddonDraw(renderable, nullptr, flags, instance);
    count();
    return drawn;
}

// The sticker models' draw function goes through AddonDrawModel from now on
// (installed once, on the first sticker model seen).
bool HookAddonDraw(void *addon)
{
    void **vtable = Read<void **>(addon, 4); // its IClientRenderable
    if (s_addonVtable)
    {
        return vtable == s_addonVtable;
    }
    void *original = Readable(vtable, 10 * sizeof(void *)) ? vtable[9] : nullptr;
    if (!original || !InCode(static_cast<uint8_t *>(original)))
    {
        return false;
    }
    DWORD oldProtect;
    if (!VirtualProtect(&vtable[9], sizeof(void *), PAGE_READWRITE, &oldProtect))
    {
        return false;
    }
    s_ogAddonDraw = reinterpret_cast<DrawModelFn>(original);
    vtable[9] = reinterpret_cast<void *>(&AddonDrawModel);
    VirtualProtect(&vtable[9], sizeof(void *), oldProtect, &oldProtect);
    s_addonVtable = vtable;
    return true;
}

// Hides the game's own sticker model where ours takes over.
bool HideAddon(void *addon)
{
    if (!HookAddonDraw(addon))
    {
        Platform::Print("stickers: first person: the sticker models' draw function was not found, or a sticker model of an"
                        " unexpected kind; not hidden\n");
        return false;
    }

    const uint32_t handle = HandleOf(addon);
    for (uint32_t hidden : s_hiddenAddons)
    {
        if (hidden == handle)
        {
            return true;
        }
    }
    if (s_hiddenAddons.size() < 64)
    {
        s_hiddenAddons.push_back(handle);
    }
    return true;
}

void ForgetHidden(const uint32_t *addons, int count)
{
    for (int i = 0; i < count; i++)
    {
        for (size_t j = 0; j < s_hiddenAddons.size(); j++)
        {
            if (s_hiddenAddons[j] == addons[i])
            {
                s_hiddenAddons.erase(s_hiddenAddons.begin() + static_cast<std::ptrdiff_t>(j));
                break;
            }
        }
    }
}

// Where the game's own first-person patch for this slot sits on the viewmodel
// right now, in world space.
//
// The inspect view has no entity: pass its gun's studio header and bone
// matrices (model space) as menuHdr/menuBones instead, with viewmodel null.
int MenuBoneIndex(const uint8_t *hdr, const char *name)
{
    const int numBones = Read<int>(hdr, 0x9C);
    const int boneIndex = Read<int>(hdr, 0xA0);
    if (numBones <= 0 || numBones > 256 || !Readable(hdr + boneIndex, static_cast<size_t>(numBones) * 216))
    {
        return -1;
    }
    for (int b = 0; b < numBones; b++)
    {
        const uint8_t *bone = hdr + boneIndex + b * 216;
        const char *boneName = reinterpret_cast<const char *>(bone + Read<int>(bone, 0));
        if (Readable(boneName, 1) && !_stricmp(boneName, name))
        {
            return b;
        }
    }
    return -1;
}

// Solves the 3x3 normal equations of a least-squares fit world = C + u A + v B.
bool SolveFit(const double (&m)[3][3], const double (&rhs)[3][3], Vec &c, Vec &a, Vec &b)
{
    const double det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0])
        + m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    if (std::fabs(det) < 1e-9 || m[0][0] < 3.0)
    {
        return false;
    }
    double inv[3][3];
    inv[0][0] = (m[1][1] * m[2][2] - m[1][2] * m[2][1]) / det;
    inv[0][1] = (m[0][2] * m[2][1] - m[0][1] * m[2][2]) / det;
    inv[0][2] = (m[0][1] * m[1][2] - m[0][2] * m[1][1]) / det;
    inv[1][0] = (m[1][2] * m[2][0] - m[1][0] * m[2][2]) / det;
    inv[1][1] = (m[0][0] * m[2][2] - m[0][2] * m[2][0]) / det;
    inv[1][2] = (m[0][2] * m[1][0] - m[0][0] * m[1][2]) / det;
    inv[2][0] = (m[1][0] * m[2][1] - m[1][1] * m[2][0]) / det;
    inv[2][1] = (m[0][1] * m[2][0] - m[0][0] * m[2][1]) / det;
    inv[2][2] = (m[0][0] * m[1][1] - m[0][1] * m[1][0]) / det;
    float *outs[3] = { &c.x, &a.x, &b.x };
    for (int coord = 0; coord < 3; coord++) // x, y, z
    {
        for (int k = 0; k < 3; k++) // C, A, B
        {
            double sum = 0.0;
            for (int j = 0; j < 3; j++)
            {
                sum += inv[k][j] * rhs[coord][j];
            }
            outs[k][coord] = static_cast<float>(sum);
        }
    }
    return true;
}

// A patch's fitted square in the space of the one bone it hangs off, kept
// per patch model: the patch is rigid on its bone, so where it sits is that
// bone's matrix times this -- no model cache, no reading its vertices, no
// memory checks, every deploy (which was most of the "shape" time, 15 Oct
// 2026). Patches weighted to more than one bone are not kept (none seen).
struct PatchFit
{
    char geometry[260];
    char bone[64];       // the gun bone the patch merges onto
    float poseToBone[12]; // the patch's own bone: pose space -> bone space
    Vec c, a, b, normal;  // the fit, in the patch's pose space
};
std::vector<PatchFit> s_patchFits;

// The frame from a kept fit and the bone's matrix on the gun now.
bool FrameFromFit(const PatchFit &fit, const float *vmMatrix, StockFrame &frame, const char *&why)
{
    float m[12];
    for (int r = 0; r < 3; r++) // boneToWorld = vmMatrix * poseToBone
    {
        for (int c = 0; c < 4; c++)
        {
            float sum = c == 3 ? vmMatrix[r * 4 + 3] : 0.0f;
            for (int k = 0; k < 3; k++)
            {
                sum += vmMatrix[r * 4 + k] * fit.poseToBone[k * 4 + c];
            }
            m[r * 4 + c] = sum;
        }
    }
    auto point = [&](Vec p) {
        return Vec{ m[0] * p.x + m[1] * p.y + m[2] * p.z + m[3], m[4] * p.x + m[5] * p.y + m[6] * p.z + m[7],
            m[8] * p.x + m[9] * p.y + m[10] * p.z + m[11] };
    };
    auto direction = [&](Vec d) {
        return Vec{ m[0] * d.x + m[1] * d.y + m[2] * d.z, m[4] * d.x + m[5] * d.y + m[6] * d.z,
            m[8] * d.x + m[9] * d.y + m[10] * d.z };
    };
    const Vec fitC = point(fit.c);
    const Vec fitA = direction(fit.a);
    const Vec fitB = direction(fit.b);
    Vec normal = direction(fit.normal);
    why = "a kept fit with no facing";
    if (!Normalize(normal))
    {
        return false;
    }
    frame.out = normal;
    frame.centre = Add(fitC, Add(Scale(fitA, 0.5f), Scale(fitB, 0.5f)));
    Vec up = Scale(fitB, -1.0f);
    up = Add(up, Scale(normal, -Dot(up, normal)));
    if (!Normalize(up))
    {
        return false;
    }
    frame.up = up;
    frame.half = std::sqrt(Dot(fitA, fitA)) * 0.5f;
    why = "an odd size";
    return frame.half > 0.1f && frame.half < 12.0f;
}

// Finds where the game itself would put a sticker on this gun, so ours starts
// from the same place.
bool StockFrameOf(void *viewmodel, const char *geometry, StockFrame &frame, const char *&why,
    const uint8_t *menuHdr = nullptr, const float *menuBones = nullptr)
{
    why = "no model name";
    if (!s_mdlCache || !geometry || !geometry[0])
    {
        return false;
    }

    // kept from an earlier fit?
    for (const PatchFit &fit : s_patchFits)
    {
        if (_stricmp(fit.geometry, geometry) != 0)
        {
            continue;
        }
        float vmMatrix[12];
        if (menuHdr)
        {
            const int gunBone = MenuBoneIndex(menuHdr, fit.bone);
            if (gunBone < 0 || !Readable(menuBones + gunBone * 12, sizeof(vmMatrix)))
            {
                break; // the gun has no such bone here: fitted afresh below
            }
            memcpy(vmMatrix, menuBones + gunBone * 12, sizeof(vmMatrix));
        }
        else
        {
            const int vmBone = s_lookupBone(viewmodel, nullptr, fit.bone);
            if (vmBone < 0)
            {
                break;
            }
            s_getBoneTransform(viewmodel, nullptr, vmBone, vmMatrix);
        }
        return FrameFromFit(fit, vmMatrix, frame, why);
    }

    why = "the model cache does not know it";
    const uint16_t handle = VFunc<uint16_t(__thiscall *)(void *, const char *)>(s_mdlCache, kMdlFind)(s_mdlCache,
        geometry);
    if (handle == 0xFFFF)
    {
        return false;
    }

    bool ok = false;
    const uint8_t *hdr = VFunc<const uint8_t *(__thiscall *)(void *, int)>(s_mdlCache, kMdlStudioHdr)(s_mdlCache,
        handle);
    const uint8_t *vvd = VFunc<const uint8_t *(__thiscall *)(void *, int)>(s_mdlCache, kMdlVertexData)(s_mdlCache,
        handle);

    do
    {
        why = !hdr ? "no model header" : (!vvd ? "no vertex data (not loaded?)" : "vertex data unreadable");
        if (!hdr || !vvd || !Readable(hdr, 0xA4) || !Readable(vvd, 64) || memcmp(vvd, "IDSV", 4) != 0)
        {
            break;
        }

        const int numBones = Read<int>(hdr, 0x9C);
        const int boneIndex = Read<int>(hdr, 0xA0);
        const int numVerts = Read<int>(vvd, 16);    // numLODVertexes[0]
        const int numFixups = Read<int>(vvd, 48);
        const int vertexStart = Read<int>(vvd, 56);
        constexpr int kBoneSize = 216;              // mstudiobone_t
        constexpr int kVertexSize = 48;             // mstudiovertex_t
        static char detail[256];
        snprintf(detail, sizeof(detail), "unexpected model (bones %d, vertices %d, fixups %d, start %d)", numBones,
            numVerts, numFixups, vertexStart);
        why = detail;
        if (numBones <= 0 || numBones > 16 || numVerts < 3 || numVerts > 8192 || numFixups != 0 || vertexStart < 64
            || !Readable(hdr + boneIndex, static_cast<size_t>(numBones) * kBoneSize))
        {
            break;
        }

        // the vertices may run over more than one block of memory
        bool vertsReadable = true;
        for (int i = 0; i < numVerts && vertsReadable; i += 64)
        {
            const int n = numVerts - i < 64 ? numVerts - i : 64;
            vertsReadable = Readable(vvd + vertexStart + i * kVertexSize, static_cast<size_t>(n) * kVertexSize);
        }
        if (!vertsReadable)
        {
            why = "vertices unreadable";
            break;
        }

        // the patch's bones on the viewmodel, by name, as the bone-merge does
        float boneToWorld[16][12];
        bool boneOk[16] = {};
        for (int b = 0; b < numBones; b++)
        {
            const uint8_t *bone = hdr + boneIndex + b * kBoneSize;
            const char *name = reinterpret_cast<const char *>(bone + Read<int>(bone, 0));
            float vmMatrix[12];
            if (menuHdr)
            {
                const int gunBone = MenuBoneIndex(menuHdr, name);
                if (gunBone < 0 || !Readable(menuBones + gunBone * 12, sizeof(vmMatrix)))
                {
                    continue;
                }
                memcpy(vmMatrix, menuBones + gunBone * 12, sizeof(vmMatrix));
            }
            else
            {
                const int vmBone = s_lookupBone(viewmodel, nullptr, name);
                if (vmBone < 0)
                {
                    continue;
                }
                s_getBoneTransform(viewmodel, nullptr, vmBone, vmMatrix);
            }
            const float *poseToBone = reinterpret_cast<const float *>(bone + 0x60);
            for (int r = 0; r < 3; r++) // boneToWorld = vmMatrix * poseToBone
            {
                for (int c = 0; c < 4; c++)
                {
                    float sum = r < 3 && c == 3 ? vmMatrix[r * 4 + 3] : 0.0f;
                    for (int k = 0; k < 3; k++)
                    {
                        sum += vmMatrix[r * 4 + k] * poseToBone[k * 4 + c];
                    }
                    boneToWorld[b][r * 4 + c] = sum;
                }
            }
            boneOk[b] = true;
        }

        // The patch's texture square in the world: the best-fit (least squares)
        // world = C + u A + v B over its vertices. Its width is A, its
        // height B, and v runs down the texture. (Bands of vertices near each
        // edge were used before, scaled up by a guess at how far in their
        // middles sat: a plain four-cornered quad came out 18% too big, and a
        // patch with more vertices on one side a few degrees turned, so a
        // sticker jumped as soon as it moved, 14 Oct 2026.)
        double fit[3][3] = {};  // sum of [1 u v]^T [1 u v]
        double fitRhs[3][3] = {}; // per x y z: sum of [1 u v]^T * coordinate
        double fitRhsPose[3][3] = {}; // the same in the patch's pose space (for keeping)
        Vec normalPose = {};
        int singleBone = -1; // the one bone every vertex uses, or -2
        // bands of the patch's texture: top, bottom, left, right (the fallback)
        Vec top = {}, bottom = {}, left = {}, right = {}, normal = {};
        int nTop = 0, nBottom = 0, nLeft = 0, nRight = 0, used = 0;
        for (int i = 0; i < numVerts; i++)
        {
            const uint8_t *vertex = vvd + vertexStart + i * kVertexSize;
            const int b = vertex[12];
            if (b >= numBones || !boneOk[b])
            {
                continue;
            }
            singleBone = singleBone == -1 || singleBone == b ? b : -2;

            const Vec pos = Read<Vec>(vertex, 16);
            const Vec nrm = Read<Vec>(vertex, 28);
            const float u = Read<float>(vertex, 40);
            const float v = Read<float>(vertex, 44);
            const float *m = boneToWorld[b];
            const Vec world = { m[0] * pos.x + m[1] * pos.y + m[2] * pos.z + m[3],
                m[4] * pos.x + m[5] * pos.y + m[6] * pos.z + m[7], m[8] * pos.x + m[9] * pos.y + m[10] * pos.z + m[11] };
            const Vec worldNormal = { m[0] * nrm.x + m[1] * nrm.y + m[2] * nrm.z,
                m[4] * nrm.x + m[5] * nrm.y + m[6] * nrm.z, m[8] * nrm.x + m[9] * nrm.y + m[10] * nrm.z };

            normal = Add(normal, worldNormal);
            normalPose = Add(normalPose, nrm);
            used++;
            {
                const double row[3] = { 1.0, u, v };
                const double coord[3] = { world.x, world.y, world.z };
                const double posed[3] = { pos.x, pos.y, pos.z };
                for (int r = 0; r < 3; r++)
                {
                    for (int c = 0; c < 3; c++)
                    {
                        fit[r][c] += row[r] * row[c];
                        fitRhs[c][r] += row[r] * coord[c];
                        fitRhsPose[c][r] += row[r] * posed[c];
                    }
                }
            }
            if (v <= 0.15f) { top = Add(top, world); nTop++; }
            if (v >= 0.85f) { bottom = Add(bottom, world); nBottom++; }
            if (u <= 0.15f) { left = Add(left, world); nLeft++; }
            if (u >= 0.85f) { right = Add(right, world); nRight++; }
        }

        snprintf(detail, sizeof(detail), "could not find its shape (used %d, edges %d/%d/%d/%d; model \"%.40s\", %d bones, first \"%.24s\")",
            used, nTop, nBottom, nLeft, nRight, reinterpret_cast<const char *>(hdr + 0x0C), numBones,
            numBones > 0 ? reinterpret_cast<const char *>(hdr + boneIndex + Read<int>(hdr + boneIndex, 0)) : "");
        why = detail;
        if (used < 3 || !nTop || !nBottom || !nLeft || !nRight || !Normalize(normal))
        {
            break;
        }

        top = Scale(top, 1.0f / nTop);
        bottom = Scale(bottom, 1.0f / nBottom);
        left = Scale(left, 1.0f / nLeft);
        right = Scale(right, 1.0f / nRight);

        frame.out = normal;
        Vec up, across;
        float width, height;
        Vec fitC = {}, fitA = {}, fitB = {};
        if (SolveFit(fit, fitRhs, fitC, fitA, fitB))
        {
            frame.centre = Add(fitC, Add(Scale(fitA, 0.5f), Scale(fitB, 0.5f)));
            across = fitA;
            up = Scale(fitB, -1.0f);
            width = std::sqrt(Dot(across, across));
            height = std::sqrt(Dot(up, up));

            // kept, in its bone's space, for every later deploy
            PatchFit keep = {};
            if (singleBone >= 0 && Normalize(normalPose)
                && SolveFit(fit, fitRhsPose, keep.c, keep.a, keep.b))
            {
                const uint8_t *bone = hdr + boneIndex + singleBone * kBoneSize;
                snprintf(keep.geometry, sizeof(keep.geometry), "%s", geometry);
                snprintf(keep.bone, sizeof(keep.bone), "%s", reinterpret_cast<const char *>(bone + Read<int>(bone, 0)));
                memcpy(keep.poseToBone, bone + 0x60, sizeof(keep.poseToBone));
                keep.normal = normalPose;
                if (s_patchFits.size() >= 256)
                {
                    s_patchFits.erase(s_patchFits.begin());
                }
                s_patchFits.push_back(keep);
            }
        }
        else
        {
            frame.centre = Scale(Add(Add(top, bottom), Add(left, right)), 0.25f);
            up = Add(top, Scale(bottom, -1.0f));
            across = Add(right, Scale(left, -1.0f));
            // the bands' middles are about 85% of the way across the patch
            height = std::sqrt(Dot(up, up)) / 0.85f;
            width = std::sqrt(Dot(across, across)) / 0.85f;
        }
        up = Add(up, Scale(normal, -Dot(up, normal)));
        if (!Normalize(up))
        {
            break;
        }
        frame.up = up;
        why = "an odd size";
        // The decal's texture runs 0..1 across twice its radius, so the
        // sticker is as wide as the patch when the radius is half its width
        // (the art's height follows from the texture's aspect, as on the patch).
        frame.half = (width > 0.0f ? width : height) * 0.5f;
        ok = frame.half > 0.1f && frame.half < 12.0f;
        if (ok && s_logAll)
        {
            Platform::Print("stickers: %s: %.2f wide, %.2f tall, %s\n", geometry, static_cast<double>(width),
                static_cast<double>(height), fitA.x != 0.0f || fitA.y != 0.0f || fitA.z != 0.0f ? "fitted" : "from its edges");
        }
    } while (false);

    VFunc<void(__thiscall *)(void *, int)>(s_mdlCache, kMdlRelease)(s_mdlCache, handle);
    return ok;
}

// The largest stock sticker on a gun: the biggest of its slots' patches (half
// their width), fitted as above; 0 when none can be read. Kept per item
// definition, as every placed sticker asks.
constexpr float kSizeOverLargest = 1.1f; // a sticker may grow to 110% of it
struct LargestHalf
{
    const void *definition;
    float half;
};
std::vector<LargestHalf> s_largestHalves;

// The size of the biggest sticker place the game has on this gun.
float LargestStockHalf(void *definition, void *viewmodel, const uint8_t *menuHdr = nullptr, const float *menuBones = nullptr)
{
    if (!definition || !s_vtStickerGeometry)
    {
        return 0.0f;
    }
    for (const LargestHalf &kept : s_largestHalves)
    {
        if (kept.definition == definition)
        {
            return kept.half;
        }
    }
    float largest = 0.0f;
    int read = 0;
    for (int slot = 0; slot < kSlots; slot++)
    {
        const char *geometry = VFunc<const char *(__thiscall *)(void *, int)>(definition, s_vtStickerGeometry)(definition, slot);
        StockFrame frame;
        const char *why = "";
        if (geometry && geometry[0] && StockFrameOf(viewmodel, geometry, frame, why, menuHdr, menuBones))
        {
            largest = frame.half > largest ? frame.half : largest;
            read++;
        }
    }
    // (kept only once every slot's patch read: a slot's patch may not be
    // loaded yet on the first ask)
    if (read > 0 && largest > 0.0f)
    {
        int slots = 0;
        for (int slot = 0; slot < kSlots; slot++)
        {
            const char *geometry = VFunc<const char *(__thiscall *)(void *, int)>(definition, s_vtStickerGeometry)(definition, slot);
            slots += geometry && geometry[0] ? 1 : 0;
        }
        if (read == slots)
        {
            if (s_largestHalves.size() >= 128)
            {
                s_largestHalves.erase(s_largestHalves.begin());
            }
            s_largestHalves.push_back({ definition, largest });
        }
    }
    return largest;
}

// A placed sticker's half-size: its slot's stock size times the placement's
// size, kept within half the stock size and 110% of the gun's largest stock
// sticker (18 Oct 2026: a sticker grown to twice a big slot's size wraps
// round the gun and its parts, and may not show at all). The editor keeps
// its size within the same (ApplySizeMax), so what is stored is what shows;
// this is for what older or tampered items hold.
float PlacedHalf(const StockFrame &frame, const Placement &placement, float largestHalf)
{
    float size = frame.half * placement.size;
    const float least = frame.half * StickerPlacement::SizeMin;
    const float most = largestHalf > 0.0f ? largestHalf * kSizeOverLargest : frame.half * StickerPlacement::SizeMax;
    size = size < least ? least : size;
    size = size > most && most >= least ? most : size;
    return size < 0.1f ? 0.1f : (size > 12.0f ? 12.0f : size);
}

// ... and the most the editor lets a slot's size (as stored) grow to
float ApplySizeMax(const StockFrame &frame, float largestHalf)
{
    if (largestHalf <= 0.0f || frame.half <= 0.0f)
    {
        return StickerPlacement::SizeMax;
    }
    // (on a step the item stores, so the editor's number is what is kept)
    const float most = StickerPlacement::SizeMin
        + std::floor((largestHalf * kSizeOverLargest / frame.half - StickerPlacement::SizeMin) / StickerPlacement::SizeStep)
            * StickerPlacement::SizeStep;
    return most < StickerPlacement::SizeMin ? StickerPlacement::SizeMin
                                            : (most > StickerPlacement::SizeMax ? StickerPlacement::SizeMax : most);
}

