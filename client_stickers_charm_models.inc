// Part of client_stickers.cpp: Making a charm's models on the gun, and the extra model slots they use
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// --- making a charm's models ---------------------------------------------------------

// Off the game's thread (RunGenJob hands a charm's job here): the charm part
// moved to where it hangs on the posed gun, then into the gun's bind pose.
// How much further out from the surface a charm hung at origin (its axes
// given) has to go to clear the gun: none of its points inside it, with a
// little room to swing. Used by RunCharmJob (first person) and CharmHangOn
// (third person, the inspect view and the main menu).
float CharmClearance(const GunMesh &mesh, const CharmMesh &charm, Vec origin, Vec normal, Vec axisX, Vec axisY, Vec axisZ)
{
    std::vector<Vec> points;
    size_t total = 0;
    for (const CharmPart &each : charm.parts)
    {
        total += each.pos.size();
    }
    const size_t every = total > 400 ? total / 400 : 1;
    size_t counted = 0;
    float radius = 0.0f;
    // The clip at the top (the loop and the ring through the slab) is meant to sit on the gun, so only the
    // body below it has to clear the gun. With the clip counted too, every charm was pushed out by the
    // clip's size and hung a gap off the gun (7 Dec 2026: "it's once again not attached to the silencer").
    constexpr float kClipBottom = -0.35f;
    for (const CharmPart &each : charm.parts)
    {
        for (const Vec &c : each.pos)
        {
            if (c.z > kClipBottom)
            {
                continue;
            }
            if (counted++ % every == 0)
            {
                points.push_back(c);
                const float r = sqrtf(Dot(c, c));
                radius = r > radius ? r : radius;
            }
        }
    }
    constexpr float kCell = 0.7f, kMaxExtra = 4.0f, kRoom = 0.1f;
    const float reach = radius + kMaxExtra + 1.0f;
    std::unordered_map<int64_t, std::vector<uint32_t>> grid;
    auto cellOf = [&](Vec v, int &x, int &y, int &z) {
        x = static_cast<int>(std::floor(v.x / kCell));
        y = static_cast<int>(std::floor(v.y / kCell));
        z = static_cast<int>(std::floor(v.z / kCell));
    };
    auto keyOf = [](int x, int y, int z) {
        return (static_cast<int64_t>(x & 0x1FFFFF) << 42) | (static_cast<int64_t>(y & 0x1FFFFF) << 21)
            | static_cast<int64_t>(z & 0x1FFFFF);
    };
    for (size_t i = 0; i < mesh.pos.size() && i < mesh.nrm.size(); i++)
    {
        if (!mesh.placed[i])
        {
            continue;
        }
        const Vec d = Sub(mesh.pos[i], origin);
        if (Dot(d, d) > reach * reach)
        {
            continue;
        }
        int x, y, z;
        cellOf(mesh.pos[i], x, y, z);
        grid[keyOf(x, y, z)].push_back(static_cast<uint32_t>(i));
    }
    auto inside = [&](float extra) {
        const Vec at = Add(origin, Scale(normal, extra));
        for (const Vec &c : points)
        {
            const Vec w = Add(at, Add(Add(Scale(axisX, c.x), Scale(axisY, c.y)), Scale(axisZ, c.z)));
            int x, y, z;
            cellOf(w, x, y, z);
            float best = kCell * kCell;
            int nearest = -1;
            for (int dx = -1; dx <= 1; dx++)
            {
                for (int dy = -1; dy <= 1; dy++)
                {
                    for (int dz = -1; dz <= 1; dz++)
                    {
                        const auto found = grid.find(keyOf(x + dx, y + dy, z + dz));
                        if (found == grid.end())
                        {
                            continue;
                        }
                        for (uint32_t i : found->second)
                        {
                            const Vec d = Sub(w, mesh.pos[i]);
                            const float dd = Dot(d, d);
                            if (dd < best)
                            {
                                best = dd;
                                nearest = static_cast<int>(i);
                            }
                        }
                    }
                }
            }
            if (nearest >= 0 && Dot(Sub(w, mesh.pos[static_cast<size_t>(nearest)]), mesh.nrm[static_cast<size_t>(nearest)]) < kRoom)
            {
                return true;
            }
        }
        return false;
    };
    float extra = 0.0f;
    while (extra < kMaxExtra && inside(extra))
    {
        extra += 0.1f;
    }
    return extra;
}

