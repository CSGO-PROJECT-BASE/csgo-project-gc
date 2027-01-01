// Part of client_stickers.cpp: Drawing charms in third person, the inspect view and the main menu
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// --- charms in third person, the inspect view and the main menu: the drawing ----------
// (see "charms in third person" above for what this is)

std::mutex s_menuCharmsLock;                     // the GC's thread sets it...
std::vector<ClientStickers::MenuCharm> s_menuCharms; // ...the game's reads it: the equipped guns' charms
void *s_itemVtable;        // a CEconItemView's first vtable (from any item seen), to find and check a gun's item
void *s_itemIfaceVtable;   // ...and its IEconItemInterface's (the item as a menu model's proxy may point at it)
void *s_charmViewmodel;    // the local player's first-person gun this frame (its charm is drawn as sticker models)
CharmOnItem s_charmHeld;   // ...this one...
void *s_charmHeldDefinition; // ...and this is its definition

// Where a gun keeps its item: told by the game's own sticker code (PlaceDecal knows both), and
// any item seen gives the item's vtable, which finds and checks it in any gun.
void CharmNoteItem(void *item, void *weapon)
{
    if (!item || !Readable(item, 4))
    {
        return;
    }
    if (!s_itemVtable)
    {
        s_itemVtable = Read<void *>(item, 0);
    }
    if (!s_itemIfaceVtable && s_offItemInterface && Readable(static_cast<uint8_t *>(item) + s_offItemInterface, 4))
    {
        s_itemIfaceVtable = Read<void *>(static_cast<uint8_t *>(item) + s_offItemInterface, 0);
    }
    if (weapon && !s_itemInWeapon)
    {
        const ptrdiff_t offset = static_cast<uint8_t *>(item) - static_cast<uint8_t *>(weapon);
        if (offset > 0x100 && offset < 0x8000 && Read<void *>(item, 0) == s_itemVtable)
        {
            s_itemInWeapon = static_cast<int>(offset);
            if (s_log || s_charmFileLog)
            {
                Platform::Print("charms: a gun keeps its item at +%Xh (from a sticker going on)\n", s_itemInWeapon);
            }
        }
    }
}

// A gun entity's item, or null (checked by its vtable every time).
void *CharmItemInWeapon(void *weapon)
{
    if (!weapon || !s_itemVtable)
    {
        return nullptr;
    }
    uint8_t *gun = static_cast<uint8_t *>(weapon);
    if (!s_itemInWeapon)
    {
        static int s_scans;
        if (s_scans >= 32 || !Readable(gun, 0x4000))
        {
            return nullptr;
        }
        s_scans++;
        for (int offset = 0x400; offset + 4 <= 0x4000; offset += 4)
        {
            if (Read<void *>(gun, static_cast<size_t>(offset)) == s_itemVtable)
            {
                s_itemInWeapon = offset;
                Platform::Print("charms: a gun keeps its item at +%Xh (found in the gun)\n", offset);
                break;
            }
        }
        if (!s_itemInWeapon)
        {
            if (s_scans == 32)
            {
                Platform::Print("charms: where a gun keeps its item was not found; no charms in third person\n");
            }
            return nullptr;
        }
    }
    if (!Readable(gun + s_itemInWeapon, 0x40) || Read<void *>(gun, static_cast<size_t>(s_itemInWeapon)) != s_itemVtable)
    {
        return nullptr;
    }
    return gun + s_itemInWeapon;
}

// An item's charm, read again every two seconds (a charm put on in a match), for many items at once.
struct CharmItemSeen
{
    void *item = nullptr;
    uint64_t id = 0;
    CharmOnItem charm;
    bool has = false;
    Clock::time_point at;
};
std::vector<CharmItemSeen> s_charmItems;

// Which charm hangs on an item, kept for a moment so the item is not read again
// for every picture.
bool CharmOfCached(void *item, CharmOnItem &out)
{
    const uint64_t id = ItemId(item);
    const Clock::time_point now = Clock::now();
    for (CharmItemSeen &seen : s_charmItems)
    {
        if (seen.item == item && seen.id == id)
        {
            if (now >= seen.at + std::chrono::seconds{ 2 })
            {
                seen.has = CharmOf(item, seen.charm);
                seen.at = now;
            }
            out = seen.charm;
            return seen.has;
        }
    }
    if (s_charmItems.size() >= 64)
    {
        s_charmItems.clear();
    }
    CharmItemSeen seen;
    seen.item = item;
    seen.id = id;
    seen.has = CharmOf(item, seen.charm);
    seen.at = now;
    s_charmItems.push_back(seen);
    out = seen.charm;
    return seen.has;
}

// The guns in third person with a charm this frame: the model drawn, its item, the charm.
struct CharmWorldGun
{
    void *target = nullptr;
    void *item = nullptr;
    void *definition = nullptr;
    CharmOnItem charm;
    bool firstPerson = false; // the gun in hand (or the one spectated in first person), not a gun out in the world
    uint64_t itemId = 0;      // the item's id (0 not known), for CharmShown
};
std::vector<CharmWorldGun> s_charmWorldGuns;

// A charm's materials, part by part (null for a part not drawn: a slab with no sticker).
struct CharmMats
{
    uint32_t id = 0;
    uint32_t sticker = 0;
    std::vector<void *> mats;
    mutable int usedFrame = 0; // the frame a draw last used it: the one unused longest goes when the list is full
};
std::vector<CharmMats> s_charmMats;

const CharmMats *CharmMatsFind(uint32_t id, uint32_t sticker)
{
    for (const CharmMats &have : s_charmMats)
    {
        if (have.id == id && have.sticker == sticker)
        {
            return &have;
        }
    }
    return nullptr;
}

