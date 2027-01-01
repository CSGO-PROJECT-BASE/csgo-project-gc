// Part of client_stickers.cpp: Making the generated models off the game's thread
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// --- making the models off the game's thread (21 Oct 2026) -------------------
//
// A model was made start to finish on the game's thread, and a test match
// measured what that cost: 60 to 360 ms a sticker, nearly all of it the
// shading bake (BakePatchAo) and the rest the patch itself (BuildPatchMesh).
// Ahead of time in warmup that was a hitch per sticker; for a craft picked up
// off the floor whose models were not made yet, eight of them in a row.
// Both only read the gun's mesh (shared, never written once loaded) and a few
// settings, as the spot worker's bakes do (BakeWorker), so a worker of their
// own does them, and everything else stays here: what the engine is asked
// (the gun's mesh and bones, before; mounting the pack, loading and
// registering the model, after, which is a few ms). Meanwhile the sticker is
// drawn the way it was before its model was made, a decal; the hand-over to
// the model is the same as before (HandOffToGenerated).
enum class GenFor
{
    FirstPerson,
    Ahead,     // PrewarmStep
    ApplyView, // the inspect and apply view (MenuPlaceDecal)
};

struct CharmMesh; // a charm's triangles (see "charms and sticker slabs")

struct GenJob
{
    // what it is made from (all of it copied here: the worker touches nothing else)
    AoCacheKey key;
    Placement placement;
    Vec start, delta, up;
    float size;
    bool tight;
    float lift;
    uint64_t hash;
    std::shared_ptr<const GunMesh> mesh;
    bool hasSmoothed;
    std::vector<std::pair<uint32_t, Vec>> smoothed;
    std::vector<PatchBone> gunBones; // every bone of the gun, by its index
    GenFor origin;
    Clock::time_point queued;
    uint16_t gunHandle = 0xFFFF; // the model cache's reference to the gun, held while the worker reads its vertices
    std::string packDir;          // where the worker writes the model's pack (GeneratedDirectory), or empty
    // a charm's part instead of a sticker (6 Dec 2026, RunCharmJob): start is the
    // spot, delta the frame's out, up its up, size how far it stands off the gun
    bool charm = false;
    std::shared_ptr<const CharmMesh> charmMesh;
    int charmPart = -1;
    float charmClearance = 0.0f; // how much further out it was moved to clear the gun (RunCharmJob)

    // what the worker made of it
    bool built = false;
    bool spotOnly = false; // failed for this spot alone
    std::string why;
    std::vector<PackFile> files;
    std::vector<PatchBone> bones; // the ones the model uses, in its order
    size_t verts = 0, triangles = 0;
    int bone = -1;
    float boneShare = 0.0f;
    double buildMs = 0.0, bakeMs = 0.0;
    bool packWritten = false;     // the pack is on disk (<packBase>_dir.vpk in packDir), only to be mounted
    std::string packBase;         // "m_<hash>" (one model), or "m_b<id>" shared by the models made with it (WriteJobsPack)
    size_t packModels = 0;        // how many models that pack holds
    double writeMs = 0.0;
};
SRWLOCK s_genLock = SRWLOCK_INIT;
CONDITION_VARIABLE s_genWake = CONDITION_VARIABLE_INIT;
std::deque<std::unique_ptr<GenJob>> s_genQueue;   // waiting, oldest first
std::vector<std::unique_ptr<GenJob>> s_genDone;   // finished, for the game's thread
HANDLE s_genThread;
std::vector<AoCacheKey> s_genPending;             // queued or being made (the game's thread only)

void RunCharmJob(GenJob &job); // a charm's part (see "charms and sticker slabs")