// Works out where a charm hangs on a gun, following the gun's real surface.
void RunCharmJob(GenJob &job)
{
    const Clock::time_point began = Clock::now();
    job.spotOnly = true; // a charm that cannot be made stops nothing else
    const GunMesh &mesh = *job.mesh;
    if (!job.charmMesh || job.charmPart < 0 || job.charmPart >= static_cast<int>(job.charmMesh->parts.size()))
    {
        job.why = "no such charm part";
        return;
    }
    const CharmPart &part = job.charmMesh->parts[static_cast<size_t>(job.charmPart)];
    if (part.pos.empty() || part.pos.size() > 60000 || part.indices.size() < 3)
    {
        job.why = "the charm part is empty or too big";
        return;
    }

    // the surface under the spot
    Vec point = job.start, normal = job.delta; // (a charm job keeps the spot in start and the frame's out in delta)
    SurfacePoint surface;
    const char *why = "";
    if (SurfaceUnder(mesh, job.start, job.delta, 0.5f, surface, why))
    {
        point = surface.point;
        normal = surface.normal;
    }
    else
    {
        Platform::Print("charms: no gun surface found under the spot (%s); hung from the sticker's own plane\n", why);
    }
    if (!Normalize(normal))
    {
        job.why = "the spot has no direction";
        return;
    }
    // the gun vertex nearest the spot, on one bone if there is one near
    int bestOne = -1, bestAny = -1;
    float distOne = 1e30f, distAny = 1e30f;
    for (size_t i = 0; i < mesh.pos.size(); i++)
    {
        if (!mesh.placed[i] || !mesh.at[i] || mesh.rot.size() < (i + 1) * 9)
        {
            continue;
        }
        const Vec d = Sub(mesh.pos[i], point);
        const float dist = Dot(d, d);
        const uint8_t *vertex = mesh.at[i];
        const bool oneBone = vertex[15] == 1 || Read<float>(vertex, 0) >= 0.99f;
        if (dist < distAny)
        {
            distAny = dist;
            bestAny = static_cast<int>(i);
        }
        if (oneBone && dist < distOne)
        {
            distOne = dist;
            bestOne = static_cast<int>(i);
        }
    }
    const int nearest = bestOne != -1 && distOne < distAny + 4.0f ? bestOne : bestAny;
    if (nearest == -1)
    {
        job.why = "the gun has no vertices near the spot";
        return;
    }
    const uint8_t *vertex = mesh.at[static_cast<size_t>(nearest)];
    const int gunBone = vertex[12];
    const float *rot = &mesh.rot[static_cast<size_t>(nearest) * 9]; // posed = rot * bind + shift
    const Vec bindAt = Read<Vec>(vertex, 16);
    const Vec posedAt = mesh.pos[static_cast<size_t>(nearest)];
    auto toPosed = [&](Vec bind) {
        return Vec{ rot[0] * bind.x + rot[1] * bind.y + rot[2] * bind.z, rot[3] * bind.x + rot[4] * bind.y + rot[5] * bind.z,
                    rot[6] * bind.x + rot[7] * bind.y + rot[8] * bind.z };
    };
    const Vec shift = Sub(posedAt, toPosed(bindAt));
    auto toBind = [&](Vec posed) {
        return Vec{ rot[0] * posed.x + rot[3] * posed.y + rot[6] * posed.z, rot[1] * posed.x + rot[4] * posed.y + rot[7] * posed.z,
                    rot[2] * posed.x + rot[5] * posed.y + rot[8] * posed.z };
    };

    // Its axes. It hangs straight down the gun, as a CS2 charm does at rest:
    // z is the gun's own up (its model's +z, as that part of the gun is turned
    // now), y faces out of the gun's surface where it hangs (laid level), x
    // across, right-handed (x = y cross z; a left-handed set mirrored every
    // sticker in a slab, 6 Dec 2026). rotate turns it about the vertical.
    Vec axisZ = toPosed(Vec{ 0.0f, 0.0f, 1.0f });
    if (!Normalize(axisZ))
    {
        job.why = "the gun's up could not be worked out";
        return;
    }
    Vec facing = Add(normal, Scale(axisZ, -Dot(normal, axisZ)));
    if (!Normalize(facing))
    {
        // hung from a flat top or bottom: it faces the gun's side
        facing = toPosed(Vec{ 0.0f, -1.0f, 0.0f });
        facing = Add(facing, Scale(axisZ, -Dot(facing, axisZ)));
        if (!Normalize(facing))
        {
            job.why = "the spot has no side to face";
            return;
        }
    }
    const Vec across0 = Cross(facing, axisZ);
    const float radians = job.placement.rotate * 3.14159265f / 180.0f;
    Vec axisY = Add(Scale(facing, std::cos(radians)), Scale(across0, std::sin(radians)));
    Normalize(axisY);
    const Vec axisX = Cross(axisY, axisZ);
    Vec origin = Add(point, Scale(normal, job.size)); // (a charm job keeps how far it stands off in size)

    // Not into the gun (6 Dec 2026, "these need to not clip into the weapon"):
    // the whole charm (every part, so the parts stay together) is moved further
    // out from the surface, a tenth of a unit at a time, until none of its
    // points is inside the gun, with a little room left for it to swing. A
    // point is inside when the gun vertex nearest it, within 0.7 units, faces
    // away from it. The gun's vertices near the charm go in a grid first, so
    // this is a few milliseconds here on the worker, once per spot.
    {
        const float extra = CharmClearance(mesh, *job.charmMesh, origin, normal, axisX, axisY, axisZ);
        origin = Add(origin, Scale(normal, extra));
        job.charmClearance = extra;
    }

    // which way the gun's triangles are wound, by the whole gun's vote (as
    // BuildPatchMesh does): the charm's are made to face the same way, so the
    // engine draws their outsides
    double agree = 0.0;
    for (size_t t = 0; t + 2 < mesh.corners.size(); t += 3)
    {
        const uint32_t i0 = mesh.corners[t], i1 = mesh.corners[t + 1], i2 = mesh.corners[t + 2];
        if (i0 >= mesh.pos.size() || i1 >= mesh.pos.size() || i2 >= mesh.pos.size())
        {
            continue;
        }
        const Vec face = Cross(Sub(mesh.pos[i1], mesh.pos[i0]), Sub(mesh.pos[i2], mesh.pos[i0]));
        agree += Dot(face, Add(Add(mesh.nrm[i0], mesh.nrm[i1]), mesh.nrm[i2])) < 0.0f ? -1.0 : 1.0;
    }
    const bool flipWinding = agree < 0.0;

    PatchMesh patch;
    patch.verts.resize(part.pos.size());
    for (size_t i = 0; i < part.pos.size(); i++)
    {
        const Vec c = part.pos[i];
        const Vec cn = part.nrm[i];
        PatchVertex &p = patch.verts[i];
        p = PatchVertex{};
        p.pos = Add(origin, Add(Add(Scale(axisX, c.x), Scale(axisY, c.y)), Scale(axisZ, c.z)));
        p.nrm = Add(Add(Scale(axisX, cn.x), Scale(axisY, cn.y)), Scale(axisZ, cn.z));
        p.bind = toBind(Sub(p.pos, shift));
        p.bindNrm = toBind(p.nrm);
        if (!Normalize(p.bindNrm))
        {
            p.bindNrm = { 0.0f, 0.0f, 1.0f };
        }
        p.bindLift = p.bindNrm;
        p.u = part.uv[i * 2];
        p.v = part.uv[i * 2 + 1];
        p.weight[0] = 1.0f;
        p.bone[0] = static_cast<uint8_t>(s_charmSwing ? kCharmSwingBone : gunBone);
        p.bones = 1;
        p.from = -1;
    }
    patch.indices = part.indices;
    if (flipWinding)
    {
        for (size_t t = 0; t + 2 < patch.indices.size(); t += 3)
        {
            std::swap(patch.indices[t + 1], patch.indices[t + 2]);
        }
    }
    patch.gunBones.push_back(gunBone);
    if (s_charmSwing)
    {
        patch.gunBones.push_back(kCharmSwingBone);
    }
    patch.bone = gunBone;
    patch.boneShare = 1.0f;
    if (gunBone < 0 || gunBone >= kCharmSwingBone || static_cast<size_t>(gunBone) >= job.gunBones.size()
        || !job.gunBones[static_cast<size_t>(gunBone)].name[0])
    {
        job.why = "the gun's bones could not be read";
        return;
    }
    job.bones.push_back(job.gunBones[static_cast<size_t>(gunBone)]);
    if (s_charmSwing)
    {
        // the swing bone (CharmSwing): at the loop, with the charm's own axes, in
        // the gun's bind pose, hanging from the gun bone; every vertex is on it
        PatchBone pivot = job.gunBones[static_cast<size_t>(gunBone)];
        snprintf(pivot.name, sizeof(pivot.name), "%s", kCharmSwingBoneName);
        pivot.gunBone = -1;
        pivot.parent = 0;
        const Vec bx = toBind(axisX), by = toBind(axisY), bz = toBind(axisZ);
        const Vec bo = toBind(Sub(origin, shift));
        const float boneToModel[12] = { bx.x, by.x, bz.x, bo.x, bx.y, by.y, bz.y, bo.y, bx.z, by.z, bz.z, bo.z };
        InvertRigid(boneToModel, pivot.poseToBone);
        job.bones.push_back(pivot);
    }
    FinishPatch(patch, 0.0f);

    const int32_t checksum = static_cast<int32_t>(job.hash ^ (job.hash >> 32));
    char stem[64], modelName[96];
    snprintf(stem, sizeof(stem), "gen_%016llx", static_cast<unsigned long long>(job.hash));
    snprintf(modelName, sizeof(modelName), "weapons\\stickers\\v_models\\%s.mdl", stem);
    job.files.resize(3);
    job.files[0].path = std::string("models/weapons/stickers/v_models/") + stem + ".mdl";
    job.files[0].data = WritePatchMdl(patch, job.bones, checksum, modelName);
    job.files[1].path = std::string("models/weapons/stickers/v_models/") + stem + ".vvd";
    job.files[1].data = WritePatchVvd(patch, checksum);
    job.files[2].path = std::string("models/weapons/stickers/v_models/") + stem + ".dx90.vtx";
    job.files[2].data = WritePatchVtx(patch, checksum);
    job.verts = patch.verts.size();
    job.triangles = patch.indices.size() / 3;
    job.bone = gunBone;
    job.boneShare = 1.0f;
    job.buildMs = MsSince(began);
    job.built = true;
    // (spotOnly stays set: a charm model the engine will not take is not tried
    // again, and stops no sticker's models, see CollectGenerated)
}

