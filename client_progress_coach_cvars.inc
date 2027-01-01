// Part of client_progress.cpp: pulled into that file by #include, in the order written there.
// Not built on its own and not in CMakeLists.txt.
//
// CLIENT PROGRESS: THE AFTER-MATCH COACH, AND THE CVAR HELPERS.
// PublishCoach (the coach's text into the stats screen's cvars), and the helpers every later
// part uses to find and read one of the launcher's setinfo cvars (FindOwnCvar, ReadOwnCvar).

// --- the after-match coach's cvars (2 Nov 2026) ------------------------------
// The same way client_stickers.cpp sets cs_sticker_edit: the engine's ICvar
// (VEngineCvar007, FindVar) finds each cvar the launcher made with setinfo, its
// userinfo flag is cleared (the coach is nobody else's business) and
// ConVar::SetValue puts the text in.
constexpr uint32_t kCvarFindVarSlot = 16 * 4;    // ICvar::FindVar
constexpr uint32_t kConVarSetValueSlot = 14 * 4; // ConVar::SetValue(const char *)
constexpr int kFcvarUserInfo = 1 << 9;
constexpr int kCoachSlots = 13;
constexpr int kRecSlots = ClientProgress::kRecordingSlots; // cs_rec_0 ... cs_rec_29
void *s_cvars;

template <typename Fn>
Fn VirtualAt(void *object, uint32_t offset)
{
    return *reinterpret_cast<Fn *>(*reinterpret_cast<uint8_t **>(object) + offset);
}

// True when every slot was set; false to try again next second (the cvars
// are made by the launcher's start-up config, a moment after the game starts).
bool PublishCoach(const std::vector<std::string> &slots)
{
    if (!s_cvars)
    {
        HMODULE vstdlib = GetModuleHandleA("vstdlib.dll");
        using CreateInterfaceFn = void *(*)(const char *, int *);
        auto factory = vstdlib ? reinterpret_cast<CreateInterfaceFn>(reinterpret_cast<void *>(GetProcAddress(vstdlib, "CreateInterface")))
                               : nullptr;
        s_cvars = factory ? factory("VEngineCvar007", nullptr) : nullptr;
        if (!s_cvars)
        {
            return false;
        }
    }
    for (int slot = 0; slot < kCoachSlots; ++slot)
    {
        const std::string name = "cs_coach_" + std::to_string(slot);
        void *var = VirtualAt<void *(__thiscall *)(void *, const char *)>(s_cvars, kCvarFindVarSlot)(s_cvars, name.c_str());
        if (!var || !Readable(var, 0x50))
        {
            return false;
        }
        const char *found = *reinterpret_cast<const char **>(static_cast<uint8_t *>(var) + 12);
        if (!found || !Readable(found, name.size() + 1) || name != found)
        {
            return false;
        }
        int &flags = *reinterpret_cast<int *>(static_cast<uint8_t *>(var) + 20);
        if (flags & kFcvarUserInfo)
        {
            flags &= ~kFcvarUserInfo;
        }
        const std::string value = slot < static_cast<int>(slots.size()) ? slots[slot] : std::string();
        VirtualAt<void(__thiscall *)(void *, const char *)>(var, kConVarSetValueSlot)(var, value.c_str());
    }
    return true;
}

// One of the launcher's setinfo cvars, checked by name the way PublishCoach
// does, with its userinfo flag cleared. nullptr until it exists.
//
// REMEMBERED ONCE FOUND (stutter fix, 13 Dec 2026). This is called many
// times a second on the game's main thread (the Armory answer every frame,
// the replay bar and Case Watch every quarter second), and each look
// used to ask Windows twice whether the memory was readable. On some PCs each
// of those questions is slow, and players got a hitch four times a second
// (a player's frame recording: 9% of the main thread waiting in these calls). A
// cvar made by setinfo is never taken away while the game runs, so once one
// is found and checked, the same one is handed back without asking again.
// Only main-thread callers use this.
void *FindOwnCvarUncached(const char *name);

void *FindOwnCvar(const char *name)
{
    static std::unordered_map<std::string, void *> s_found;
    const auto known = s_found.find(name);
    if (known != s_found.end())
    {
        return known->second;
    }
    void *var = FindOwnCvarUncached(name);
    if (var)
    {
        s_found.emplace(name, var);
    }
    return var;
}

// Finds one of our own console settings in the engine.
void *FindOwnCvarUncached(const char *name)
{
    if (!s_cvars)
    {
        HMODULE vstdlib = GetModuleHandleA("vstdlib.dll");
        using CreateInterfaceFn = void *(*)(const char *, int *);
        auto factory = vstdlib ? reinterpret_cast<CreateInterfaceFn>(reinterpret_cast<void *>(GetProcAddress(vstdlib, "CreateInterface")))
                               : nullptr;
        s_cvars = factory ? factory("VEngineCvar007", nullptr) : nullptr;
        if (!s_cvars)
        {
            return nullptr;
        }
    }
    void *var = VirtualAt<void *(__thiscall *)(void *, const char *)>(s_cvars, kCvarFindVarSlot)(s_cvars, name);
    if (!var || !Readable(var, 0x50))
    {
        return nullptr;
    }
    const char *found = *reinterpret_cast<const char **>(static_cast<uint8_t *>(var) + 12);
    if (!found || !Readable(found, std::strlen(name) + 1) || std::strcmp(found, name) != 0)
    {
        return nullptr;
    }
    int &flags = *reinterpret_cast<int *>(static_cast<uint8_t *>(var) + 20);
    if (flags & kFcvarUserInfo)
    {
        flags &= ~kFcvarUserInfo;
    }
    return var;
}

// A cvar's text: ConVar::m_pParent at 28, and the parent's m_pszString at 36
// (the 32-bit CS:GO ConVar, whose name is at 12 and flags at 20, as above).
// The parent is checked to carry the same name before its text is trusted.
// NO QUESTIONS TO WINDOWS AT ALL (20 Dec 2026). This used to ask Windows
// three times a read whether the memory was readable (VirtualQuery). On the
// game's big blocks of memory one such question was measured at 0.65 ms, and
// with a recording playing the replay bar reads about 55 cvars a second:
// about 4% of the game's main thread (FPS benchmark, 20 Dec 2026). The reads
// are now simply done inside a guard that catches a bad address, which costs
// nothing when the address is good and gives the same "could not read"
// answer when it is not.
//
// 0 = could not be read or not the cvar named, 1 = read, `length` characters
// (at most `room`) copied into `buffer`.
int CopyOwnCvarText(void *var, const char *name, size_t nameLength, char *buffer, size_t room, size_t &length)
{
    length = 0;
    __try
    {
        const uint8_t *parent = *reinterpret_cast<const uint8_t *const *>(static_cast<const uint8_t *>(var) + 28);
        if (!parent)
        {
            return 0;
        }
        const char *parentName = *reinterpret_cast<const char *const *>(parent + 12);
        if (!parentName || memcmp(parentName, name, nameLength + 1) != 0)
        {
            return 0;
        }
        const char *text = *reinterpret_cast<const char *const *>(parent + 36);
        if (!text)
        {
            return 1;
        }
        while (length < room && text[length] != '\0')
        {
            buffer[length] = text[length];
            length++;
        }
        return 1;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        length = 0;
        return 0;
    }
}

bool ReadOwnCvar(void *var, const char *name, std::string &out)
{
    char buffer[256]; // never past 256 characters, as before
    size_t length = 0;
    if (!CopyOwnCvarText(var, name, std::strlen(name), buffer, sizeof(buffer), length))
    {
        return false;
    }
    out.assign(buffer, length);
    return true;
}