// Makes one sticker model: cuts the sticker's shape out of the gun's surface at
// that place.
void RunGenJob(GenJob &job)
{
    if (job.charm)
    {
        RunCharmJob(job);
        return;
    }
    const Clock::time_point began = Clock::now();
    PatchMesh patch;
    const char *why = "";
    if (!BuildPatchMesh(*job.mesh, job.start, job.delta, job.up, job.size, job.tight,
            job.hasSmoothed ? &job.smoothed : nullptr, patch, why))
    {
        job.why = why;
        job.spotOnly = true;
        return;
    }
    if (patch.verts.size() > 65535)
    {
        job.why = "the sticker's model has too many vertices for the engine";
        job.spotOnly = true;
        return;
    }
    for (const int gunBone : patch.gunBones)
    {
        if (gunBone < 0 || static_cast<size_t>(gunBone) >= job.gunBones.size() || !job.gunBones[gunBone].name[0])
        {
            job.why = "the gun's bones could not be read";
            return;
        }
        job.bones.push_back(job.gunBones[static_cast<size_t>(gunBone)]);
    }
    if (job.bones.empty())
    {
        job.why = "the gun's bones could not be read";
        return;
    }
    FinishPatch(patch, job.lift);

    // named by the spot, so the same placement is the same model
    const int32_t checksum = static_cast<int32_t>(job.hash ^ (job.hash >> 32));
    char stem[64], modelName[96];
    snprintf(stem, sizeof(stem), "gen_%016llx", static_cast<unsigned long long>(job.hash));
    snprintf(modelName, sizeof(modelName), "weapons\\stickers\\v_models\\%s.mdl", stem);
    job.files.resize(5);
    job.files[0].path = std::string("models/weapons/stickers/v_models/") + stem + ".mdl";
    job.files[0].data = WritePatchMdl(patch, job.bones, checksum, modelName);
    job.files[1].path = std::string("models/weapons/stickers/v_models/") + stem + ".vvd";
    job.files[1].data = WritePatchVvd(patch, checksum);
    job.files[2].path = std::string("models/weapons/stickers/v_models/") + stem + ".dx90.vtx";
    job.files[2].data = WritePatchVtx(patch, checksum);
    // its shading, baked in its own texture space (BakePatchAo), as a
    // texture file and a material naming it (the material is only how the
    // texture is got hold of: FindMaterial, then its $aotexture)
    {
        const Clock::time_point baking = Clock::now();
        std::vector<uint8_t> bgra;
        BakePatchAo(*job.mesh, patch, bgra);
        job.files[3].path = std::string("materials/stickers/generated/ao_") + (stem + 4) + ".vtf";
        job.files[3].data = WriteDxt1Vtf(bgra, kBakeSize);
        char vmt[200];
        snprintf(vmt, sizeof(vmt), "\"WeaponDecal\"\n{\n\t\"$aotexture\" \"stickers/generated/ao_%s\"\n}\n", stem + 4);
        job.files[4].path = std::string("materials/stickers/generated/ao_") + (stem + 4) + ".vmt";
        job.files[4].data.assign(vmt, vmt + strlen(vmt));
        job.bakeMs = MsSince(baking);
    }
    job.verts = patch.verts.size();
    job.triangles = patch.indices.size() / 3;
    job.bone = patch.bone;
    job.boneShare = patch.boneShare;
    job.buildMs = MsSince(began);
    job.built = true;
}

// The packs of made models, written off the game's thread too (WriteJobsPack),
// so the game's thread only mounts them: writing them there was most of the
// 8-14 ms each model still cost that thread (21 Oct 2026, the first test of
// the worker). And several models made close together share one pack: each
// mount is the engine opening a new file, which took 5 ms on one tester's PC
// against 0.5 on the others (the 22 Oct 2026 test, 138 models: 5 ms of every
// model's 6 there), so a player joining with ten stickered guns was a few
// dozen of those in his first minute. The worker holds on to what it has
// made until nothing more has come for a moment (kBatchQuiet), the first of
// them has waited kBatchLongest, or there are kBatchMost; a model for the
// gun in hand or the apply view (not made ahead of time) is let go as soon
// as nothing else is waiting.
constexpr size_t kBatchMost = 12;
constexpr std::chrono::milliseconds kBatchQuiet{ 700 };
constexpr std::chrono::milliseconds kBatchLongest{ 3000 };

