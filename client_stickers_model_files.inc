// Part of client_stickers.cpp: Generated sticker models, the files. Writing the .mdl, .vvd and .vtx
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// --- the three files --------------------------------------------------------

template<>
void PutLe<float>(std::vector<uint8_t> &out, float value)
{
    uint32_t bits;
    memcpy(&bits, &value, 4);
    PutLe<uint32_t>(out, bits);
}

template<typename T>
void PutAt(std::vector<uint8_t> &out, size_t at, T value)
{
    memcpy(out.data() + at, &value, sizeof(T));
}

// Tangents from the triangles' uv derivatives, as studiomdl computes them
// (w is the handedness), in the bind pose.
void PatchTangents(const PatchMesh &patch, std::vector<float> &tangents)
{
    const size_t n = patch.verts.size();
    std::vector<Vec> tan(n, Vec{}), bit(n, Vec{});
    for (size_t t = 0; t + 2 < patch.indices.size(); t += 3)
    {
        const PatchVertex &a = patch.verts[patch.indices[t]];
        const PatchVertex &b = patch.verts[patch.indices[t + 1]];
        const PatchVertex &c = patch.verts[patch.indices[t + 2]];
        const Vec e1 = Sub(b.bind, a.bind), e2 = Sub(c.bind, a.bind);
        const float du1 = b.u - a.u, dv1 = b.v - a.v, du2 = c.u - a.u, dv2 = c.v - a.v;
        const float det = du1 * dv2 - du2 * dv1;
        if (det == 0.0f)
        {
            continue;
        }
        const float r = 1.0f / det;
        const Vec sdir = Scale(Sub(Scale(e1, dv2), Scale(e2, dv1)), r);
        const Vec tdir = Scale(Sub(Scale(e2, du1), Scale(e1, du2)), r);
        for (int k = 0; k < 3; k++)
        {
            tan[patch.indices[t + k]] = Add(tan[patch.indices[t + k]], sdir);
            bit[patch.indices[t + k]] = Add(bit[patch.indices[t + k]], tdir);
        }
    }
    tangents.assign(n * 4, 0.0f);
    for (size_t i = 0; i < n; i++)
    {
        const Vec nrm = patch.verts[i].bindNrm;
        Vec t = Sub(tan[i], Scale(nrm, Dot(nrm, tan[i])));
        if (!Normalize(t))
        {
            t = Cross(nrm, Vec{ 0.0f, 0.0f, 1.0f });
            if (!Normalize(t))
            {
                t = Cross(nrm, Vec{ 1.0f, 0.0f, 0.0f });
                Normalize(t);
            }
        }
        const float w = Dot(Cross(nrm, t), bit[i]) < 0.0f ? -1.0f : 1.0f;
        tangents[i * 4] = t.x;
        tangents[i * 4 + 1] = t.y;
        tangents[i * 4 + 2] = t.z;
        tangents[i * 4 + 3] = w;
    }
}

// The model's bone for a gun bone.
int ModelBoneOf(const PatchMesh &patch, int gunBone)
{
    for (size_t i = 0; i < patch.gunBones.size(); i++)
    {
        if (patch.gunBones[i] == gunBone)
        {
            return static_cast<int>(i);
        }
    }
    return 0;
}