// What a draw found missing, made on the game's thread between frames (CharmThirdUpdate), one a frame.
//
// ONLY IN QUIET MOMENTS FOR GUNS OUT IN THE WORLD (19 Dec 2026). Making a charm ready for a gun (the
// gun's model read, where it hangs worked out, its small models and materials put in a pack and
// mounted) is 6 to 100 ms on the game's thread, and it used to happen the moment the gun was first
// drawn: in the 16 Dec match that was most of our own mid-round hitches. So for another player's gun
// and a gun on the floor it now waits (canWait) until the round is not live: warmup, freeze time, the
// end of a round, the menus. Until then that gun is drawn as the game draws it, whole, just without
// its charm, exactly as it already was for the frame or two this used to take. Not waited for: the
// gun in hand, the inspect and inventory views, the main menu, and anything while a recording is
// played (a clip must look the same every time). See CharmQuietNow for modes with no quiet moment.
//
// A CHARM ALREADY SHOWING DOES NOT VANISH (19 Dec 2026, from the review). A gun that is dropped is
// drawn with another model, and so is one whose silencer comes off: each needs its own working out.
// So a gun whose charm has been drawn once (CharmShown, by the item's id) is never made to wait
// again: its other models are made at once, as before this change (one slow frame of 10 to 25 ms
// the first time that model, charm and spot meet on this map). Late is fine; gone is not.
//
// ONE AT A TIME WITH A GAP (the same review). The ones that waited are not all made on the frames
// right after the round ends (14 waiting was 14 slow frames in a row, about 0.4 s): there is
// kCharmGapQuiet between two of them, and kCharmGapLive in a mode with no quiet moment, where they
// land in play. What a freeze time cannot get through simply stays queued for the next quiet
// moment (a full list of 64 at 100 ms apart is under 10 s; freeze time is 15). The gun in hand
// and the menus never wait for the gap.
struct CharmPrep
{
    char path[300] = {};
    int body = 0;
    void *definition = nullptr;
    CharmOnItem charm;
    bool canWait = false;            // for a gun out in the world: made in a quiet moment
    Clock::time_point asked = {};
};
std::vector<CharmPrep> s_charmPreps;
constexpr size_t kCharmMostPreps = 64;
// A round live for longer than this is a mode with no quiet moments (deathmatch, or one long round):
// from then on charms are made as their guns are seen, as they always were, so they do appear. The
// longest round with real rounds is under 3 minutes (2:15 and a 40 s bomb), so this never comes up there.
constexpr std::chrono::seconds kCharmLongestWait{ 200 };
unsigned s_charmPrepsWaited; // (for the log) made after waiting for a quiet moment, this map
constexpr std::chrono::milliseconds kCharmGapQuiet{ 100 };  // between two that can wait, in a quiet moment
constexpr std::chrono::milliseconds kCharmGapLive{ 2000 };  // ...and when a long live round is not waited out
Clock::time_point s_charmNextWaiting;                        // when the next one that can wait may be made

// The guns whose charm has been drawn (by item id, this map): see CharmPrep.
std::vector<uint64_t> s_charmShown;

bool CharmShown(uint64_t itemId)
{
    return itemId != 0 && std::find(s_charmShown.begin(), s_charmShown.end(), itemId) != s_charmShown.end();
}

void CharmNoteShown(uint64_t itemId)
{
    if (itemId == 0 || CharmShown(itemId))
    {
        return;
    }
    if (s_charmShown.size() >= 256)
    {
        s_charmShown.erase(s_charmShown.begin());
    }
    s_charmShown.push_back(itemId);
}

// Asks the worker to prepare a charm that has not been drawn yet.
void CharmAskPrep(const char *path, int body, void *definition, const CharmOnItem &charm, bool canWait)
{
    for (CharmPrep &asked : s_charmPreps)
    {
        if (asked.body == body && asked.charm.id == charm.id && asked.charm.sticker == charm.sticker
            && SamePlace(asked.charm.where, charm.where) && strcmp(asked.path, path) == 0)
        {
            if (!canWait)
            {
                asked.canWait = false; // now wanted for the gun in hand or a menu as well
            }
            return;
        }
    }
    if (s_charmPreps.size() >= kCharmMostPreps)
    {
        if (canWait)
        {
            return; // asked again by a later draw
        }
        // room for one that cannot wait: the newest of the waiting ones goes (a later draw asks again)
        bool dropped = false;
        for (size_t i = s_charmPreps.size(); i-- > 0;)
        {
            if (s_charmPreps[i].canWait)
            {
                s_charmPreps.erase(s_charmPreps.begin() + static_cast<ptrdiff_t>(i));
                dropped = true;
                break;
            }
        }
        if (!dropped)
        {
            return;
        }
    }
    CharmPrep prep;
    snprintf(prep.path, sizeof(prep.path), "%s", path);
    prep.body = body;
    prep.definition = definition;
    prep.charm = charm;
    prep.canWait = canWait;
    prep.asked = Clock::now();
    s_charmPreps.push_back(prep);
}

// Whether a charm that can wait may be made now: not while a round is live. Why not, when it may all
// the same: "" (a quiet moment), or the reason it is not being held back.
bool CharmQuietNow(const char *&why)
{
    static bool s_wasLive;
    static Clock::time_point s_liveSince;
    why = "";
    const bool live = ClientWinChance::RoundLive();
    const Clock::time_point now = Clock::now();
    if (live && !s_wasLive)
    {
        s_liveSince = now;
    }
    s_wasLive = live;
    // A recording first, whatever its round is doing: nothing is held back or spaced out in one.
    // Asked of the engine itself, every frame, so it is right from a recording's first frame (a
    // remembered answer was up to 1.5 s old, long enough for a clip to start without a charm).
    if (ClientWinChance::PlayingDemo())
    {
        why = "a recording is playing";
        return true;
    }
    if (!live)
    {
        return true;
    }
    if (now - s_liveSince > kCharmLongestWait)
    {
        why = "the round has been live too long to wait for its end";
        return true;
    }
    return false;
}