// One pack for these made models, in their packDir; each told whether it is
// on disk and under what name. A single model's is "m_<hash>", as before
// (and as the launcher looks for it); several share "m_b<id>".
void WriteJobsPack(const std::vector<GenJob *> &jobs)
{
    std::vector<GenJob *> made;
    for (GenJob *job : jobs)
    {
        if (job && job->built && !job->packDir.empty())
        {
            made.push_back(job);
        }
    }
    if (made.empty())
    {
        return;
    }
    const Clock::time_point writing = Clock::now();
    char base[64];
    if (made.size() == 1)
    {
        snprintf(base, sizeof(base), "m_%016llx", static_cast<unsigned long long>(made[0]->hash));
    }
    else
    {
        // its own name every time: never one that is mounted (and so open) already
        const uint64_t id = made[0]->hash ^ (static_cast<uint64_t>(GetTickCount64()) * 0x9E3779B97F4A7C15ull)
            ^ (static_cast<uint64_t>(made.size()) << 56);
        snprintf(base, sizeof(base), "m_b%016llx", static_cast<unsigned long long>(id));
    }
    std::vector<PackFile> files;
    for (GenJob *job : made)
    {
        files.insert(files.end(), job->files.begin(), job->files.end());
    }
    char path[MAX_PATH];
    snprintf(path, sizeof(path), "%s\\%s_dir.vpk", made[0]->packDir.c_str(), base);
    const std::vector<uint8_t> pack = WritePack(files);
    bool written = false;
    if (FILE *file = fopen(path, "wb"))
    {
        written = fwrite(pack.data(), 1, pack.size(), file) == pack.size();
        written = fclose(file) == 0 && written;
    }
    if (written)
    {
        // Read back here, once, so that the first open of a new file -- which
        // is when a virus scanner looks at it, and on one tester's PC was the
        // 5 ms of the game's mount (22 Oct 2026) -- is this thread's, and the
        // game's thread opens a file already looked at and in the cache.
        // (24 Oct 2026)
        HANDLE back = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
            FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (back != INVALID_HANDLE_VALUE)
        {
            static thread_local std::vector<uint8_t> buffer(64 * 1024);
            DWORD got = 0;
            while (ReadFile(back, buffer.data(), static_cast<DWORD>(buffer.size()), &got, nullptr) && got)
            {
            }
            CloseHandle(back);
        }
    }
    const double ms = MsSince(writing);
    for (GenJob *job : made)
    {
        job->packWritten = written;
        job->packBase = base;
        job->packModels = made.size();
        job->writeMs = ms;
    }
}

DWORD WINAPI GenWorker(void *)
{
    GC_THREAD_NAME("gc.stickers.models"); // profiling build only
    // below the game's threads: a model a few frames later is fine, a frame
    // taken from the game to make it sooner is not
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    std::vector<std::unique_ptr<GenJob>> batch; // made, waiting to share a pack (WriteJobsPack)
    Clock::time_point batchFirst, batchLast;
    bool batchUrgent = false; // holds a model that is not made ahead of time
    // the batch into one pack and over to the game's thread, all at once
    auto flush = [&]() {
        if (batch.empty())
        {
            return;
        }
        std::vector<GenJob *> jobs;
        for (const std::unique_ptr<GenJob> &job : batch)
        {
            jobs.push_back(job.get());
        }
        WriteJobsPack(jobs);
        AcquireSRWLockExclusive(&s_genLock);
        for (std::unique_ptr<GenJob> &job : batch)
        {
            s_genDone.push_back(std::move(job));
        }
        ReleaseSRWLockExclusive(&s_genLock);
        batch.clear();
        batchUrgent = false;
    };
    for (;;)
    {
        std::unique_ptr<GenJob> job;
        bool flushNow = false;
        AcquireSRWLockExclusive(&s_genLock);
        while (s_genQueue.empty())
        {
            if (batch.empty())
            {
                SleepConditionVariableSRW(&s_genWake, &s_genLock, INFINITE, 0);
                continue;
            }
            const Clock::time_point now = Clock::now();
            const Clock::time_point due = batchUrgent ? now
                                                      : (batchLast + kBatchQuiet < batchFirst + kBatchLongest
                                                              ? batchLast + kBatchQuiet
                                                              : batchFirst + kBatchLongest);
            if (now >= due)
            {
                flushNow = true;
                break;
            }
            const auto wait = std::chrono::duration_cast<std::chrono::milliseconds>(due - now).count() + 1;
            SleepConditionVariableSRW(&s_genWake, &s_genLock, static_cast<DWORD>(wait), 0);
        }
        if (!flushNow)
        {
            job = std::move(s_genQueue.front());
            s_genQueue.pop_front();
        }
        ReleaseSRWLockExclusive(&s_genLock);
        if (flushNow)
        {
            flush();
            continue;
        }

        RunGenJob(*job);

        if (!job->built || job->packDir.empty())
        {
            // nothing to pack: straight back (a failure, or written by the game's thread)
            AcquireSRWLockExclusive(&s_genLock);
            s_genDone.push_back(std::move(job));
            ReleaseSRWLockExclusive(&s_genLock);
            continue;
        }
        const Clock::time_point now = Clock::now();
        if (batch.empty())
        {
            batchFirst = now;
        }
        batchLast = now;
        batchUrgent = batchUrgent || job->origin != GenFor::Ahead;
        batch.push_back(std::move(job));
        if (batch.size() >= kBatchMost || now >= batchFirst + kBatchLongest)
        {
            flush();
        }
    }
}

