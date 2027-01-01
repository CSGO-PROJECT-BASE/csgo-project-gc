// Part of refund.cpp: The server's interfaces, its modules, and turning edicts into entities and back
// Not built on its own: refund.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
//-----------------------------------------------------------------------------
// interfaces
//-----------------------------------------------------------------------------

void *s_serverGameDll;
void *s_serverGameClients;
void *s_serverGameEnts;
void *s_serverTools;
void *s_playerInfoManager;
void *s_cvar;
void *s_engine;

CGlobalVars *s_globals;
edict_t *s_edictList;
// 30 Nov 2026: true from LevelShutdown until the next ServerActivate. While a
// map is being swapped the old edict list is freed, so it must not be looked
// for then (see FindEdictListFromPlayer).
bool s_betweenMaps;
int s_edictCount;

void **GetVTable(void *instance)
{
    return *reinterpret_cast<void ***>(instance);
}

template<typename Fn>
Fn VirtualAt(void *instance, int index)
{
    return reinterpret_cast<Fn>(GetVTable(instance)[index]);
}

// Swaps a single vtable entry. Simpler and more reversible than an inline
// detour, and the interface objects here are singletons.
bool PatchVTable(void *instance, int index, void *replacement, void **original)
{
    void **vtable = GetVTable(instance);
    if (!IsReadable(vtable + index, sizeof(void *)))
    {
        return false;
    }

#if defined(_WIN32)
    DWORD oldProtect;
    if (!VirtualProtect(vtable + index, sizeof(void *), PAGE_READWRITE, &oldProtect))
    {
        return false;
    }

    *original = vtable[index];
    vtable[index] = replacement;
    VirtualProtect(vtable + index, sizeof(void *), oldProtect, &oldProtect);
    return true;
#else
    // The vtable may live in relro data (read-only once the loader is done)
    // or, on a binary built without relro, in plain writable .data. Open the
    // page, swap the slot, and put the page back EXACTLY as it was: leaving a
    // writable data page read-only would fault the next global written on it,
    // somewhere far from here, a frame later.
    const uintptr_t pageSize = static_cast<uintptr_t>(sysconf(_SC_PAGESIZE));
    const uintptr_t slot = reinterpret_cast<uintptr_t>(vtable + index);
    void *page = reinterpret_cast<void *>(slot & ~(pageSize - 1));

    int prot = PROT_READ;
    RefreshReadableRanges();
    if (!InReadableRange(slot, slot + sizeof(void *), &prot))
    {
        return false;
    }
    if (!(prot & PROT_WRITE) && mprotect(page, pageSize, prot | PROT_WRITE) != 0)
    {
        return false;
    }

    *original = vtable[index];
    vtable[index] = replacement;

    if (!(prot & PROT_WRITE))
    {
        mprotect(page, pageSize, prot);
    }
    return true;
#endif
}

#if !defined(_WIN32)
// The loaded module whose file name ends in one of the given names -- the
// dedicated server ships server.so / engine.so / libvstdlib.so, a Linux
// listen server the _client.so variants -- as a dlopen handle that dlsym can
// use, plus its address range for PointsIntoModule.
struct LinuxModule
{
    void *handle;
    uintptr_t start;
    uintptr_t end;
};

// Finds a loaded library on Linux by one of its names.
bool FindLinuxModule(const char *const *names, size_t nameCount, LinuxModule &out)
{
    struct Search
    {
        const char *const *names;
        size_t nameCount;
        LinuxModule *out;
        bool found;
    } search{ names, nameCount, &out, false };

    dl_iterate_phdr(
        [](dl_phdr_info *info, size_t, void *data)
        {
            Search *search = static_cast<Search *>(data);
            const char *path = info->dlpi_name;
            if (!path || !*path)
            {
                return 0;
            }
            const char *file = strrchr(path, '/');
            file = file ? file + 1 : path;
            for (size_t i = 0; i < search->nameCount; i++)
            {
                if (strcmp(file, search->names[i]) != 0)
                {
                    continue;
                }
                uintptr_t start = UINTPTR_MAX, end = 0;
                for (int j = 0; j < info->dlpi_phnum; j++)
                {
                    if (info->dlpi_phdr[j].p_type != PT_LOAD)
                    {
                        continue;
                    }
                    const uintptr_t segStart = info->dlpi_addr + info->dlpi_phdr[j].p_vaddr;
                    start = std::min(start, segStart);
                    end = std::max(end, segStart + info->dlpi_phdr[j].p_memsz);
                }
                search->out->handle = dlopen(path, RTLD_LAZY | RTLD_NOLOAD);
                search->out->start = start;
                search->out->end = end;
                search->found = search->out->handle != nullptr;
                return search->found ? 1 : 0;
            }
            return 0;
        },
        &search);

    return search.found;
}

