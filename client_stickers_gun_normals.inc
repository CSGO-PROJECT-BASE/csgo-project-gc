// Part of client_stickers.cpp: The gun's normals smoothed under a sticker, and put back after
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// --- the gun's normals under a sticker ---------------------------------------
//
// A decal on a skinned model is lit with the gun's own vertex normals:
// studiorender reads them out of the vertex data every time it draws the
// decal (DrawMultiBoneDecals), and the weapondecal shader lights, shines and
// (for holograms) colours the sticker by them. So where a sticker crosses a
// panel line or a chamfer it catches the light the way the bevel does: a
// bright or rainbow streak through the art (LDLC on the AK's receiver, Vox on
// the Deagle's slide, 14 Oct 2026). Valve's own patches are flat quads with
// one normal and never show it.
//
// So the normals of the vertices under a moved sticker are replaced, in the
// vertex data, by a smoothed one: the average of the outward-facing normals
// within smooth x half-size of the vertex (smooth 0: the sticker's own out).
// They go back when the sticker moves on or the file turns it off (smooth -1).
// Only decals read these normals after the model loads; the gun itself is
// drawn from its hardware mesh, built from the same data once at load.
float s_smooth = 1.0f;
float s_shade = 0.45f; // how dark the baked shading goes beside a step or a wall
int s_freeTurn = 1; // the inspect view's turning: 0 the game's own, 1 yaw and across freed, 2 yaw and pitch
bool s_turnInvert;  // "invert 1": dragging up sends the top away instead

// One spot on one gun: what everything worked out for a sticker depends on.
// Compared bytewise, so it is zeroed before filling.
struct AoCacheKey
{
    char model[128];
    int body;
    int slot;
    float across;
    float up;
    float rotate;
    float size; // to a thousandth: the fitted patch wobbles in its last bits as the gun moves
};

// Everything worked out for a spot, kept: where the sticker sits on the
// surface (in the patch frame's own basis, so it follows the gun), its baked
// shading, and the gun's normals under it (byte offsets into the vertex data
// and the normal to write there). A repeat deploy in a match used to skin the
// whole gun, trace the surface, bake and smooth again, 170 ms for four
// stickers (14 Oct 2026).
struct Spot
{
    AoCacheKey key;
    Vec centre;  // (across, up, out) from the frame's centre
    Vec out;     // the surface normal, in the frame's basis
    Vec up;      // the sticker's up, in the frame's basis
    bool snapped;
    bool pending; // its shading and normals are still being worked out (BakeWorker)
    int indices;  // about how many decal indices the sticker takes on the gun (for the material budget)
    size_t vertexBytes;
    std::vector<uint8_t> ao;
    std::vector<std::pair<uint32_t, Vec>> normals;
    uint32_t used;
};
constexpr size_t kSpots = 640; // kept, the least recently used dropped (128 until 21 Oct 2026: every placed sticker
                               // in a match is worked out ahead of time now, up to ten players' crafts)
std::vector<Spot> s_spots;
uint32_t s_spotUse;

Spot *FindSpot(const AoCacheKey &key)
{
    for (Spot &spot : s_spots)
    {
        if (memcmp(&spot.key, &key, sizeof(key)) == 0)
        {
            spot.used = ++s_spotUse;
            return &spot;
        }
    }
    return nullptr;
}

// A free place in the list of sticker shading.
Spot &NewSpot(const AoCacheKey &key)
{
    Spot *put = nullptr;
    if (s_spots.size() < kSpots)
    {
        s_spots.push_back(Spot{});
        put = &s_spots.back();
    }
    else
    {
        put = &s_spots[0];
        for (Spot &spot : s_spots)
        {
            put = spot.used < put->used ? &spot : put;
        }
        *put = Spot{};
    }
    put->key = key;
    put->used = ++s_spotUse;
    return *put;
}