// The gun's bones (names and bind poses from its own header) into a job, the
// gun held in the model cache until the job is done. False with why.
bool FillGunBones(GenJob &job, const GunMesh &mesh, const char *&why);

// One part of a charm at one spot, handed to the worker (made like a placed
// sticker's model, see GeneratePatchModel). True when it is on its way.
bool GenerateCharmPart(const AoCacheKey &key, const std::shared_ptr<const CharmMesh> &charm, int part, Vec centre,
    Vec out, Vec up, const CharmPlacement::Value &where, int body, GunBoneFn boneOf, void *context, const char *&why)
{
    if (GenerationPending(key))
    {
        return true;
    }
    why = "no model cache";
    if (!s_mdlCache)
    {
        return false;
    }
    std::shared_ptr<const GunMesh> mesh;
    if (!LoadGunMesh(key.model, body, boneOf, context, mesh, why) || !mesh)
    {
        return false;
    }
    std::unique_ptr<GenJob> job = std::make_unique<GenJob>();
    if (!FillGunBones(*job, *mesh, why))
    {
        return false;
    }
    job->key = key;
    job->placement.across = where.across;
    job->placement.up = where.up;
    job->placement.rotate = where.rotate;
    job->placement.size = 1.0f;
    job->placement.set = true;
    job->start = centre;
    job->delta = out;
    job->up = up;
    job->size = where.out;
    job->hash = ModelHashFor(key);
    job->mesh = mesh;
    job->charm = true;
    job->charmMesh = charm;
    job->charmPart = part;
    job->origin = GenFor::FirstPerson;
    job->queued = Clock::now();
    {
        char dir[MAX_PATH];
        if (!s_packsOff && ResolveFileSystem() && GeneratedDirectory(dir, sizeof(dir)))
        {
            job->packDir = dir;
        }
    }
    s_genPending.push_back(key);
    AcquireSRWLockExclusive(&s_genLock);
    s_genQueue.push_back(std::move(job));
    if (!s_genThread)
    {
        s_genThread = CreateThread(nullptr, 0, &GenWorker, nullptr, 0, nullptr);
    }
    const bool threaded = s_genThread != nullptr;
    std::unique_ptr<GenJob> inline_;
    if (!threaded)
    {
        inline_ = std::move(s_genQueue.back());
        s_genQueue.pop_back();
    }
    ReleaseSRWLockExclusive(&s_genLock);
    if (threaded)
    {
        WakeConditionVariable(&s_genWake);
    }
    else
    {
        RunGenJob(*inline_);
        WriteJobsPack({ inline_.get() });
        AcquireSRWLockExclusive(&s_genLock);
        s_genDone.push_back(std::move(inline_));
        ReleaseSRWLockExclusive(&s_genLock);
    }
    return true;
}

bool CharmFailed(const AoCacheKey &key)
{
    for (const AoCacheKey &failed : s_generationFailed)
    {
        if (memcmp(&failed, &key, sizeof(key)) == 0)
        {
            return true;
        }
    }
    return false;
}

// --- the extra slots -------------------------------------------------------------------

uint64_t s_charmSaidFor;      // the item whose charm was last said in the log (with "log 1")
uint64_t s_charmQueuedFor;    // the item, spot and gun whose models were last asked for
Clock::time_point s_charmQueuedAt;

uint64_t CharmQueueKey(uint64_t itemId, const CharmOnItem &charm, const char *gunPath, int body)
{
    char what[400];
    snprintf(what, sizeof(what), "%llu|%u|%u|%u|%s|%d", static_cast<unsigned long long>(itemId), charm.id, charm.sticker,
        CharmPlacement::Encode(charm.where), gunPath, body);
    return Fnv64(what);
}

// The charm's slots for this gun: up to "room" of them, each a material and a
// model path, once every part's model is ready. Asks for the models when they
// are not made yet (waiting is then true).
