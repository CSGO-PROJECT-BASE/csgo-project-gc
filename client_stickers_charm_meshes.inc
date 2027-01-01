// Part of client_stickers.cpp: Charms and sticker slabs, the shapes. The ones made here and the CS2 models
// read in
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// --- charms and sticker slabs, hung anywhere on the gun (6 Dec 2026) --------------
//
// One charm or one sticker slab per gun (charm_placement.h says how it is
// stored). In first person it is drawn the same way a CS2-mesh skin's overlay
// is (see "an overlay model over the first-person gun"): while the game makes
// the gun's sticker models, it is shown one to three sticker slots more than
// the gun has, one for each material of the charm, and each of those slots'
// model is one made here for this charm at this spot. So the game makes them,
// bone-merges them onto the gun, keeps them with the sticker models and takes
// them away with them.
//
// Each of those models is made exactly as a placed sticker's is (GenJob, off
// the game's thread, kept between sessions): the charm's triangles are moved
// to where it hangs, onto the gun's surface under the spot, then into the gun's
// bind pose through the bone of the gun vertex nearest that spot, and written
// with that one bone, which the game bone-merges by name. So the charm moves
// with that part of the gun (a charm on the magazine goes with the magazine
// in a reload). It does not swing; that is for later.
//
// Where the spot is: a sticker slot's own spot, slid across and up exactly as
// a sticker's placement slides it, so the same numbers mean the same place
// in every view and in the launcher's Sticker Studio.
//
// What it is: attribute 299 on the item (CharmPlacement::CharmId). The dog
// tag and the sticker slab are made here, in code (CharmMeshOf), so they need
// no files; their materials are written into a pack of ours at the first use
// (CharmMaterial). A sticker slab's sticker is attribute 321, a sticker kit;
// its picture is the kit's own texture ($basetexture of its sticker
// material), read once from items_game and the kit's material file.
//
// THE TEST FILE (optional): csgo_gc\charm_place.txt, read again whenever it
// changes. While it names a charm, the gun in your hands shows it, whatever
// the item has:
//
//     charm   1        1 dog tag, 2 sticker slab, 0 = off (the item's own)
//     sticker 4572     the sticker kit in a slab
//     slot    0        the sticker slot whose spot it is measured from (0-9)
//     across  0        units to slide towards the sticker's right
//     up      -1       units to slide towards the sticker's top
//     rotate  0        degrees to turn it, clockwise as you look at it
//     out     0.4      how far it stands off the gun (0.2 to 0.9)
//     log     1        say what is made and drawn in the GC log
//
// First person only for now: third person, the inspect view and the main
// menu do not show it yet.

constexpr int kCharmKeySlot = 200;    // AoCacheKey.slot = this + anchor * 8 + part: never a real sticker slot
constexpr int kCharmMeshVersion = 5;  // 5: the slab sticker has a back face (13 Dec 2026); 4: the swing bone and the clearance from the gun  // raised with any change to the meshes made here (their models are remade)
constexpr int kCharmMaxParts = 3;     // never more than kMaxExtraSlots - 1 (one is kept for an overlay)
constexpr const char *kCharmFile = "csgo_gc/charm_place.txt";

struct CharmPart
{
    std::string material;          // "charms/generated/metal" (FindMaterial's name)
    std::vector<Vec> pos, nrm;     // charm space: the loop's top at the origin, x right, y towards you, z up
    std::vector<float> uv;         // two per vertex
    std::vector<uint16_t> indices; // three per triangle
};

struct CharmMesh
{
    uint32_t id = 0;
    std::vector<CharmPart> parts;
};

// --- the meshes made here -------------------------------------------------------

void CharmVertex(CharmPart &part, Vec pos, Vec nrm, float u, float v)
{
    part.pos.push_back(pos);
    part.nrm.push_back(nrm);
    part.uv.push_back(u);
    part.uv.push_back(v);
}