const char *const kServerModuleNames[] = { "server.so", "server_client.so", "server_srv.so" };
const char *const kEngineModuleNames[] = { "engine.so", "engine_client.so", "engine_srv.so" };
const char *const kVstdlibModuleNames[] = { "libvstdlib.so", "libvstdlib_client.so", "libvstdlib_srv.so" };
#endif

void *EdictToBaseEntity(edict_t *edict)
{
    if (!edict || edict->IsFree() || !edict->IsFull())
    {
        return nullptr;
    }

    using Fn = void *(REFUND_CALL *)(REFUND_THIS, edict_t *);
    return VirtualAt<Fn>(s_serverGameEnts, VTable::EdictToBaseEntity)(REFUND_THISCALL(s_serverGameEnts), edict);
}

edict_t *BaseEntityToEdict(void *entity)
{
    using Fn = edict_t *(REFUND_CALL *)(REFUND_THIS, void *);
    return VirtualAt<Fn>(s_serverGameEnts, VTable::BaseEntityToEdict)(REFUND_THISCALL(s_serverGameEnts), entity);
}

void FreeContainingEntity(edict_t *edict)
{
    using Fn = void(REFUND_CALL *)(REFUND_THIS, edict_t *);
    VirtualAt<Fn>(s_serverGameEnts, VTable::FreeContainingEntity)(REFUND_THISCALL(s_serverGameEnts), edict);
}

// IVEngineServer is a long interface and only a couple of slots deep into it
// are used, so confirm the vtable really is where the header says by asking for
// a value we can sanity check before printing through it.
bool EngineUsable(edict_t *playerEdict)
{
    static int state; // 0 unknown, 1 ok, -1 rejected

    if (state)
    {
        return state > 0;
    }

    if (!s_engine)
    {
        state = -1;
        return false;
    }

    using Fn = int(REFUND_CALL *)(REFUND_THIS, const edict_t *);
    int userId = VirtualAt<Fn>(s_engine, VTable::GetPlayerUserId)(REFUND_THISCALL(s_engine), playerEdict);

    state = (userId > 0 && userId < 0x10000) ? 1 : -1;
    Platform::Print("refund: engine interface %s (userid %d)\n", state > 0 ? "ok" : "REJECTED", userId);
    return state > 0;
}

void PrintToPlayer(edict_t *playerEdict, const char *format, ...)
{
    if (!EngineUsable(playerEdict))
    {
        return;
    }

    char message[256];
    va_list args;
    va_start(args, format);
    vsnprintf(message, sizeof(message), format, args);
    va_end(args);

    using Fn = void(REFUND_CALL *)(REFUND_THIS, edict_t *, const char *);
    VirtualAt<Fn>(s_engine, VTable::ClientPrintf)(REFUND_THISCALL(s_engine), playerEdict, message);
}

bool EnsureUserMessageHook(edict_t *playerEdict);


bool ToolsGetKeyValue(void *entity, const char *field, char *value, int maxLength)
{
    using Fn = bool(REFUND_CALL *)(REFUND_THIS, void *, const char *, char *, int);
    return VirtualAt<Fn>(s_serverTools, VTable::GetKeyValue)(REFUND_THISCALL(s_serverTools), entity, field, value, maxLength);
}

