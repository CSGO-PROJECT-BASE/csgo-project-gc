// Part of client_stickers.cpp: Charms in third person, the inspect view and the main menu, the models they
// use
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// --- charms in third person, the inspect view and the main menu (6 Dec 2026) ---------
//
// First person draws a charm as the gun's sticker models (above). Nothing else
// has those: a gun in another player's hands (or yours in third person), the
// inventory's inspect view and the main menu's weapon are drawn straight
// through IStudioRender::DrawModel, the world models with no attachments at
// all. So the charm is drawn the same way, right after the gun: when DrawModel
// has just drawn a gun that has a charm, it is called again for each part of
// the charm, with the gun's own lighting (the same DrawModelInfo_t, its model
// swapped for the part's), the part's material forced for that one call, and
// one bone placed on the gun bone it hangs from (the bones the gun was just
// drawn with), turned by its swing.
//
// Each part is a small model of its own, one bone at the loop and the part's
// triangles in the charm's own space (CharmRigidModel), made once per charm and
// shared by every gun. Where it hangs on a gun (CharmHangOn) is worked out once
// per gun model, charm and spot, in the gun's bind pose, exactly as first
// person does it: the slot's spot (its patch model on a first-person gun, its
// "sticker_a".."sticker_e" bone on a world model), slid across and up, onto the
// surface there, hung straight down the gun, turned, stood off it and moved out
// until it clears the gun (CharmClearance).
//
// Which gun: a world model's gun is the one ApplyThirdPersonStickers was called
// for (s_targets); its item is found at a fixed offset in the gun, learnt from
// the game's own sticker code the first time a sticker goes on (PlaceDecal).
// In the inspect view and the main menu it is the held view's item.
//
// "charmthird 0" in csgo_gc\sticker_place.txt turns all of this off.

bool s_charmThird = true;        // "charmthird 0"
// First person drawn the same way (7 Dec 2026): the charm drawn after the viewmodel's gun, with the
// pendulum, instead of as one of its sticker models (the game poses those itself, so the swing bone
// written into them never moved anything: the charm hung still). "charmfirstdraw 0": as before.
bool s_charmFirstDraw = true;
float s_charmBig = 1.0f;         // "charmbig 8" in sticker_place.txt: third-person charms drawn eight times the size (for finding them)
int s_itemInWeapon = 0;          // the CEconItemView's offset in a gun entity (learnt, 0 not yet)
bool s_charmHeldView;            // the models drawn now are the held view's (its camera was set last)
unsigned s_charmHeldViews;       // (for the test log) times the held view's camera was seen...
unsigned s_charmLooseGunDraws;   // ...and gun models drawn with no entity
bool s_charmHeldOn;              // the held view's item has a charm (s_charmHeld, further down)
bool HookStudioRender();
int s_charmFlip = -1;            // the game's triangles are wound the other way to a charm's (from the first gun read; -1 not yet)
// Which of a world model's sticker bone axes point out of the gun and up it, as the guns that
// could be read showed it (7 Dec 2026). A gun whose own shape says nothing at its sticker bone (the
// CS2-model AWP: its bone sits off the vertices this reads) hangs its charm by these instead.
// Valve's sticker bones all point the same way, so the first gun read sets them for the rest.
int s_stickerOutAxis = -1, s_stickerUpAxis = -1;
float s_stickerOutSign = 1.0f, s_stickerUpSign = 1.0f;

struct CharmRigid
{
    uint32_t id = 0;
    int part = 0;
    bool flip = false;
    char path[128] = {};
    uint16_t handle = 0xFFFF;
    bool failed = false;
};
std::vector<CharmRigid> s_charmRigid;

// One part of a charm as a model of its own: one bone at the loop, the part in the charm's own space.
const CharmRigid *CharmRigidFind(uint32_t id, int part)
{
    const bool flip = s_charmFlip == 1;
    for (const CharmRigid &have : s_charmRigid)
    {
        if (have.id == id && have.part == part && have.flip == flip)
        {
            return &have;
        }
    }
    return nullptr;
}