// A ring: centre, the two directions its circle runs in, its radius and its wire's.
void CharmTorus(CharmPart &part, Vec centre, Vec a, Vec b, float radius, float wire, int around = 14, int sides = 6)
{
    const Vec axis = Cross(a, b);
    const uint16_t first = static_cast<uint16_t>(part.pos.size());
    for (int i = 0; i <= around; i++)
    {
        const float t = 6.2831853f * static_cast<float>(i) / static_cast<float>(around);
        const Vec dir = Add(Scale(a, std::cos(t)), Scale(b, std::sin(t)));
        const Vec ring = Add(centre, Scale(dir, radius));
        for (int j = 0; j <= sides; j++)
        {
            const float s = 6.2831853f * static_cast<float>(j) / static_cast<float>(sides);
            const Vec n = Add(Scale(dir, std::cos(s)), Scale(axis, std::sin(s)));
            CharmVertex(part, Add(ring, Scale(n, wire)), n, static_cast<float>(i) / around, static_cast<float>(j) / sides);
        }
    }
    const int row = sides + 1;
    for (int i = 0; i < around; i++)
    {
        for (int j = 0; j < sides; j++)
        {
            const uint16_t p = static_cast<uint16_t>(first + i * row + j);
            const uint16_t q = static_cast<uint16_t>(p + row);
            part.indices.insert(part.indices.end(), { p, q, static_cast<uint16_t>(p + 1), static_cast<uint16_t>(p + 1), q,
                                                         static_cast<uint16_t>(q + 1) });
        }
    }
}

// A box: its centre and half sizes along x, y, z, each face with its own normals.
// NOT CONNECTED: nothing in this release calls this. It is here if you need it.
void CharmBox(CharmPart &part, Vec centre, Vec half)
{
    static const float faces[6][3] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
    for (const auto &f : faces)
    {
        const Vec n = { f[0], f[1], f[2] };
        // two directions across the face
        const Vec s = std::fabs(n.z) > 0.5f ? Vec{ 1, 0, 0 } : Vec{ 0, 0, 1 };
        const Vec t = Cross(n, s);
        const uint16_t first = static_cast<uint16_t>(part.pos.size());
        const float cs[4][2] = { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } };
        for (const auto &c : cs)
        {
            const Vec d = Add(Add(n, Scale(s, c[0])), Scale(t, c[1]));
            CharmVertex(part, Add(centre, Vec{ d.x * half.x, d.y * half.y, d.z * half.z }), n, (c[0] + 1) * 0.5f,
                (1 - c[1]) * 0.5f);
        }
        part.indices.insert(part.indices.end(), { first, static_cast<uint16_t>(first + 1), static_cast<uint16_t>(first + 2),
                                                     first, static_cast<uint16_t>(first + 2), static_cast<uint16_t>(first + 3) });
    }
}

// A flat picture facing +y: centre, half width and height (u runs along x, v down z).
void CharmQuad(CharmPart &part, Vec centre, float halfX, float halfZ)
{
    const uint16_t first = static_cast<uint16_t>(part.pos.size());
    const Vec n = { 0, 1, 0 };
    CharmVertex(part, Add(centre, Vec{ -halfX, 0, halfZ }), n, 0, 0);
    CharmVertex(part, Add(centre, Vec{ halfX, 0, halfZ }), n, 1, 0);
    CharmVertex(part, Add(centre, Vec{ halfX, 0, -halfZ }), n, 1, 1);
    CharmVertex(part, Add(centre, Vec{ -halfX, 0, -halfZ }), n, 0, 1);
    part.indices.insert(part.indices.end(), { first, static_cast<uint16_t>(first + 1), static_cast<uint16_t>(first + 2),
                                                 first, static_cast<uint16_t>(first + 2), static_cast<uint16_t>(first + 3) });
}

