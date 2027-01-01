// Part of client_stickers.cpp: The slow part of wrapping a sticker, done off the game's thread, and WrapFor
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// --- the slow part, off the game's thread (14 Oct 2026) ----------------------
//
// Baking a sticker's shading is 35 ms and smoothing the normals under it up
// to 10 ms, which froze the game for a third of a second the first time a gun
// with ten stickers came out, and made dragging a sticker in the apply view
// stutter. Both only read the gun's mesh (shared, never written once loaded)
// and a few numbers, so a worker thread does them: the sticker is placed at
// once, flat and with the gun's own normals, its Spot marked pending, and
// when the worker is done (CollectBakes, every frame) the Spot is filled in
// and the gun's stickers are placed again from it, which is cheap.
struct BakeJob
{
    AoCacheKey key;
    int slot;
    std::shared_ptr<const GunMesh> mesh;
    Vec start, out, up;
    float size;
    bool wantAo;
    std::vector<uint8_t> ao;
    std::vector<std::pair<uint32_t, Vec>> normals;
};
SRWLOCK s_bakeLock = SRWLOCK_INIT;
CONDITION_VARIABLE s_bakeWake = CONDITION_VARIABLE_INIT;
std::deque<std::unique_ptr<BakeJob>> s_bakeQueue;      // waiting, oldest first
std::vector<std::unique_ptr<BakeJob>> s_bakeDone;      // finished, for the game's thread
HANDLE s_bakeThread;
bool s_bakeBusy; // the worker holds a job

// Worker thread that works out sticker shading, so the game does not wait.
DWORD WINAPI BakeWorker(void *)
{
    GC_THREAD_NAME("gc.stickers.bake"); // profiling build only
    for (;;)
    {
        std::unique_ptr<BakeJob> job;
        AcquireSRWLockExclusive(&s_bakeLock);
        while (s_bakeQueue.empty())
        {
            SleepConditionVariableSRW(&s_bakeWake, &s_bakeLock, INFINITE, 0);
        }
        job = std::move(s_bakeQueue.front());
        s_bakeQueue.pop_front();
        s_bakeBusy = true;
        ReleaseSRWLockExclusive(&s_bakeLock);

        if (job->wantAo && !BakeStickerAo(*job->mesh, job->start, job->out, job->up, job->size, job->ao))
        {
            job->ao.clear();
        }
        SmoothedNormalsUnder(*job->mesh, job->start, job->out, job->up, job->size, job->normals);

        AcquireSRWLockExclusive(&s_bakeLock);
        s_bakeDone.push_back(std::move(job));
        s_bakeBusy = false;
        ReleaseSRWLockExclusive(&s_bakeLock);
    }
}

// Hands the worker a spot to finish. A spot still waiting for the same slot
// on the same gun (the sticker dragged on since) is dropped, and forgotten,
// so a drag never queues more than one.
void QueueBake(std::unique_ptr<BakeJob> job)
{
    AcquireSRWLockExclusive(&s_bakeLock);
    for (size_t i = 0; i < s_bakeQueue.size();)
    {
        const AoCacheKey &other = s_bakeQueue[i]->key;
        if (other.slot == job->key.slot && other.body == job->key.body && strcmp(other.model, job->key.model) == 0)
        {
            for (size_t k = 0; k < s_spots.size(); k++)
            {
                if (memcmp(&s_spots[k].key, &other, sizeof(other)) == 0)
                {
                    s_spots.erase(s_spots.begin() + static_cast<ptrdiff_t>(k));
                    break;
                }
            }
            s_bakeQueue.erase(s_bakeQueue.begin() + static_cast<ptrdiff_t>(i));
            continue;
        }
        i++;
    }
    s_bakeQueue.push_back(std::move(job));
    if (!s_bakeThread)
    {
        s_bakeThread = CreateThread(nullptr, 0, &BakeWorker, nullptr, 0, nullptr);
        if (!s_bakeThread)
        {
            Platform::Print("stickers: no worker thread (error %lu): shading is worked out as the gun is drawn\n",
                static_cast<unsigned long>(GetLastError()));
        }
    }
    ReleaseSRWLockExclusive(&s_bakeLock);
    WakeConditionVariable(&s_bakeWake);
}

