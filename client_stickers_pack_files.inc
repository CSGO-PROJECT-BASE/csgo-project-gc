// Part of client_stickers.cpp: Generated files handed to the game through a pack of our own
// (stickers_generated), and the pure-server check that goes with it
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// --- generated files, through a pack of our own (15 Oct 2026) ---------------
//
// This build will not load loose files under materials\ or models\ (the
// pure whitelist's "from the paks only", applied offline too: a .vmt
// written beside gameinfo.txt was invisible to the game's file system while
// gameinfo.txt itself was seen). So anything generated goes into a small
// VPK of its own under csgo\stickers_generated\, mounted through the
// engine's file system at the head of the GAME path, as the engine mounts
// pak01. One pack per file; never unmounted (the model cache reads packs
// again later); all of them mounted again at start.
const char *GameDirectory();
void *s_fileSystem;            // VFileSystem017: IAppSystem's virtuals, then IFileSystem's own
int s_fsAddVpk = -1;           // AddVPKFile(base name, head/tail): found by its ".vpk" check
int s_fsGetSearchPath = -1;    // found from IsSteam (a two-byte constant return)
bool s_packsOff;

// The check number (CRC32) the game's pack files use.
uint32_t Crc32(const uint8_t *data, size_t size)
{
    static uint32_t table[256];
    if (!table[1])
    {
        for (uint32_t i = 0; i < 256; i++)
        {
            uint32_t c = i;
            for (int k = 0; k < 8; k++)
            {
                c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            }
            table[i] = c;
        }
    }
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < size; i++)
    {
        crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
    }
    return crc ^ 0xFFFFFFFFu;
}

bool Md5(const uint8_t *data, size_t size, uint8_t out[16])
{
    HCRYPTPROV provider = 0;
    HCRYPTHASH hash = 0;
    bool ok = CryptAcquireContextW(&provider, nullptr, nullptr, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT) != 0;
    ok = ok && CryptCreateHash(provider, CALG_MD5, 0, 0, &hash) != 0;
    ok = ok && CryptHashData(hash, data, static_cast<DWORD>(size), 0) != 0;
    DWORD length = 16;
    ok = ok && CryptGetHashParam(hash, HP_HASHVAL, out, &length, 0) != 0;
    if (hash)
    {
        CryptDestroyHash(hash);
    }
    if (provider)
    {
        CryptReleaseContext(provider, 0);
    }
    return ok;
}

struct PackFile
{
    std::string path; // "materials/stickers/generated/x.vmt": forward slashes, lower case
    std::vector<uint8_t> data;
};

template<typename T>
void PutLe(std::vector<uint8_t> &out, T value)
{
    for (size_t i = 0; i < sizeof(T); i++)
    {
        out.push_back(static_cast<uint8_t>(static_cast<uint64_t>(value) >> (8 * i)));
    }
}

