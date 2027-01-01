// Part of client_stickers.cpp: The swing itself, moved on once a frame
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
struct CharmPendulum
{
    const void *key = nullptr; // the entity, or the held view's root model
    Vec hang = {}, prevHang = {}; // the charm's weight from its loop (world axes)
    Vec loop = {};                // the loop, beside the player, last frame
    Vec loopSpeed = {};           // the loop's smoothed speed beside the player
    Vec loopInRoot = {};          // the loop in the gun model's root bone (which turns with the view), last frame
    bool haveRoot = false;
    Vec clampSide = {};           // the way it was last held at a limit (the gun's own axes)...
    bool haveClampSide = false;   // ...kept while the gun is upside down, so it does not flick from side to side
    Vec origin = {};              // the player's origin (the gun model's) last frame
    Vec speed = {};               // the player's smoothed speed
    float lastTime = 0.0f;
    int frame = -1;
    bool started = false;
    float swing[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
};
CharmPendulum s_charmPendulums[32];

// The swing of the charm whose rest frame in the world is `frame` (columns x, y, z) with its loop at
// `pivot`, on a gun model drawn at `modelOrigin` (null when not known), moved on once a frame. A charm
// hung on the side of a gun is kept from swinging into it (towardsGun); `limits` (null when none) are
// the 24 most swings worked out against the gun's shape.
const float *CharmPendulumStep(const void *key, const float *frame, Vec pivot, const float *modelOrigin, Vec rest,
    float length, bool towardsGun, const float *limits, const float *root, const Vec *body = nullptr, int bodyCount = 0,
    const CharmHands *hands = nullptr)
{
    CharmPendulum *state = nullptr;
    CharmPendulum *oldest = &s_charmPendulums[0];
    for (CharmPendulum &each : s_charmPendulums)
    {
        if (each.key == key)
        {
            state = &each;
            break;
        }
        if (each.frame < oldest->frame)
        {
            oldest = &each;
        }
    }
    if (!state)
    {
        *oldest = CharmPendulum{};
        oldest->key = key;
        state = oldest;
    }
    const int now = RenderFrameCount();
    if (state->frame == now && state->started)
    {
        return state->swing;
    }
    state->frame = now;
    auto toWorld = [&](Vec v) {
        return Vec{ frame[0] * v.x + frame[1] * v.y + frame[2] * v.z, frame[3] * v.x + frame[4] * v.y + frame[5] * v.z,
                    frame[6] * v.x + frame[7] * v.y + frame[8] * v.z };
    };
    auto toLocal = [&](Vec v) {
        return Vec{ frame[0] * v.x + frame[3] * v.y + frame[6] * v.z, frame[1] * v.x + frame[4] * v.y + frame[7] * v.z,
                    frame[2] * v.x + frame[5] * v.y + frame[8] * v.z };
    };
    const Vec origin = modelOrigin && Readable(modelOrigin, 3 * sizeof(float))
        ? Vec{ modelOrigin[0], modelOrigin[1], modelOrigin[2] }
        : Vec{};
    const Vec loop = Sub(pivot, origin);
    const float time = s_globalsPointer && *s_globalsPointer ? Read<float>(*s_globalsPointer, 0) : 0.0f;
    float dt = time - state->lastTime;
    state->lastTime = time;
    const Vec loopMoved = Sub(loop, state->loop);
    const Vec originMoved = Sub(origin, state->origin);
    // The loop as seen from the gun model's root bone, which turns with the view: what the animation moves
    // (the reload, the inspect, the recoil) is told apart from what turning the view moves (7 Dec 2026:
    // "it's now only odd during reloading and big flicks" - a flick swung the gun round the camera, about
    // two feet away, and threw the charm out flat).
    Vec loopInRoot = {};
    const bool haveRoot = root && Readable(root, 12 * sizeof(float));
    if (haveRoot)
    {
        const Vec d = Sub(pivot, Vec{ root[3], root[7], root[11] });
        loopInRoot = { root[0] * d.x + root[4] * d.y + root[8] * d.z, root[1] * d.x + root[5] * d.y + root[9] * d.z,
                       root[2] * d.x + root[6] * d.y + root[10] * d.z };
    }
    const Vec rootMoved = Sub(loopInRoot, state->loopInRoot);
    if (!state->started || dt <= 0.0f || dt > 0.25f || Dot(loopMoved, loopMoved) > 40.0f * 40.0f
        || Dot(originMoved, originMoved) > 64.0f * 64.0f || (haveRoot && state->haveRoot && Dot(rootMoved, rootMoved) > 40.0f * 40.0f))
    {
        // a new gun, a pause, a teleport or a respawn: hung at rest
        state->hang = state->prevHang = Scale(toWorld(rest), length);
        state->loop = loop;
        state->loopSpeed = {};
        state->loopInRoot = loopInRoot;
        state->haveRoot = haveRoot;
        state->origin = origin;
        state->speed = {};
        state->started = true;
        dt = 0.0f;
    }
    constexpr float kGravity = 386.0f;     // the charm's own weight (inches a second squared)
    constexpr float kLoopDamping = 3.2f;   // at the loop: how soon a jiggle dies away
    constexpr float kAir = 0.45f;          // air: about a 16 degree lean back running at full speed
    constexpr float kShareAcross = 0.18f;  // how much of the player speeding up and slowing down reaches it...
    constexpr float kShareUp = 0.5f;       // ...and up and down (the game's gravity is 800: falling, it floats; 0.65 threw it flat)
    constexpr float kSmoothAcross = 0.18f; // the player's speed smoothed over this long (seconds)...
    constexpr float kSmoothUp = 0.1f;      // ...and up and down (a jump starts and lands at once)
    constexpr float kMostPush = 1000.0f;   // the biggest push from the player's change of speed
    // (7 Dec 2026, "in the jump sometimes it floats to the right then completely jumps to the left") the most
    // it may turn in a second, so nothing can snap it across in a frame: 75 degrees takes at least 0.1 s
    constexpr float kMostTurnSpeed = 13.0f;
    constexpr float kShareGun = 0.75f;     // how much of the gun's own movement reaches it (the animation)...
    constexpr float kShareTurn = 0.15f;    // ...and of the gun swung round the camera by turning the view
    constexpr float kSmoothGun = 0.1f;     // the gun's speed smoothed over this long
    constexpr float kMostGunPush = 320.0f; // and the biggest push from it (under one g)
    constexpr float kTowardsGun = -0.08f;
    auto smoothed = [&](Vec before, Vec raw, float across, float up) {
        return Vec{ before.x + (raw.x - before.x) * across, before.y + (raw.y - before.y) * across,
                    before.z + (raw.z - before.z) * up };
    };
    auto capped = [](Vec v, float most) {
        const float size = sqrtf(Dot(v, v));
        return size > most ? Scale(v, most / size) : v;
    };
    const Vec speedBefore = state->speed, loopSpeedBefore = state->loopSpeed;
    Vec speedAfter = speedBefore, loopSpeedAfter = loopSpeedBefore;
    Vec push = {};
    if (dt > 0.0f)
    {
        const float across = 1.0f - std::exp(-dt / kSmoothAcross);
        const float up = 1.0f - std::exp(-dt / kSmoothUp);
        speedAfter = smoothed(speedBefore, Scale(originMoved, 1.0f / dt), across, up);
        const Vec change = capped(Scale(Sub(speedAfter, speedBefore), 1.0f / dt), kMostPush);
        const float gun = 1.0f - std::exp(-dt / kSmoothGun);
        Vec gunSpeed = Scale(loopMoved, 1.0f / dt);
        if (haveRoot && state->haveRoot)
        {
            const Vec a = Scale(rootMoved, 1.0f / dt); // moved by the animation, turned back into the world
            const Vec animated = { root[0] * a.x + root[1] * a.y + root[2] * a.z, root[4] * a.x + root[5] * a.y + root[6] * a.z,
                                   root[8] * a.x + root[9] * a.y + root[10] * a.z };
            gunSpeed = Add(animated, Scale(Sub(gunSpeed, animated), kShareTurn));
        }
        loopSpeedAfter = smoothed(loopSpeedBefore, gunSpeed, gun, gun);
        const Vec gunChange = capped(Scale(Sub(loopSpeedAfter, loopSpeedBefore), 1.0f / dt), kMostGunPush);
        // the push felt by the charm is the other way to each change of speed
        push = { -change.x * kShareAcross - gunChange.x * kShareGun, -change.y * kShareAcross - gunChange.y * kShareGun,
                 -change.z * kShareUp - gunChange.z * kShareGun };
    }
    state->speed = speedAfter;
    state->loopSpeed = loopSpeedAfter;
    state->loopInRoot = loopInRoot;
    state->haveRoot = haveRoot;
    state->origin = origin;
    state->loop = loop;
    const int steps = dt > 0.0f ? (dt * 120.0f > 1.0f ? static_cast<int>(dt * 120.0f) + 1 : 1) : 0;
    const float h = steps ? dt / static_cast<float>(steps) : 0.0f;
    const float keep = steps ? std::exp(-kLoopDamping * h) : 1.0f;
    // Held inside its limits. Pulled almost straight away from its hang (the gun turned upside down in the
    // inspect), which side of the limit it rests on is kept from before: worked out afresh, it flicked from
    // one side to the other every frame with the gun hardly moving (7 Dec 2026).
    auto holdIn = [&](Vec local, bool &held) {
        held = false;
        if (!Normalize(local))
        {
            local = rest;
        }
        if (towardsGun && local.y < kTowardsGun)
        {
            local.y = kTowardsGun;
            Normalize(local);
            held = true;
        }
        const float cosine = Dot(local, rest);
        Vec side = Sub(local, Scale(rest, cosine));
        const float sideSize = sqrtf(Dot(side, side));
        if (cosine < 0.0f && sideSize < 0.45f && state->haveClampSide)
        {
            side = state->clampSide; // nearly straight away from the hang: stay on the side it was on
        }
        else if (!Normalize(side))
        {
            return local;
        }
        const float most = limits ? CharmSwingLimitFor(limits, rest, side) : kSwingMost;
        if (cosine < std::cos(most))
        {
            local = Add(Scale(rest, std::cos(most)), Scale(side, std::sin(most)));
            held = true;
        }
        state->clampSide = side;
        state->haveClampSide = true;
        return local;
    };
    // Kept out of the hands (13 Dec 2026, see CharmHandsFrom): only the rods that could be reached, and
    // never one the loop is in.
    CharmRod nearRods[48];
    int nearCount = 0;
    if (hands && body && bodyCount > 0)
    {
        float reach = 0.0f;
        for (int p = 0; p < bodyCount; p++)
        {
            reach = (std::max)(reach, sqrtf(Dot(body[p], body[p])));
        }
        for (int r = 0; r < hands->count && nearCount < 48; r++)
        {
            Vec at;
            const float d = CharmRodDistance(hands->rods[r], pivot, at);
            if (d < hands->rods[r].radius + 0.15f || d > reach + hands->rods[r].radius + 0.5f)
            {
                continue;
            }
            nearRods[nearCount++] = hands->rods[r];
        }
    }
    constexpr float kHandGap = 0.06f;   // how far off a hand the charm is kept
    constexpr float kMostHandTurn = 0.35f; // the most one push turns it (radians)
    auto outOfHands = [&](Vec local, bool &held) {
        held = false;
        for (int round = 0; round < 6; round++)
        {
            float worst = 0.0f;
            Vec worstPoint = {}, worstAway = {};
            for (int p = 0; p < bodyCount; p++)
            {
                const Vec q = CharmTurnLike(rest, local, body[p]); // the point, swung, in the charm's frame
                const Vec w = Add(pivot, toWorld(q));
                for (int r = 0; r < nearCount; r++)
                {
                    Vec at;
                    const float d = CharmRodDistance(nearRods[r], w, at);
                    const float into = nearRods[r].radius + kHandGap - d;
                    if (into > worst)
                    {
                        Vec away = Sub(w, at);
                        if (!Normalize(away))
                        {
                            continue;
                        }
                        worst = into;
                        worstPoint = q;
                        worstAway = toLocal(away);
                    }
                }
            }
            if (worst <= 0.0f)
            {
                break;
            }
            held = true;
            const float lever = sqrtf(Dot(worstPoint, worstPoint));
            float angle = worst / (lever > 0.3f ? lever : 0.3f);
            angle = angle > kMostHandTurn ? kMostHandTurn : angle;
            Vec axis = Cross(worstPoint, worstAway);
            if (!Normalize(axis))
            {
                break;
            }
            const float c = std::cos(angle), sn = std::sin(angle);
            local = Add(Add(Scale(local, c), Scale(Cross(axis, local), sn)), Scale(axis, Dot(axis, local) * (1.0f - c)));
            if (!Normalize(local))
            {
                local = rest;
                break;
            }
        }
        return local;
    };
    auto holdAll = [&](Vec local, bool &held) {
        Vec v = holdIn(local, held);
        if (nearCount)
        {
            bool pushed = false;
            v = outOfHands(v, pushed);
            if (pushed)
            {
                held = true;
                bool again = false;
                v = holdIn(v, again); // the gun's own limits still come first
            }
        }
        return v;
    };
    for (int i = 1; i <= steps; i++)
    {
        const float part = static_cast<float>(i) / static_cast<float>(steps);
        const Vec through = Add(Add(speedBefore, Scale(Sub(speedAfter, speedBefore), part)),
            Add(loopSpeedBefore, Scale(Sub(loopSpeedAfter, loopSpeedBefore), part))); // the loop through the air
        const Vec moved = Sub(state->hang, state->prevHang);
        const Vec bobSpeed = Add(Scale(moved, 1.0f / h), through);
        const Vec force = Add(Add(Vec{ 0.0f, 0.0f, -kGravity }, push), Scale(bobSpeed, -kAir));
        state->prevHang = state->hang;
        const Vec next = Add(Add(state->hang, Scale(moved, keep)), Scale(force, h * h));
        bool held = false;
        Vec to = Scale(toWorld(holdAll(toLocal(next), held)), length);
        // turned no faster than kMostTurnSpeed: a larger turn is cut short, along the same way
        {
            Vec a = state->prevHang, b = to;
            if (Normalize(a) && Normalize(b))
            {
                const float c = Dot(a, b) > 1.0f ? 1.0f : (Dot(a, b) < -1.0f ? -1.0f : Dot(a, b));
                const float angle = std::acos(c);
                const float most = kMostTurnSpeed * h;
                if (angle > most)
                {
                    Vec across = Sub(b, Scale(a, c));
                    if (!Normalize(across))
                    {
                        across = {};
                    }
                    const Vec cut = Add(Scale(a, std::cos(most)), Scale(across, std::sin(most)));
                    bool heldAgain = false;
                    to = Scale(toWorld(holdAll(toLocal(cut), heldAgain)), length);
                    held = held || heldAgain;
                }
            }
        }
        state->hang = to;
        if (held)
        {
            // stopped dead against a limit: no bounce off it to rattle about with
            state->prevHang = state->hang;
        }
    }
    // the gun turning on its own (with no step to take) still keeps it out of the gun
    {
        bool held = false;
        const Vec before = state->hang;
        state->hang = Scale(toWorld(holdAll(toLocal(state->hang), held)), length);
        if (held)
        {
            state->prevHang = Add(state->prevHang, Sub(state->hang, before));
        }
    }
    Vec dir = toLocal(state->hang);
    if (!Normalize(dir))
    {
        dir = rest;
    }
    float *m = state->swing;
    m[0] = 1; m[1] = 0; m[2] = 0; m[3] = 0; m[4] = 1; m[5] = 0; m[6] = 0; m[7] = 0; m[8] = 1;
    Vec axis = Cross(rest, dir);
    const float sine = sqrtf(Dot(axis, axis));
    const float c = Dot(rest, dir);
    if (sine > 1.0e-5f)
    {
        axis = Scale(axis, 1.0f / sine);
        const float v = 1.0f - c;
        m[0] = c + axis.x * axis.x * v;          m[1] = axis.x * axis.y * v - axis.z * sine; m[2] = axis.x * axis.z * v + axis.y * sine;
        m[3] = axis.y * axis.x * v + axis.z * sine; m[4] = c + axis.y * axis.y * v;          m[5] = axis.y * axis.z * v - axis.x * sine;
        m[6] = axis.z * axis.x * v - axis.y * sine; m[7] = axis.z * axis.y * v + axis.x * sine; m[8] = c + axis.z * axis.z * v;
    }
    return state->swing;
}