// A vertex whose normal a sticker has replaced: what it was, and how many
// stickers want it replaced (it goes back when the last of them moves on).
// Kept per model by the vertex's byte offset into the model's vertex data,
// with where that data was when the normals were written: the model cache
// reloads a gun's vertices elsewhere (the apply view closed and opened
// again, say), and edits kept by their old addresses were then "put back"
// into whatever had that memory next -- the gun's own vertices again, at
// the wrong alignment, which left 227 of the UMP's with no bones: its
// decals, which skin from the vertex data, flew off in streaks (the owner's
// "holographic" lines, 19 Oct 2026). Vertices that moved are simply
// forgotten: the reload brought the file's normals with it.
struct OriginalNormal
{
    Vec original;
    int users;
};
struct ModelNormals
{
    char model[300];
    const uint8_t *base; // the vertex data the edits were written into
    size_t bytes;
    std::unordered_map<uint32_t, OriginalNormal> originals; // by byte offset
};
std::vector<ModelNormals> s_modelNormals;

struct SmoothedSlot
{
    char model[300];
    int slot;
    std::vector<uint32_t> at; // the vertices replaced for this slot: byte offsets
};
std::vector<SmoothedSlot> s_smoothed;

// The model's record, made or (its vertex data having moved) started afresh.
ModelNormals &NormalsOf(const char *path, const uint8_t *vertexBase, size_t vertexBytes)
{
    for (ModelNormals &have : s_modelNormals)
    {
        if (strcmp(have.model, path) != 0)
        {
            continue;
        }
        if (have.base != vertexBase)
        {
            // reloaded elsewhere: nothing of ours is in it
            if (s_log && !have.originals.empty())
            {
                Platform::Print("stickers: %s: its vertices were reloaded; %u edited normals forgotten\n", path,
                    static_cast<unsigned>(have.originals.size()));
            }
            have.originals.clear();
            for (size_t i = 0; i < s_smoothed.size();)
            {
                if (strcmp(s_smoothed[i].model, path) == 0)
                {
                    s_smoothed.erase(s_smoothed.begin() + static_cast<ptrdiff_t>(i));
                }
                else
                {
                    i++;
                }
            }
            have.base = vertexBase;
            have.bytes = vertexBytes;
        }
        have.bytes = vertexBytes > have.bytes ? vertexBytes : have.bytes;
        return have;
    }
    ModelNormals made = {};
    snprintf(made.model, sizeof(made.model), "%s", path);
    made.base = vertexBase;
    made.bytes = vertexBytes;
    s_modelNormals.push_back(std::move(made));
    return s_modelNormals.back();
}

// Turns a 3 by 3 matrix round.
bool Invert3(const float *m, float *inv)
{
    const float det = m[0] * (m[4] * m[8] - m[5] * m[7]) - m[1] * (m[3] * m[8] - m[5] * m[6])
        + m[2] * (m[3] * m[7] - m[4] * m[6]);
    if (std::fabs(det) < 1e-9f)
    {
        return false;
    }
    const float d = 1.0f / det;
    inv[0] = (m[4] * m[8] - m[5] * m[7]) * d;
    inv[1] = (m[2] * m[7] - m[1] * m[8]) * d;
    inv[2] = (m[1] * m[5] - m[2] * m[4]) * d;
    inv[3] = (m[5] * m[6] - m[3] * m[8]) * d;
    inv[4] = (m[0] * m[8] - m[2] * m[6]) * d;
    inv[5] = (m[2] * m[3] - m[0] * m[5]) * d;
    inv[6] = (m[3] * m[7] - m[4] * m[6]) * d;
    inv[7] = (m[1] * m[6] - m[0] * m[7]) * d;
    inv[8] = (m[0] * m[4] - m[1] * m[3]) * d;
    return true;
}

// Put a slot's edits back (those still in the gun's vertex data: a reload
// elsewhere since is noticed by NormalsOf and takes them with it).
int RestoreNormals(const char *path, const uint8_t *vertexBase, size_t vertexBytes, int slot)
{
    int restored = 0;
    ModelNormals &kept = NormalsOf(path, vertexBase, vertexBytes);
    for (size_t i = 0; i < s_smoothed.size();)
    {
        SmoothedSlot &done = s_smoothed[i];
        if (done.slot != slot || strcmp(done.model, path) != 0)
        {
            i++;
            continue;
        }
        for (uint32_t at : done.at)
        {
            auto found = kept.originals.find(at);
            if (found == kept.originals.end())
            {
                continue;
            }
            if (--found->second.users <= 0)
            {
                if (at % 48 == 0 && at + 48 <= vertexBytes)
                {
                    memcpy(const_cast<uint8_t *>(vertexBase) + at + 28, &found->second.original, sizeof(Vec));
                    restored++;
                }
                kept.originals.erase(found);
            }
        }
        s_smoothed.erase(s_smoothed.begin() + static_cast<ptrdiff_t>(i));
    }
    return restored;
}