// Prepares one charm: its models, its material and where it hangs.
void CharmDoPrep(const CharmPrep &prep)
{
    const std::shared_ptr<const CharmMesh> mesh = CharmMeshOf(prep.charm.id);
    bool known = false;
    CharmHangFind(prep.path, prep.body, prep.charm.id, prep.charm.where, known);
    if (!known)
    {
        if (mesh && !mesh->parts.empty())
        {
            CharmHangOn(prep.path, prep.body, prep.definition, prep.charm.id, prep.charm.where, *mesh);
        }
        else
        {
            CharmHang failed;
            snprintf(failed.model, sizeof(failed.model), "%s", prep.path);
            failed.body = prep.body;
            failed.id = prep.charm.id;
            failed.where = prep.charm.where;
            s_charmHangs.push_back(failed);
            Platform::Print("charms: charm %u has no model to draw in third person\n", prep.charm.id);
        }
    }
    if (!mesh || mesh->parts.empty())
    {
        return;
    }
    for (int part = 0; part < static_cast<int>(mesh->parts.size()) && part < kCharmMaxParts; part++)
    {
        CharmRigidModel(*mesh, part);
    }
    if (!CharmMatsFind(prep.charm.id, prep.charm.sticker))
    {
        CharmMats mats;
        mats.id = prep.charm.id;
        mats.sticker = prep.charm.sticker;
        for (int part = 0; part < static_cast<int>(mesh->parts.size()) && part < kCharmMaxParts; part++)
        {
            mats.mats.push_back(CharmMaterial(mesh->parts[static_cast<size_t>(part)], prep.charm.sticker));
        }
        if (s_charmMats.size() > 64)
        {
            // full: the one unused longest goes, not all of them (19 Dec 2026, as CharmHangOn's list)
            size_t oldest = 0;
            for (size_t i = 1; i < s_charmMats.size(); i++)
            {
                if (s_charmMats[i].usedFrame < s_charmMats[oldest].usedFrame)
                {
                    oldest = i;
                }
            }
            s_charmMats.erase(s_charmMats.begin() + static_cast<ptrdiff_t>(oldest));
        }
        mats.usedFrame = RenderFrameCount();
        s_charmMats.push_back(mats);
    }
}

// A map is ending or loading: the charm models' references let go (see ReleaseGeneratedRefs).
void CharmThirdForget()
{
    for (CharmRigid &rigid : s_charmRigid)
    {
        if (!rigid.failed && rigid.handle != 0xFFFF && s_mdlCache)
        {
            VFunc<void(__thiscall *)(void *, int)>(s_mdlCache, kMdlRelease)(s_mdlCache, rigid.handle);
        }
    }
    s_charmRigid.clear();
    s_charmPreps.clear();
    s_charmPrepsWaited = 0;
    s_charmShown.clear();
    s_charmWorldGuns.clear();
    s_charmHeldOn = false;
}

// Where studiorender keeps its material override (7 Dec 2026). A gun with a skin is drawn with the
// skin's material forced onto its own material slots, and that override is still set when the charm
// is drawn right after it: set over it, the charm's own material is drawn instead, and the bytes it
// changed are put back afterwards, so the gun's next pass still has its skin. Which bytes those are
// is found once, between frames, by setting overrides and seeing what changes.
int s_overrideLow = -1, s_overrideHigh = -1; // the bytes of IStudioRender that the override is kept in
bool s_overrideLearnt;

// Learns how the engine swaps materials while drawing, needed to give a charm
// its own look.
void CharmLearnOverride()
{
    if (s_overrideLearnt || !s_studioRenderGlobal || s_charmMats.empty())
    {
        return;
    }
    void *self = *s_studioRenderGlobal;
    void *material = nullptr;
    for (const CharmMats &mats : s_charmMats)
    {
        for (void *each : mats.mats)
        {
            material = material ? material : each;
        }
    }
    if (!self || !material || VFunc<bool(__thiscall *)(void *)>(self, 0x88)(self))
    {
        return; // tried again next frame
    }
    // a few tries, a second apart: on the main menu something else in it can change between the looks
    static int s_tries;
    static Clock::time_point s_nextTry;
    if (Clock::now() < s_nextTry)
    {
        return;
    }
    s_nextTry = Clock::now() + std::chrono::seconds{ 1 };
    s_overrideLearnt = ++s_tries >= 8;
    constexpr size_t kSpan = 0x1000;
    if (!Readable(self, kSpan))
    {
        Platform::Print("charms: studiorender could not be read; charms on guns with skins are not drawn in third person\n");
        return;
    }
    using OverrideFn = void(__thiscall *)(void *, void *, int, int);
    std::vector<uint8_t> before(kSpan), full(kSpan), slot(kSpan), after(kSpan);
    memcpy(before.data(), self, kSpan);
    VFunc<OverrideFn>(self, 0x84)(self, material, 0, -1);
    memcpy(full.data(), self, kSpan);
    VFunc<OverrideFn>(self, 0x84)(self, material, 3, 1);
    VFunc<OverrideFn>(self, 0x84)(self, material, 3, 2);
    memcpy(slot.data(), self, kSpan);
    VFunc<OverrideFn>(self, 0x84)(self, nullptr, 0, -1);
    memcpy(after.data(), self, kSpan);
    int low = -1, high = -1;
    for (size_t i = 0; i < kSpan; i++)
    {
        if (before[i] != full[i] || full[i] != slot[i] || slot[i] != after[i])
        {
            low = low < 0 ? static_cast<int>(i) : low;
            high = static_cast<int>(i);
        }
    }
    if (low < 0 || high - low > 0x200)
    {
        if (s_overrideLearnt)
        {
            Platform::Print("charms: studiorender's override was not found (%d to %d); charms on guns with skins are not "
                            "drawn in third person\n", low, high);
        }
        return;
    }
    s_overrideLearnt = true;
    // room for a few more slots than were set here
    s_overrideLow = low & ~3;
    s_overrideHigh = (high | 3) + 33;
    if (s_overrideHigh >= static_cast<int>(kSpan))
    {
        s_overrideHigh = static_cast<int>(kSpan) - 1;
    }
    if (s_log || s_charmFileLog)
    {
        Platform::Print("charms: studiorender keeps its material override in bytes %Xh to %Xh\n", s_overrideLow, s_overrideHigh);
    }
}

