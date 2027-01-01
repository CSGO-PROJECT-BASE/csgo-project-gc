// Part of client_stickers.cpp: Placed stickers' models made ahead of time, before anyone sees the gun
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// --- placed stickers' models made ahead of time (21 Oct 2026) ----------------
//
// A placed sticker in first person is drawn from a model generated for its
// spot (GeneratePatchModel). Generated the first time it is seen -- the first
// deploy of a craft made in the launcher's sticker studio, or the moment you
// spectate another player's craft in first person -- that costs a frame or
// several. So the GC hands every placed sticker the match will show (each
// player's sheet, sticker_sheet.h, and the player's own equipped crafts) to
// Prewarm as it learns of them, which is when players connect -- warmup --
// and they are generated here, one every kPrewarmGap, from the gun in its
// bind pose: exactly what the inspect view does with the inspect model's
// pose. A model is named by its spot, so the one made here is the one first
// person (HookGeometry, GeneratedFor) and the apply view then use, and it is
// kept on disk for the next session (MountKeptModels) like any other.
//
// Nothing is drawn differently: a spot whose model is not made yet is still a
// decal until it is, as before.
void *GeneratedAoTexture(const char *modelPath);

constexpr std::chrono::milliseconds kPrewarmGap{ 40 };   // between two models (each is a few ms of work)
constexpr std::chrono::milliseconds kPrewarmWait{ 100 }; // looked at again while a spot's shading is worked out
constexpr int kPrewarmTries = 60;                        // ... for at most about six seconds

struct PrewarmItem
{
    ClientStickers::PrewarmJob job;
    int tries = 0;
};
std::mutex s_prewarmLock;
std::deque<PrewarmItem> s_prewarm;          // guarded by s_prewarmLock
std::unordered_set<std::string> s_prewarmQueued; // their keys (PrewarmKey), guarded by s_prewarmLock
// Every job handed over this session, by key, guarded by s_prewarmLock: a
// map loading drops the models registered before it (NudgeGeneratedModel),
// and the GC hands a sheet over only when it changes or a player joins, so
// on every map the lot is queued again (RequeuePrewarm). (24 Oct 2026)
std::unordered_map<std::string, ClientStickers::PrewarmJob> s_prewarmSeen;
constexpr size_t kPrewarmSeenMost = 2048;

std::string PrewarmKey(const ClientStickers::PrewarmJob &job)
{
    char key[400];
    snprintf(key, sizeof(key), "%s|%u|%08x%08x%08x%08x", job.gunModel.c_str(), job.slot,
        *reinterpret_cast<const uint32_t *>(&job.value.across), *reinterpret_cast<const uint32_t *>(&job.value.up),
        *reinterpret_cast<const uint32_t *>(&job.value.rotate), *reinterpret_cast<const uint32_t *>(&job.value.size));
    for (char *c = key; *c; c++)
    {
        *c = *c == '\\' ? '/' : static_cast<char>(*c >= 'A' && *c <= 'Z' ? *c + 32 : *c);
    }
    return key;
}
Clock::time_point s_nextPrewarm;
int s_prewarmMade, s_prewarmKnown, s_prewarmFailed;
int s_prewarmNudged; // kept models asked of the engine again ahead of time (24 Oct 2026)

// A gun's bones in its bind pose (each bone's poseToBone inverted), as the
// bone functions (MenuBone) take them: 128 matrices, the ones past the gun's
// own the identity. The gun is kept loaded (its model cache reference held).
struct BindPose
{
    char gun[128];
    uint16_t handle;
    std::vector<float> bones;
    float largestHalf;
};
std::deque<BindPose> s_bindPoses;
constexpr size_t kBindPosesKept = 48;
constexpr int kBindPoseBones = 128;