// A version 2 VPK holding the files, their data in the directory file itself.
std::vector<uint8_t> WritePack(const std::vector<PackFile> &files)
{
    // the tree: extension, then path, then file, each level ended by an empty name
    std::vector<uint8_t> tree, data;
    std::vector<std::string> extensions;
    for (const PackFile &file : files)
    {
        const size_t dot = file.path.rfind('.');
        const std::string ext = dot == std::string::npos ? "" : file.path.substr(dot + 1);
        if (std::find(extensions.begin(), extensions.end(), ext) == extensions.end())
        {
            extensions.push_back(ext);
        }
    }
    for (const std::string &ext : extensions)
    {
        tree.insert(tree.end(), ext.begin(), ext.end());
        tree.push_back(0);
        std::vector<std::string> dirs;
        for (const PackFile &file : files)
        {
            const size_t dot = file.path.rfind('.');
            if ((dot == std::string::npos ? "" : file.path.substr(dot + 1)) != ext)
            {
                continue;
            }
            const size_t slash = file.path.rfind('/');
            const std::string dir = slash == std::string::npos ? " " : file.path.substr(0, slash);
            if (std::find(dirs.begin(), dirs.end(), dir) == dirs.end())
            {
                dirs.push_back(dir);
            }
        }
        for (const std::string &dir : dirs)
        {
            tree.insert(tree.end(), dir.begin(), dir.end());
            tree.push_back(0);
            for (const PackFile &file : files)
            {
                const size_t dot = file.path.rfind('.');
                const size_t slash = file.path.rfind('/');
                if ((dot == std::string::npos ? "" : file.path.substr(dot + 1)) != ext
                    || (slash == std::string::npos ? " " : file.path.substr(0, slash)) != dir)
                {
                    continue;
                }
                const std::string name = file.path.substr(slash == std::string::npos ? 0 : slash + 1,
                    dot == std::string::npos ? std::string::npos : dot - (slash == std::string::npos ? 0 : slash + 1));
                tree.insert(tree.end(), name.begin(), name.end());
                tree.push_back(0);
                PutLe<uint32_t>(tree, Crc32(file.data.data(), file.data.size()));
                PutLe<uint16_t>(tree, 0);      // preload bytes
                PutLe<uint16_t>(tree, 0x7FFF); // archive: this file
                PutLe<uint32_t>(tree, static_cast<uint32_t>(data.size()));
                PutLe<uint32_t>(tree, static_cast<uint32_t>(file.data.size()));
                PutLe<uint16_t>(tree, 0xFFFF);
                data.insert(data.end(), file.data.begin(), file.data.end());
            }
            tree.push_back(0);
        }
        tree.push_back(0);
    }
    tree.push_back(0);

    std::vector<uint8_t> out;
    PutLe<uint32_t>(out, 0x55AA1234u);
    PutLe<uint32_t>(out, 2);
    PutLe<uint32_t>(out, static_cast<uint32_t>(tree.size()));
    PutLe<uint32_t>(out, static_cast<uint32_t>(data.size()));
    PutLe<uint32_t>(out, 0);  // archive MD5 section
    PutLe<uint32_t>(out, 48); // other MD5 section
    PutLe<uint32_t>(out, 0);  // signature section
    out.insert(out.end(), tree.begin(), tree.end());
    out.insert(out.end(), data.begin(), data.end());
    uint8_t treeMd5[16] = {}, archiveMd5[16] = {}, wholeMd5[16] = {};
    Md5(tree.data(), tree.size(), treeMd5);
    Md5(nullptr, 0, archiveMd5);
    out.insert(out.end(), treeMd5, treeMd5 + 16);
    out.insert(out.end(), archiveMd5, archiveMd5 + 16);
    Md5(out.data(), out.size(), wholeMd5);
    out.insert(out.end(), wholeMd5, wholeMd5 + 16);
    return out;
}