// Once a frame, on the game's thread (Update): which guns have a charm, and one thing made that a draw found missing.
void CharmThirdUpdate()
{
    s_charmWorldGuns.clear();
    s_charmHeldOn = false;
    if (!s_charmThird || !s_mdlCache)
    {
        return;
    }
    if (!s_studioVtable)
    {
        static int s_tries;
        if ((RenderFrameCount() & 63) == 0 && s_tries < 100)
        {
            s_tries++;
            HookStudioRender();
        }
        if (!s_studioVtable)
        {
            return;
        }
    }
    // while a map loads nothing is made (see ReleaseGeneratedRefs); on the main menu after a match
    // (still "changing" until the next map is in) the inspect view and the menu go on
    if (s_levelChanging && (LevelLoaded() || ClientWinChance::InGame()))
    {
        return;
    }
    s_charmViewmodel = s_viewmodels.empty() ? nullptr : EntityFromHandle(s_viewmodels[0].viewmodel);
    if (LevelLoaded())
    {
        for (const Target &known : s_targets)
        {
            void *target = EntityFromHandle(known.target);
            void *weapon = target ? EntityFromHandle(known.weapon) : nullptr;
            void *item = CharmItemInWeapon(weapon);
            CharmOnItem charm;
            if (!item || !CharmOfCached(item, charm))
            {
                continue;
            }
            void *definition = s_itemStaticData(item, nullptr);
            if (definition && !s_ogSlotCount)
            {
                HookSlotCount(definition); // (first person does this; a bot's gun can come first)
            }
            if (!definition || !s_ogSlotCount || s_ogSlotCount(definition) <= 0)
            {
                continue; // a knife takes no charm
            }
            if (charm.where.anchor >= s_ogSlotCount(definition))
            {
                charm.where.anchor = 0;
            }
            CharmWorldGun gun;
            gun.target = target;
            gun.item = item;
            gun.definition = definition;
            gun.charm = charm;
            gun.itemId = ItemId(item);
            s_charmWorldGuns.push_back(gun);
        }
        // the gun in first person (the local player's, or the one spectated)
        void *viewmodel = s_charmFirstDraw ? EntityFromHandle(s_fpViewmodel) : nullptr;
        void *item = s_fpItem;
        if (viewmodel && item && Readable(item, 0x40) && (!s_itemVtable || Read<void *>(item, 0) == s_itemVtable)
            && ItemId(item) == s_fpItemId)
        {
            CharmOnItem charm;
            void *definition = s_itemStaticData(item, nullptr);
            const int slots = definition && s_ogSlotCount ? s_ogSlotCount(definition) : 0;
            if (slots > 0 && CharmOfCached(item, charm))
            {
                if (charm.where.anchor >= slots)
                {
                    charm.where.anchor = 0;
                }
                CharmWorldGun gun;
                gun.target = viewmodel;
                gun.item = item;
                gun.definition = definition;
                gun.charm = charm;
                gun.firstPerson = true;
                gun.itemId = s_fpItemId;
                s_charmWorldGuns.push_back(gun);
            }
        }
    }
    if (s_charmFileLog)
    {
        static Clock::time_point s_saidAt;
        if (Clock::now() > s_saidAt + std::chrono::seconds{ 10 })
        {
            s_saidAt = Clock::now();
            std::string models;
            for (const CharmWorldGun &gun : s_charmWorldGuns)
            {
                const char *name = EntityModelName(gun.target);
                models += name ? name : "?";
                models += " ";
            }
            Platform::Print("charms: third person: %zu gun model(s) known, %zu with a charm: %s; held view: %s, its camera "
                            "seen %u time(s), gun models drawn in no entity %u time(s)\n",
                s_targets.size(), s_charmWorldGuns.size(), models.c_str(), s_charmHeldOn ? "has a charm" : "no charm",
                s_charmHeldViews, s_charmLooseGunDraws);
            s_charmHeldViews = 0;
            s_charmLooseGunDraws = 0;
        }
    }
    if (InspectOpen() && s_inspect.item)
    {
        CharmOnItem charm;
        void *definition = s_itemStaticData(s_inspect.item, nullptr);
        if (definition && !s_ogSlotCount)
        {
            HookSlotCount(definition); // on the main menu, before any match, nothing has asked yet
        }
        if (definition && s_ogSlotCount && s_ogSlotCount(definition) > 0 && CharmOfCached(s_inspect.item, charm))
        {
            if (charm.where.anchor >= s_ogSlotCount(definition))
            {
                charm.where.anchor = 0;
            }
            s_charmHeld = charm;
            s_charmHeldDefinition = definition;
            s_charmHeldOn = true;
        }
    }
    CharmLearnOverride();
    // one a frame, the oldest that may be made now (see CharmPrep)
    const char *quietWhy = "";
    const bool quiet = CharmQuietNow(quietWhy); // (every frame, so it sees the round go live)
    const bool recording = strcmp(quietWhy, "a recording is playing") == 0;
    for (size_t i = 0; i < s_charmPreps.size(); i++)
    {
        // one that can wait: only in a quiet moment, and a gap after the last one (none in a recording)
        if (s_charmPreps[i].canWait && (!quiet || (!recording && Clock::now() < s_charmNextWaiting)))
        {
            continue;
        }
        const CharmPrep prep = s_charmPreps[i];
        s_charmPreps.erase(s_charmPreps.begin() + static_cast<ptrdiff_t>(i));
        const Clock::time_point began = Clock::now();
        if (prep.canWait)
        {
            s_charmNextWaiting = began + (ClientWinChance::RoundLive() ? kCharmGapLive : kCharmGapQuiet);
        }
        const double waitedMs = std::chrono::duration<double, std::milli>(began - prep.asked).count();
        CharmDoPrep(prep);
        const double tookMs = MsSince(began);
        const bool waited = prep.canWait && waitedMs > 500.0;
        if (waited)
        {
            s_charmPrepsWaited++;
        }
        size_t waiting = 0;
        for (const CharmPrep &left : s_charmPreps)
        {
            waiting += left.canWait ? 1 : 0;
        }
        // said when it cost something or was held back (a knife's gun asks again every second for a while
        // and costs nothing: not a line each time), or always with "log 1"
        if (tookMs >= 2.0 || waited || s_log)
        {
            Platform::Print("charms: charm %u made ready for %s in %.1f ms on the game's thread, %.1f s after it was first "
                            "drawn (%s%s%s; round %s; %u waiting, %u made after a wait this map)\n",
                prep.charm.id, prep.path, tookMs, waitedMs / 1000.0,
                !prep.canWait ? "the gun in hand or a menu: made at once"
                              : quietWhy[0] ? "a gun in the world" : "a gun in the world: made in a quiet moment",
                prep.canWait && quietWhy[0] ? ", not held back: " : "", prep.canWait ? quietWhy : "",
                ClientWinChance::RoundLive() ? "live" : "not live", static_cast<unsigned>(waiting), s_charmPrepsWaited);
        }
        break;
    }
}

