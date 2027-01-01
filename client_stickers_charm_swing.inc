// Part of client_stickers.cpp: Charms swing, in first person
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// --- charms swing (6 Dec 2026) ---------------------------------------------------------
//
// "need to have the same physics they do in cs2 when ur playing without a big
// performance impact". A CS2 charm hangs from its loop and swings as the gun
// moves: turning, strafing, the gun's own animations, and it settles back
// down under gravity. Here each part's model has a second bone, the swing bone
// (RunCharmJob): it hangs from the gun bone the charm is on, at the loop, and
// every vertex is on it. The game bone-merges the gun bone onto the gun as
// before and places the swing bone where the model's own pose puts it under
// that bone; that pose is the bone's pos and quat in the loaded model, which
// the game reads every time it sets the bones up (InitPose). So once a frame,
// before the first part is drawn, the charm is moved on as a pendulum and the
// new turn is written into each part's swing bone. That is one bone read from
// the gun, a few dozen sums and three small writes a frame: no measurable cost.
//
// The pendulum: a point at the charm's centre of mass, the loop's distance
// below it, moved by gravity and kept that far from the loop (Verlet, in steps
// of at most 1/120 s, the loop moved smoothly between frames so a fast turn
// does not jerk it). It may not swing into the gun (it stays out from the
// surface it hangs from) nor more than 75 degrees off its rest.

struct CharmSwingModel
{
    char path[128];
    uint16_t handle = 0xFFFF; // the model cache's, a reference held while the charm is on
};

struct CharmSwingState
{
    uint32_t viewmodel = 0xFFFFFFFF;
    std::vector<CharmSwingModel> models;
    Vec rest = { 0.0f, 0.0f, -1.0f }; // towards the centre of mass, in the charm's own frame
    float length = 1.0f;
    float restPos[3] = {};
    float restRot[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 }; // the swing bone's turn under the gun bone at rest
    bool haveRest = false;
    int gunBone = -2; // the viewmodel's bone it hangs from (-2 not looked up, -1 none)
    bool started = false;
    Vec bob = {}, prevBob = {}, pivot = {};
    float lastTime = 0.0f;
    int frame = -1;
    float quat[4] = { 0, 0, 0, 1 };
    float euler[3] = {};
};
CharmSwingState s_charmSwingState;

void CharmSwingClear()
{
    for (CharmSwingModel &model : s_charmSwingState.models)
    {
        if (model.handle != 0xFFFF && s_mdlCache)
        {
            VFunc<void(__thiscall *)(void *, uint16_t)>(s_mdlCache, kMdlRelease)(s_mdlCache, model.handle);
        }
    }
    s_charmSwingState = CharmSwingState{};
    s_charmSwingActive = false;
}

// The charm on the gun in hand now: its parts' models and where its weight hangs.
void CharmSwingSet(void *viewmodel, const std::shared_ptr<const CharmMesh> &mesh, char (*paths)[128], int count)
{
    if (!s_charmSwing || !viewmodel || !mesh || count <= 0 || !s_mdlCache || !s_getBoneTransform || !s_lookupBone)
    {
        if (s_charmSwingActive)
        {
            CharmSwingClear();
        }
        return;
    }
    CharmSwingState &state = s_charmSwingState;
    const uint32_t handle = HandleOf(viewmodel);
    bool same = state.viewmodel == handle && static_cast<int>(state.models.size()) == count;
    for (int i = 0; same && i < count; i++)
    {
        same = _stricmp(state.models[static_cast<size_t>(i)].path, paths[i]) == 0;
    }
    if (same)
    {
        return;
    }
    CharmSwingClear();
    state.viewmodel = handle;
    for (int i = 0; i < count; i++)
    {
        CharmSwingModel model;
        snprintf(model.path, sizeof(model.path), "%s", paths[i]);
        model.handle = VFunc<uint16_t(__thiscall *)(void *, const char *)>(s_mdlCache, kMdlFind)(s_mdlCache, model.path);
        state.models.push_back(model);
    }
    // the centre of mass, from every part's vertices
    Vec sum = {};
    size_t n = 0;
    for (const CharmPart &part : mesh->parts)
    {
        for (const Vec &v : part.pos)
        {
            sum = Add(sum, v);
            n++;
        }
    }
    const Vec centre = n ? Scale(sum, 1.0f / static_cast<float>(n)) : Vec{ 0.0f, 0.0f, -1.0f };
    state.length = sqrtf(Dot(centre, centre));
    if (state.length < 0.3f)
    {
        state.length = 0.3f;
    }
    state.rest = centre;
    if (!Normalize(state.rest))
    {
        state.rest = { 0.0f, 0.0f, -1.0f };
    }
    s_charmSwingActive = true;
}