bool InvertBone(const float *m, float *out)
{
    // [R|t] -> [R^-1 | -R^-1 t]
    const float a = m[0], b = m[1], c = m[2], d = m[4], e = m[5], f = m[6], g = m[8], h = m[9], i = m[10];
    const float det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    if (!(std::fabs(det) > 1e-8f))
    {
        return false;
    }
    const float inv = 1.0f / det;
    const float r[9] = { (e * i - f * h) * inv, (c * h - b * i) * inv, (b * f - c * e) * inv,
        (f * g - d * i) * inv, (a * i - c * g) * inv, (c * d - a * f) * inv,
        (d * h - e * g) * inv, (b * g - a * h) * inv, (a * e - b * d) * inv };
    const float t[3] = { m[3], m[7], m[11] };
    for (int row = 0; row < 3; row++)
    {
        out[row * 4 + 0] = r[row * 3 + 0];
        out[row * 4 + 1] = r[row * 3 + 1];
        out[row * 4 + 2] = r[row * 3 + 2];
        out[row * 4 + 3] = -(r[row * 3 + 0] * t[0] + r[row * 3 + 1] * t[1] + r[row * 3 + 2] * t[2]);
    }
    return true;
}

// Reads how a gun's bones stand at rest, which the sticker places are measured
// from.
BindPose *BindPoseOf(const char *gunPath, const uint8_t *&hdr, const char *&why)
{
    hdr = nullptr;
    for (BindPose &pose : s_bindPoses)
    {
        if (_stricmp(pose.gun, gunPath) == 0)
        {
            hdr = VFunc<const uint8_t *(__thiscall *)(void *, int)>(s_mdlCache, kMdlStudioHdr)(s_mdlCache, pose.handle);
            why = "the gun's header is gone";
            return hdr && Readable(hdr, 0xA4) ? &pose : nullptr;
        }
    }
    why = "the model cache does not know the gun";
    const uint16_t handle = VFunc<uint16_t(__thiscall *)(void *, const char *)>(s_mdlCache, kMdlFind)(s_mdlCache, gunPath);
    if (handle == 0xFFFF)
    {
        return nullptr;
    }
    hdr = VFunc<const uint8_t *(__thiscall *)(void *, int)>(s_mdlCache, kMdlStudioHdr)(s_mdlCache, handle);
    const int numBones = hdr && Readable(hdr, 0xA4) ? Read<int>(hdr, 0x9C) : 0;
    const int boneIndex = numBones > 0 ? Read<int>(hdr, 0xA0) : 0;
    why = "the gun's bones could not be read";
    if (numBones <= 0 || numBones > kBindPoseBones || !Readable(hdr + boneIndex, static_cast<size_t>(numBones) * 216))
    {
        VFunc<void(__thiscall *)(void *, int)>(s_mdlCache, kMdlRelease)(s_mdlCache, handle);
        hdr = nullptr;
        return nullptr;
    }
    BindPose pose = {};
    snprintf(pose.gun, sizeof(pose.gun), "%s", gunPath);
    pose.handle = handle;
    pose.bones.assign(static_cast<size_t>(kBindPoseBones) * 12, 0.0f);
    for (int b = 0; b < kBindPoseBones; b++)
    {
        float *m = &pose.bones[static_cast<size_t>(b) * 12];
        m[0] = m[5] = m[10] = 1.0f;
        if (b < numBones)
        {
            const float *poseToBone = reinterpret_cast<const float *>(hdr + boneIndex + b * 216 + 0x60);
            if (!InvertBone(poseToBone, m))
            {
                m[0] = m[5] = m[10] = 1.0f;
            }
        }
    }
    pose.largestHalf = 0.0f;
    if (s_bindPoses.size() >= kBindPosesKept)
    {
        VFunc<void(__thiscall *)(void *, int)>(s_mdlCache, kMdlRelease)(s_mdlCache, s_bindPoses.front().handle);
        s_bindPoses.pop_front();
    }
    s_bindPoses.push_back(std::move(pose));
    return &s_bindPoses.back();
}

const float *BindBonesOf(const char *gunPath, const uint8_t *&hdr, const char *&why)
{
    BindPose *pose = BindPoseOf(gunPath, hdr, why);
    return pose ? pose->bones.data() : nullptr;
}

// The gun the local player holds (its first-person model), or empty.
bool GunInHand(const char *gunPath)
{
    if (s_viewmodels.empty())
    {
        return false;
    }
    void *viewmodel = EntityFromHandle(s_viewmodels[0].viewmodel);
    const char *gunModel = viewmodel ? EntityModelName(viewmodel) : nullptr;
    if (!gunModel)
    {
        return false;
    }
    char inHand[300];
    ModelPathOf(gunModel, inHand, sizeof(inHand));
    return _stricmp(inHand, gunPath) == 0;
}