bool GenerationPending(const AoCacheKey &key)
{
    for (const AoCacheKey &pending : s_genPending)
    {
        if (memcmp(&pending, &key, sizeof(key)) == 0)
        {
            return true;
        }
    }
    return false;
}

// The gun's bones into a job: names and bind poses from its own header, all of
// them (which ones a model uses is only known once it is made). The gun is
// held in the model cache until the job is done. False with why.
bool FillGunBones(GenJob &job, const GunMesh &mesh, const char *&why)
{
    const uint16_t handle = VFunc<uint16_t(__thiscall *)(void *, const char *)>(s_mdlCache, kMdlFind)(s_mdlCache,
        mesh.path);
    why = "the model cache does not know the gun";
    if (handle == 0xFFFF)
    {
        return false;
    }
    const uint8_t *hdr = VFunc<const uint8_t *(__thiscall *)(void *, int)>(s_mdlCache, kMdlStudioHdr)(s_mdlCache,
        handle);
    bool ok = hdr && Readable(hdr, 0xF0);
    const int numBones = ok ? Read<int>(hdr, 0x9C) : 0;
    const int boneIndex = ok ? Read<int>(hdr, 0xA0) : 0;
    ok = ok && numBones > 0 && numBones <= 256 && Readable(hdr + boneIndex, static_cast<size_t>(numBones) * 216);
    if (ok)
    {
        job.gunBones.resize(static_cast<size_t>(numBones));
    }
    for (int b = 0; ok && b < numBones; b++)
    {
        const uint8_t *bone = hdr + boneIndex + b * 216;
        const char *name = reinterpret_cast<const char *>(bone + Read<int>(bone, 0));
        PatchBone &made = job.gunBones[static_cast<size_t>(b)];
        made = {};
        made.gunBone = b;
        if (Readable(name, 64))
        {
            snprintf(made.name, sizeof(made.name), "%.63s", name);
        }
        memcpy(made.poseToBone, bone + 0x60, sizeof(made.poseToBone));
        memcpy(made.record, bone, sizeof(made.record));
    }
    why = "the gun's bones could not be read";
    if (!ok)
    {
        VFunc<void(__thiscall *)(void *, int)>(s_mdlCache, kMdlRelease)(s_mdlCache, handle);
        return false;
    }
    // kept until the model is in (CollectGenerated): the worker reads the
    // gun's vertex data, which is the model cache's
    job.gunHandle = handle;
    return true;
}

