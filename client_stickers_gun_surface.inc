// Part of client_stickers.cpp: The gun's triangles, and the surface found under a moved sticker
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// --- the gun's surface under a moved sticker --------------------------------------
//
// A sticker is moved across the flat plane of its slot's patch. The gun is not
// flat: an AK's receiver patch leans about 20 degrees off the side of the gun,
// so three units down that plane is a unit away from the metal, and the
// magazine sits somewhere else again. Wrapped from there the engine's depth
// window (about 3/4 of the sticker's half-size either side of where the ray
// starts) missed the surface: the xyp9x ribbon was cut off along the receiver,
// and a sticker faded away as it was dragged onto the magazine.
//
// So, as CS2 does, the sticker is put on the surface under it: a ray along the
// patch's direction through the moved centre is cast against the gun's own
// triangles (its .dx90.vtx, read through the game's file system, with the
// vertices the model cache already holds, posed as the gun is posed now); the
// decal is then wrapped from just off the first surface it meets, straight
// along that surface's facing (taken from a ring of rays across the
// sticker, so a magazine's ribs or a screw head under the middle average out).
//
// (14 Oct 2026: a first try guessed the surface from the vertices alone, each
// vertex's own tangent plane. Around the ribs and edges where Valve's patches
// sit those disagree wildly, and stickers vanished there.)
//
// "snap 0" in the placement file turns this off (the patch plane, as before).
bool s_snap = true;

using GunBoneFn = bool (*)(void *context, int bone, float *matrix3x4);

bool ViewmodelBone(void *viewmodel, int bone, float *matrix)
{
    s_getBoneTransform(viewmodel, nullptr, bone, matrix);
    return true;
}

// A bone matrix that turns left into right: a left-handed player's viewmodel
// (cl_righthand 0), whose every bone the game mirrors through the view
// (C_BaseViewModel::ApplyBoneMatrixTransform). Its determinant is -1, where
// a gun's own bones' is 1.
bool MatrixMirrored(const float *m)
{
    const float det = m[0] * (m[5] * m[10] - m[6] * m[9]) - m[1] * (m[4] * m[10] - m[6] * m[8])
        + m[2] * (m[4] * m[9] - m[5] * m[8]);
    return det < -0.5f;
}

bool MenuBone(void *bones, int bone, float *matrix)
{
    const float *at = static_cast<const float *>(bones) + bone * 12;
    if (!Readable(at, 12 * sizeof(float)))
    {
        return false;
    }
    memcpy(matrix, at, 12 * sizeof(float));
    return true;
}

// "models/weapons/v_rif_ak47.mdl" from an entity (IClientRenderable::GetModel,
// then the model_t's name), or null
const char *EntityModelName(void *entity)
{
    void *renderable = static_cast<uint8_t *>(entity) + 4;
    const uint8_t *model = VFunc<const uint8_t *(__thiscall *)(void *)>(renderable, 8 * 4)(renderable);
    if (!model || !Readable(model, 4 + 260))
    {
        return nullptr;
    }
    const char *name = reinterpret_cast<const char *>(model + 4);
    const size_t length = strnlen(name, 260);
    if (length < 8 || length >= 260 || _strnicmp(name, "models", 6) != 0 || _stricmp(name + length - 4, ".mdl") != 0)
    {
        return nullptr;
    }
    return name;
}