// A model's swing bone record (its second bone), or null.
uint8_t *CharmSwingBone(uint16_t handle, const char **gunBoneName)
{
    if (handle == 0xFFFF)
    {
        return nullptr;
    }
    uint8_t *hdr = VFunc<uint8_t *(__thiscall *)(void *, int)>(s_mdlCache, kMdlStudioHdr)(s_mdlCache, handle);
    if (!hdr || !Readable(hdr, 0xA4) || Read<int>(hdr, 0x9C) != 2)
    {
        return nullptr;
    }
    uint8_t *bones = hdr + Read<int>(hdr, 0xA0);
    if (!Readable(bones, 2 * 216))
    {
        return nullptr;
    }
    uint8_t *swing = bones + 216;
    if (Read<int>(swing, 4) != 0)
    {
        return nullptr; // not ours: the swing bone hangs from bone 0
    }
    if (gunBoneName)
    {
        *gunBoneName = reinterpret_cast<const char *>(bones + Read<int>(bones, 0));
    }
    return swing;
}

void QuaternionToMatrix3(const float *q, float *m)
{
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    m[0] = 1 - 2 * (y * y + z * z); m[1] = 2 * (x * y - z * w); m[2] = 2 * (x * z + y * w);
    m[3] = 2 * (x * y + z * w); m[4] = 1 - 2 * (x * x + z * z); m[5] = 2 * (y * z - x * w);
    m[6] = 2 * (x * z - y * w); m[7] = 2 * (y * z + x * w); m[8] = 1 - 2 * (x * x + y * y);
}