// A short upright cylinder: centre of its bottom, its height and radius (no caps: it sits in the slab).
void CharmCylinder(CharmPart &part, Vec base, float height, float radius, int around = 10)
{
    const uint16_t first = static_cast<uint16_t>(part.pos.size());
    for (int i = 0; i <= around; i++)
    {
        const float t = 6.2831853f * static_cast<float>(i) / static_cast<float>(around);
        const Vec n = { std::cos(t), std::sin(t), 0.0f };
        CharmVertex(part, Add(base, Scale(n, radius)), n, static_cast<float>(i) / around, 1.0f);
        CharmVertex(part, Add(Add(base, Scale(n, radius)), Vec{ 0, 0, height }), n, static_cast<float>(i) / around, 0.0f);
    }
    for (int i = 0; i < around; i++)
    {
        const uint16_t a = static_cast<uint16_t>(first + i * 2);
        part.indices.insert(part.indices.end(), { a, static_cast<uint16_t>(a + 2), static_cast<uint16_t>(a + 1),
                                                     static_cast<uint16_t>(a + 1), static_cast<uint16_t>(a + 2),
                                                     static_cast<uint16_t>(a + 3) });
    }
}

// A slab with rounded corners and bevelled edges, standing upright (faces +y and -y):
// its centre, half width (x), half height (z), half thickness (y), corner radius and bevel.
void CharmRoundedSlab(CharmPart &part, Vec centre, float halfX, float halfZ, float halfY, float radius, float bevel)
{
    // the outline, corner by corner, at a given inset
    constexpr int kCornerSteps = 6;
    auto outline = [&](float inset, std::vector<Vec> &points, std::vector<Vec> &outward) {
        points.clear();
        outward.clear();
        const float r = radius - inset > 0.001f ? radius - inset : 0.001f;
        const float cx[4] = { halfX - radius, -(halfX - radius), -(halfX - radius), halfX - radius };
        const float cz[4] = { halfZ - radius, halfZ - radius, -(halfZ - radius), -(halfZ - radius) };
        for (int c = 0; c < 4; c++)
        {
            for (int s = 0; s <= kCornerSteps; s++)
            {
                const float a = (static_cast<float>(c) + static_cast<float>(s) / kCornerSteps) * 1.5707963f;
                const Vec dir = { std::cos(a), 0.0f, std::sin(a) };
                points.push_back(Vec{ cx[c] + dir.x * r, 0.0f, cz[c] + dir.z * r });
                outward.push_back(dir);
            }
        }
    };
    std::vector<Vec> inner, innerOut, outer, outerOut;
    outline(bevel, inner, innerOut);
    outline(0.0f, outer, outerOut);
    const size_t n = inner.size();
    auto at = [&](const Vec &p, float y) { return Add(centre, Vec{ p.x, y, p.z }); };
    auto uvOf = [&](const Vec &p, float &u, float &v) {
        u = 0.5f + p.x / (2.0f * halfX);
        v = 0.5f - p.z / (2.0f * halfZ);
    };
    for (int side = 0; side < 2; side++)
    {
        const float sign = side == 0 ? 1.0f : -1.0f;
        const Vec faceN = { 0.0f, sign, 0.0f };
        // the face: a fan from the middle
        {
            const uint16_t mid = static_cast<uint16_t>(part.pos.size());
            CharmVertex(part, at(Vec{ 0, 0, 0 }, sign * halfY), faceN, 0.5f, 0.5f);
            for (size_t i = 0; i < n; i++)
            {
                float u, v;
                uvOf(inner[i], u, v);
                CharmVertex(part, at(inner[i], sign * halfY), faceN, u, v);
            }
            for (size_t i = 0; i < n; i++)
            {
                const uint16_t a = static_cast<uint16_t>(mid + 1 + i);
                const uint16_t b = static_cast<uint16_t>(mid + 1 + (i + 1) % n);
                part.indices.insert(part.indices.end(), { mid, a, b });
            }
        }
        // the bevel, from the face's edge out to the side wall
        {
            const uint16_t first = static_cast<uint16_t>(part.pos.size());
            for (size_t i = 0; i < n; i++)
            {
                Vec bn = Add(Scale(outerOut[i], 0.7f), Scale(faceN, 0.7f));
                Normalize(bn);
                float u, v;
                uvOf(inner[i], u, v);
                CharmVertex(part, at(inner[i], sign * halfY), bn, u, v);
                uvOf(outer[i], u, v);
                CharmVertex(part, at(outer[i], sign * (halfY - bevel)), bn, u, v);
            }
            for (size_t i = 0; i < n; i++)
            {
                const uint16_t a = static_cast<uint16_t>(first + i * 2);
                const uint16_t b = static_cast<uint16_t>(first + ((i + 1) % n) * 2);
                part.indices.insert(part.indices.end(), { a, static_cast<uint16_t>(a + 1), b, b, static_cast<uint16_t>(a + 1),
                                                             static_cast<uint16_t>(b + 1) });
            }
        }
    }
    // the side wall
    {
        const uint16_t first = static_cast<uint16_t>(part.pos.size());
        for (size_t i = 0; i < n; i++)
        {
            float u, v;
            uvOf(outer[i], u, v);
            CharmVertex(part, at(outer[i], halfY - bevel), outerOut[i], u, v);
            CharmVertex(part, at(outer[i], -(halfY - bevel)), outerOut[i], u, v);
        }
        for (size_t i = 0; i < n; i++)
        {
            const uint16_t a = static_cast<uint16_t>(first + i * 2);
            const uint16_t b = static_cast<uint16_t>(first + ((i + 1) % n) * 2);
            part.indices.insert(part.indices.end(), { a, static_cast<uint16_t>(a + 1), b, b, static_cast<uint16_t>(a + 1),
                                                         static_cast<uint16_t>(b + 1) });
        }
    }
}