// A whole file through the game's file system (so from pak01), or false.
bool ReadGameFile(const char *path, std::vector<uint8_t> &data, const char *pathId)
{
    if (!s_baseFileSystem)
    {
        // first person finds it as it starts up; on the main menu before any match (the inspect view's
        // charms, 7 Dec 2026) that has not happened yet, so it is found here the same way
        using CreateInterfaceFn = void *(*)(const char *, int *);
        HMODULE fileSystem = GetModuleHandleA("filesystem_stdio.dll");
        auto factory = fileSystem ? reinterpret_cast<CreateInterfaceFn>(
                                        reinterpret_cast<void *>(GetProcAddress(fileSystem, "CreateInterface")))
                                  : nullptr;
        void *base = factory ? factory("VBaseFileSystem011", nullptr) : nullptr;
        if (!base || !Readable(Read<void *>(base, 0), 8 * sizeof(void *)))
        {
            return false;
        }
        s_baseFileSystem = base;
    }
    using OpenFn = void *(__thiscall *)(void *, const char *, const char *, const char *);
    using CloseFn = void(__thiscall *)(void *, void *);
    using SizeFn = unsigned(__thiscall *)(void *, void *);
    using ReadFn = int(__thiscall *)(void *, void *, int, void *);
    void *file = VFunc<OpenFn>(s_baseFileSystem, 2 * 4)(s_baseFileSystem, path, "rb", pathId);
    if (!file)
    {
        return false;
    }
    // Size(FileHandle_t) is the second of the two Size()s, but MSVC lays
    // overloads out in reverse: it is entry 7 (6 is Size(name, path), which
    // took the handle for a name and said 0 -- the "could not be read" of
    // 14 Oct 2026)
    const unsigned size = VFunc<SizeFn>(s_baseFileSystem, 7 * 4)(s_baseFileSystem, file);
    bool ok = size > 0 && size < 64u * 1024 * 1024;
    if (ok)
    {
        data.resize(size);
        ok = VFunc<ReadFn>(s_baseFileSystem, 0 * 4)(s_baseFileSystem, data.data(), static_cast<int>(size), file)
            == static_cast<int>(size);
    }
    VFunc<CloseFn>(s_baseFileSystem, 3 * 4)(s_baseFileSystem, file);
    return ok;
}

// The gun's triangles for one body (bodygroup choice), as first-LOD vertex
// numbers (the order the model cache's vertex data is in). Cached by model and
// body; empty when the file could not be read or did not match the model.
struct GunTriangleList
{
    std::string key;
    std::vector<uint32_t> corners; // three per triangle
};
std::vector<GunTriangleList> s_gunTriangles;