// One step of the queue: at most one model made. On the game's thread (Update).
//
// Each job also leaves its spot worked out (WrapFor: where the sticker meets
// the gun, its shading, the gun's normals under it) and its model's shading
// texture loaded, because first person needs those too the first time it
// draws the sticker, model or not -- and a model kept from an earlier session
// comes with neither. Nothing here touches the gun's vertex data
// (s_leaveNormals): the normals are written when first person places it.
void PrewarmStep()
{
    if (!s_genModels || s_genOff || !s_mdlCache || !s_vtStickerGeometry)
    {
        return;
    }
    const Clock::time_point now = Clock::now();
    if (now < s_nextPrewarm || !LevelLoaded() || s_levelChanging)
    {
        return;
    }
    // Not while a round is live: every step here is a few ms on this thread
    // (the spot, the model registered and loaded, its shading texture), which
    // is a hitch felt mid-round. Warmup, freeze time and the end of a round
    // are when it is done; a sticker whose model is not made yet is a decal
    // meanwhile, as always. (24 Oct 2026)
    if (ClientWinChance::RoundLive())
    {
        return;
    }
    PrewarmItem item;
    {
        // never waits on the GC's thread filling the queue
        std::unique_lock<std::mutex> lock(s_prewarmLock, std::try_to_lock);
        if (!lock.owns_lock() || s_prewarm.empty())
        {
            return;
        }
        item = std::move(s_prewarm.front());
        s_prewarm.pop_front();
    }
    s_nextPrewarm = now + kPrewarmGap;
    bool requeued = false;
    auto later = [&item, &requeued, now]() {
        // not yet (the spot's shading or a patch model is still coming): to
        // the back of the queue, so the rest go on meanwhile
        if (++item.tries < kPrewarmTries)
        {
            std::lock_guard<std::mutex> lock(s_prewarmLock);
            s_prewarm.push_back(std::move(item));
            requeued = true;
        }
        else
        {
            s_prewarmFailed++;
        }
        s_nextPrewarm = now + kPrewarmWait;
    };
    // the job is done with (made, had, or given up): it may be queued again
    struct Done
    {
        PrewarmItem &item;
        bool &requeued;
        ~Done()
        {
            if (!requeued)
            {
                std::lock_guard<std::mutex> lock(s_prewarmLock);
                s_prewarmQueued.erase(PrewarmKey(item.job));
            }
        }
    } done{ item, requeued };

    const ClientStickers::PrewarmJob &job = item.job;
    const int slot = static_cast<int>(job.slot);
    if (slot < 0 || slot >= kSlots || job.gunModel.empty() || job.geometry[slot].empty())
    {
        return;
    }
    Placement placement;
    placement.set = true;
    placement.across = job.value.across;
    placement.up = job.value.up;
    placement.rotate = job.value.rotate;
    placement.size = job.value.size;
    char gunPath[300];
    ModelPathOf(job.gunModel.c_str(), gunPath, sizeof(gunPath));

    const char *why = "";
    const uint8_t *hdr = nullptr;
    BindPose *pose = BindPoseOf(gunPath, hdr, why);
    if (!pose)
    {
        if (s_log)
        {
            Platform::Print("stickers: ahead of time: %s slot %d: %s\n", gunPath, slot + 1, why);
        }
        s_prewarmFailed++;
        return;
    }
    const float *bones = pose->bones.data();
    StockFrame frame;
    if (!StockFrameOf(nullptr, job.geometry[slot].c_str(), frame, why, hdr, bones))
    {
        later(); // its patch model may still be loading
        return;
    }
    // the gun's largest stock sticker, as LargestStockHalf works it out --
    // from every slot's patch, or the size could come out smaller than first
    // person's and the model made for it would be kept (21 Oct 2026 review)
    if (pose->largestHalf <= 0.0f)
    {
        float largest = 0.0f;
        bool all = true;
        for (int s = 0; s < kSlots; s++)
        {
            if (job.geometry[s].empty())
            {
                continue;
            }
            StockFrame other;
            const char *otherWhy = "";
            if (StockFrameOf(nullptr, job.geometry[s].c_str(), other, otherWhy, hdr, bones))
            {
                largest = other.half > largest ? other.half : largest;
            }
            else
            {
                all = false;
            }
        }
        if (!all || largest <= 0.0f)
        {
            later();
            return;
        }
        pose->largestHalf = largest;
    }
    const float size = PlacedHalf(frame, placement, pose->largestHalf);

    // the spot: worked out here unless it already is (WrapFor queues the
    // shading for the worker, and is asked again once that is in)
    AoCacheKey probe = {};
    snprintf(probe.model, sizeof(probe.model), "%s", gunPath);
    probe.body = 0;
    probe.slot = slot;
    probe.across = placement.across;
    probe.up = placement.up;
    probe.rotate = placement.rotate;
    probe.size = std::round(size * 1000.0f) / 1000.0f;
    const bool spotsWanted = s_snap && s_tight;
    const bool newSpot = spotsWanted && !FindSpot(probe);
    s_leaveNormals = true;
    const Wrap wrap = WrapFor(frame, placement, size, gunPath, 0, &MenuBone, const_cast<float *>(bones), slot);
    s_leaveNormals = false;
    const Spot *spot = spotsWanted ? FindSpot(wrap.key) : nullptr;
    if (spotsWanted && !spot)
    {
        // the gun's mesh could not be read (WrapFor says why in the log):
        // not tried again, every try would read it afresh
        s_prewarmFailed++;
        if (s_log)
        {
            Platform::Print("stickers: ahead of time: %s slot %d: the spot could not be worked out\n", gunPath, slot + 1);
        }
        return;
    }
    if (newSpot && !GunInHand(gunPath) && s_aheadSpots.size() < 1024)
    {
        s_aheadSpots.push_back(wrap.key); // its shading coming in redoes nothing (CollectBakes)
    }
    if (spot && spot->pending)
    {
        later(); // the worker is still working the spot out
        return;
    }

    // the model: made unless it is already (this session, or kept on disk)
    const GeneratedModel *had = GeneratedFor(gunPath, 0, slot, placement);
    if (!had)
    {
        had = FindGenerated(wrap.key);
    }
    if (had)
    {
        GeneratedAoTexture(had->path); // its shading texture, loaded now
        // A model kept from an earlier session is registered with the engine
        // in the menus, and a map loading drops it again (16 Oct 2026), so
        // until now it was asked for again only at the gun's first deploy --
        // the model loaded right then, mid-round, and the game's patch drawn
        // until it was. Asked for here instead, ahead of time. (24 Oct 2026)
        int type = -1;
        if (!GeneratedModelReady(had->modelIndex, type))
        {
            NudgeGeneratedModel(*const_cast<GeneratedModel *>(had));
            s_prewarmNudged++;
        }
        s_prewarmKnown++;
        return;
    }
    for (const AoCacheKey &failed : s_generationFailed)
    {
        if (memcmp(&failed, &wrap.key, sizeof(failed)) == 0)
        {
            return;
        }
    }
    // the model itself is made off the game's thread (GenWorker) and
    // counted when it is in (CollectGenerated)
    const char *genWhy = "";
    if (!GeneratePatchModel(wrap, placement, size, 0, &MenuBone, const_cast<float *>(bones), spot ? &spot->normals : nullptr,
            genWhy, GenFor::Ahead))
    {
        // (not s_genOff: one gun that will not take a model is no reason to
        // stop making the rest; first person decides that for itself)
        s_prewarmFailed++;
        Platform::Print("stickers: ahead of time: %s slot %d: no model: %s\n", gunPath, slot + 1, genWhy);
        return;
    }
}