// Every triangle of a part turned to face the way its vertices' normals point
// (so the meshes above need not care about the order they list corners in).
void CharmFaceOutward(CharmPart &part)
{
    for (size_t t = 0; t + 2 < part.indices.size(); t += 3)
    {
        const uint16_t i0 = part.indices[t], i1 = part.indices[t + 1], i2 = part.indices[t + 2];
        const Vec face = Cross(Sub(part.pos[i1], part.pos[i0]), Sub(part.pos[i2], part.pos[i0]));
        const Vec n = Add(Add(part.nrm[i0], part.nrm[i1]), part.nrm[i2]);
        if (Dot(face, n) < 0.0f)
        {
            std::swap(part.indices[t + 1], part.indices[t + 2]);
        }
    }
}

// The loop round the gun, and the ring hanging from it. Ends at "bottom".
void CharmHanger(CharmPart &part, float &bottom)
{
    const Vec x = { 1, 0, 0 }, y = { 0, 1, 0 }, z = { 0, 0, 1 };
    // the loop the charm hangs from (the gun's attachment point): upright, across the gun
    CharmTorus(part, Vec{ 0, 0, -0.16f }, y, z, 0.16f, 0.04f);
    // a split ring through it, turned a quarter
    CharmTorus(part, Vec{ 0, 0, -0.38f }, x, z, 0.13f, 0.032f, 12, 5);
    bottom = -0.5f;
}