const std::vector<uint32_t> &GunTriangles(const char *mdlPath, const uint8_t *hdr, int body, const char *&why)
{
    char key[320];
    snprintf(key, sizeof(key), "%s#%d", mdlPath, body);
    for (const GunTriangleList &list : s_gunTriangles)
    {
        if (list.key == key)
        {
            why = list.corners.empty() ? "the gun's triangles could not be read" : "";
            return list.corners;
        }
    }
    if (s_gunTriangles.size() >= 48)
    {
        s_gunTriangles.erase(s_gunTriangles.begin());
    }
    s_gunTriangles.push_back({ key, {} });
    std::vector<uint32_t> &corners = s_gunTriangles.back().corners;

    char vtxPath[300];
    snprintf(vtxPath, sizeof(vtxPath), "%s", mdlPath);
    const size_t length = strlen(vtxPath);
    if (length < 5 || length + 6 >= sizeof(vtxPath))
    {
        why = "an odd model name";
        return corners;
    }
    memcpy(vtxPath + length - 4, ".dx90.vtx", 10);

    std::vector<uint8_t> vtx;
    why = "the gun's .dx90.vtx could not be read";
    if (!ReadGameFile(vtxPath, vtx) || vtx.size() < 36)
    {
        return corners;
    }
    const auto in = [&](size_t at, size_t size) { return at <= vtx.size() && size <= vtx.size() - at; };
    const auto vi = [&](size_t at) { return Read<int>(vtx.data(), at); };

    const int mdlLength = Read<int>(hdr, 0x4C);
    const auto inHdr = [&](long long at, long long size) { return at >= 0 && size >= 0 && at + size <= mdlLength; };
    why = "the gun's .dx90.vtx does not match its model";
    if (vi(0) != 7 || vi(16) != Read<int>(hdr, 0x08) || vi(28) != Read<int>(hdr, 0xE8))
    {
        return corners;
    }

    const int numParts = Read<int>(hdr, 0xE8);
    const int partIndex = Read<int>(hdr, 0xEC);
    const size_t vtxParts = static_cast<size_t>(vi(32));
    if (numParts <= 0 || numParts > 32 || !inHdr(partIndex, static_cast<long long>(numParts) * 16)
        || !in(vtxParts, static_cast<size_t>(numParts) * 8))
    {
        return corners;
    }

    std::vector<uint32_t> found;
    for (int p = 0; p < numParts; p++)
    {
        const uint8_t *part = hdr + partIndex + p * 16;
        const int numModels = Read<int>(part, 4);
        const int base = Read<int>(part, 8);
        const int modelIndex = Read<int>(part, 12);
        if (numModels <= 0 || numModels > 64 || base <= 0
            || !inHdr(partIndex + p * 16 + static_cast<long long>(modelIndex), static_cast<long long>(numModels) * 148))
        {
            return corners;
        }
        const int m = (body / base) % numModels;
        const uint8_t *model = part + modelIndex + m * 148;
        const int numMeshes = Read<int>(model, 72);
        const int meshIndex = Read<int>(model, 76);
        const int modelFirst = Read<int>(model, 84) / 48; // vertexindex is in bytes
        const long long modelAt = model - hdr;
        if (numMeshes < 0 || numMeshes > 256 || !inHdr(modelAt + meshIndex, static_cast<long long>(numMeshes) * 116))
        {
            return corners;
        }

        const size_t vtxPart = vtxParts + p * 8;
        if (vi(vtxPart) != numModels || !in(vtxPart + vi(vtxPart + 4) + m * 8, 8))
        {
            return corners;
        }
        const size_t vtxModel = vtxPart + vi(vtxPart + 4) + m * 8;
        if (vi(vtxModel) < 1 || !in(vtxModel + vi(vtxModel + 4), 12))
        {
            return corners;
        }
        const size_t lod = vtxModel + vi(vtxModel + 4); // LOD 0
        const int vtxMeshes = vi(lod);
        const size_t meshes = lod + vi(lod + 4);
        if (vtxMeshes != numMeshes || !in(meshes, static_cast<size_t>(numMeshes) * 9))
        {
            return corners;
        }

        for (int me = 0; me < numMeshes; me++)
        {
            const uint8_t *mesh = model + meshIndex + me * 116;
            const int meshFirst = modelFirst + Read<int>(mesh, 12); // vertexoffset
            const int meshVerts = Read<int>(mesh, 8);
            const size_t vtxMesh = meshes + me * 9;
            const int numGroups = vi(vtxMesh);
            const size_t groups = vtxMesh + vi(vtxMesh + 4);
            if (numGroups < 0 || numGroups > 64)
            {
                return corners;
            }

            // strip group headers are 33 bytes in CS:GO's files (25 in older
            // ones): whichever keeps every group inside the file
            size_t stride = 0;
            for (size_t tryStride : { size_t(33), size_t(25) })
            {
                bool fits = in(groups, numGroups * tryStride);
                for (int g = 0; g < numGroups && fits; g++)
                {
                    const size_t group = groups + g * tryStride;
                    const int nv = vi(group), vo = vi(group + 4), ni = vi(group + 8), io = vi(group + 12);
                    fits = nv >= 0 && ni >= 0 && ni % 3 == 0 && in(group + vo, static_cast<size_t>(nv) * 9)
                        && in(group + io, static_cast<size_t>(ni) * 2);
                }
                if (fits)
                {
                    stride = tryStride;
                    break;
                }
            }
            if (!stride)
            {
                return corners;
            }

            for (int g = 0; g < numGroups; g++)
            {
                const size_t group = groups + g * stride;
                const int nv = vi(group), vo = vi(group + 4), ni = vi(group + 8), io = vi(group + 12);
                for (int i = 0; i < ni; i++)
                {
                    const uint16_t local = Read<uint16_t>(vtx.data(), group + io + i * 2);
                    if (local >= nv)
                    {
                        return corners;
                    }
                    const uint16_t meshVertex = Read<uint16_t>(vtx.data(), group + vo + local * 9 + 4);
                    if (meshVertex >= meshVerts)
                    {
                        return corners;
                    }
                    found.push_back(static_cast<uint32_t>(meshFirst + meshVertex));
                }
            }
        }
    }

    corners.swap(found);
    why = corners.empty() ? "the gun has no triangles" : "";
    if (s_log)
    {
        Platform::Print("stickers: %s: %u triangles\n", vtxPath, static_cast<unsigned>(corners.size() / 3));
    }
    return corners;
}