// IFileSystem's own virtuals follow IAppSystem's; IsSteam is the first of
// them and returns a constant ("xor al,al / ret"), so it marks where they
// start. GetSearchPath, nine on (IsSteam, MountSteamContent, AddSearchPath,
// RemoveSearchPath, RemoveAllSearchPaths, RemoveSearchPaths,
// MarkPathIDByRequestOnly, an extra two-argument query, RelativePathToFullPath
// in this build), is tried on "GAME" and must come back with a list naming
// csgo before anything is mounted. Packs are mounted the way AddSearchPath
// mounts pak01 for the game folder: AddVPKFile(base name, head/tail), the
// virtual (much further down the table) that starts by checking the name's
// extension against ".vpk"; it is found by that check.
// The two calls into the file system, guarded so a wrong entry is a logged
// failure rather than a crash (plain functions: no destructors under __try).
using GetSearchPathFn = int(__thiscall *)(void *, const char *, bool, char *, int);
using AddVpkFn = void(__thiscall *)(void *, const char *, int);
bool CallGetSearchPath(void *fs, int index, char *buffer, int size, int *length)
{
#ifdef STICKERS_PROBES
    __try
    {
#endif
        *length = VFunc<GetSearchPathFn>(fs, static_cast<uint32_t>(index * 4))(fs, "GAME", true, buffer, size);
        return true;
#ifdef STICKERS_PROBES
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
#endif
}

bool CallAddVpk(void *fs, int index, const char *name, int addType)
{
#ifdef STICKERS_PROBES
    __try
    {
#endif
        VFunc<AddVpkFn>(fs, static_cast<uint32_t>(index * 4))(fs, name, addType);
        return true;
#ifdef STICKERS_PROBES
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
#endif
}

// sv_pure. The game reports every pack it has open to a pure server, and the
// server kicks a player whose pack it hasn't got the same of ("unrecognized
// vpk file"; engine pure_server.cpp). A generated pack exists on one player's
// machine only, so every one would get its owner kicked. The file system's
// list of files to report (GetUnverifiedFileHashes, which the game empties a
// few at a time while connected) is filtered here: the packs this file
// mounted (MountPack, by file name) are taken out, everything else is
// reported as before.
struct UnverifiedFile // CUnverifiedFileHash
{
    char pathId[260];
    char fileName[260];
    int fraction;
    uint8_t hash[36]; // FileHash_t
};
static_assert(sizeof(UnverifiedFile) == 0x230, "CUnverifiedFileHash is 0x230 bytes in filesystem_stdio");
using UnverifiedFn = int(__thiscall *)(void *, UnverifiedFile *, int);
UnverifiedFn s_ogUnverified;
std::mutex s_ownPacksLock;
std::vector<std::string> s_ownPacks; // "<base>_dir.vpk", lower case
unsigned s_reportsHeld;
unsigned s_reportsPassed;

void NoteOwnPack(const char *base)
{
    std::string name = std::string(base) + "_dir.vpk";
    for (char &c : name)
    {
        c = static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c);
    }
    std::lock_guard<std::mutex> lock(s_ownPacksLock);
    for (const std::string &known : s_ownPacks)
    {
        if (known == name)
        {
            return;
        }
    }
    s_ownPacks.push_back(name);
}

// True when a pack file is one of ours, so it may be replaced.
bool IsOwnPack(const char *fileName)
{
    char lower[260];
    size_t n = 0;
    for (; fileName[n] && n + 1 < sizeof(lower); n++)
    {
        const char c = fileName[n];
        lower[n] = static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c);
    }
    lower[n] = 0;
    // Anything in the folder our packs are written to is ours: nothing else
    // ever lives there (GeneratedDirectory). The engine names a pack as it
    // was mounted -- "<base>.vpk", not "<base>_dir.vpk" -- and with the
    // folder, so a match on the file name alone let packs through and their
    // owner was kicked from a pure server (24 Oct 2026).
    if (strstr(lower, "stickers_generated"))
    {
        return true;
    }
    const char *name = lower;
    for (const char *c = lower; *c; c++)
    {
        if (*c == '\\' || *c == '/')
        {
            name = c + 1;
        }
    }
    std::lock_guard<std::mutex> lock(s_ownPacksLock);
    for (const std::string &known : s_ownPacks)
    {
        if (known == name)
        {
            return true;
        }
        // "<base>.vpk" for "<base>_dir.vpk"
        if (known.size() > 8 && strlen(name) + 4 == known.size() && known.compare(known.size() - 8, 8, "_dir.vpk") == 0
            && strncmp(name, known.c_str(), known.size() - 8) == 0 && strcmp(name + known.size() - 8, ".vpk") == 0)
        {
            return true;
        }
    }
    return false;
}

