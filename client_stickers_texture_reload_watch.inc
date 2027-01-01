// Part of client_stickers.cpp: Noticing the game reloading all its textures (alt-tab, video settings)
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// --- the game reloading all its textures (16 Dec 2026) ----------------------
//
// The red and black walls (6 Dec 2026 on a map change; 10 Dec 2026, ticket
// 0949, after stalls that fit alt-tabbing out of full screen) both came while
// our memory savers were holding on to or freeing textures. A map change
// already stops them (CompositeFix::OnLevelShutdown). A reload of every
// texture (alt-tab out of full screen, a video setting, mat_reloadtextures)
// did not, and was only noticed here when a sticker shading texture happened
// to exist. So a tiny texture of our own, never drawn, is made at start: the
// material system asks it for its bits again at every such reload, and the
// count of those reloads tells the skin reuse, the model flush at the menu
// and the sticker edges to let go of what they hold and start afresh.
volatile LONG s_graphicsReloads;  // reloads seen so far
volatile LONG s_reloadWatchAsked; // our own Download calls still to be answered

// --- room during a reload of everything (22 Dec 2026) -----------------------
//
// client_texture_reload_room.h has the why. In short: while the game uses
// several cores, shaderapidx9 keeps the spare copy of every texture it puts
// on the card for two frames, and a reload of everything is one frame, so
// in a match 1 GB and more of spare copies piled up and the game's 4 GB ran
// out. The game's own switch for that (one byte of its data) is set to 0 at
// the first texture of such a reload and put back a few frames later.
// Nothing is hooked and no game code is changed.
std::mutex s_roomLock;
uint8_t *s_roomSwitch;          // the game's switch, null until found (or never, when its code is not as read)
const uint8_t *s_roomImage;     // where shaderapidx9.dll was loaded when the switch was found
volatile LONG s_roomLooked;     // 1 once the game thread has looked for the switch; 0 asks it to look (again)
uint8_t s_roomBefore;           // what the switch held when we set it to 0
bool s_roomHeld;                // set to 0 by us and not yet put back
long s_roomHeldSince;           // the frame it was set in
unsigned s_roomFreeAtHold;      // MB free of the 4 GB at that moment
volatile LONG s_roomFrame;      // goes up once a frame
volatile LONG s_roomFirstAsked; // our own Download of the first-texture watch still to be answered

unsigned ReloadRoomFreeMb()
{
    MEMORYSTATUSEX status{};
    status.dwLength = sizeof(status);
    return GlobalMemoryStatusEx(&status) ? static_cast<unsigned>(status.ullAvailVirtual >> 20) : 0;
}

// The switch as named by the code of the shaderapidx9.dll loaded at image, or
// null when that memory is not (or no longer) exactly the code that was read.
// Only looks at memory: no Windows loader call, so any thread may ask.
uint8_t *ReloadRoomLocate(const uint8_t *image)
{
    if (!image || !Readable(image, 0x1000))
    {
        return nullptr;
    }
    const uint32_t header = TextureReloadRoom::ReadU32(image + 0x3C);
    if (header > 0xF00 || memcmp(image + header, "PE\0\0", 4) != 0)
    {
        return nullptr;
    }
    const uint32_t imageSize = TextureReloadRoom::ReadU32(image + header + 0x50); // SizeOfImage
    if (!Readable(image + TextureReloadRoom::kChoiceAt, TextureReloadRoom::kChoiceLength))
    {
        return nullptr;
    }
    const uint32_t at = TextureReloadRoom::FindSwitch(image, imageSize,
        static_cast<uint32_t>(reinterpret_cast<uintptr_t>(image)));
    MEMORY_BASIC_INFORMATION info{};
    if (!at || !VirtualQuery(reinterpret_cast<void *>(static_cast<uintptr_t>(at)), &info, sizeof(info))
        || info.State != MEM_COMMIT || (info.Protect & 0xFF) != PAGE_READWRITE)
    {
        return nullptr;
    }
    return reinterpret_cast<uint8_t *>(static_cast<uintptr_t>(at));
}

// Once, on the game's thread: find the switch by the code that reads it.
// (Once more after ReloadRoomStillThere found the dll gone from its place.)
void ReloadRoomFind()
{
    if (s_roomLooked)
    {
        return;
    }
    s_roomLooked = 1;
    if (!GetConfig().TextureReloadRoom())
    {
        Platform::Print("graphics: room during a texture reload is switched off (texture_reload_room 0)\n");
        return;
    }
    const uint8_t *image = reinterpret_cast<const uint8_t *>(GetModuleHandleA("shaderapidx9.dll"));
    if (!image || !Readable(image, 0x1000))
    {
        Platform::Print("graphics: room during a texture reload: shaderapidx9.dll was not found, nothing changed\n");
        return;
    }
    uint8_t *found = ReloadRoomLocate(image);
    if (!found)
    {
        Platform::Print("graphics: room during a texture reload: the game's code is not the code that was read, "
                        "nothing changed\n");
        return;
    }
    int reads;
    {
        std::lock_guard<std::mutex> lock(s_roomLock);
        s_roomImage = image;
        s_roomSwitch = found;
        reads = *found;
    }
    Platform::Print("graphics: room during a texture reload is ready (the switch reads %d)\n", reads);
}