struct SurfacePoint
{
    Vec point;
    Vec normal;
};

// The gun as it is posed now: every first-LOD vertex's position, normal and
// texture coordinate, and its triangles (GunTriangles).
struct GunMesh
{
    std::vector<Vec> pos;
    std::vector<Vec> nrm;
    std::vector<float> uv;      // two per vertex
    std::vector<char> placed;   // the vertex's bones were all found
    std::vector<uint32_t> corners; // three per triangle
    std::vector<uint8_t *> at;  // each vertex's mstudiovertex_t in the vertex data
    std::vector<float> rot;     // nine per vertex: pose -> world rotation, as skinned
    const uint8_t *vertexBase = nullptr; // the vertex data's vertices...
    size_t vertexBytes = 0;              // ...and how many bytes of them
    char path[300] = {};        // "models/weapons/v_rif_ak47.mdl"
};

bool LoadGunMeshUncached(const char *modelName, int body, GunBoneFn boneOf, void *context, GunMesh &mesh,
    const char *&why);

// The last gun mesh loaded, kept as long as the same model is asked for in
// the same pose (a sum over its bone matrices): a gun with ten stickers had
// its ten thousand vertices skinned ten times a pass, 14 Oct 2026.
struct GunMeshCache
{
    std::shared_ptr<const GunMesh> mesh;
    int body = -1;
    double pose = 0.0;
    bool valid = false;
};
GunMeshCache s_meshCache;

bool LoadGunMesh(const char *modelName, int body, GunBoneFn boneOf, void *context, std::shared_ptr<const GunMesh> &mesh,
    const char *&why)
{
    // the pose: every bone the model has, as far as the bone function gives them
    double pose = 0.0;
    int bones = 0;
    for (int b = 0; b < 128; b++)
    {
        float matrix[12];
        if (!boneOf(context, b, matrix))
        {
            break;
        }
        for (int k = 0; k < 12; k++)
        {
            pose += static_cast<double>(matrix[k]) * (k + 1) * (b + 1);
        }
        bones++;
    }
    if (bones > 0 && s_meshCache.valid && s_meshCache.mesh && s_meshCache.body == body && s_meshCache.pose == pose
        && modelName
        && (_stricmp(s_meshCache.mesh->path, modelName) == 0
            || (_strnicmp(modelName, "models", 6) != 0 && _stricmp(s_meshCache.mesh->path + 7, modelName) == 0)))
    {
        // still the same vertex data in memory (the cached mesh points into
        // it; the model cache may have reloaded the gun elsewhere since)
        bool same = false;
        const uint16_t handle = s_mdlCache
            ? VFunc<uint16_t(__thiscall *)(void *, const char *)>(s_mdlCache, kMdlFind)(s_mdlCache, s_meshCache.mesh->path)
            : 0xFFFF;
        if (handle != 0xFFFF)
        {
            const uint8_t *vvd = VFunc<const uint8_t *(__thiscall *)(void *, int)>(s_mdlCache, kMdlVertexData)(s_mdlCache,
                handle);
            same = vvd && Readable(vvd, 64) && memcmp(vvd, "IDSV", 4) == 0
                && vvd + Read<int>(vvd, 56) == s_meshCache.mesh->vertexBase;
            VFunc<void(__thiscall *)(void *, int)>(s_mdlCache, kMdlRelease)(s_mdlCache, handle);
        }
        if (same)
        {
            mesh = s_meshCache.mesh;
            why = "cached";
            return true;
        }
        s_meshCache.valid = false;
    }
    std::shared_ptr<GunMesh> loaded = std::make_shared<GunMesh>();
    const bool ok = LoadGunMeshUncached(modelName, body, boneOf, context, *loaded, why);
    if (!ok)
    {
        return false;
    }
    mesh = loaded;
    if (bones > 0)
    {
        s_meshCache.mesh = loaded;
        s_meshCache.body = body;
        s_meshCache.pose = pose;
        s_meshCache.valid = true;
    }
    return true;
}