// The item a menu model is drawn for, from its proxy (7 Dec 2026). The main menu's agent holds a gun
// that is not the item the panel was set up with (that is the agent), but the game hands the gun's
// own item to its model as the proxy its materials read (the skin, the StatTrak count), and the
// draw passes that proxy in DrawModelInfo_t's client entity. Checked by the item's vtables.
void *CharmItemOfProxy(void *proxy)
{
    if (!proxy || !s_itemVtable || !Readable(proxy, 4))
    {
        return nullptr;
    }
    void *vtable = Read<void *>(proxy, 0);
    if (vtable == s_itemVtable)
    {
        return proxy;
    }
    if (s_itemIfaceVtable && vtable == s_itemIfaceVtable && s_offItemInterface)
    {
        return static_cast<uint8_t *>(proxy) - s_offItemInterface;
    }
    return nullptr;
}

// A gun model's own part of its name: "weapons\\w_pist_elite.mdl" and "models/weapons/v_pist_elite.mdl"
// both give "pist_elite" (and a CS2 model's "_cs2" and a dropped one's "_dropped" are left off).
std::string GunModelStem(const char *name)
{
    std::string stem;
    for (const char *c = name; *c; c++)
    {
        stem += *c == '\\' ? '/' : static_cast<char>(*c >= 'A' && *c <= 'Z' ? *c + 32 : *c);
    }
    const size_t slash = stem.rfind('/');
    if (slash != std::string::npos)
    {
        stem.erase(0, slash + 1);
    }
    if (stem.size() > 2 && (stem.compare(0, 2, "v_") == 0 || stem.compare(0, 2, "w_") == 0))
    {
        stem.erase(0, 2);
    }
    for (const char *tail : { ".mdl", "_dropped", "_cs2" })
    {
        const size_t length = strlen(tail);
        if (stem.size() > length && stem.compare(stem.size() - length, length, tail) == 0)
        {
            stem.erase(stem.size() - length);
        }
    }
    return stem;
}

// The charm of the equipped gun drawn by this model (the main menu's agent's gun), or false.
bool MenuCharmOf(const uint8_t *hdr, CharmOnItem &out)
{
    PollCharmFile();
    if (s_charmFile.id)
    {
        out = s_charmFile; // the test file's charm, as on every gun
        return true;
    }
    char name[65];
    memcpy(name, hdr + 0xC, 64);
    name[64] = 0;
    const std::string stem = GunModelStem(name);
    std::lock_guard<std::mutex> lock(s_menuCharmsLock);
    for (const ClientStickers::MenuCharm &charm : s_menuCharms)
    {
        if (GunModelStem(charm.viewModel.c_str()) == stem)
        {
            out = CharmOnItem{};
            out.id = charm.charmId;
            out.sticker = charm.sticker;
            if (!CharmPlacement::Decode(charm.placement, out.where))
            {
                out.where = CharmPlacement::Default();
            }
            return out.id != 0;
        }
    }
    return false;
}

// A gun's model, by its name (not its sticker or charm models, nor arms or gloves).
bool CharmGunModelName(const uint8_t *hdr)
{
    char name[65];
    memcpy(name, hdr + 0xC, 64);
    name[64] = 0;
    for (char *c = name; *c; c++)
    {
        *c = *c == '\\' ? '/' : static_cast<char>(*c >= 'A' && *c <= 'Z' ? *c + 32 : *c);
    }
    return strstr(name, "weapons/") && (strstr(name, "/v_") || strstr(name, "/w_")) && !strstr(name, "sticker")
        && !strstr(name, "charm") && !strstr(name, "arms") && !strstr(name, "glove");
}