// The meshes made here, by charm id (made once, kept).
// Sizes: a placed sticker is 2.4 units across; a CS2 charm hangs about two
// stickers' height below its loop, and a sticker slab is a little narrower
// than a sticker, square with rounded corners, about a fifth as thick as it
// is wide, the sticker inside it nearly to its edges.
// The CS2 charms (6 Dec 2026): taken from CS2's own files (models and textures,
// exported with Source 2 Viewer and turned into ours by a
// converter). Each is a small file of its own,
// models/weapons/charms/charm_<id>.csch, in charm space like the meshes made
// here (the loop's top at the origin, x right, y out of the gun, z up, in game
// units), one part per material, at most kCharmMaxParts. Its materials are
// ordinary VertexLitGeneric ones in materials/models/weapons/charms. Read once
// per charm, the first time a gun shows it, and kept.
//
//     "CSCH", version 1, part count, then for each part: material name (u16
//     length then the name), vertex count, index count, positions (3 floats
//     each), normals (3 floats), uv (2 floats), indices (u16, 3 a triangle)
// The CS2 charms' models and materials come in one pack, csgo\charms_cs2_dir.vpk (7 Dec 2026),
// mounted here the way the generated packs are and, like them, left out of a pure server's file
// checks. As loose files in csgo\models and csgo\materials a pure server (and the main menu before
// any match, which starts out pure) refused them: no charm in the inspect view, and none online.
bool MountCs2CharmPack()
{
    static int s_state; // 0 not tried, 1 mounted, -1 not there or failed
    if (s_state != 0)
    {
        return s_state > 0;
    }
    if (!ResolveFileSystem())
    {
        return false; // tried again later
    }
    char dir[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, dir, MAX_PATH);
    char *slash = strrchr(dir, '\\');
    if (!slash)
    {
        s_state = -1;
        return false;
    }
    snprintf(slash + 1, static_cast<size_t>(dir + MAX_PATH - (slash + 1)), "csgo");
    char file[MAX_PATH];
    snprintf(file, sizeof(file), "%s\\charms_cs2_dir.vpk", dir);
    if (GetFileAttributesA(file) == INVALID_FILE_ATTRIBUTES)
    {
        s_state = -1;
        Platform::Print("charms: %s is not there; the CS2 charms are read from loose files\n", file);
        return false;
    }
    char mountName[MAX_PATH];
    snprintf(mountName, sizeof(mountName), "%s\\charms_cs2.vpk", dir);
    if (!CallAddVpk(s_fileSystem, s_fsAddVpk, mountName, 0 /* PATH_ADD_TO_HEAD */))
    {
        s_state = -1;
        Platform::Print("charms: mounting %s faulted; the CS2 charms are read from loose files\n", mountName);
        return false;
    }
    NoteOwnPack("charms_cs2");
    s_state = 1;
    if (s_log || s_charmFileLog)
    {
        Platform::Print("charms: the CS2 charms' pack is mounted (%s)\n", file);
    }
    return true;
}