// The smoothed normal of every vertex under the sticker, in the vertex
// data's space: the work behind SmoothedNormalsUnder.
void ComputeSmoothedNormals(const GunMesh &mesh, Vec start, Vec out, Vec up, float half,
    std::vector<std::pair<uint32_t, Vec>> &normals, int &flat)
{
    normals.clear();
    flat = 0;
    const Vec side = Cross(up, out);
    const float reach = half * 1.25f;
    const float window = (s_depth > 0.0f ? s_depth : 0.5f * half) + 0.5f * half;
    std::vector<uint32_t> under;
    for (size_t i = 0; i < mesh.pos.size(); i++)
    {
        if (!mesh.placed[i] || !mesh.at[i])
        {
            continue;
        }
        const Vec d = Sub(mesh.pos[i], start);
        if (std::fabs(Dot(d, side)) > reach || std::fabs(Dot(d, up)) > reach || std::fabs(Dot(d, out)) > window
            || Dot(mesh.nrm[i], out) <= s_facing)
        {
            continue;
        }
        under.push_back(static_cast<uint32_t>(i));
    }

    // the outward-facing vertices, in cells the size of the smoothing radius
    const float radius = s_smooth * half;
    const float cell = radius > 0.0f ? radius : 1.0f;
    std::unordered_map<uint64_t, std::vector<uint32_t>> cells;
    auto cellOf = [&](Vec p, int dx, int dy, int dz) {
        const int64_t x = static_cast<int64_t>(std::floor(p.x / cell)) + dx;
        const int64_t y = static_cast<int64_t>(std::floor(p.y / cell)) + dy;
        const int64_t z = static_cast<int64_t>(std::floor(p.z / cell)) + dz;
        return (static_cast<uint64_t>(x & 0x1FFFFF) << 42) | (static_cast<uint64_t>(y & 0x1FFFFF) << 21)
            | static_cast<uint64_t>(z & 0x1FFFFF);
    };
    if (radius > 0.0f)
    {
        for (uint32_t j : under)
        {
            if (Dot(mesh.nrm[j], out) >= 0.5f) // not a bevel's wall
            {
                cells[cellOf(mesh.pos[j], 0, 0, 0)].push_back(j);
            }
        }
    }

    for (uint32_t i : under)
    {
        Vec normal = {};
        if (radius > 0.0f)
        {
            for (int dx = -1; dx <= 1; dx++)
            {
                for (int dy = -1; dy <= 1; dy++)
                {
                    for (int dz = -1; dz <= 1; dz++)
                    {
                        auto found = cells.find(cellOf(mesh.pos[i], dx, dy, dz));
                        if (found == cells.end())
                        {
                            continue;
                        }
                        for (uint32_t j : found->second)
                        {
                            const Vec d = Sub(mesh.pos[j], mesh.pos[i]);
                            const float dist = std::sqrt(Dot(d, d));
                            if (dist < radius)
                            {
                                normal = Add(normal, Scale(mesh.nrm[j], 1.0f - dist / radius));
                            }
                        }
                    }
                }
            }
        }
        if (!Normalize(normal))
        {
            normal = out;
            flat++;
        }

        // back into the vertex data's space
        float inv[9];
        const float *rot = &mesh.rot[static_cast<size_t>(i) * 9];
        if (!Invert3(rot, inv))
        {
            for (int r = 0; r < 3; r++)
            {
                for (int c = 0; c < 3; c++)
                {
                    inv[r * 3 + c] = rot[c * 3 + r];
                }
            }
        }
        Vec pose = { inv[0] * normal.x + inv[1] * normal.y + inv[2] * normal.z,
                     inv[3] * normal.x + inv[4] * normal.y + inv[5] * normal.z,
                     inv[6] * normal.x + inv[7] * normal.y + inv[8] * normal.z };
        if (Normalize(pose))
        {
            normals.emplace_back(i, pose);
        }
    }
}

