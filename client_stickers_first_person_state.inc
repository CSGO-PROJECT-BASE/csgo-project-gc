// Part of client_stickers.cpp: First person, how the game draws it. What was found for it, its settings and
// its running totals
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// --- first person ----------------------------------------------------------------
//
// HOW THE GAME DRAWS A FIRST-PERSON STICKER
//
// C_BaseViewModel::UpdateAllViewmodelAddons (every frame, from the player's
// think, not from drawing) calls AddViewmodelStickers(item, weaponID). Unless
// the stickers it made last time are still right, that removes them and, for
// each slot with a first-person material, makes a C_ViewmodelAttachmentModel
// from the slot's "viewmodel_geometry" (rif_ak47_decal_a.mdl and so on: a small
// hand-made patch of triangles that sits just off the gun), bone-merges it onto
// the viewmodel, and gives it the sticker's first-person material. Those are
// kept, in slot order, in the viewmodel's m_hStickerModelAddons.
//
// WHAT THIS CHANGES
//
// The call to AddViewmodelStickers is redirected to ViewmodelStickersThunk,
// which lets the game do all of that and then, if it made new ones, for every
// slot with a placement:
//
//   * reads where the game's own patch sits on the gun -- its middle, which way
//     it faces and which way is up on the sticker -- from the patch model's
//     vertices (the .vvd, through the model cache), put on the viewmodel's
//     bones exactly the way the bone-merge puts the patch there;
//   * stops the patch being drawn (AddonDrawModel: the viewmodel draws its
//     patches itself, so EF_NODRAW would not do it);
//   * fires a ray at the gun from just in front of the patch, moved, turned and
//     sized by the placement, and has the engine wrap a decal with the sticker's
//     first-person material onto the gun -- the same thing third person does.
//
// The decal lives on the viewmodel's model instance, which the game throws
// away when the gun changes, at the same moment it remakes the patches; so it
// is put back every time the patches are. Editing the file removes the
// patches, and the game makes them (and this makes the decals) again.

using AddVmStickersFn = void(__fastcall *)(void *viewmodel, void *edx, void *item, int weaponId);
using RemoveVmStickersFn = void(__fastcall *)(void *viewmodel, void *edx);
using ThisPtrFn = void *(__fastcall *)(void *object, void *edx);
using AddEffectsFn = void(__fastcall *)(void *entity, void *edx, int effects);
using LookupBoneFn = int(__fastcall *)(void *entity, void *edx, const char *name);
using GetBoneTransformFn = void(__fastcall *)(void *entity, void *edx, int bone, float *matrix3x4);

AddVmStickersFn s_ogAddVmStickers;
RemoveVmStickersFn s_removeVmStickers;
ThisPtrFn s_itemStaticData;   // CEconItemView::GetStaticData
AddEffectsFn s_addEffects;
LookupBoneFn s_lookupBone;
GetBoneTransformFn s_getBoneTransform;

uint32_t s_offVmStickerList;   // C_BaseViewModel::m_hStickerModelAddons elements
uint32_t s_offVmStickerCount;  //   ... and count
uint32_t s_offAttachMaterial;  // C_ViewmodelAttachmentModel: its material
uint32_t s_vtNumStickerSlots;  // item definition: number of sticker slots
uint32_t s_vtStickerGeometry;  // item definition: slot -> viewmodel_geometry path
void **s_globalsPointer;       // gpGlobals (curtime at +10h)
void *s_mdlCache;              // MDLCache004 (datacache.dll)
void *s_baseFileSystem;        // VBaseFileSystem011 (filesystem_stdio.dll)

constexpr uint32_t kMdlFind = 0x28;          // FindMDL(path) -> handle, adds a reference
constexpr uint32_t kMdlRelease = 0x30;
constexpr uint32_t kMdlStudioHdr = 0x38;
constexpr uint32_t kMdlVertexData = 0x58;
constexpr uint32_t kRenderableSetupBones = 0x34;
constexpr int kBoneUsedByAnything = 0x0007FF00;

bool s_fpEnabled;          // everything above was found
bool s_firstPerson = true; // "firstperson 0" in the file turns it off
bool s_fpThirdMaterial;    // "fpmaterial 3": use the third-person material instead
bool s_genDecalFlag = true; // "gendecalflag 0": generated models' materials without the decal depth bias