// Reads the 3D shape of a charm from its file.
std::shared_ptr<const CharmMesh> ReadCs2Charm(uint32_t id)
{
    MountCs2CharmPack();
    char path[64];
    snprintf(path, sizeof(path), "models/weapons/charms/charm_%u.csch", id);
    std::vector<uint8_t> data;
    const bool fromGame = ReadGameFile(path, data);
    if (!fromGame)
    {
        // on the main menu before any match the game's file system does not hand it over (7 Dec 2026):
        // read straight from the game's own csgo folder, next to the exe
        char exe[MAX_PATH] = {};
        GetModuleFileNameA(nullptr, exe, MAX_PATH);
        char *slash = strrchr(exe, '\\');
        if (slash)
        {
            snprintf(slash + 1, static_cast<size_t>(exe + MAX_PATH - (slash + 1)), "csgo\\%s", path);
            for (char *c = slash + 1; *c; c++)
            {
                *c = *c == '/' ? '\\' : *c;
            }
            if (FILE *file = fopen(exe, "rb"))
            {
                fseek(file, 0, SEEK_END);
                const long size = ftell(file);
                fseek(file, 0, SEEK_SET);
                if (size > 12 && size < 16 * 1024 * 1024)
                {
                    data.resize(static_cast<size_t>(size));
                    if (fread(data.data(), 1, data.size(), file) != data.size())
                    {
                        data.clear();
                    }
                }
                fclose(file);
            }
        }
    }
    if (data.size() < 12 || memcmp(data.data(), "CSCH", 4) != 0)
    {
        Platform::Print("charms: charm %u has no file (%s%s)\n", id, path,
            fromGame ? "" : "; the game's file system did not have it either");
        return nullptr;
    }
    size_t at = 4;
    auto u32 = [&](uint32_t &v) {
        if (at + 4 > data.size()) return false;
        memcpy(&v, data.data() + at, 4);
        at += 4;
        return true;
    };
    uint32_t version = 0, parts = 0;
    if (!u32(version) || version != 1 || !u32(parts) || parts == 0 || parts > static_cast<uint32_t>(kCharmMaxParts))
    {
        Platform::Print("charms: charm %u's file is not one this GC reads\n", id);
        return nullptr;
    }
    auto mesh = std::make_shared<CharmMesh>();
    mesh->id = id;
    for (uint32_t p = 0; p < parts; p++)
    {
        CharmPart part;
        if (at + 2 > data.size()) return nullptr;
        uint16_t nameLength = 0;
        memcpy(&nameLength, data.data() + at, 2);
        at += 2;
        if (at + nameLength > data.size()) return nullptr;
        part.material.assign(reinterpret_cast<const char *>(data.data() + at), nameLength);
        at += nameLength;
        uint32_t verts = 0, indices = 0;
        if (!u32(verts) || !u32(indices) || verts == 0 || verts > 60000 || indices < 3 || indices % 3 != 0)
        {
            Platform::Print("charms: charm %u's file has a bad part\n", id);
            return nullptr;
        }
        const size_t need = static_cast<size_t>(verts) * (12 + 12 + 8) + static_cast<size_t>(indices) * 2;
        if (at + need > data.size())
        {
            Platform::Print("charms: charm %u's file is cut short\n", id);
            return nullptr;
        }
        part.pos.resize(verts);
        part.nrm.resize(verts);
        part.uv.resize(static_cast<size_t>(verts) * 2);
        part.indices.resize(indices);
        memcpy(part.pos.data(), data.data() + at, static_cast<size_t>(verts) * 12);
        at += static_cast<size_t>(verts) * 12;
        memcpy(part.nrm.data(), data.data() + at, static_cast<size_t>(verts) * 12);
        at += static_cast<size_t>(verts) * 12;
        memcpy(part.uv.data(), data.data() + at, static_cast<size_t>(verts) * 8);
        at += static_cast<size_t>(verts) * 8;
        memcpy(part.indices.data(), data.data() + at, static_cast<size_t>(indices) * 2);
        at += static_cast<size_t>(indices) * 2;
        for (uint16_t index : part.indices)
        {
            if (index >= verts)
            {
                Platform::Print("charms: charm %u's file points past its vertices\n", id);
                return nullptr;
            }
        }
        if (part.material.empty())
        {
            // A sticker slab's sticker (the part with no material of its own) is only the window's front
            // face, so from behind the slab it was not drawn at all and the slab looked empty (13 Dec 2026,
            // "sometimes any sticker will not show"). A back face is added: the same triangles turned the
            // other way, facing back, with the picture mirrored so it reads the right way round from behind,
            // as the slab made in code did.
            const size_t count = part.pos.size();
            const size_t triangles = part.indices.size();
            if (count * 2 < 65535)
            {
                for (size_t v = 0; v < count; v++)
                {
                    part.pos.push_back(part.pos[v]);
                    part.nrm.push_back(Scale(part.nrm[v], -1.0f));
                    part.uv.push_back(1.0f - part.uv[v * 2]);
                    part.uv.push_back(part.uv[v * 2 + 1]);
                }
                for (size_t t = 0; t + 2 < triangles; t += 3)
                {
                    part.indices.push_back(static_cast<uint16_t>(part.indices[t] + count));
                    part.indices.push_back(static_cast<uint16_t>(part.indices[t + 2] + count));
                    part.indices.push_back(static_cast<uint16_t>(part.indices[t + 1] + count));
                }
            }
        }
        mesh->parts.push_back(std::move(part));
    }
    return mesh;
}