// With the lock held, just before the switch is written (a few times per
// reload, never once a frame). The switch is an address inside
// shaderapidx9.dll; the game's "_restart" loads that file afresh, perhaps
// somewhere else, and then the old address is no longer the switch. So the
// code at the old place must still be there and still name this address. If
// not, nothing is written, the address is forgotten, and the game thread
// looks for the switch again on its next frame.
bool ReloadRoomStillThere()
{
    if (!s_roomSwitch)
    {
        return false;
    }
    if (ReloadRoomLocate(s_roomImage) == s_roomSwitch)
    {
        return true;
    }
    s_roomSwitch = nullptr;
    s_roomImage = nullptr;
    s_roomHeld = false;
    s_roomLooked = 0; // found once, so it is worth one more look; a look that fails is not repeated
    return false;
}

// From the watch textures, as the game asks one of them for its bits in a
// reload of everything. May be the render thread.
void ReloadRoomHold()
{
    std::lock_guard<std::mutex> lock(s_roomLock);
    if (!ReloadRoomStillThere())
    {
        return;
    }
    const long frame = s_roomFrame;
    if (!s_roomHeld)
    {
        s_roomBefore = *s_roomSwitch;
        s_roomFreeAtHold = ReloadRoomFreeMb();
        s_roomHeld = true;
        if (s_roomBefore != 0)
        {
            *s_roomSwitch = 0;
        }
    }
    s_roomHeldSince = frame; // a second reload straight after keeps it held
}

// Once a frame on the game's thread: the frame count, and the switch put back.
void ReloadRoomStep()
{
    ReloadRoomFind();
    const long frame = InterlockedIncrement(&s_roomFrame);
    if (!s_roomSwitch)
    {
        return;
    }
    unsigned freeAtHold;
    int before;
    int after;
    {
        std::lock_guard<std::mutex> lock(s_roomLock);
        if (!s_roomHeld || !TextureReloadRoom::PutBackNow(s_roomHeldSince, frame))
        {
            return;
        }
        if (!ReloadRoomStillThere())
        {
            return; // the dll is no longer where the switch was found: nothing to put back there
        }
        s_roomHeld = false;
        // Known and harmless: if the player turned multicore rendering off in
        // these few frames, the game's own 0 cannot be told from ours and the
        // old 1 goes back. The copies are then released two frames late, as
        // they always were with multicore on; the lists are emptied every frame.
        const uint8_t now = *s_roomSwitch;
        if (TextureReloadRoom::ShouldWriteBack(now, s_roomBefore))
        {
            *s_roomSwitch = s_roomBefore;
        }
        freeAtHold = s_roomFreeAtHold;
        before = s_roomBefore;
        after = *s_roomSwitch;
    }
    // printed with the lock let go, so the render thread never waits on the log
    Platform::Print("graphics: room kept during a texture reload: %u MB free before it, %u MB free after "
                    "(the switch was %d, is %d again)\n",
        freeAtHold, ReloadRoomFreeMb(), before, after);
}

struct ReloadWatch
{
    virtual void RegenerateTextureBits(void * /*texture*/, void *vtf, void * /*rect*/)
    {
        if (InterlockedDecrement(&s_reloadWatchAsked) < 0)
        {
            InterlockedIncrement(&s_reloadWatchAsked);
            InterlockedIncrement(&s_graphicsReloads); // asked for by nobody here: a reload of everything
            ReloadRoomHold();
        }
        if (!vtf || !Readable(vtf, 4))
        {
            return;
        }
        const int width = VFunc<int(__thiscall *)(void *)>(vtf, kVtfWidth)(vtf);
        const int height = VFunc<int(__thiscall *)(void *)>(vtf, kVtfHeight)(vtf);
        const int format = VFunc<int(__thiscall *)(void *)>(vtf, kVtfFormat)(vtf);
        uint8_t *bits = VFunc<uint8_t *(__thiscall *)(void *, int, int, int)>(vtf, kVtfImageData)(vtf, 0, 0, 0);
        if (bits && width == kReloadWatchSize && height == kReloadWatchSize
            && (format == kFormatBGRA8888 || format == kFormatRGBA8888))
        {
            memset(bits, 0, static_cast<size_t>(kReloadWatchSize) * kReloadWatchSize * 4);
        }
    }
    virtual void Release() {}
    virtual bool HasPreallocatedScratchTexture() const { return false; }
    virtual void *GetPreallocatedScratchTexture() { return nullptr; }