// Once a frame: the pendulum moved on, from the gun bone as the gun is now.
void CharmSwingStep()
{
    CharmSwingState &state = s_charmSwingState;
    void *viewmodel = EntityFromHandle(state.viewmodel);
    if (!viewmodel || state.models.empty())
    {
        return;
    }
    if (!state.haveRest)
    {
        const char *gunBoneName = nullptr;
        uint8_t *swing = CharmSwingBone(state.models.front().handle, &gunBoneName);
        if (!swing || !gunBoneName || !Readable(gunBoneName, 2))
        {
            return; // not loaded yet
        }
        float q[4];
        for (int k = 0; k < 3; k++)
        {
            state.restPos[k] = Read<float>(swing, 32 + k * 4);
        }
        for (int k = 0; k < 4; k++)
        {
            q[k] = Read<float>(swing, 44 + k * 4);
        }
        QuaternionToMatrix3(q, state.restRot);
        state.gunBone = s_lookupBone(viewmodel, nullptr, gunBoneName);
        state.haveRest = true;
    }
    if (state.gunBone < 0)
    {
        return;
    }
    float m[12];
    s_getBoneTransform(viewmodel, nullptr, state.gunBone, m);
    if (MatrixMirrored(m))
    {
        return; // a left-handed gun: left hanging still
    }
    // the loop and the charm's rest frame, as the gun is now
    const float *p = state.restPos;
    const Vec pivot = { m[0] * p[0] + m[1] * p[1] + m[2] * p[2] + m[3], m[4] * p[0] + m[5] * p[1] + m[6] * p[2] + m[7],
                        m[8] * p[0] + m[9] * p[1] + m[10] * p[2] + m[11] };
    float frame[9]; // world from the charm's own frame: the gun bone's turn times the rest turn
    for (int r = 0; r < 3; r++)
    {
        for (int c = 0; c < 3; c++)
        {
            frame[r * 3 + c] = m[r * 4] * state.restRot[c] + m[r * 4 + 1] * state.restRot[3 + c] + m[r * 4 + 2] * state.restRot[6 + c];
        }
    }
    auto toWorld = [&](Vec v) {
        return Vec{ frame[0] * v.x + frame[1] * v.y + frame[2] * v.z, frame[3] * v.x + frame[4] * v.y + frame[5] * v.z,
                    frame[6] * v.x + frame[7] * v.y + frame[8] * v.z };
    };
    auto toLocal = [&](Vec v) {
        return Vec{ frame[0] * v.x + frame[3] * v.y + frame[6] * v.z, frame[1] * v.x + frame[4] * v.y + frame[7] * v.z,
                    frame[2] * v.x + frame[5] * v.y + frame[8] * v.z };
    };
    const float now = s_globalsPointer && *s_globalsPointer ? Read<float>(*s_globalsPointer, 0) : 0.0f; // realtime
    float dt = now - state.lastTime;
    state.lastTime = now;
    const Vec jump = Sub(pivot, state.pivot);
    if (!state.started || dt <= 0.0f || dt > 0.25f || Dot(jump, jump) > 40.0f * 40.0f)
    {
        state.bob = state.prevBob = Add(pivot, Scale(toWorld(state.rest), state.length));
        state.pivot = pivot;
        state.started = true;
        dt = 0.0f;
    }
    // CS2's charms: a real pendulum a couple of inches long, settling in about a second
    constexpr float kGravity = 386.0f;    // units (inches) per second squared
    constexpr float kDamping = 2.6f;      // per second
    constexpr float kMaxSwing = 1.309f;   // 75 degrees off its rest
    constexpr float kTowardsGun = -0.08f; // how far it may lean back towards the gun (the charm's own y)
    Vec dir = {};
    const int steps = dt > 0.0f ? (dt * 120.0f > 1.0f ? static_cast<int>(dt * 120.0f) + 1 : 1) : 0;
    const float h = steps ? dt / static_cast<float>(steps) : 0.0f;
    const float keep = steps ? std::exp(-kDamping * h) : 1.0f;
    for (int i = 1; i <= steps; i++)
    {
        const float t = static_cast<float>(i) / static_cast<float>(steps);
        const Vec at = Add(state.pivot, Scale(jump, t));
        const Vec velocity = Scale(Sub(state.bob, state.prevBob), keep);
        state.prevBob = state.bob;
        state.bob = Add(Add(state.bob, velocity), Vec{ 0.0f, 0.0f, -kGravity * h * h });
        // held at its length, inside its limits
        Vec local = toLocal(Sub(state.bob, at));
        if (!Normalize(local))
        {
            local = state.rest;
        }
        if (local.y < kTowardsGun)
        {
            local.y = kTowardsGun;
            Normalize(local);
        }
        const float cosine = Dot(local, state.rest);
        if (cosine < std::cos(kMaxSwing))
        {
            // pulled back onto the cone round its rest
            Vec side = Sub(local, Scale(state.rest, cosine));
            if (!Normalize(side))
            {
                side = { 1.0f, 0.0f, 0.0f };
            }
            local = Add(Scale(state.rest, std::cos(kMaxSwing)), Scale(side, std::sin(kMaxSwing)));
        }
        state.bob = Add(at, Scale(toWorld(local), state.length));
    }
    state.pivot = pivot;
    dir = toLocal(Sub(state.bob, pivot));
    if (!Normalize(dir))
    {
        dir = state.rest;
    }
    // the turn that takes the rest direction to where it hangs now (in the charm's frame), after the rest turn
    float swing[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
    Vec axis = Cross(state.rest, dir);
    const float sine = sqrtf(Dot(axis, axis));
    const float cosine = Dot(state.rest, dir);
    if (sine > 1.0e-5f)
    {
        axis = Scale(axis, 1.0f / sine);
        const float c = cosine, s1 = sine, v = 1.0f - c;
        swing[0] = c + axis.x * axis.x * v;          swing[1] = axis.x * axis.y * v - axis.z * s1; swing[2] = axis.x * axis.z * v + axis.y * s1;
        swing[3] = axis.y * axis.x * v + axis.z * s1; swing[4] = c + axis.y * axis.y * v;          swing[5] = axis.y * axis.z * v - axis.x * s1;
        swing[6] = axis.z * axis.x * v - axis.y * s1; swing[7] = axis.z * axis.y * v + axis.x * s1; swing[8] = c + axis.z * axis.z * v;
    }
    float local[12] = {};
    for (int r = 0; r < 3; r++)
    {
        for (int c = 0; c < 3; c++)
        {
            local[r * 4 + c] = state.restRot[r * 3] * swing[c] + state.restRot[r * 3 + 1] * swing[3 + c] + state.restRot[r * 3 + 2] * swing[6 + c];
        }
        local[r * 4 + 3] = state.restPos[r];
    }
    MatrixToQuaternion(local, state.quat);
    MatrixToRadianEuler(local, state.euler);
}

// Before a sticker model is drawn: if it is a part of the charm on the gun in
// hand, the pendulum is moved on (once a frame) and its swing bone turned.
void CharmSwingBeforeDraw(void *addon)
{
    CharmSwingState &state = s_charmSwingState;
    const char *name = EntityModelName(addon);
    if (!name)
    {
        return;
    }
    CharmSwingModel *mine = nullptr;
    for (CharmSwingModel &model : state.models)
    {
        if (_stricmp(model.path, name) == 0)
        {
            mine = &model;
            break;
        }
    }
    if (!mine)
    {
        return;
    }
    const int frame = RenderFrameCount();
    if (frame != state.frame)
    {
        state.frame = frame;
        CharmSwingStep();
    }
    if (!state.haveRest)
    {
        return;
    }
    uint8_t *swing = CharmSwingBone(mine->handle, nullptr);
    if (!swing || !Writable(swing + 44, 28))
    {
        return;
    }
    memcpy(swing + 44, state.quat, sizeof(state.quat));
    memcpy(swing + 60, state.euler, sizeof(state.euler));
}