// The 3D shape of a charm, read once and kept.
std::shared_ptr<const CharmMesh> CharmMeshOf(uint32_t id)
{
    static std::shared_ptr<const CharmMesh> s_made[3];
    if (id >= CharmPlacement::FirstCs2)
    {
        // read once each; a charm with no file (or a bad one) is not asked for again
        static std::unordered_map<uint32_t, std::shared_ptr<const CharmMesh>> s_cs2;
        const auto found = s_cs2.find(id);
        if (found != s_cs2.end())
        {
            return found->second;
        }
        std::shared_ptr<const CharmMesh> read = ReadCs2Charm(id);
        s_cs2[id] = read;
        return read;
    }
    if (id != CharmPlacement::DogTag && id != CharmPlacement::StickerSlab)
    {
        return nullptr;
    }
    if (s_made[id])
    {
        return s_made[id];
    }
    // The sticker slab is CS2's own (6 Dec 2026): its case and clip, and the
    // sticker on the window's front face where CS2's shader draws it, from
    // models/weapons/charms/charm_2.csch. Its sticker part has no material
    // name, so CharmMaterial gives it the slab's sticker kit. The slab made
    // here below is only used if that file is missing.
    if (id == CharmPlacement::StickerSlab)
    {
        static bool s_slabTried;
        if (!s_slabTried)
        {
            s_slabTried = true;
            if (std::shared_ptr<const CharmMesh> cs2 = ReadCs2Charm(id))
            {
                s_made[id] = cs2;
                return cs2;
            }
        }
    }
    auto mesh = std::make_shared<CharmMesh>();
    mesh->id = id;
    CharmPart metal;
    metal.material = "charms/generated/metal";
    float bottom = 0.0f;
    CharmHanger(metal, bottom);
    if (id == CharmPlacement::DogTag)
    {
        // two chain links, a ring through the tag's hole, then the tag
        CharmTorus(metal, Vec{ 0, 0, bottom - 0.08f }, Vec{ 0, 1, 0 }, Vec{ 0, 0, 1 }, 0.1f, 0.028f, 10, 5);
        CharmTorus(metal, Vec{ 0, 0, bottom - 0.24f }, Vec{ 1, 0, 0 }, Vec{ 0, 0, 1 }, 0.1f, 0.028f, 10, 5);
        const float top = bottom - 0.34f;
        CharmPart tag;
        tag.material = "charms/generated/tag";
        CharmRoundedSlab(tag, Vec{ 0, 0, top - 0.75f }, 0.46f, 0.75f, 0.03f, 0.2f, 0.015f);
        mesh->parts.push_back(std::move(metal));
        mesh->parts.push_back(std::move(tag));
    }
    else
    {
        // the slab's screw eye: a ring and a short stem into the top of the slab
        constexpr float kHalfX = 0.9f, kHalfZ = 0.9f, kHalfY = 0.2f;
        CharmTorus(metal, Vec{ 0, 0, bottom - 0.1f }, Vec{ 0, 1, 0 }, Vec{ 0, 0, 1 }, 0.1f, 0.03f, 10, 5);
        const float top = bottom - 0.26f;
        CharmCylinder(metal, Vec{ 0, 0, top - 0.12f }, 0.12f, 0.035f);
        const float middle = top - kHalfZ;
        // the sticker, inside the slab: one face each way (the back one mirrored,
        // as a sticker inside clear plastic is seen from behind)
        CharmPart sticker;
        sticker.material = ""; // the slab's sticker: its own sticker material (CharmMaterial)
        constexpr float kStickerHalf = kHalfX * 0.84f;
        CharmQuad(sticker, Vec{ 0, 0.004f, middle }, kStickerHalf, kStickerHalf);
        {
            const uint16_t first = static_cast<uint16_t>(sticker.pos.size());
            const Vec n = { 0, -1, 0 };
            CharmVertex(sticker, Vec{ -kStickerHalf, -0.004f, middle + kStickerHalf }, n, 0, 0);
            CharmVertex(sticker, Vec{ kStickerHalf, -0.004f, middle + kStickerHalf }, n, 1, 0);
            CharmVertex(sticker, Vec{ kStickerHalf, -0.004f, middle - kStickerHalf }, n, 1, 1);
            CharmVertex(sticker, Vec{ -kStickerHalf, -0.004f, middle - kStickerHalf }, n, 0, 1);
            sticker.indices.insert(sticker.indices.end(), { first, static_cast<uint16_t>(first + 2), static_cast<uint16_t>(first + 1),
                                                               first, static_cast<uint16_t>(first + 3), static_cast<uint16_t>(first + 2) });
        }
        CharmPart glass;
        glass.material = "charms/generated/glass";
        CharmRoundedSlab(glass, Vec{ 0, 0, middle }, kHalfX, kHalfZ, kHalfY, 0.28f, 0.07f);
        mesh->parts.push_back(std::move(metal));
        mesh->parts.push_back(std::move(sticker)); // before the glass: drawn first, seen through it
        mesh->parts.push_back(std::move(glass));
    }
    for (CharmPart &part : mesh->parts)
    {
        CharmFaceOutward(part);
    }
    s_made[id] = mesh;
    return mesh;
}