// What our code costs each frame (log 1 prints it every five seconds): the
// frame hook, the game's sticker-model pass with ours in it, and the draws
// of the sticker models that go through our hook.
struct FrameCost
{
    double update, stickers, draws;
    double updateMax;
    int frames, drawn;
    Clock::time_point since;
    // Of the draws: the generated sticker models' alone (the hook also draws
    // the arms, the gloves and the StatTrak counter, which cost the same
    // without any sticker).
    double genDraws;
    int genDrawn;
    // "frames" above are this hook's calls, once a game tick (128 a second in
    // a match, whatever the fps); the frames actually drawn are counted from
    // gpGlobals->framecount.
    int frameCount0;
};
FrameCost s_frameCost;

int RenderFrameCount()
{
    return s_globalsPointer && *s_globalsPointer ? Read<int>(*s_globalsPointer, 4) : 0; // gpGlobals->framecount
}

// Writes to the log how much time the stickers cost for each picture.
void ReportFrameCost()
{
    const Clock::time_point now = Clock::now();
    if (s_frameCost.since == Clock::time_point{})
    {
        s_frameCost.since = now;
        s_frameCost.frameCount0 = RenderFrameCount();
        return;
    }
    if (now - s_frameCost.since < std::chrono::seconds{ 5 })
    {
        return;
    }
    ReportDecalDrawSkips();
    if (s_log && s_frameCost.frames > 0)
    {
        const double frames = static_cast<double>(s_frameCost.frames);
        Platform::Print("stickers: our cost per frame over %d frames: frame hook %.0f us (worst %.0f), the game's sticker pass"
                        " %.0f us, %.1f sticker model draws taking %.0f us (%.1f of them generated stickers, %.0f us)\n",
            s_frameCost.frames, s_frameCost.update * 1000.0 / frames, s_frameCost.updateMax * 1000.0,
            s_frameCost.stickers * 1000.0 / frames, static_cast<double>(s_frameCost.drawn) / frames,
            s_frameCost.draws * 1000.0 / frames, static_cast<double>(s_frameCost.genDrawn) / frames,
            s_frameCost.genDraws * 1000.0 / frames);
        // the same per frame actually drawn
        const int drawnFrames = RenderFrameCount() - s_frameCost.frameCount0;
        if (drawnFrames > 0)
        {
            const double per = static_cast<double>(drawnFrames);
            Platform::Print("stickers: per drawn frame (%d frames drawn in %.1f s, %.0f fps): %.1f sticker model draws taking"
                            " %.0f us\n",
                drawnFrames, std::chrono::duration<double>(now - s_frameCost.since).count(),
                per / std::chrono::duration<double>(now - s_frameCost.since).count(),
                static_cast<double>(s_frameCost.drawn) / per, s_frameCost.draws * 1000.0 / per);
        }
    }
    s_frameCost = FrameCost{};
    s_frameCost.since = now;
    s_frameCost.frameCount0 = RenderFrameCount();
}
// "tight" (default on; "tight 0" in the test file turns it off): first person
// and inspect wrap a sticker with the rules under DecalRules below -- faces
// within the sticker's own half-size of its surface, from a ray that starts on
// that surface. Without it a sticker is wrapped the game's own way (any face
// within 84 degrees, however far in) from a ray two units off the patch.
bool s_tight = true;
float TightOffset(float halfSize) { return 0.25f * halfSize; }

// "border" (default on; "border 0" turns it off): the sticker's own texture
// ends at its edge -- clamped, with its outermost ring of texels made
// transparent on every level (BorderStickerTexture). The first try,
// clamp-to-border addressing, worked but the border colour came out opaque
// black: the dark lines and the gold bar of 14 Oct 2026.
//
// Why: on a skinned model -- every gun -- studiorender does not clip a decal's
// triangles to the sticker's square. A triangle with one corner inside is kept
// whole, so it reaches out past the sticker with texture coordinates beyond
// 0..1 (r_studiodecal.cpp, AddTriangleToDecal: "trivial accept for skinned
// polys"). The third-person sticker shader discards those pixels; the
// first-person one, made for Valve's patches whose coordinates never leave 0..1,
// does not -- and the texture clamps, so the sticker's edge row is smeared down
// the rest of each long triangle: the xyp9x ribbon running down the gun, the
// dark line under the Intel sticker on a magazine. With border addressing every
// sample outside the square reads alpha 0, which that shader already throws
// away (alpha below 0.1 is clipped), so the sticker ends at its edge.
//
// Done through materialsystem's CTexture: the TEXTUREFLAGS_BORDER bit in its
// flags, then its own SetFilteringAndClampingMode, which hands the wrap modes to
// the shader API. The bit stays in the texture's flags, so a later re-download
// (alt-tab, mat_reloadtextures) keeps it. Only textures whose name has
// "sticker" in it are touched; Valve's patches look the same either way.
bool s_border = true;