// Writes a spot's normals into the gun's vertex data (the slot's earlier
// ones put back first) and remembers them for putting back.
bool s_leaveNormals; // PrewarmStep: a spot worked out ahead of time touches no gun's vertex data

// Smooths the gun's surface directions under a sticker, so light falls on it the
// way it falls on the gun.
void ApplyNormals(const char *path, const uint8_t *vertexBase, size_t vertexBytes, int slot,
    const std::vector<std::pair<uint32_t, Vec>> &normals, const char *how)
{
    if (s_leaveNormals)
    {
        // (the gun's vertex data is shared by every gun of its kind: the one
        // in hand keeps its own; the spot's normals are written when first
        // person places that sticker, WrapFor's kept branch)
        return;
    }
    const int restored = RestoreNormals(path, vertexBase, vertexBytes, slot);
    if (s_smooth < 0.0f)
    {
        if (s_logAll && restored)
        {
            Platform::Print("stickers: slot %d: %d of the gun's normals put back\n", slot, restored);
        }
        return;
    }
    if (!Writable(vertexBase, vertexBytes))
    {
        if (s_log)
        {
            Platform::Print("stickers: slot %d: the gun's vertex data cannot be written, normals left alone\n", slot);
        }
        return;
    }

    ModelNormals &kept = NormalsOf(path, vertexBase, vertexBytes);
    SmoothedSlot smoothed = {};
    snprintf(smoothed.model, sizeof(smoothed.model), "%s", path);
    smoothed.slot = slot;
    smoothed.at.reserve(normals.size());
    for (const auto &entry : normals)
    {
        if (entry.first % 48 != 0 || entry.first + 48 > vertexBytes)
        {
            continue;
        }
        uint8_t *at = const_cast<uint8_t *>(vertexBase) + entry.first;
        auto found = kept.originals.find(entry.first);
        if (found == kept.originals.end())
        {
            kept.originals[entry.first] = { Read<Vec>(at, 28), 1 };
        }
        else
        {
            found->second.users++;
        }
        memcpy(at + 28, &entry.second, sizeof(Vec));
        smoothed.at.push_back(entry.first);
    }
    if (s_logAll)
    {
        Platform::Print("stickers: slot %d: %d of the gun's normals smoothed under the sticker (%s, %d put back)\n",
            slot, static_cast<int>(smoothed.at.size()), how, restored);
    }
    s_smoothed.push_back(std::move(smoothed));
}

// The normals under a sticker, as byte offsets into the gun's vertex data
// (what a Spot keeps).
void SmoothedNormalsUnder(const GunMesh &mesh, Vec start, Vec out, Vec up, float half,
    std::vector<std::pair<uint32_t, Vec>> &normals)
{
    normals.clear();
    if (s_smooth < 0.0f)
    {
        return;
    }
    std::vector<std::pair<uint32_t, Vec>> byIndex;
    int flat = 0;
    ComputeSmoothedNormals(mesh, start, out, up, half, byIndex, flat);
    normals.reserve(byIndex.size());
    for (const auto &entry : byIndex)
    {
        if (entry.first < mesh.at.size() && mesh.at[entry.first] && mesh.at[entry.first] >= mesh.vertexBase)
        {
            normals.emplace_back(static_cast<uint32_t>(mesh.at[entry.first] - mesh.vertexBase), entry.second);
        }
    }
}

// Where and how to wrap a moved sticker: the ray's start and direction and the
// decal's up, from the slot's patch frame and the placement.
struct Wrap
{
    Vec start;
    Vec delta;
    Vec up;
    Vec centre; // for the log
    Vec out;
    bool snapped;
    std::vector<uint8_t> ao; // the baked shading (BakeStickerAo), or empty
    AoCacheKey key;          // the spot (model, slot, placement)
    int indices;             // about how many decal indices it takes (MaterialBucket)
};