    static constexpr int kReloadWatchSize = 4;
};

// A second tiny texture whose name sorts before every other texture's, so in
// a reload of everything it is asked for its bits before the game's own
// textures are loaded, wherever "_cs_reload_watch" comes in the order. It
// only keeps the room; the count of reloads stays with the watch above.
struct ReloadFirstWatch
{
    virtual void RegenerateTextureBits(void * /*texture*/, void *vtf, void * /*rect*/)
    {
        if (InterlockedDecrement(&s_roomFirstAsked) < 0)
        {
            InterlockedIncrement(&s_roomFirstAsked);
            ReloadRoomHold();
        }
        if (!vtf || !Readable(vtf, 4))
        {
            return;
        }
        const int width = VFunc<int(__thiscall *)(void *)>(vtf, kVtfWidth)(vtf);
        const int height = VFunc<int(__thiscall *)(void *)>(vtf, kVtfHeight)(vtf);
        const int format = VFunc<int(__thiscall *)(void *)>(vtf, kVtfFormat)(vtf);
        uint8_t *bits = VFunc<uint8_t *(__thiscall *)(void *, int, int, int)>(vtf, kVtfImageData)(vtf, 0, 0, 0);
        if (bits && width == 4 && height == 4 && (format == kFormatBGRA8888 || format == kFormatRGBA8888))
        {
            memset(bits, 0, 4 * 4 * 4);
        }
    }
    virtual void Release() {}
    virtual bool HasPreallocatedScratchTexture() const { return false; }
    virtual void *GetPreallocatedScratchTexture() { return nullptr; }
};

void MakeReloadFirstWatch()
{
    using CreateFn = void *(__thiscall *)(void *, const char *, const char *, int, int, int, int);
    void *texture = VFunc<CreateFn>(s_materials, kCreateProceduralTexture)(s_materials, "!cs_reload_first",
        "Other textures", 4, 4, kFormatBGRA8888, static_cast<int>(kTextureFlagsForAo));
    if (!texture || !Readable(texture, 4))
    {
        Platform::Print("graphics: the first-texture watch could not be made; room is kept from the reload watch on\n");
        return;
    }
    ReloadFirstWatch *watch = new ReloadFirstWatch; // never freed, as the watch below
    VFunc<void(__thiscall *)(void *)>(texture, kTextureAddRef)(texture);
    VFunc<void(__thiscall *)(void *, void *, bool)>(texture, kTextureSetRegenerator)(texture, watch, false);
    InterlockedIncrement(&s_roomFirstAsked);
    VFunc<void(__thiscall *)(void *, void *, int)>(texture, kTextureDownload)(texture, nullptr, 0);
}

// Makes a tiny texture that tells us when the game has thrown all textures away.
void MakeReloadWatch()
{
    static bool s_made;
    static int s_failed;
    if (s_made || !s_materials || s_failed >= 20)
    {
        return;
    }
    using CreateFn = void *(__thiscall *)(void *, const char *, const char *, int, int, int, int);
    void *texture = VFunc<CreateFn>(s_materials, kCreateProceduralTexture)(s_materials, "_cs_reload_watch",
        "Other textures", ReloadWatch::kReloadWatchSize, ReloadWatch::kReloadWatchSize, kFormatBGRA8888,
        static_cast<int>(kTextureFlagsForAo));
    if (!texture || !Readable(texture, 4))
    {
        if (++s_failed == 20)
        {
            Platform::Print("graphics: the texture reload watch could not be made; texture reloads are not noticed\n");
        }
        return;
    }
    ReloadWatch *watch = new ReloadWatch; // never freed: the material system may call it any time
    VFunc<void(__thiscall *)(void *)>(texture, kTextureAddRef)(texture);
    VFunc<void(__thiscall *)(void *, void *, bool)>(texture, kTextureSetRegenerator)(texture, watch, false);
    InterlockedIncrement(&s_reloadWatchAsked);
    VFunc<void(__thiscall *)(void *, void *, int)>(texture, kTextureDownload)(texture, nullptr, 0);
    s_made = true;
    if (GetConfig().TextureReloadRoom())
    {
        MakeReloadFirstWatch();
    }
    Platform::Print("graphics: watching for the game reloading its textures (alt-tab out of full screen, video settings)\n");
}