// Right after a model is drawn: if it is a gun with a charm, the charm drawn on it (part by part).
void CharmDrawAfter(void *self, const uint8_t *info, float *bones, int flags, const float *origin)
{
    if (!info || !bones)
    {
        return;
    }
    const uint8_t *hdr = Read<const uint8_t *>(info, 0); // (DrawModelInfo_t is the caller's, always there)
    if (!hdr)
    {
        return;
    }
    if (s_log && s_heldRenderer && s_charmWorldGuns.empty())
    {
        // (the test log: every model the menu draws, once, with its proxy)
        static std::vector<const void *> s_menuSaid;
        if (s_menuSaid.size() < 48 && std::find(s_menuSaid.begin(), s_menuSaid.end(), hdr) == s_menuSaid.end()
            && Readable(hdr, 0x4C))
        {
            s_menuSaid.push_back(hdr);
            void *proxy = Read<void *>(info, 0x18);
            Platform::Print("charms: menu draws %s, proxy %p (vtable %p; an item's is %p, its interface's %p)\n",
                reinterpret_cast<const char *>(hdr + 0xC), proxy, proxy && Readable(proxy, 4) ? Read<void *>(proxy, 0) : nullptr,
                s_itemVtable, s_itemIfaceVtable);
        }
    }
    // with no gun in a match and no inspected gun with a charm, only a menu's own models (no entity) are looked at
    if (s_charmWorldGuns.empty() && !s_charmHeldOn && !(s_heldRenderer && !Read<void *>(info, 0x18)))
    {
        return;
    }
    if (!Readable(hdr, 0xA0) || !Readable(info, 0x300))
    {
        return;
    }
    void *renderable = Read<void *>(info, 0x18);
    void *entity = renderable ? static_cast<uint8_t *>(renderable) - 4 : nullptr;
    const CharmOnItem *charm = nullptr;
    void *definition = nullptr;
    const void *key = nullptr;
    bool canWait = false; // a gun out in the world: what it is missing is made in a quiet moment (CharmPrep)
    uint64_t shownId = 0; // the gun's item, noted once its charm is drawn (CharmShown)
    if (entity)
    {
        for (const CharmWorldGun &gun : s_charmWorldGuns)
        {
            if (gun.target == entity)
            {
                charm = &gun.charm;
                definition = gun.definition;
                key = entity;
                canWait = !gun.firstPerson && !CharmShown(gun.itemId); // (one already showing never waits)
                shownId = gun.itemId;
                break;
            }
        }
    }
    if (!charm && !entity && s_charmHeldOn && s_charmFileLog && CharmGunModelName(hdr))
    {
        s_charmLooseGunDraws++;
    }
    // a menu model whose proxy is its gun's item: the main menu's agent's gun (and any other panel's)
    static CharmOnItem s_proxyCharm;
    if (!charm && renderable && (!entity || entity != s_charmViewmodel) && CharmGunModelName(hdr))
    {
        void *item = CharmItemOfProxy(renderable);
        if (s_charmFileLog || s_log)
        {
            static std::vector<const void *> s_saidHdr;
            if (s_saidHdr.size() < 32 && std::find(s_saidHdr.begin(), s_saidHdr.end(), hdr) == s_saidHdr.end())
            {
                s_saidHdr.push_back(hdr);
                Platform::Print("charms: menu model %s: its proxy %p is %s\n", reinterpret_cast<const char *>(hdr + 0xC),
                    renderable, item ? "its gun's item" : "not an item");
            }
        }
        void *def = item ? s_itemStaticData(item, nullptr) : nullptr;
        if (def && !s_ogSlotCount)
        {
            HookSlotCount(def);
        }
        const int slots = def && s_ogSlotCount ? s_ogSlotCount(def) : 0;
        if (slots > 0 && CharmOfCached(item, s_proxyCharm))
        {
            if (s_proxyCharm.where.anchor >= slots)
            {
                s_proxyCharm.where.anchor = 0;
            }
            charm = &s_proxyCharm;
            definition = def;
            key = item;
        }
    }
    // the main menu's agent's gun: no proxy, matched to the equipped guns by its model
    static CharmOnItem s_menuCharm;
    if (!charm && !entity && s_heldRenderer && !s_charmHeldOn && !s_inspect.freeView && CharmGunModelName(hdr)
        && MenuCharmOf(hdr, s_menuCharm))
    {
        charm = &s_menuCharm;
        definition = nullptr;
        key = hdr;
    }
    if (!charm && s_charmHeldOn && (!entity || entity != s_charmViewmodel)
        && (s_charmHeldView || hdr == s_inspect.rootHdr) && CharmGunModelName(hdr))
    {
        charm = &s_charmHeld;
        definition = s_charmHeldDefinition;
        key = s_inspect.scene ? s_inspect.scene : static_cast<const void *>(hdr);
    }
    if (!charm)
    {
        return;
    }
    char path[300];
    char name[65];
    memcpy(name, hdr + 0xC, 64);
    name[64] = 0;
    ModelPathOf(name, path, sizeof(path));
    const int body = Read<int>(info, 0x10);
    bool known = false;
    const CharmHang *hang = CharmHangFind(path, body, charm->id, charm->where, known);
    const CharmMats *mats = CharmMatsFind(charm->id, charm->sticker);
    if (!known || !mats)
    {
        CharmAskPrep(path, body, definition, *charm, canWait);
        return;
    }
    if (hang)
    {
        hang->usedFrame = RenderFrameCount();
    }
    mats->usedFrame = RenderFrameCount();
    if (!hang || hang->bone < 0 || hang->bone >= Read<int>(hdr, 0x9C))
    {
        return;
    }
    const float *b = bones + hang->bone * 12;
    if (!Readable(b, 12 * sizeof(float)))
    {
        return;
    }
    // the charm's frame in the world: the gun bone as drawn, times where it hangs on it
    float m[12];
    const float *l = hang->local;
    for (int r = 0; r < 3; r++)
    {
        for (int c = 0; c < 4; c++)
        {
            m[r * 4 + c] = b[r * 4] * l[c] + b[r * 4 + 1] * l[4 + c] + b[r * 4 + 2] * l[8 + c] + (c == 3 ? b[r * 4 + 3] : 0.0f);
        }
    }
    const float frame[9] = { m[0], m[1], m[2], m[4], m[5], m[6], m[8], m[9], m[10] };
    const Vec pivot = { m[3], m[7], m[11] };
    static const float kNoSwing[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
    // the player's own running and jumping is taken in by the pendulum itself, smoothed (CharmPendulumStep)
    // the first-person gun's model carries the hands' bones: the charm is kept out of them (13 Dec 2026)
    static CharmHands s_hands;
    s_hands.count = 0;
    if (s_charmSwing && hang->bodyCount > 0 && hdr != s_inspect.rootHdr
        && (strstr(name, "weapons\\v_") || strstr(name, "weapons/v_")))
    {
        CharmHandsFrom(hdr, bones, s_hands);
    }
    const float *swing =
        s_charmSwing ? CharmPendulumStep(key, frame, pivot, origin, hang->rest, hang->length, !hang->under,
                           hang->haveLimits ? hang->limits : nullptr, bones, hang->bodyPoints, hang->bodyCount,
                           s_hands.count ? &s_hands : nullptr)
                     : kNoSwing;
    alignas(16) float draw[12];
    for (int r = 0; r < 3; r++)
    {
        for (int c = 0; c < 3; c++)
        {
            draw[r * 4 + c] = frame[r * 3] * swing[c] + frame[r * 3 + 1] * swing[3 + c] + frame[r * 3 + 2] * swing[6 + c];
        }
    }
    if (s_charmBig != 1.0f)
    {
        for (int r = 0; r < 3; r++)
        {
            for (int c = 0; c < 3; c++)
            {
                draw[r * 4 + c] *= s_charmBig;
            }
        }
    }
    draw[3] = pivot.x;
    draw[7] = pivot.y;
    draw[11] = pivot.z;
    // the gun's own DrawModelInfo_t (its lighting), its model swapped for each part's
    alignas(16) uint8_t copy[0x300];
    memcpy(copy, info, sizeof(copy));
    const bool forced = VFunc<bool(__thiscall *)(void *)>(self, 0x88)(self); // IsForcedMaterialOverride
    // a depth pass (shadows, SSAO) keeps the game's override: the charm casts its shadow with it.
    // Otherwise an override still set is the gun's skin: ours goes over it and it is put back after.
    const bool depthPass = (flags & (0x200 | 0x8000)) != 0; // STUDIORENDER_SHADOWDEPTHTEXTURE, _SSAODEPTHTEXTURE
    const bool keepGame = forced && depthPass;
    const bool overGame = forced && !depthPass;
    if (overGame && s_overrideLow < 0)
    {
        return; // where the override is kept is not known: not drawn rather than drawn in the skin
    }
    uint8_t saved[0x240];
    const size_t savedSize = overGame ? static_cast<size_t>(s_overrideHigh - s_overrideLow + 1) : 0;
    if (savedSize > sizeof(saved))
    {
        return;
    }
    using OverrideFn = void(__thiscall *)(void *, void *, int, int);         // ForcedMaterialOverride
    for (size_t part = 0; part < mats->mats.size(); part++)
    {
        void *material = mats->mats[part];
        const CharmRigid *rigid = CharmRigidFind(charm->id, static_cast<int>(part));
        if (!rigid)
        {
            CharmAskPrep(path, body, definition, *charm, canWait);
            continue;
        }
        if (!material || rigid->failed || rigid->handle == 0xFFFF)
        {
            continue;
        }
        const uint8_t *partHdr =
            VFunc<const uint8_t *(__thiscall *)(void *, int)>(s_mdlCache, kMdlStudioHdr)(s_mdlCache, rigid->handle);
        const uint8_t *partHw =
            VFunc<const uint8_t *(__thiscall *)(void *, int)>(s_mdlCache, kMdlHardwareData)(s_mdlCache, rigid->handle);
        if (!partHdr || !partHw)
        {
            continue;
        }
        memcpy(copy + 0x00, &partHdr, 4);
        memcpy(copy + 0x04, &partHw, 4);
        memset(copy + 0x08, 0, 4);  // decals: none
        memset(copy + 0x0C, 0, 4);  // skin
        memset(copy + 0x10, 0, 4);  // body
        memset(copy + 0x14, 0, 4);  // hitbox set
        memset(copy + 0x1C, 0, 4);  // lod
        memset(copy + 0x20, 0, 4);  // colour meshes
        copy[0x24] = 0;             // no static lighting
        if (s_charmFileLog)
        {
            // said once per gun model and part, to see where it is drawn (only with the charm test file's "log 1")
            static std::vector<std::string> s_said;
            const std::string what = std::string(path) + "#" + std::to_string(part);
            if (s_said.size() < 64 && std::find(s_said.begin(), s_said.end(), what) == s_said.end())
            {
                if (s_said.size() < 64)
                {
                    s_said.push_back(what);
                }
                Platform::Print("charms: drawn on %s part %d at (%.1f %.1f %.1f), gun bone %d at (%.1f %.1f %.1f), model %s, "
                                "%d bone(s), forced %d, flags %X, %s\n",
                    path, static_cast<int>(part), static_cast<double>(pivot.x), static_cast<double>(pivot.y),
                    static_cast<double>(pivot.z), hang->bone, static_cast<double>(b[3]), static_cast<double>(b[7]),
                    static_cast<double>(b[11]), reinterpret_cast<const char *>(partHdr + 0xC), Read<int>(partHdr, 0x9C),
                    forced ? 1 : 0, static_cast<unsigned>(flags), key == entity ? "third person" : "held view");
            }
        }
        if (overGame)
        {
            memcpy(saved, static_cast<uint8_t *>(self) + s_overrideLow, savedSize);
        }
        if (!keepGame)
        {
            VFunc<OverrideFn>(self, 0x84)(self, material, 0, -1);
        }
        s_ogStudioDraw(self, nullptr, nullptr, copy, draw, nullptr, nullptr, &pivot.x, flags);
        if (overGame)
        {
            memcpy(static_cast<uint8_t *>(self) + s_overrideLow, saved, savedSize);
        }
        else if (!keepGame)
        {
            VFunc<OverrideFn>(self, 0x84)(self, nullptr, 0, -1);
        }
        // Only now is this gun's charm "showing" (CharmShown): a part of it has really been drawn. Noted
        // any earlier (it was, once the hang spot and materials were found) a gun on a second map was
        // marked before its small models, which are cleared between maps, were made again, and so was
        // made at once in a live round. (19 Dec 2026, from the review.)
        CharmNoteShown(shownId);
    }
}

// Runs for every model the game draws: adds the charm after the gun it hangs on.
void __fastcall StudioDrawModel(void *self, void *, void *results, const uint8_t *info, float *bones, float *flex,
    float *flexDelayed, const float *origin, int flags)
{
    if (s_centreWanted && info && bones && Readable(info, 4))
    {
        const uint8_t *hdr = Read<const uint8_t *>(info, 0); // DrawModelInfo_t::m_pStudioHdr comes first
        if (s_drawingHeld)
        {
            MeasureCentre(hdr, bones);
        }
        else if (hdr == s_inspect.rootHdr)
        {
            s_itemDraws++;
            // Fallback (28 Oct 2026): the CS2-mesh guns' held draw never matched the renderer's camera (the
            // root model was drawn once a frame all the same, so its centre was never measured and the view
            // turned about its own pivot, far behind the gun). After a second of waiting, a draw of the root
            // model is taken as the held view's own, with a note of the cameras seen.
            if (s_heldRenderer && Clock::now() - s_heldSince > std::chrono::seconds{ 1 })
            {
                if (s_fallbackSaidFor != s_heldSince && Readable(s_heldRenderer, kRendererCamera + 12))
                {
                    s_fallbackSaidFor = s_heldSince;
                    const float *camera = reinterpret_cast<const float *>(s_heldRenderer + kRendererCamera);
                    Platform::Print("stickers: inspect: the held view's camera was not seen in 1 s (renderer camera "
                                    "(%.2f %.2f %.2f), the last view origin (%.2f %.2f %.2f), %u views set); measuring "
                                    "from a draw of the root model instead\n",
                        static_cast<double>(camera[0]), static_cast<double>(camera[1]), static_cast<double>(camera[2]),
                        static_cast<double>(s_lastViewOrigin[0]), static_cast<double>(s_lastViewOrigin[1]),
                        static_cast<double>(s_lastViewOrigin[2]), s_viewsSet);
                }
                s_measureWhy[0] = 0;
                MeasureCentre(hdr, bones);
                if (s_measureWhy[0] && s_fallbackWhySaidFor != s_heldSince)
                {
                    s_fallbackWhySaidFor = s_heldSince;
                    Platform::Print("stickers: inspect: the fallback draw could not be measured: %s\n", s_measureWhy);
                }
            }
        }
    }
    s_ogStudioDraw(self, nullptr, results, info, bones, flex, flexDelayed, origin, flags);
    if (s_charmThird && (s_charmHeldOn || !s_charmWorldGuns.empty() || s_heldRenderer))
    {
        CharmDrawAfter(self, info, bones, flags, origin); // a charm on the gun just drawn (6 Dec 2026)
    }
}

// IStudioRender's SetViewState and DrawModel go through the two above from
// now on (checked: both in studiorender.dll, as AddDecal is; client.dll's
// CMDL::Draw calls +6Ch, +70h, +74h, +84h, then AddDecal is at +94h).
bool HookStudioRender()
{
    if (s_studioVtable)
    {
        return true;
    }
    void **studioRender = s_studioRenderGlobal ? *s_studioRenderGlobal : nullptr;
    if (!studioRender || !Readable(studioRender, 4))
    {
        return false;
    }
    void **vtable = *reinterpret_cast<void ***>(studioRender);
    if (!Readable(vtable, kStudioAddDecal + 4))
    {
        return false;
    }
    HMODULE module = GetModuleHandleA("studiorender.dll");
    void *view = vtable[kStudioSetViewState / 4];
    void *draw = vtable[kStudioDrawModel / 4];
    if (!InModule(view, module) || !InModule(draw, module) || !InModule(vtable[kStudioAddDecal / 4], module))
    {
        static bool s_said;
        if (!s_said)
        {
            s_said = true;
            Platform::Print("stickers: inspect: studiorender's draw functions are not where expected; items turn about "
                            "the view's own pivot\n");
        }
        return false;
    }
    DWORD oldProtect;
    if (!VirtualProtect(vtable + kStudioSetViewState / 4, kStudioDrawModel - kStudioSetViewState + 4, PAGE_READWRITE,
            &oldProtect))
    {
        return false;
    }
    s_ogStudioView = reinterpret_cast<StudioSetViewStateFn>(view);
    s_ogStudioDraw = reinterpret_cast<StudioDrawModelFn>(draw);
    vtable[kStudioSetViewState / 4] = reinterpret_cast<void *>(&StudioSetViewState);
    vtable[kStudioDrawModel / 4] = reinterpret_cast<void *>(&StudioDrawModel);
    VirtualProtect(vtable + kStudioSetViewState / 4, kStudioDrawModel - kStudioSetViewState + 4, oldProtect, &oldProtect);
    s_studioVtable = vtable;
    if (s_log)
    {
        Platform::Print("stickers: inspect: items turn about their own centre (studiorender's draw watched)\n");
    }
    return true;
}