// The vertex file: one LOD, no fixups, each vertex with its bones.
std::vector<uint8_t> WritePatchVvd(const PatchMesh &patch, int32_t checksum)
{
    const int n = static_cast<int>(patch.verts.size());
    std::vector<float> tangents;
    PatchTangents(patch, tangents);
    std::vector<uint8_t> out;
    out.reserve(64 + static_cast<size_t>(n) * 64);
    PutLe<uint32_t>(out, 0x56534449u); // "IDSV"
    PutLe<int32_t>(out, 4);
    PutLe<int32_t>(out, checksum);
    PutLe<int32_t>(out, 1); // LODs
    for (int k = 0; k < 8; k++)
    {
        PutLe<int32_t>(out, n);
    }
    PutLe<int32_t>(out, 0);  // fixups
    PutLe<int32_t>(out, 64); // fixup table
    PutLe<int32_t>(out, 64); // vertices
    PutLe<int32_t>(out, 64 + n * 48); // tangents
    for (const PatchVertex &p : patch.verts)
    {
        for (int k = 0; k < 3; k++)
        {
            PutLe<float>(out, k < p.bones ? p.weight[k] : 0.0f);
        }
        for (int k = 0; k < 3; k++)
        {
            out.push_back(static_cast<uint8_t>(k < p.bones ? ModelBoneOf(patch, p.bone[k]) : 0));
        }
        out.push_back(static_cast<uint8_t>(p.bones));
        PutLe<float>(out, p.bind.x);
        PutLe<float>(out, p.bind.y);
        PutLe<float>(out, p.bind.z);
        PutLe<float>(out, p.bindNrm.x);
        PutLe<float>(out, p.bindNrm.y);
        PutLe<float>(out, p.bindNrm.z);
        PutLe<float>(out, p.u);
        PutLe<float>(out, p.v);
    }
    for (float f : tangents)
    {
        PutLe<float>(out, f);
    }
    return out;
}