// Models the worker has made, into the engine (FinishGenerated), on the game's
// thread every frame; and what each was made for told.
void CollectGenerated()
{
    // one a frame: each is a mount and a model load, a few ms, and seven
    // made in the same moment had all of them land on one frame (21 Oct 2026)
    //
    // A model made ahead of time (GenFor::Ahead) is not taken while a round
    // is live (see PrewarmStep): it waits, made, for a quiet moment. One
    // wanted now -- the gun in hand, the apply view -- is taken at once, ahead
    // of any waiting, and so is one made ahead of time for the gun in hand
    // (first person found it on its way and waits for it). (24 Oct 2026)
    if (s_levelChanging && LevelLoaded())
    {
        return; // into the engine once the new map is in (ReleaseGeneratedRefs); in the menus as before
    }
    const bool roundLive = ClientWinChance::RoundLive();
    char inHand[300] = {};
    if (roundLive && !s_viewmodels.empty())
    {
        void *viewmodel = EntityFromHandle(s_viewmodels[0].viewmodel);
        const char *gunModel = viewmodel ? EntityModelName(viewmodel) : nullptr;
        if (gunModel)
        {
            ModelPathOf(gunModel, inHand, sizeof(inHand));
        }
    }
    std::vector<std::unique_ptr<GenJob>> done;
    AcquireSRWLockExclusive(&s_genLock);
    for (size_t i = 0; i < s_genDone.size(); i++)
    {
        if (roundLive && s_genDone[i]->origin == GenFor::Ahead
            && !(inHand[0] && _stricmp(inHand, s_genDone[i]->key.model) == 0))
        {
            continue;
        }
        done.push_back(std::move(s_genDone[i]));
        s_genDone.erase(s_genDone.begin() + static_cast<ptrdiff_t>(i));
        break;
    }
    ReleaseSRWLockExclusive(&s_genLock);
    for (std::unique_ptr<GenJob> &job : done)
    {
        for (size_t i = 0; i < s_genPending.size(); i++)
        {
            if (memcmp(&s_genPending[i], &job->key, sizeof(job->key)) == 0)
            {
                s_genPending.erase(s_genPending.begin() + static_cast<ptrdiff_t>(i));
                break;
            }
        }
        if (job->gunHandle != 0xFFFF && s_mdlCache)
        {
            VFunc<void(__thiscall *)(void *, int)>(s_mdlCache, kMdlRelease)(s_mdlCache, job->gunHandle);
            job->gunHandle = 0xFFFF;
        }
        const int slot = job->key.slot;
        const bool handOffBefore = s_handOffWanted;
        const char *why = job->why.c_str();
        const Clock::time_point finishing = Clock::now();
        const bool ok = job->built && FinishGenerated(*job, why);
        if (!ok)
        {
            if (job->spotOnly)
            {
                s_generationFailed.push_back(job->key); // this spot only
            }
            switch (job->origin)
            {
            case GenFor::Ahead:
                // (not s_genOff, as above)
                s_prewarmFailed++;
                Platform::Print("stickers: ahead of time: %s slot %d: no model: %s\n", job->key.model, slot + 1, why);
                break;
            case GenFor::ApplyView:
                Platform::Print("stickers: inspect slot %d: no model generated: %s; %s\n", slot + 1, why,
                    job->spotOnly ? "a decal for this one" : "none more this session");
                s_genOff = !job->spotOnly;
                break;
            case GenFor::FirstPerson:
                Platform::Print("stickers: slot %d: no model generated: %s; %s\n", slot + 1, why,
                    job->spotOnly ? "a decal for this one" : "none more this session");
                s_genOff = !job->spotOnly;
                break;
            }
            continue;
        }
        switch (job->origin)
        {
        case GenFor::Ahead:
        {
            s_prewarmMade++;
            if (const GeneratedModel *made = FindGenerated(job->key))
            {
                GeneratedAoTexture(made->path);
            }
            // made for a gun nobody here holds: there is no sticker on screen to
            // hand over to it (a hand-over rebuilds the gun in hand's stickers)
            if (!handOffBefore && !GunInHand(job->key.model))
            {
                s_handOffWanted = false;
            }
            if (s_log)
            {
                size_t left = 0;
                {
                    std::lock_guard<std::mutex> lock(s_prewarmLock);
                    left = s_prewarm.size();
                }
                Platform::Print("stickers: ahead of time: %s slot %d made in %.1f ms off the game's thread, %.1f ms on "
                                "it (%d made, %d had (%d of them asked of the engine again), %d failed, %u to go)\n",
                    job->key.model, slot + 1, job->buildMs, MsSince(finishing), s_prewarmMade, s_prewarmKnown,
                    s_prewarmNudged, s_prewarmFailed, static_cast<unsigned>(left));
            }
            break;
        }
        case GenFor::ApplyView:
            s_inspectDirty = true; // the apply view drawn again, now with it
            break;
        case GenFor::FirstPerson:
            break;
        }
    }
}