// Finished jobs into their spots. How many spots were filled in.
// Spots worked out ahead of time for a gun not in hand (PrewarmStep): their
// shading coming in redraws nothing.
std::vector<AoCacheKey> s_aheadSpots;
bool GunInHand(const char *gunPath);

// Takes finished shading from the worker and uses it.
int CollectBakes()
{
    GC_ZONE("gc.stickers.CollectBakes"); // profiling build only
    std::vector<std::unique_ptr<BakeJob>> done;
    AcquireSRWLockExclusive(&s_bakeLock);
    done.swap(s_bakeDone);
    ReleaseSRWLockExclusive(&s_bakeLock);
    int filled = 0;
    for (std::unique_ptr<BakeJob> &job : done)
    {
        for (Spot &spot : s_spots)
        {
            if (spot.pending && memcmp(&spot.key, &job->key, sizeof(job->key)) == 0)
            {
                spot.ao = std::move(job->ao);
                spot.indices = static_cast<int>(job->normals.size()) * 6;
                spot.normals = std::move(job->normals);
                spot.pending = false;
                bool ahead = false;
                for (size_t i = 0; i < s_aheadSpots.size(); i++)
                {
                    if (memcmp(&s_aheadSpots[i], &spot.key, sizeof(spot.key)) == 0)
                    {
                        s_aheadSpots.erase(s_aheadSpots.begin() + static_cast<std::ptrdiff_t>(i));
                        ahead = !GunInHand(spot.key.model);
                        break;
                    }
                }
                filled += ahead ? 0 : 1;
                break;
            }
        }
    }
    return filled;
}

Wrap WrapFor(const StockFrame &frame, const Placement &placement, float size, const char *gunModel, int body,
    GunBoneFn boneOf, void *context, int slot)
{
    // right = up x out, as the engine lays the decal's texture out
    const Vec across = Cross(frame.up, frame.out);
    Wrap wrap = {};
    wrap.centre = Add(frame.centre, Add(Scale(across, placement.across), Scale(frame.up, placement.up)));
    wrap.out = frame.out;

    ApplyLift();

    // the spot, if it was worked out before: the surface under the patch
    // moves with the patch, so everything found then still holds
    AoCacheKey key = {};
    if (gunModel)
    {
        char path[300];
        ModelPathOf(gunModel, path, sizeof(path));
        snprintf(key.model, sizeof(key.model), "%s", path);
    }
    key.body = body;
    key.slot = slot;
    key.across = placement.across;
    key.up = placement.up;
    key.rotate = placement.rotate;
    key.size = std::round(size * 1000.0f) / 1000.0f;
    wrap.key = key;
    const bool wanted = s_snap && s_tight && gunModel;
    auto fromFrame = [&](Vec local) {
        return Add(Add(Scale(across, local.x), Scale(frame.up, local.y)), Scale(frame.out, local.z));
    };
    auto toFrame = [&](Vec world) {
        return Vec{ Dot(world, across), Dot(world, frame.up), Dot(world, frame.out) };
    };
    const Spot *kept = wanted ? FindSpot(key) : nullptr;
    if (kept)
    {
        wrap.centre = Add(frame.centre, fromFrame(kept->centre));
        wrap.out = fromFrame(kept->out);
        wrap.up = fromFrame(kept->up);
        wrap.snapped = kept->snapped;
        wrap.start = Add(wrap.centre, Scale(wrap.out, wrap.snapped ? 0.0f : (s_tight ? TightOffset(size) : 2.0f)));
        wrap.delta = Scale(wrap.out, -4.0f);
        wrap.ao = kept->ao;
        wrap.indices = kept->indices;
        const uint8_t *vertexBase = nullptr;
        if (VertexDataOf(key.model, vertexBase) && Readable(vertexBase, kept->vertexBytes))
        {
            ApplyNormals(key.model, vertexBase, kept->vertexBytes, slot, kept->normals,
                kept->pending ? "still being worked out" : "kept");
        }
        else if (s_log)
        {
            Platform::Print("stickers: slot %d: the gun's vertices are not loaded, normals left alone\n", slot);
        }
        return wrap;
    }

    SurfacePoint surface;
    const char *why = "off";
    std::shared_ptr<const GunMesh> mesh;
    const Clock::time_point loading = Clock::now();
    const bool meshOk = wanted && LoadGunMesh(gunModel, body, boneOf, context, mesh, why) && mesh;
    const double loadMs = MsSince(loading);
    const char *loaded = why;
    const Clock::time_point tracing = Clock::now();
    if (meshOk && SurfaceUnder(*mesh, wrap.centre, frame.out, size, surface, why))
    {
        wrap.centre = surface.point;
        wrap.out = surface.normal;
        wrap.snapped = true;
    }
    else if (s_snap && s_tight && s_logAll)
    {
        Platform::Print("stickers: slot %d: stays on its patch's plane (%s)\n", slot, why);
    }
    const double traceMs = MsSince(tracing);

    // the patch's up, laid onto the surface, then turned
    Vec up = Add(frame.up, Scale(wrap.out, -Dot(frame.up, wrap.out)));
    if (!Normalize(up))
    {
        up = frame.up;
    }
    const Vec side = Cross(up, wrap.out);
    const float radians = placement.rotate * 3.14159265f / 180.0f;
    wrap.up = Add(Scale(up, std::cos(radians)), Scale(side, std::sin(radians)));

    wrap.start = Add(wrap.centre, Scale(wrap.out, wrap.snapped ? 0.0f : (s_tight ? TightOffset(size) : 2.0f)));
    wrap.delta = Scale(wrap.out, -4.0f);

    // its shading and the normals under it: the worker's (the spot is placed
    // flat meanwhile, and again once they are in)
    if (meshOk)
    {
        Spot &spot = NewSpot(key);
        spot.centre = toFrame(Sub(wrap.centre, frame.centre));
        spot.out = toFrame(wrap.out);
        spot.up = toFrame(wrap.up);
        spot.snapped = wrap.snapped;
        spot.pending = true;
        spot.indices = static_cast<int>(6.0f * 400.0f * size * size); // about: 6 per vertex under it
        spot.vertexBytes = mesh->vertexBytes;
        wrap.indices = spot.indices;

        // the slot's earlier normals go back now (it moved)
        ApplyNormals(mesh->path, mesh->vertexBase, mesh->vertexBytes, slot, {}, "being worked out");

        std::unique_ptr<BakeJob> job(new BakeJob{});
        job->key = key;
        job->slot = slot;
        job->mesh = mesh;
        job->start = wrap.start;
        job->out = wrap.out;
        job->up = wrap.up;
        job->size = size;
        job->wantAo = s_aoFlat && !s_aoFlatOnly;
        QueueBake(std::move(job));
    }
    if (s_logAll && wanted)
    {
        Platform::Print("stickers: slot %d: worked out: gun %s in %.1f ms, surface %.1f ms; shading and normals to come\n",
            slot, loaded, loadMs, traceMs);
    }
    return wrap;
}