// Hands the model for one placed sticker to the worker; it is mounted and
// loaded when done (CollectGenerated). True when it is on its way (or was
// already); false with why when it cannot be made at all.
bool GeneratePatchModel(const Wrap &wrap, const Placement &placement, float size, int body, GunBoneFn boneOf,
    void *context, const std::vector<std::pair<uint32_t, Vec>> *smoothed, const char *&why,
    GenFor origin = GenFor::FirstPerson)
{
    if (GenerationPending(wrap.key))
    {
        return true;
    }
    why = "no model cache";
    if (!s_mdlCache)
    {
        return false;
    }
    std::shared_ptr<const GunMesh> mesh;
    if (!LoadGunMesh(wrap.key.model, body, boneOf, context, mesh, why) || !mesh)
    {
        return false;
    }

    std::unique_ptr<GenJob> job = std::make_unique<GenJob>();
    if (!FillGunBones(*job, *mesh, why))
    {
        return false;
    }
    (void)boneOf;
    (void)context;
    job->key = wrap.key;
    job->placement = placement;
    job->start = wrap.start;
    job->delta = wrap.delta;
    job->up = wrap.up;
    job->size = size;
    job->tight = s_tight;
    job->lift = s_genLift + kGenLiftPerSlot * static_cast<float>(wrap.key.slot);
    job->hash = ModelHashFor(wrap.key);
    job->mesh = mesh;
    job->hasSmoothed = smoothed != nullptr;
    if (smoothed)
    {
        job->smoothed = *smoothed;
    }
    job->origin = origin;
    job->queued = Clock::now();
    {
        char dir[MAX_PATH];
        if (!s_packsOff && ResolveFileSystem() && GeneratedDirectory(dir, sizeof(dir)))
        {
            job->packDir = dir;
        }
    }
    s_genPending.push_back(wrap.key);

    AcquireSRWLockExclusive(&s_genLock);
    s_genQueue.push_back(std::move(job));
    if (!s_genThread)
    {
        s_genThread = CreateThread(nullptr, 0, &GenWorker, nullptr, 0, nullptr);
        if (!s_genThread)
        {
            Platform::Print("stickers: no thread for making sticker models (error %lu): they are made as the gun "
                            "is drawn\n", static_cast<unsigned long>(GetLastError()));
        }
    }
    const bool threaded = s_genThread != nullptr;
    std::unique_ptr<GenJob> inline_;
    if (!threaded)
    {
        // no worker: made here, as before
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

// A made model into the engine: its pack mounted, the model loaded and checked,
// registered. True when the engine has it as a drawable model.
bool FinishGenerated(GenJob &job, const char *&why)
{
    const char *stem = job.files[0].path.c_str() + strlen("models/weapons/stickers/v_models/"); // "gen_<hash>.mdl"
    char stemCopy[64];
    snprintf(stemCopy, sizeof(stemCopy), "%.*s", static_cast<int>(strlen(stem) - 4), stem);
    why = "the pack could not be written or mounted";
    char keepAs[80];
    snprintf(keepAs, sizeof(keepAs), "m_%s", stemCopy + 4); // "m_<hash>": kept for the next session
    if (job.packWritten)
    {
        snprintf(keepAs, sizeof(keepAs), "%s", job.packBase.c_str()); // or the pack it shares
    }
    const Clock::time_point mounting = Clock::now();
    bool mountedNow = false;
    if (job.packWritten)
    {
        // written by the worker: mounted here (once, for every model in it),
        // and the model looked for in it
        if (!PackMounted(keepAs))
        {
            if (!MountPack(job.packDir.c_str(), keepAs))
            {
                return false;
            }
            NoteMounted(keepAs);
            mountedNow = true;
        }
        std::vector<uint8_t> back;
        if (!ReadGameFile(job.files[0].path.c_str(), back) || back.size() != job.files[0].data.size())
        {
            Platform::Print("stickers: %s\\%s_dir.vpk was mounted but %s is still not seen; nothing generated\n",
                job.packDir.c_str(), keepAs, job.files[0].path.c_str());
            s_packsOff = true;
            return false;
        }
    }
    else if (!MountGenerated(job.files, why, keepAs))
    {
        return false;
    }
    else
    {
        NoteMounted(keepAs);
        mountedNow = true;
    }
    const double mountMs = MsSince(mounting);

    // does the engine take it? header, vertices and the drawable meshes
    const Clock::time_point loading = Clock::now();
    const int32_t checksum = static_cast<int32_t>(job.hash ^ (job.hash >> 32));
    const uint16_t handle = VFunc<uint16_t(__thiscall *)(void *, const char *)>(s_mdlCache, kMdlFind)(s_mdlCache,
        job.files[0].path.c_str());
    why = "the model cache would not take the model";
    if (handle == 0xFFFF)
    {
        return false;
    }
    const uint8_t *hdr = VFunc<const uint8_t *(__thiscall *)(void *, int)>(s_mdlCache, kMdlStudioHdr)(s_mdlCache,
        handle);
    static char detail[200];
    if (!hdr || !Readable(hdr, 0xF0) || Read<int>(hdr, 4) != 49 || Read<int>(hdr, 8) != checksum
        || Read<int>(hdr, 0x9C) != static_cast<int>(job.bones.size()))
    {
        snprintf(detail, sizeof(detail), "the engine loaded something else for %s (header %p, version %d, checksum %d)",
            stemCopy, static_cast<const void *>(hdr), hdr && Readable(hdr, 8) ? Read<int>(hdr, 4) : -1,
            hdr && Readable(hdr, 12) ? Read<int>(hdr, 8) : -1);
        why = detail;
        return false; // the handle is kept: the error model is referenced anyway
    }
    const uint8_t *vvd = VFunc<const uint8_t *(__thiscall *)(void *, int)>(s_mdlCache, kMdlVertexData)(s_mdlCache,
        handle);
    if (!vvd || !Readable(vvd, 64) || memcmp(vvd, "IDSV", 4) != 0 || Read<int>(vvd, 16) != static_cast<int>(job.verts))
    {
        snprintf(detail, sizeof(detail), "the engine did not take %s's vertices (%p)", stemCopy,
            static_cast<const void *>(vvd));
        why = detail;
        return false;
    }
    const uint8_t *hw = VFunc<const uint8_t *(__thiscall *)(void *, int)>(s_mdlCache, kMdlHardwareData)(s_mdlCache,
        handle);
    if (!hw || !Readable(hw, 16) || Read<int>(hw, 4) != 1 || Read<int>(hw, 12) != 1)
    {
        snprintf(detail, sizeof(detail), "the engine did not build %s's meshes (%p: %d LODs, %d meshes)", stemCopy,
            static_cast<const void *>(hw), hw && Readable(hw, 16) ? Read<int>(hw, 4) : -1,
            hw && Readable(hw, 16) ? Read<int>(hw, 12) : -1);
        why = detail;
        return false;
    }
    int modelIndex = -1;
    const char *registerWhy = "";
    if (!RegisterGeneratedModel(job.files[0].path.c_str(), job.mesh->path, modelIndex, registerWhy) && LevelLoaded())
    {
        why = registerWhy;
        return false; // in a map, that is a real failure
    }
    GeneratedModel made = {};
    made.key = job.key;
    made.placement = job.placement;
    snprintf(made.path, sizeof(made.path), "%s", job.files[0].path.c_str());
    made.verts = static_cast<int>(job.verts);
    made.bone = job.bone;
    made.modelIndex = modelIndex;
    made.refs = modelIndex != -1 ? 1 : 0;
    s_generated.push_back(made);
    RememberGenerated(made, stemCopy + 4, keepAs);
    s_handOffWanted = true;
    s_handOffAt = Clock::now() + std::chrono::milliseconds{ 400 };
    if (s_log)
    {
        char boneList[200] = {};
        for (const PatchBone &bone : job.bones)
        {
            snprintf(boneList + strlen(boneList), sizeof(boneList) - strlen(boneList), "%s%s", boneList[0] ? ", " : "",
                bone.name);
        }
        Platform::Print("stickers: slot %d: generated %s: %u vertices, %u triangles on %u bones (%s; %.0f%% on bone %d; "
                        "built in %.1f ms off the game's thread, shading %.1f ms of it, pack written in %.1f ms %s, "
                        "%.1f ms after it was asked for; %s %s (%u models) in %.1f ms, loaded in %.1f ms; %u + %u + %u bytes; "
                        "model index %d)\n",
            job.key.slot + 1, stemCopy, static_cast<unsigned>(job.verts), static_cast<unsigned>(job.triangles),
            static_cast<unsigned>(job.bones.size()), boneList, static_cast<double>(job.boneShare) * 100.0, job.bone,
            job.buildMs, job.bakeMs, job.writeMs, job.packWritten ? "off it" : "on it", MsSince(job.queued),
            mountedNow ? "mounted" : "already mounted:", keepAs,
            static_cast<unsigned>(job.packModels ? job.packModels : 1), mountMs, MsSince(loading),
            static_cast<unsigned>(job.files[0].data.size()), static_cast<unsigned>(job.files[1].data.size()),
            static_cast<unsigned>(job.files[2].data.size()), modelIndex);
    }
    return true;
}