// "models/weapons/v_rif_ak47.mdl" as the model cache names it, from either
// that or a studiohdr_t's "weapons\\v_rif_ak47.mdl"
void ModelPathOf(const char *modelName, char *path, size_t size)
{
    if (_strnicmp(modelName, "models", 6) == 0)
    {
        snprintf(path, size, "%s", modelName);
    }
    else
    {
        snprintf(path, size, "models/%s", modelName);
    }
    for (char *c = path; *c; c++)
    {
        *c = *c == '\\' ? '/' : static_cast<char>(*c >= 'A' && *c <= 'Z' ? *c + 32 : *c);
    }
}

// Where the gun's vertices are in memory right now, without reading them.
bool VertexDataOf(const char *path, const uint8_t *&vertexBase)
{
    vertexBase = nullptr;
    if (!s_mdlCache)
    {
        return false;
    }
    const uint16_t handle = VFunc<uint16_t(__thiscall *)(void *, const char *)>(s_mdlCache, kMdlFind)(s_mdlCache, path);
    if (handle == 0xFFFF)
    {
        return false;
    }
    const uint8_t *vvd = VFunc<const uint8_t *(__thiscall *)(void *, int)>(s_mdlCache, kMdlVertexData)(s_mdlCache, handle);
    if (vvd && Readable(vvd, 64) && memcmp(vvd, "IDSV", 4) == 0 && Read<int>(vvd, 56) >= 64)
    {
        vertexBase = vvd + Read<int>(vvd, 56);
    }
    VFunc<void(__thiscall *)(void *, int)>(s_mdlCache, kMdlRelease)(s_mdlCache, handle);
    return vertexBase != nullptr;
}