// The strip file: one body part, model, LOD, mesh, strip group and strip,
// laid out as the game's sticker models are; the strip's hardware bones are
// the model's bones, one state change each.
std::vector<uint8_t> WritePatchVtx(const PatchMesh &patch, int32_t checksum)
{
    // The mesh's triangles in strip groups of at most 32768 indices: the
    // engine's index buffers are that big ("too many indices for index
    // buffer", a sticker folded over most of the AK's receiver, 17 Oct
    // 2026). Each group lists its own vertices (by the mesh's vertex).
    constexpr size_t kGroupIndices = 32766; // whole triangles
    const int nb = static_cast<int>(patch.gunBones.size());
    struct Group
    {
        std::vector<uint32_t> verts;   // mesh vertices, in order of first use
        std::vector<uint16_t> indices; // into verts
    };
    std::vector<Group> groups;
    {
        std::vector<int32_t> local(patch.verts.size(), -1);
        Group group;
        for (size_t t = 0; t + 2 < patch.indices.size(); t += 3)
        {
            if (group.indices.size() + 3 > kGroupIndices)
            {
                groups.push_back(std::move(group));
                group = Group{};
                std::fill(local.begin(), local.end(), -1);
            }
            for (int k = 0; k < 3; k++)
            {
                const uint16_t index = patch.indices[t + k];
                if (local[index] < 0)
                {
                    local[index] = static_cast<int32_t>(group.verts.size());
                    group.verts.push_back(index);
                }
                group.indices.push_back(static_cast<uint16_t>(local[index]));
            }
        }
        groups.push_back(std::move(group));
    }
    const int ng = static_cast<int>(groups.size());
    std::vector<uint8_t> out;
    out.reserve(static_cast<size_t>(200 + patch.verts.size() * 9 + patch.indices.size() * 2 + ng * (70 + nb * 8)));
    // header (36)
    PutLe<int32_t>(out, 7);
    PutLe<int32_t>(out, 24); // vertex cache size
    PutLe<uint16_t>(out, 53); // max bones per strip
    PutLe<uint16_t>(out, 9);  // per tri
    PutLe<int32_t>(out, 3);   // per vert
    PutLe<int32_t>(out, checksum);
    PutLe<int32_t>(out, 1);   // LODs
    const size_t materialListOffsetAt = out.size();
    PutLe<int32_t>(out, 0);   // material replacement list: filled in below
    PutLe<int32_t>(out, 1);   // body parts
    PutLe<int32_t>(out, 36);  // at
    // body part (8) at 36: models 1 at +8
    PutLe<int32_t>(out, 1);
    PutLe<int32_t>(out, 8);
    // model (8) at 44: LODs 1 at +8
    PutLe<int32_t>(out, 1);
    PutLe<int32_t>(out, 8);
    // LOD (12) at 52: meshes 1 at +12, switch point
    PutLe<int32_t>(out, 1);
    PutLe<int32_t>(out, 12);
    PutLe<float>(out, 0.0f);
    // mesh (9) at 64: the strip groups at +9, flags
    PutLe<int32_t>(out, ng);
    PutLe<int32_t>(out, 9);
    out.push_back(0);
    // strip group headers (33 each) at 73, their data after all of them:
    // vertices (9 each), indices (2 each), one strip (35), its bone state
    // changes (8 each)
    const size_t groupsAt = out.size();
    size_t dataAt = groupsAt + static_cast<size_t>(ng) * 33;
    for (int g = 0; g < ng; g++)
    {
        const Group &group = groups[static_cast<size_t>(g)];
        const size_t here = groupsAt + static_cast<size_t>(g) * 33;
        const size_t n = group.verts.size(), ni = group.indices.size();
        const size_t vertsAt = dataAt, indicesAt = vertsAt + n * 9, stripAt = indicesAt + ni * 2;
        PutLe<int32_t>(out, static_cast<int32_t>(n));
        PutLe<int32_t>(out, static_cast<int32_t>(vertsAt - here));
        PutLe<int32_t>(out, static_cast<int32_t>(ni));
        PutLe<int32_t>(out, static_cast<int32_t>(indicesAt - here));
        PutLe<int32_t>(out, 1); // strips
        PutLe<int32_t>(out, static_cast<int32_t>(stripAt - here));
        out.push_back(2);       // STRIPGROUP_IS_HWSKINNED
        PutLe<int32_t>(out, 0); // topology indices
        PutLe<int32_t>(out, 0);
        dataAt = stripAt + 35 + static_cast<size_t>(nb) * 8;
    }
    for (int g = 0; g < ng; g++)
    {
        const Group &group = groups[static_cast<size_t>(g)];
        // vertices (9 each): the hardware bone slots are the model's bones
        for (uint32_t index : group.verts)
        {
            const PatchVertex &p = patch.verts[index];
            out.push_back(0); // bone weight indices
            out.push_back(1);
            out.push_back(2);
            out.push_back(static_cast<uint8_t>(p.bones));
            PutLe<uint16_t>(out, static_cast<uint16_t>(index)); // the vertex in the vvd
            for (int k = 0; k < 3; k++)
            {
                out.push_back(static_cast<uint8_t>(k < p.bones ? ModelBoneOf(patch, p.bone[k]) : 0));
            }
        }
        for (uint16_t index : group.indices)
        {
            PutLe<uint16_t>(out, index);
        }
        // strip (35): all of the group's indices and vertices
        PutLe<int32_t>(out, static_cast<int32_t>(group.indices.size()));
        PutLe<int32_t>(out, 0);
        PutLe<int32_t>(out, static_cast<int32_t>(group.verts.size()));
        PutLe<int32_t>(out, 0);
        PutLe<int16_t>(out, static_cast<int16_t>(nb)); // bones
        out.push_back(1);        // STRIP_IS_TRILIST
        PutLe<int32_t>(out, nb); // bone state changes
        PutLe<int32_t>(out, 35); // right after the strip
        PutLe<int32_t>(out, 0);  // topology
        PutLe<int32_t>(out, 0);
        // bone state changes: hardware bone k is bone k
        for (int k = 0; k < nb; k++)
        {
            PutLe<int32_t>(out, k);
            PutLe<int32_t>(out, k);
        }
    }
    // material replacement list for the LOD
    PutAt<int32_t>(out, materialListOffsetAt, static_cast<int32_t>(out.size()));
    PutLe<int32_t>(out, 0);
    PutLe<int32_t>(out, 0);
    return out;
}