const CharmRigid *CharmRigidModel(const CharmMesh &mesh, int part)
{
    if (const CharmRigid *have = CharmRigidFind(mesh.id, part))
    {
        return have->failed ? nullptr : have;
    }
    CharmRigid made;
    made.id = mesh.id;
    made.part = part;
    made.flip = s_charmFlip == 1;
    made.failed = true;
    if (part < 0 || part >= static_cast<int>(mesh.parts.size()) || !s_mdlCache)
    {
        s_charmRigid.push_back(made);
        return nullptr;
    }
    const CharmPart &from = mesh.parts[static_cast<size_t>(part)];
    PatchMesh patch;
    patch.verts.resize(from.pos.size());
    for (size_t i = 0; i < from.pos.size(); i++)
    {
        PatchVertex &p = patch.verts[i];
        p = PatchVertex{};
        p.pos = p.bind = from.pos[i];
        p.nrm = p.bindNrm = from.nrm[i];
        p.bindLift = Vec{};
        p.u = from.uv[i * 2];
        p.v = from.uv[i * 2 + 1];
        p.weight[0] = 1.0f;
        p.bone[0] = 0;
        p.bones = 1;
        p.from = -1;
    }
    patch.indices = from.indices;
    if (made.flip)
    {
        for (size_t t = 0; t + 2 < patch.indices.size(); t += 3)
        {
            std::swap(patch.indices[t + 1], patch.indices[t + 2]);
        }
    }
    patch.gunBones.push_back(0);
    patch.bone = 0;
    patch.boneShare = 1.0f;
    FinishPatch(patch, 0.0f);
    PatchBone root = {};
    root.gunBone = 0;
    snprintf(root.name, sizeof(root.name), "cs_charm_root");
    memcpy(root.record, kPatchTemplateMdl + 664, sizeof(root.record));
    const float identity[12] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0 };
    memcpy(root.poseToBone, identity, sizeof(identity));
    const std::vector<PatchBone> bones = { root };
    char stem[64], modelName[128];
    snprintf(stem, sizeof(stem), "charm_rigid_%u_%d_v%d%s", mesh.id, part, kCharmMeshVersion, made.flip ? "f" : "");
    snprintf(modelName, sizeof(modelName), "weapons\\stickers\\v_models\\%s.mdl", stem);
    uint32_t checksum = 2166136261u;
    for (const char *c = stem; *c; c++)
    {
        checksum = (checksum ^ static_cast<uint8_t>(*c)) * 16777619u;
    }
    std::vector<PackFile> files(3);
    files[0].path = std::string("models/weapons/stickers/v_models/") + stem + ".mdl";
    files[0].data = WritePatchMdl(patch, bones, static_cast<int32_t>(checksum), modelName);
    files[1].path = std::string("models/weapons/stickers/v_models/") + stem + ".vvd";
    files[1].data = WritePatchVvd(patch, static_cast<int32_t>(checksum));
    files[2].path = std::string("models/weapons/stickers/v_models/") + stem + ".dx90.vtx";
    files[2].data = WritePatchVtx(patch, static_cast<int32_t>(checksum));
    if (!MountGenerated(files, "a charm's model for third person"))
    {
        Platform::Print("charms: charm %u part %d: its third-person model could not be put in a pack\n", mesh.id, part + 1);
        s_charmRigid.push_back(made);
        return nullptr;
    }
    snprintf(made.path, sizeof(made.path), "%s", files[0].path.c_str());
    made.handle = VFunc<uint16_t(__thiscall *)(void *, const char *)>(s_mdlCache, kMdlFind)(s_mdlCache, made.path);
    made.failed = made.handle == 0xFFFF;
    if (!made.failed)
    {
        // loaded now, between frames, so a draw never has to
        const uint8_t *hdr = VFunc<const uint8_t *(__thiscall *)(void *, int)>(s_mdlCache, kMdlStudioHdr)(s_mdlCache, made.handle);
        const uint8_t *hw = VFunc<const uint8_t *(__thiscall *)(void *, int)>(s_mdlCache, kMdlHardwareData)(s_mdlCache, made.handle);
        made.failed = !hdr || !hw;
    }
    if (made.failed)
    {
        Platform::Print("charms: charm %u part %d: the model cache would not take %s\n", mesh.id, part + 1, made.path);
    }
    s_charmRigid.push_back(made);
    return made.failed ? nullptr : &s_charmRigid.back();
}