int __fastcall HkGetUnverifiedFileHashes(void *fs, void *, UnverifiedFile *files, int maxFiles)
{
    int kept = 0;
    // a batch that was all ours is refilled from the list, so the game's
    // own files are not held back by ours
    for (int round = 0; round < 8 && kept < maxFiles; round++)
    {
        const int got = s_ogUnverified(fs, files + kept, maxFiles - kept);
        if (got <= 0)
        {
            break;
        }
        int write = kept;
        for (int read = kept; read < kept + got; read++)
        {
            files[read].pathId[sizeof(files[read].pathId) - 1] = 0;
            files[read].fileName[sizeof(files[read].fileName) - 1] = 0;
            if (IsOwnPack(files[read].fileName))
            {
                if (s_reportsHeld++ < 3 || s_log)
                {
                    Platform::Print("stickers: pure server: [%s] %s (ours, generated here) left out of the file checks\n",
                        files[read].pathId, files[read].fileName);
                }
                continue;
            }
            if (s_reportsPassed++ < 5)
            {
                // what else is reported, so a kick for one of ours is easy to see
                Platform::Print("stickers: pure server: [%s] %s reported to the server\n", files[read].pathId,
                    files[read].fileName);
            }
            if (write != read)
            {
                memcpy(&files[write], &files[read], sizeof(UnverifiedFile));
            }
            write++;
        }
        kept = write;
    }
    return kept;
}

// "[push ebp / mov ebp,esp /] add ecx,<member> [/ pop ebp] / jmp": a call
// passed on to one of the file system's members. Its offset, or -1.
long ThunkMember(const uint8_t *code)
{
    if (!Readable(code, 16))
    {
        return -1;
    }
    size_t at = 0;
    if (code[0] == 0x55 && code[1] == 0x8B && code[2] == 0xEC)
    {
        at = 3;
    }
    long member;
    if (code[at] == 0x81 && code[at + 1] == 0xC1)
    {
        int32_t value;
        memcpy(&value, code + at + 2, 4);
        member = value;
        at += 6;
    }
    else if (code[at] == 0x83 && code[at + 1] == 0xC1)
    {
        member = static_cast<int8_t>(code[at + 2]);
        at += 3;
    }
    else
    {
        return -1;
    }
    if (code[at] == 0x5D)
    {
        at++;
    }
    return code[at] == 0xE9 && member > 0 ? member : -1;
}

// Installed once the file system is found. In IFileSystem,
// GetUnverifiedFileHashes sits 11 before AddVPKFile, right after
// CheckCachedFileHash: both hand the call to the same member (the file
// tracker), and GetWhitelistSpewFlags after them reads a field and returns.
void InstallPureFilter(void **vtable, int addVpk)
{
    const int index = addVpk - 11;
    if (index < 1 || !Readable(vtable + index - 1, 3 * sizeof(void *)))
    {
        Platform::Print("stickers: pure server: the file checks list was not found; generated packs will be reported\n");
        return;
    }
    const long checkCached = ThunkMember(static_cast<const uint8_t *>(vtable[index - 1]));
    const long unverified = ThunkMember(static_cast<const uint8_t *>(vtable[index]));
    const uint8_t *spew = static_cast<const uint8_t *>(vtable[index + 1]);
    const bool spewShape = Readable(spew, 4) && spew[0] == 0x8B && spew[1] == 0x41 && spew[3] == 0xC3;
    if (unverified < 0 || unverified != checkCached || !spewShape)
    {
        Platform::Print("stickers: pure server: the file checks list did not look as expected (%ld %ld %d); generated"
                        " packs will be reported, so play on sv_pure 0\n",
            checkCached, unverified, spewShape ? 1 : 0);
        return;
    }
    DWORD oldProtect;
    if (!VirtualProtect(&vtable[index], sizeof(void *), PAGE_READWRITE, &oldProtect))
    {
        return;
    }
    s_ogUnverified = reinterpret_cast<UnverifiedFn>(vtable[index]);
    vtable[index] = reinterpret_cast<void *>(&HkGetUnverifiedFileHashes);
    VirtualProtect(&vtable[index], sizeof(void *), oldProtect, &oldProtect);
    if (s_log)
    {
        Platform::Print("stickers: pure server: generated packs left out of the file checks (slot %d)\n", index);
    }
}