// Rotation (3x3 of a 3x4) to a quaternion (x, y, z, w).
void MatrixToQuaternion(const float *m, float *q)
{
    const float trace = m[0] + m[5] + m[10];
    if (trace > 0.0f)
    {
        const float s = sqrtf(trace + 1.0f) * 2.0f;
        q[3] = 0.25f * s;
        q[0] = (m[9] - m[6]) / s;
        q[1] = (m[2] - m[8]) / s;
        q[2] = (m[4] - m[1]) / s;
    }
    else if (m[0] > m[5] && m[0] > m[10])
    {
        const float s = sqrtf(1.0f + m[0] - m[5] - m[10]) * 2.0f;
        q[3] = (m[9] - m[6]) / s;
        q[0] = 0.25f * s;
        q[1] = (m[1] + m[4]) / s;
        q[2] = (m[2] + m[8]) / s;
    }
    else if (m[5] > m[10])
    {
        const float s = sqrtf(1.0f + m[5] - m[0] - m[10]) * 2.0f;
        q[3] = (m[2] - m[8]) / s;
        q[0] = (m[1] + m[4]) / s;
        q[1] = 0.25f * s;
        q[2] = (m[6] + m[9]) / s;
    }
    else
    {
        const float s = sqrtf(1.0f + m[10] - m[0] - m[5]) * 2.0f;
        q[3] = (m[4] - m[1]) / s;
        q[0] = (m[2] + m[8]) / s;
        q[1] = (m[6] + m[9]) / s;
        q[2] = 0.25f * s;
    }
}

// The game's MatrixAngles, to radians in RadianEuler order (roll, pitch, yaw).
void MatrixToRadianEuler(const float *m, float *rot)
{
    const float forward[3] = { m[0], m[4], m[8] };
    const float left[3] = { m[1], m[5], m[9] };
    const float upZ = m[10];
    const float xyDist = sqrtf(forward[0] * forward[0] + forward[1] * forward[1]);
    float yaw, pitch, roll;
    if (xyDist > 0.001f)
    {
        yaw = atan2f(forward[1], forward[0]);
        pitch = atan2f(-forward[2], xyDist);
        roll = atan2f(left[2], upZ);
    }
    else
    {
        yaw = atan2f(-left[0], left[1]);
        pitch = atan2f(-forward[2], xyDist);
        roll = 0.0f;
    }
    rot[0] = roll;
    rot[1] = pitch;
    rot[2] = yaw;
}