// The viewmodels' stickers placed again on their next frame, from what is
// kept (after the worker has filled a spot in).
void ReplaceFirstPerson()
{
    for (VmSeen &seen : s_viewmodels)
    {
        if (seen.instance >= 0)
        {
            seen.instance = 0x10000; // never a model instance: "our decals were gone"
        }
    }
}

// True when this gun in your hands was seen before.
VmSeen *SeenViewmodel(void *viewmodel)
{
    const uint32_t handle = HandleOf(viewmodel);
    for (VmSeen &seen : s_viewmodels)
    {
        if (seen.viewmodel == handle)
        {
            return &seen;
        }
    }

    if (s_viewmodels.size() >= 8)
    {
        return nullptr;
    }

    VmSeen seen = {};
    seen.viewmodel = handle;
    seen.count = -1;
    seen.instance = -1;
    s_viewmodels.push_back(seen);
    return &s_viewmodels.back();
}

bool AnyPlacement()
{
    if (s_all.set)
    {
        return true;
    }
    for (const Placement &placement : s_slot)
    {
        if (placement.set)
        {
            return true;
        }
    }
    return false;
}

extern int s_aoSetTextures, s_aoDownloads;


using FindMaterialFn = void *(__thiscall *)(void *materials, const char *name, const char *group, bool complain,
    const char *prefix);
constexpr uint32_t kFindMaterial = 0x150;        // IMaterialSystem::FindMaterial
constexpr uint32_t kMaterialIsError = 0xA8;      // IMaterial::IsErrorMaterial
extern void *s_materials;        // VMaterialSystem080 (found with the inspect code)