// Finds the game's file system in the engine.
bool ResolveFileSystem()
{
    if (s_fileSystem)
    {
        return s_fsAddVpk >= 0;
    }
    using CreateInterfaceFn = void *(*)(const char *, int *);
    HMODULE module = GetModuleHandleA("filesystem_stdio.dll");
    auto factory = module ? reinterpret_cast<CreateInterfaceFn>(
                                reinterpret_cast<void *>(GetProcAddress(module, "CreateInterface")))
                          : nullptr;
    s_fileSystem = factory ? factory("VFileSystem017", nullptr) : nullptr;
    if (!s_fileSystem || !Readable(s_fileSystem, 4))
    {
        s_fileSystem = nullptr;
        return false;
    }
    // IAppSystem ends with IsSingleton ("mov al,1 / ret"); IsSteam follows it
    // ("xor al,al / ret" in filesystem_stdio). Both are required, in that
    // order, so a lone constant-returning function cannot be mistaken.
    void **vtable = Read<void **>(s_fileSystem, 0);
    int isSteam = -1;
    char bytes[160] = {};
    for (int i = 7; i <= 12 && Readable(vtable, (i + 1) * sizeof(void *)); i++)
    {
        const uint8_t *code = static_cast<const uint8_t *>(vtable[i]);
        const uint8_t *before = static_cast<const uint8_t *>(vtable[i - 1]);
        if (!Readable(code, 3) || !Readable(before, 3))
        {
            continue;
        }
        snprintf(bytes + strlen(bytes), sizeof(bytes) - strlen(bytes), " %d:%02X%02X%02X", i, code[0], code[1],
            code[2]);
        const bool xorRet = (code[0] == 0x32 || code[0] == 0x33) && code[1] == 0xC0 && code[2] == 0xC3;
        const bool trueRet = before[0] == 0xB0 && before[1] == 0x01 && before[2] == 0xC3;
        if (xorRet && trueRet)
        {
            isSteam = i;
            break;
        }
    }
    if (isSteam < 0 || !Readable(vtable, (isSteam + 9) * sizeof(void *)))
    {
        Platform::Print("stickers: the file system's search path functions were not found (%s); nothing generated\n",
            bytes);
        return false;
    }
    if (s_log)
    {
        Platform::Print("stickers: file system: interface %p, IsSteam at %d (%s)\n", s_fileSystem, isSteam, bytes);
    }
    char paths[4096] = {};
    int length = 0;
    if (!CallGetSearchPath(s_fileSystem, isSteam + 9, paths, sizeof(paths), &length))
    {
        Platform::Print("stickers: the file system's GetSearchPath faulted; nothing generated\n");
        return false;
    }
    for (char *c = paths; *c; c++)
    {
        *c = static_cast<char>(*c >= 'A' && *c <= 'Z' ? *c + 32 : *c);
    }
    if (length <= 0 || !strstr(paths, "csgo"))
    {
        Platform::Print("stickers: the file system's search paths read oddly (%d: \"%.80s\"); nothing generated\n",
            length, paths);
        return false;
    }
    // the module's bounds: only its own code and text are looked at
    const uintptr_t moduleBase = reinterpret_cast<uintptr_t>(module);
    uintptr_t moduleEnd = moduleBase;
    {
        const IMAGE_DOS_HEADER *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(module);
        if (Readable(dos, sizeof(*dos)))
        {
            const IMAGE_NT_HEADERS *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(moduleBase + dos->e_lfanew);
            if (Readable(nt, sizeof(*nt)))
            {
                moduleEnd = moduleBase + nt->OptionalHeader.SizeOfImage;
            }
        }
    }
    auto inModule = [&](uintptr_t at, size_t size) { return at >= moduleBase && at + size <= moduleEnd; };
    int addVpk = -1, hits = 0;
    for (int i = isSteam + 10; i < isSteam + 150 && inModule(reinterpret_cast<uintptr_t>(vtable + i), 2 * sizeof(void *));
         i++)
    {
        const uint8_t *code = static_cast<const uint8_t *>(vtable[i]);
        if (!inModule(reinterpret_cast<uintptr_t>(code), 48))
        {
            break; // past the table
        }
        for (int k = 0; k + 5 <= 48; k++)
        {
            if (code[k] != 0xB9) // mov ecx, imm32
            {
                continue;
            }
            uint32_t target;
            memcpy(&target, code + k + 1, 4);
            const char *text = reinterpret_cast<const char *>(static_cast<uintptr_t>(target));
            if (inModule(target, 5) && memcmp(text, ".vpk", 5) == 0)
            {
                addVpk = i;
                hits++;
                break;
            }
        }
    }
    if (hits != 1)
    {
        Platform::Print("stickers: the file system's AddVPKFile was not found (%d candidates); nothing generated\n",
            hits);
        return false;
    }
    s_fsGetSearchPath = isSteam + 9;
    s_fsAddVpk = addVpk;
    InstallPureFilter(vtable, addVpk);
    if (s_log)
    {
        Platform::Print("stickers: file system: IsSteam at %d, AddVPKFile at %d; GAME is %s\n", isSteam, addVpk, paths);
    }
    return true;
}