// The game's own one-bone sticker model (rif_ak47_decal_a.mdl, 1892 bytes)
// with its bone table grown to the patch's bones and the strings it needs
// appended; the fields that describe the patch are written over it. Layout
// of the template (parsed 16 Oct 2026): header 408, studiohdr2 408, bone
// 664 (216 bytes), then from 880 everything else: hitbox set 880, animation
// 896 (its data 1008), sequence 1032, body part 1252, model 1268, mesh 1416,
// texture 1532, cdtextures 1596, skin 1604, keyvalues 1608, strings from
// 1700. That tail is moved up by the extra bones; the header's offsets into
// it (and the cdtexture entries, which are absolute) move with it, the
// relative ones inside it hold.
std::vector<uint8_t> WritePatchMdl(const PatchMesh &patch, const std::vector<PatchBone> &bones, int32_t checksum,
    const char *modelName)
{
    const int nb = static_cast<int>(bones.size());
    const int n = static_cast<int>(patch.verts.size());
    constexpr int kBoneAt = 664, kTailAt = 880, kBoneSize = 216;
    const int delta = (nb - 1) * kBoneSize;

    std::vector<uint8_t> out(kPatchTemplateMdl, kPatchTemplateMdl + kTailAt);
    out.resize(static_cast<size_t>(kTailAt + delta), 0);
    out.insert(out.end(), kPatchTemplateMdl + kTailAt, kPatchTemplateMdl + sizeof(kPatchTemplateMdl));

    // the header's offsets into the tail
    static const int kTailOffsets[] = { 0xA8 /*bonecontrollerindex*/, 0xB0 /*hitboxsetindex*/, 0xB8 /*localanimindex*/,
        0xC0 /*localseqindex*/, 0xD0 /*textureindex*/, 0xD8 /*cdtextureindex*/, 0xE4 /*skinindex*/,
        0xEC /*bodypartindex*/, 0xF4 /*localattachmentindex*/, 0xFC /*localnodeindex*/, 0x100 /*localnodenameindex*/,
        0x108 /*flexdescindex*/, 0x110 /*flexcontrollerindex*/, 0x118 /*flexruleindex*/, 0x120 /*ikchainindex*/,
        0x128 /*mouthindex*/, 0x130 /*localposeparamindex*/, 0x134 /*surfacepropindex*/, 0x138 /*keyvalueindex*/,
        0x144 /*localikautoplaylockindex*/, 0x154 /*includemodelindex*/, 0x15C /*szanimblocknameindex*/,
        0x164 /*animblockindex*/, 0x16C /*bonetablebynameindex*/, 0x184 /*flexcontrolleruiindex*/ };
    for (int at : kTailOffsets)
    {
        int32_t value;
        memcpy(&value, out.data() + at, 4);
        if (value >= kTailAt)
        {
            PutAt<int32_t>(out, static_cast<size_t>(at), value + delta);
        }
    }
    // the cdtexture entries are absolute offsets
    {
        int32_t cdtextureindex, numcdtextures;
        memcpy(&cdtextureindex, out.data() + 0xD8, 4);
        memcpy(&numcdtextures, out.data() + 0xD4, 4);
        for (int i = 0; i < numcdtextures; i++)
        {
            int32_t value;
            memcpy(&value, out.data() + cdtextureindex + i * 4, 4);
            PutAt<int32_t>(out, static_cast<size_t>(cdtextureindex + i * 4), value + delta);
        }
    }
    // studiohdr2's name (relative to 408, which did not move; the string did)
    {
        int32_t value;
        memcpy(&value, out.data() + 408 + 20, 4);
        PutAt<int32_t>(out, 408 + 20, value + delta);
    }

    // strings appended: the model's name, each bone's, the surface property;
    // then the bone table by name and the sequence's bone weights
    const int32_t modelNameAt = static_cast<int32_t>(out.size());
    out.insert(out.end(), modelName, modelName + strlen(modelName) + 1);
    std::vector<int32_t> boneNameAt(static_cast<size_t>(nb));
    for (int b = 0; b < nb; b++)
    {
        boneNameAt[static_cast<size_t>(b)] = static_cast<int32_t>(out.size());
        out.insert(out.end(), bones[static_cast<size_t>(b)].name,
            bones[static_cast<size_t>(b)].name + strlen(bones[static_cast<size_t>(b)].name) + 1);
    }
    const int32_t surfacePropAt = static_cast<int32_t>(out.size());
    static const char kDefault[] = "default";
    out.insert(out.end(), kDefault, kDefault + sizeof(kDefault));
    while (out.size() % 4)
    {
        out.push_back(0);
    }
    const int32_t byNameAt = static_cast<int32_t>(out.size());
    {
        std::vector<uint8_t> order(static_cast<size_t>(nb));
        for (int b = 0; b < nb; b++)
        {
            order[static_cast<size_t>(b)] = static_cast<uint8_t>(b);
        }
        std::sort(order.begin(), order.end(), [&](uint8_t a, uint8_t b) {
            return _stricmp(bones[a].name, bones[b].name) < 0;
        });
        out.insert(out.end(), order.begin(), order.end());
    }
    while (out.size() % 4)
    {
        out.push_back(0);
    }
    const int32_t weightsAt = static_cast<int32_t>(out.size());
    for (int b = 0; b < nb; b++)
    {
        PutLe<float>(out, 1.0f);
    }
    PutAt<int32_t>(out, 0x16C, byNameAt);
    PutAt<int32_t>(out, 408 + 20, modelNameAt - 408);
    const int32_t seqAt = 1032 + delta;
    PutAt<int32_t>(out, static_cast<size_t>(seqAt + 156), weightsAt - seqAt); // weightlistindex

    // header
    PutAt<int32_t>(out, 8, checksum);
    char name[64] = {};
    snprintf(name, sizeof(name), "%s", modelName);
    memcpy(out.data() + 12, name, 64);
    PutAt<int32_t>(out, 76, static_cast<int32_t>(out.size()));
    const Vec centre = Scale(Add(patch.bbmin, patch.bbmax), 0.5f);
    const Vec lo = Sub(patch.bbmin, Vec{ 0.5f, 0.5f, 0.5f }), hi = Add(patch.bbmax, Vec{ 0.5f, 0.5f, 0.5f });
    PutAt<Vec>(out, 92, centre);  // illumposition
    PutAt<Vec>(out, 104, lo);     // hull
    PutAt<Vec>(out, 116, hi);
    PutAt<int32_t>(out, 0x9C, nb); // numbones

    // the bones: the gun bone's record with its name, the bind pose of its
    // own (no parent here: the game bone-merges every one by name), flags
    // for a vertex bone
    for (int b = 0; b < nb; b++)
    {
        const PatchBone &bone = bones[static_cast<size_t>(b)];
        const size_t at = static_cast<size_t>(kBoneAt + b * kBoneSize);
        memcpy(out.data() + at, bone.record, kBoneSize);
        PutAt<int32_t>(out, at, boneNameAt[static_cast<size_t>(b)] - static_cast<int32_t>(at));
        const bool child = bone.parent >= 0 && bone.parent < b;
        PutAt<int32_t>(out, at + 4, child ? bone.parent : -1); // parent
        float boneToModel[12];
        InvertRigid(bone.poseToBone, boneToModel);
        if (child)
        {
            // its pose under its parent: the parent's model-to-bone times this bone-to-model
            const float *toParent = bones[static_cast<size_t>(bone.parent)].poseToBone;
            float local[12];
            for (int r = 0; r < 3; r++)
            {
                for (int c = 0; c < 4; c++)
                {
                    local[r * 4 + c] = toParent[r * 4] * boneToModel[c] + toParent[r * 4 + 1] * boneToModel[4 + c]
                        + toParent[r * 4 + 2] * boneToModel[8 + c] + (c == 3 ? toParent[r * 4 + 3] : 0.0f);
                }
            }
            memcpy(boneToModel, local, sizeof(local));
        }
        const Vec pos = { boneToModel[3], boneToModel[7], boneToModel[11] };
        float quat[4], rot[3];
        MatrixToQuaternion(boneToModel, quat);
        MatrixToRadianEuler(boneToModel, rot);
        PutAt<Vec>(out, at + 32, pos);
        for (int k = 0; k < 4; k++)
        {
            PutAt<float>(out, at + 44 + k * 4, quat[k]);
        }
        for (int k = 0; k < 3; k++)
        {
            PutAt<float>(out, at + 60 + k * 4, rot[k]);
        }
        for (int k = 0; k < 12; k++)
        {
            PutAt<float>(out, at + 96 + k * 4, bone.poseToBone[k]);
        }
        PutAt<int32_t>(out, at + 160, 0x400 /* BONE_USED_BY_VERTEX_LOD0, as the template */);
        PutAt<int32_t>(out, at + 164, 0); // proctype
        PutAt<int32_t>(out, at + 168, 0); // procindex
        PutAt<int32_t>(out, at + 176, surfacePropAt - static_cast<int32_t>(at));
    }
    // the idle animation's one bone entry: no data, so the bind poses are used
    out[static_cast<size_t>(1009 + delta)] = 0;

    // sequence bounds
    PutAt<Vec>(out, static_cast<size_t>(seqAt + 32), lo);
    PutAt<Vec>(out, static_cast<size_t>(seqAt + 44), hi);

    // model and mesh: the vertex count; run-time pointers cleared
    const int32_t model = 1268 + delta, mesh = 1416 + delta;
    float radius = 0.0f;
    for (const PatchVertex &p : patch.verts)
    {
        const Vec d = Sub(p.bind, centre);
        const float r = sqrtf(Dot(d, d));
        radius = r > radius ? r : radius;
    }
    PutAt<float>(out, static_cast<size_t>(model + 68), radius);
    PutAt<int32_t>(out, static_cast<size_t>(model + 80), n);
    PutAt<int32_t>(out, static_cast<size_t>(model + 108), 0);
    PutAt<int32_t>(out, static_cast<size_t>(model + 112), 0);
    PutAt<int32_t>(out, static_cast<size_t>(mesh + 8), n);
    PutAt<Vec>(out, static_cast<size_t>(mesh + 36), centre);
    PutAt<int32_t>(out, static_cast<size_t>(mesh + 48), 0);
    for (int k = 0; k < 8; k++)
    {
        PutAt<int32_t>(out, static_cast<size_t>(mesh + 52 + k * 4), n);
    }
    PutAt<int32_t>(out, static_cast<size_t>(1532 + delta + 16), 0); // texture's material pointer
    return out;
}