// Reads the 3D shape of a gun out of its model file, which our sticker models
// are cut from.
bool LoadGunMeshUncached(const char *modelName, int body, GunBoneFn boneOf, void *context, GunMesh &mesh,
    const char *&why)
{
    why = "no gun model";
    if (!s_mdlCache || !modelName)
    {
        return false;
    }
    char *const path = mesh.path;
    ModelPathOf(modelName, path, sizeof(mesh.path));

    const uint16_t handle = VFunc<uint16_t(__thiscall *)(void *, const char *)>(s_mdlCache, kMdlFind)(s_mdlCache,
        path);
    if (handle == 0xFFFF)
    {
        why = "the model cache does not know the gun";
        return false;
    }
    const uint8_t *hdr = VFunc<const uint8_t *(__thiscall *)(void *, int)>(s_mdlCache, kMdlStudioHdr)(s_mdlCache,
        handle);
    const uint8_t *vvd = VFunc<const uint8_t *(__thiscall *)(void *, int)>(s_mdlCache, kMdlVertexData)(s_mdlCache,
        handle);

    bool ok = false;
    do
    {
        why = "the gun's vertices are not loaded";
        if (!hdr || !vvd || !Readable(hdr, 0xF0) || !Readable(hdr, static_cast<size_t>(Read<int>(hdr, 0x4C)))
            || !Readable(vvd, 64) || memcmp(vvd, "IDSV", 4) != 0)
        {
            break;
        }
        const int numBones = Read<int>(hdr, 0x9C);
        const int boneIndex = Read<int>(hdr, 0xA0);
        const int numVerts = Read<int>(vvd, 16);
        const int numFixups = Read<int>(vvd, 48);
        const int fixupStart = Read<int>(vvd, 52);
        const int vertexStart = Read<int>(vvd, 56);
        constexpr int kBoneSize = 216;
        constexpr int kVertexSize = 48;
        why = "the gun model is not as expected";
        if (numBones <= 0 || numBones > 256 || numVerts < 3 || numVerts > 65536 || numFixups < 0 || numFixups > 4096
            || vertexStart < 64 || (numFixups && !Readable(vvd + fixupStart, static_cast<size_t>(numFixups) * 12)))
        {
            break;
        }

        mesh.corners = GunTriangles(path, hdr, body, why);
        if (mesh.corners.empty())
        {
            break;
        }

        // first-LOD vertex number -> where it is in the vertex data
        std::vector<int> fileIndex;
        fileIndex.reserve(static_cast<size_t>(numVerts));
        if (numFixups)
        {
            for (int i = 0; i < numFixups; i++)
            {
                const uint8_t *fixup = vvd + fixupStart + i * 12;
                if (Read<int>(fixup, 0) >= 0)
                {
                    for (int k = 0; k < Read<int>(fixup, 8); k++)
                    {
                        fileIndex.push_back(Read<int>(fixup, 4) + k);
                    }
                }
            }
        }
        else
        {
            for (int i = 0; i < numVerts; i++)
            {
                fileIndex.push_back(i);
            }
        }
        int last = 0;
        for (int at : fileIndex)
        {
            last = at + 1 > last ? at + 1 : last;
        }
        why = "the gun's vertices are unreadable";
        if (fileIndex.empty() || last > 65536
            || !Readable(vvd + vertexStart, static_cast<size_t>(last) * kVertexSize))
        {
            break;
        }

        // pose space -> world (or the inspect model's space), per bone
        std::vector<float> poseToWorld(static_cast<size_t>(numBones) * 12);
        std::vector<signed char> boneState(static_cast<size_t>(numBones), 0);
        auto matrixOf = [&](int b) -> const float * {
            if (b < 0 || b >= numBones)
            {
                return nullptr;
            }
            if (!boneState[b])
            {
                boneState[b] = -1;
                // the arms and hands (Bip01_* bones) are no part of the gun: in
                // first person they wrap round the receiver, and a sticker
                // made there found them in front of it and under it (models
                // made on deploy came out cut where the hand was, 16 Oct 2026)
                const uint8_t *bone = hdr + boneIndex + b * kBoneSize;
                const char *name = reinterpret_cast<const char *>(bone + Read<int>(bone, 0));
                if (Readable(name, 64))
                {
                    char lower[64];
                    snprintf(lower, sizeof(lower), "%.63s", name);
                    for (char *c = lower; *c; c++)
                    {
                        *c = static_cast<char>(tolower(static_cast<unsigned char>(*c)));
                    }
                    // A world model's own gun bones are named "weapon_hand_R", "weapon_mag", "weapon_silencer"
                    // and so on: "weapon_hand_R" is the gun itself (the receiver, the barrel, the stock), not a
                    // hand. Left out with the hands, most of a world model was missing, so a charm found no gun
                    // where its sticker bone is (the AK-47 got no charm in third person) or hung under what was
                    // left (the M4A1-S slab under its silencer). Kept since 13 Dec 2026.
                    const bool worldGunBone = strncmp(lower, "weapon_", 7) == 0;
                    if (!worldGunBone
                        && (strstr(lower, "bip01") || strstr(lower, "_hand") || strstr(lower, "finger") || strstr(lower, "forearm")))
                    {
                        return nullptr;
                    }
                }
                float boneMatrix[12];
                if (boneOf(context, b, boneMatrix))
                {
                    const float *poseToBone = reinterpret_cast<const float *>(hdr + boneIndex + b * kBoneSize + 0x60);
                    float *m = &poseToWorld[static_cast<size_t>(b) * 12];
                    for (int r = 0; r < 3; r++)
                    {
                        for (int c = 0; c < 4; c++)
                        {
                            float sum = c == 3 ? boneMatrix[r * 4 + 3] : 0.0f;
                            for (int k = 0; k < 3; k++)
                            {
                                sum += boneMatrix[r * 4 + k] * poseToBone[k * 4 + c];
                            }
                            m[r * 4 + c] = sum;
                        }
                    }
                    boneState[b] = 1;
                }
            }
            return boneState[b] > 0 ? &poseToWorld[static_cast<size_t>(b) * 12] : nullptr;
        };

        // every vertex where it is now (skinned as the engine does)
        mesh.pos.assign(fileIndex.size(), Vec{});
        mesh.nrm.assign(fileIndex.size(), Vec{});
        mesh.uv.assign(fileIndex.size() * 2, 0.0f);
        mesh.placed.assign(fileIndex.size(), 0);
        mesh.at.assign(fileIndex.size(), nullptr);
        mesh.rot.assign(fileIndex.size() * 9, 0.0f);
        mesh.vertexBase = vvd + vertexStart;
        mesh.vertexBytes = static_cast<size_t>(last) * kVertexSize;
        int noBones = 0, boneMissing = 0, highestBone = -1;
        for (size_t i = 0; i < fileIndex.size(); i++)
        {
            const uint8_t *vertex = vvd + vertexStart + fileIndex[i] * kVertexSize;
            mesh.at[i] = const_cast<uint8_t *>(vertex);
            const int count = vertex[15];
            if (count < 1 || count > 3)
            {
                noBones++;
                continue;
            }
            const Vec pos = Read<Vec>(vertex, 16);
            const Vec nrm = Read<Vec>(vertex, 28);
            Vec world = {}, normal = {};
            float rot[9] = {};
            float total = 0.0f;
            bool good = true;
            for (int k = 0; k < count && good; k++)
            {
                const float weight = Read<float>(vertex, k * 4);
                const float *m = matrixOf(vertex[12 + k]);
                good = m != nullptr;
                if (good)
                {
                    world = Add(world, Scale(Vec{ m[0] * pos.x + m[1] * pos.y + m[2] * pos.z + m[3],
                                                  m[4] * pos.x + m[5] * pos.y + m[6] * pos.z + m[7],
                                                  m[8] * pos.x + m[9] * pos.y + m[10] * pos.z + m[11] },
                                           weight));
                    normal = Add(normal, Scale(Vec{ m[0] * nrm.x + m[1] * nrm.y + m[2] * nrm.z,
                                                    m[4] * nrm.x + m[5] * nrm.y + m[6] * nrm.z,
                                                    m[8] * nrm.x + m[9] * nrm.y + m[10] * nrm.z },
                                             weight));
                    for (int r = 0; r < 3; r++)
                    {
                        for (int c = 0; c < 3; c++)
                        {
                            rot[r * 3 + c] += m[r * 4 + c] * weight;
                        }
                    }
                    total += weight;
                }
            }
            for (int k = 0; k < count; k++)
            {
                highestBone = vertex[12 + k] > highestBone ? vertex[12 + k] : highestBone;
            }
            if (!good)
            {
                boneMissing++;
            }
            if (good && total > 0.5f && Normalize(normal))
            {
                mesh.pos[i] = Scale(world, 1.0f / total);
                mesh.nrm[i] = normal;
                mesh.uv[i * 2] = Read<float>(vertex, 40);
                mesh.uv[i * 2 + 1] = Read<float>(vertex, 44);
                mesh.placed[i] = 1;
                for (int k = 0; k < 9; k++)
                {
                    mesh.rot[i * 9 + k] = rot[k] / total;
                }
            }
        }
        if (s_log && (noBones || boneMissing))
        {
            Platform::Print("stickers: %s: %d of %u vertices have no bones and %d a bone without a matrix (the gun has %d "
                            "bones, the highest asked for is %d)\n",
                path, noBones, static_cast<unsigned>(fileIndex.size()), boneMissing, numBones, highestBone);
        }
        why = "loaded";
        ok = true;
    } while (false);

    VFunc<void(__thiscall *)(void *, int)>(s_mdlCache, kMdlRelease)(s_mdlCache, handle);
    return ok;
}