// Writes the files into a pack of their own and mounts it. True when the
// engine then sees the first of them.
// The folder the packs live in ("<csgo>\stickers_generated"), made if need be.
bool GeneratedDirectory(char *dir, size_t size);

// True when a file can be made in the folder (made first if need be).
static bool FolderWritable(const char *dir)
{
    CreateDirectoryA(dir, nullptr);
    char probe[MAX_PATH];
    snprintf(probe, sizeof(probe), "%s\\.write_check", dir);
    HANDLE file = CreateFileA(probe, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
        FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (file == INVALID_HANDLE_VALUE)
    {
        return false;
    }
    CloseHandle(file);
    return true;
}

// "<csgo>\stickers_generated" when the game's folder can be written to. A
// game in Program Files run without admin rights can't be, so then the packs
// go to "%LOCALAPPDATA%\CSGO Project\stickers_generated" instead (the
// engine mounts a pack from anywhere). Worked out once.
bool GeneratedDirectory(char *dir, size_t size)
{
    static char s_dir[MAX_PATH];
    if (!s_dir[0])
    {
        const char *gameDir = GameDirectory();
        if (!gameDir[0])
        {
            return false;
        }
        char inGame[MAX_PATH];
        snprintf(inGame, sizeof(inGame), "%sstickers_generated", gameDir);
        if (FolderWritable(inGame))
        {
            snprintf(s_dir, sizeof(s_dir), "%s", inGame);
        }
        else
        {
            char local[MAX_PATH] = {};
            const DWORD got = GetEnvironmentVariableA("LOCALAPPDATA", local, sizeof(local));
            char base[MAX_PATH];
            snprintf(base, sizeof(base), "%s\\CSGO Project", local);
            char fallback[MAX_PATH];
            snprintf(fallback, sizeof(fallback), "%s\\stickers_generated", base);
            if (got > 0 && got < sizeof(local) && (CreateDirectoryA(base, nullptr), FolderWritable(fallback)))
            {
                snprintf(s_dir, sizeof(s_dir), "%s", fallback);
                Platform::Print("stickers: %s can't be written to (no admin rights?); generated stickers go to %s\n", inGame, fallback);
            }
            else
            {
                // neither: keep the game's folder, and the write itself says it failed
                snprintf(s_dir, sizeof(s_dir), "%s", inGame);
                Platform::Print("stickers: neither %s nor %%LOCALAPPDATA%% can be written to; no generated stickers\n", inGame);
            }
        }
    }
    snprintf(dir, size, "%s", s_dir);
    return true;
}

// Mounts "<dir>\<base>_dir.vpk" (asked for as <base>.vpk, as the game asks
// for pak01).
bool MountPack(const char *dir, const char *base)
{
    char mountName[MAX_PATH];
    snprintf(mountName, sizeof(mountName), "%s\\%s.vpk", dir, base);
    if (!CallAddVpk(s_fileSystem, s_fsAddVpk, mountName, 0 /* PATH_ADD_TO_HEAD */))
    {
        Platform::Print("stickers: mounting %s faulted; nothing generated\n", mountName);
        s_packsOff = true;
        return false;
    }
    NoteOwnPack(base);
    return true;
}

// The kept-model packs mounted this session, by base name (one pack can hold
// several models: WriteJobsPack), so each is mounted once. The game's thread only.
std::vector<std::string> s_mountedPacks;

bool PackMounted(const char *base)
{
    for (const std::string &mounted : s_mountedPacks)
    {
        if (_stricmp(mounted.c_str(), base) == 0)
        {
            return true;
        }
    }
    return false;
}

void NoteMounted(const char *base)
{
    if (!PackMounted(base))
    {
        s_mountedPacks.push_back(base);
    }
}

// Packs the finished models into a pack file and gives it to the running game.
bool MountGenerated(const std::vector<PackFile> &files, const char *why_, const char *keepAs = nullptr)
{
    (void)why_;
    if (s_packsOff || files.empty() || !ResolveFileSystem())
    {
        return false;
    }
    char dir[MAX_PATH];
    if (!GeneratedDirectory(dir, sizeof(dir)))
    {
        return false;
    }
    static unsigned s_serial;
    if (s_serial == 0)
    {
        // last session's packs of the session kind (gen_*): written afresh each
        // session. The kept ones (m_*, the models) stay: MountKeptModels.
        char pattern[MAX_PATH];
        snprintf(pattern, sizeof(pattern), "%s\\gen_*_dir.vpk", dir);
        WIN32_FIND_DATAA found;
        HANDLE search = FindFirstFileA(pattern, &found);
        if (search != INVALID_HANDLE_VALUE)
        {
            do
            {
                char old[MAX_PATH];
                snprintf(old, sizeof(old), "%s\\%s", dir, found.cFileName);
                DeleteFileA(old);
            } while (FindNextFileA(search, &found));
            FindClose(search);
        }
    }
    char path[MAX_PATH];
    // the file is <base>_dir.vpk and the mount is asked for <base>.vpk, as
    // the game does for pak01
    char base[MAX_PATH];
    if (keepAs)
    {
        snprintf(base, sizeof(base), "%s", keepAs);
    }
    else
    {
        snprintf(base, sizeof(base), "gen_%08lx_%03u", static_cast<unsigned long>(GetTickCount()), s_serial);
    }
    s_serial++;
    snprintf(path, sizeof(path), "%s\\%s_dir.vpk", dir, base);
    const std::vector<uint8_t> pack = WritePack(files);
    FILE *file = fopen(path, "wb");
    if (!file)
    {
        Platform::Print("stickers: %s could not be written; nothing generated\n", path);
        s_packsOff = true;
        return false;
    }
    fwrite(pack.data(), 1, pack.size(), file);
    fclose(file);

    if (s_log)
    {
        Platform::Print("stickers: %s written (%u bytes); mounting it\n", path, static_cast<unsigned>(pack.size()));
    }
    if (!MountPack(dir, base))
    {
        return false;
    }
    std::vector<uint8_t> back;
    const bool seen = ReadGameFile(files[0].path.c_str(), back) && back.size() == files[0].data.size();
    if (!seen)
    {
        Platform::Print("stickers: %s was mounted but %s is still not seen; nothing generated\n", path,
            files[0].path.c_str());
        s_packsOff = true;
        return false;
    }
    if (s_log)
    {
        Platform::Print("stickers: %s mounted (%u bytes, %u files)\n", path, static_cast<unsigned>(pack.size()),
            static_cast<unsigned>(files.size()));
    }
    return true;
}