// The first surface a ray along out through centre meets, and how the gun
// faces around there.
bool SurfaceUnder(const GunMesh &mesh, Vec centre, Vec out, float half, SurfacePoint &found, const char *&why)
{
    const std::vector<uint32_t> &corners = mesh.corners;
    const std::vector<Vec> &where = mesh.pos;
    const std::vector<char> &placed = mesh.placed;
    bool ok = false;
    do
    {
        // the first surface a ray meets, coming in along out from well clear
        const size_t numCorners = corners.size() - corners.size() % 3;
        auto cast = [&](Vec through, float &depth, Vec &faceNormal) -> bool {
            const Vec origin = Add(through, Scale(out, 16.0f));
            const Vec dir = Scale(out, -1.0f);
            float bestT = 1e30f;
            bool any = false;
            for (size_t t = 0; t < numCorners; t += 3)
            {
                const uint32_t a = corners[t], b = corners[t + 1], c = corners[t + 2];
                if (a >= where.size() || b >= where.size() || c >= where.size() || !placed[a] || !placed[b]
                    || !placed[c])
                {
                    continue;
                }
                const Vec e1 = Add(where[b], Scale(where[a], -1.0f));
                const Vec e2 = Add(where[c], Scale(where[a], -1.0f));
                const Vec p = Cross(dir, e2);
                const float det = Dot(e1, p);
                if (std::fabs(det) < 1e-9f)
                {
                    continue;
                }
                const float inv = 1.0f / det;
                const Vec s = Add(origin, Scale(where[a], -1.0f));
                const float u = Dot(s, p) * inv;
                if (u < 0.0f || u > 1.0f)
                {
                    continue;
                }
                const Vec q = Cross(s, e1);
                const float v = Dot(dir, q) * inv;
                if (v < 0.0f || u + v > 1.0f)
                {
                    continue;
                }
                const float dist = Dot(e2, q) * inv;
                if (dist <= 0.0f || dist >= bestT)
                {
                    continue;
                }
                Vec normal = Cross(e1, e2);
                if (!Normalize(normal))
                {
                    continue;
                }
                if (Dot(normal, out) < 0.0f)
                {
                    normal = Scale(normal, -1.0f); // winding either way
                }
                if (Dot(normal, out) < 0.2f)
                {
                    continue; // edge-on
                }
                bestT = dist;
                faceNormal = normal;
                any = true;
            }
            depth = 16.0f - bestT; // along out, from the line's point
            return any;
        };

        float centreDepth = 0.0f;
        Vec centreNormal = {};
        why = "nothing of the gun under the sticker";
        Vec side = Cross(out, std::fabs(out.z) < 0.9f ? Vec{ 0.0f, 0.0f, 1.0f } : Vec{ 1.0f, 0.0f, 0.0f });
        Normalize(side);
        const Vec side2 = Cross(out, side);
        if (!cast(centre, centreDepth, centreNormal))
        {
            // Nothing under the middle (half off an edge, over a gap): the
            // surface under the rest of it, from the ring of rays below --
            // so what does overlap the gun is still drawn (the MAC-10's
            // fifth sticker vanished below the receiver, 16 Oct 2026).
            int hits = 0;
            float depthSum = 0.0f;
            Vec normalSum = {};
            for (int k = 0; k < 8; k++)
            {
                const float angle = k * 0.785398f;
                const Vec offset = Add(Scale(side, 0.6f * half * std::cos(angle)), Scale(side2, 0.6f * half * std::sin(angle)));
                float depth = 0.0f;
                Vec n = {};
                if (cast(Add(centre, offset), depth, n))
                {
                    hits++;
                    depthSum += depth;
                    normalSum = Add(normalSum, n);
                }
            }
            if (hits == 0 || !Normalize(normalSum))
            {
                break;
            }
            centreDepth = depthSum / static_cast<float>(hits);
            centreNormal = normalSum;
        }
        const Vec point = Add(centre, Scale(out, centreDepth));

        // Which way the surface faces: the faces under a ring of eight more
        // rays across the sticker, with the middle one counting double, so a
        // screw head, a rib or the edge of a step under the middle does not
        // tip the whole sticker over. Rays landing far above or below the
        // middle (another part, a gap) are left out.
        Vec normal = Scale(centreNormal, 2.0f);
        for (int k = 0; k < 8; k++)
        {
            const float angle = k * 0.785398f;
            const Vec offset = Add(Scale(side, 0.6f * half * std::cos(angle)), Scale(side2, 0.6f * half * std::sin(angle)));
            float depth = 0.0f;
            Vec n = {};
            if (cast(Add(centre, offset), depth, n) && std::fabs(depth - centreDepth) <= 0.5f * half)
            {
                normal = Add(normal, n);
            }
        }
        if (!Normalize(normal))
        {
            normal = centreNormal;
        }

        found.point = point;
        found.normal = normal;
        ok = true;
    } while (false);

    return ok;
}

// Defined with the inspect code (they need the material system found there).
bool BakeStickerAo(const GunMesh &mesh, Vec start, Vec out, Vec up, float radius, std::vector<uint8_t> &bgra);

