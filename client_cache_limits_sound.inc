// Part of client_cache_limits.cpp: pulled into that file by #include, in the order written there.
// Not built on its own and not in CMakeLists.txt.
//
// CACHES: THE SOUND CACHE.
// The fix to how the engine picks a sound to throw out (FixSoundEvictor: without it a full
// sound cache froze the game for good) and SetSoundLimit (sound_cache_mb).

// THE SOUND CACHE FIX (2 Dec 2026). When a new sound would take the cache
// over its limit, engine.dll's evictor (engine + 0x5DED0) looks through
// every cached sound for the one used longest ago and frees it. Freeing a
// sound that is still being read from disk calls the filesystem's AsyncAbort
// with "wait", while the evictor holds the sound cache's lock, and the read
// needs that lock to finish: the game freezes for good. It also gives up on
// the first sound something still holds a reference to. The engine's own
// 256 MB limit is almost never reached, so this was never seen until the
// limit was lowered (the freeze of 1 December).
//
// The fix is in the evictor's choice. Its loop has, for each candidate,
//
//     mov eax, [ebx+4]      ; the cached sound
//     test eax, eax
//     je next               ; empty slot
//     mov ecx, [eax+8]      ; when it was last used ...
//
// and those first seven bytes are replaced with a jump to
// SoundCandidateCheck, which skips, as well as an empty slot, a sound with
// references ([sound+0xC] not 0) and a sound whose file read is still going
// (its wave's read handle [wave+0x3C] set and its done bits [wave+0x54] & 3
// clear: exactly the test the free function uses before it aborts and
// waits). So the evictor only ever picks a sound it can free at once. The
// bytes are checked before anything is written, and the sound cache's limit
// is only lowered once the fix is in.
const unsigned char kEvictorBytes[] = { 0x8B, 0x43, 0x04, 0x85, 0xC0, 0x74, 0x18, 0x8B, 0x48, 0x08, 0x3B, 0x4D, 0xF4,
    0x73, 0x10, 0x8B, 0x58, 0x04 };
uintptr_t s_soundContinue; // the "mov ecx, [eax+8]" after the patched bytes
uintptr_t s_soundSkip;     // "next"
bool s_evictorFixed, s_evictorTried;

// The check the engine jumps to for each sound it may throw out. Written in
// assembler because it sits in the middle of an engine function.
__declspec(naked) void SoundCandidateCheck()
{
    __asm {
        mov eax, [ebx+4]
        test eax, eax
        jz skip
        cmp dword ptr [eax+0Ch], 0
        jne skip
        push edx
        mov edx, [eax]
        test edx, edx
        jz usable
        cmp dword ptr [edx+3Ch], 0
        je usable
        test byte ptr [edx+54h], 3
        jnz usable
        pop edx
    skip:
        jmp dword ptr [s_soundSkip]
    usable:
        pop edx
        jmp dword ptr [s_soundContinue]
    }
}

// Puts the fix in. True when it is in (now or before).
bool FixSoundEvictor()
{
    if (s_evictorTried)
    {
        return s_evictorFixed;
    }
    s_evictorTried = true;
    HMODULE module = GetModuleHandleA("engine.dll");
    if (!module)
    {
        s_evictorTried = false;
        return false;
    }
    const unsigned char *base = reinterpret_cast<const unsigned char *>(module);
    const IMAGE_DOS_HEADER *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    const IMAGE_NT_HEADERS32 *nt = reinterpret_cast<const IMAGE_NT_HEADERS32 *>(base + dos->e_lfanew);
    const IMAGE_SECTION_HEADER *section = IMAGE_FIRST_SECTION(nt);
    unsigned char *found = nullptr;
    int matches = 0;
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section)
    {
        if (!(section->Characteristics & IMAGE_SCN_MEM_EXECUTE))
        {
            continue;
        }
        unsigned char *at = const_cast<unsigned char *>(base) + section->VirtualAddress;
        const size_t size = section->Misc.VirtualSize;
        for (size_t offset = 0; offset + sizeof(kEvictorBytes) <= size; ++offset)
        {
            if (at[offset] == kEvictorBytes[0] && memcmp(at + offset, kEvictorBytes, sizeof(kEvictorBytes)) == 0)
            {
                found = at + offset;
                ++matches;
            }
        }
    }
    if (matches != 1)
    {
        Platform::Print("caches: the sound cache's evictor was not found (%d matches); the sound cache keeps the game's own "
                        "limit\n",
            matches);
        return false;
    }
    s_soundContinue = reinterpret_cast<uintptr_t>(found) + 7;
    s_soundSkip = reinterpret_cast<uintptr_t>(found) + 7 + 0x18;
    unsigned char patch[7];
    patch[0] = 0xE9;
    const int32_t relative = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&SoundCandidateCheck) -
        (reinterpret_cast<uintptr_t>(found) + 5));
    memcpy(patch + 1, &relative, 4);
    patch[5] = 0x90;
    patch[6] = 0x90;
    DWORD oldProtect = 0;
    if (!VirtualProtect(found, sizeof(patch), PAGE_EXECUTE_READWRITE, &oldProtect))
    {
        Platform::Print("caches: the sound cache's evictor could not be fixed; the sound cache keeps the game's own limit\n");
        return false;
    }
    memcpy(found, patch, sizeof(patch));
    VirtualProtect(found, sizeof(patch), oldProtect, &oldProtect);
    FlushInstructionCache(GetCurrentProcess(), found, sizeof(patch));
    s_evictorFixed = true;
    Platform::Print("caches: sound cache evictor fixed (skips sounds still loading or still held) at engine + 0x%X\n",
        static_cast<unsigned>(reinterpret_cast<uintptr_t>(found) - reinterpret_cast<uintptr_t>(base)));
    return true;
}

// Raises the size of the engine's sound cache. It is never made smaller than the
// engine's own limit without the evictor fix, because that is what froze the
// game.
void SetSoundLimit(unsigned wantMb)
{
    const unsigned limit = *s_soundLimit;
    if (limit == 0 || limit == 0xFFFFFFFFu)
    {
        return; // the sound system has not started yet (or has no limit at all)
    }
    const unsigned want = wantMb * kMb;
    if (limit == want)
    {
        return; // already the GC's
    }
    // Never below the engine's own limit without the fix: that is the freeze.
    // Raising it (18 Dec 2026: 300 MB, so big gunfights stop throwing sounds
    // out and reading them from disk again) needs no fix, but it goes in
    // anyway, so the evictor is safe whatever the limit.
    if (!FixSoundEvictor() && want < limit)
    {
        return;
    }
    if (!s_soundLimitWas)
    {
        s_soundLimitWas = limit;
    }
    *s_soundLimit = want;
    Platform::Print("caches: sound cache limit %u MB (the game's own was %u MB); it holds %u MB and makes room as sounds "
                    "load\n",
        wantMb, s_soundLimitWas / kMb, *s_soundHeld / kMb);
}

// THE SOUND CACHE GIVES MEMORY BACK WHEN A PC RUNS SHORT (20 Dec 2026). The
// why and the sums are in client_sound_shed.h. This is the part that reads
// the game's free memory and calls the engine.
//
// The engine's throwing-out function takes one number, how many bytes to
// free, frees the sounds used longest ago until it has freed that many (or
// has none left that it can free), and takes the sound cache's own lock
// itself. With the 2 Dec fix in, it never picks a sound that is still
// loading or still held, so calling it is the same thing the engine does
// itself every time a new sound loads into a full cache. It is called from
// the game's main thread, a few MB every quarter second, only while short.
using EvictFn = void(__stdcall *)(unsigned bytes);
constexpr DWORD kShedCheckMs = 250;
EvictFn s_evict;
bool s_evictTried, s_shedOffSaid;
bool s_soundShort;         // the cache is giving memory back and its limit is the GC's short one
DWORD s_shedCheckedAt;
unsigned s_shedOwnLimit;   // the engine's own limit, for "sound_cache_mb" "0"
unsigned s_shedThrownKb, s_shedGoes;

// The start of the engine's throwing-out function, checked byte for byte.
// Only after FixSoundEvictor has found the one place the fix goes.
bool FindEvictFn()
{
    if (s_evictTried)
    {
        return s_evict != nullptr;
    }
    s_evictTried = true;
    if (!s_evictorFixed || !s_soundContinue)
    {
        s_evictTried = false; // the fix is not in yet: look again later
        return false;
    }
    const uintptr_t start = s_soundContinue - 7 - SoundShed::kEvictorStartBack;
    if (!SameBytes(reinterpret_cast<const void *>(start), SoundShed::kEvictorStartBytes, sizeof(SoundShed::kEvictorStartBytes)))
    {
        return false;
    }
    s_evict = reinterpret_cast<EvictFn>(start);
    return true;
}

bool CallEvict(unsigned bytes)
{
    __try
    {
        s_evict(bytes);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

// Gives sound memory back when the PC runs short. Does nothing unless the
// evictor fix is in.
void ShedSoundsWhenShort(DWORD now)
{
    if (s_shedCheckedAt && now - s_shedCheckedAt < kShedCheckMs)
    {
        return;
    }
    s_shedCheckedAt = now ? now : 1;
    if (!s_soundLimit || s_soundOff)
    {
        return;
    }
    const unsigned limit = *s_soundLimit;
    if (limit == 0 || limit == 0xFFFFFFFFu)
    {
        return; // the sound system has not started yet (or has no limit at all)
    }
    if (!s_shedOwnLimit)
    {
        s_shedOwnLimit = s_soundLimitWas ? s_soundLimitWas : limit;
    }
    const GCConfig &config = GetConfig();
    SoundShed::Settings settings;
    settings.fullLimitBytes = config.SoundCacheMb() > 0 ? static_cast<unsigned>(config.SoundCacheMb()) * kMb : s_shedOwnLimit;
    settings.shortLimitBytes = static_cast<unsigned>(config.SoundCacheShortMb()) * kMb;
    settings.startFreeMb = static_cast<unsigned>(config.SoundCacheShortFreeMb());
    if (!SoundShed::Enabled(settings) && !s_soundShort)
    {
        return;
    }
    MEMORYSTATUSEX status;
    memset(&status, 0, sizeof(status));
    status.dwLength = sizeof(status);
    if (!GlobalMemoryStatusEx(&status) || status.ullTotalVirtual == 0)
    {
        return;
    }
    const unsigned freeMb = static_cast<unsigned>(status.ullAvailVirtual >> 20);
    const bool isShort = SoundShed::NowShort(s_soundShort, freeMb, settings);
    if (!isShort)
    {
        if (s_soundShort)
        {
            s_soundShort = false;
            *s_soundLimit = settings.fullLimitBytes;
            Platform::Print("caches: memory has room again (%u MB free): sound cache limit back to %u MB; it gave back about "
                            "%u MB in %u goes\n",
                freeMb, settings.fullLimitBytes / kMb, s_shedThrownKb / 1024, s_shedGoes);
            s_shedThrownKb = 0;
            s_shedGoes = 0;
        }
        return; // with room nothing here touches the cache
    }
    if (!s_soundShort)
    {
        // Never without the fix and the checked function: without them the
        // cache is left exactly as it is.
        if (!FixSoundEvictor() || !FindEvictFn())
        {
            if (!s_shedOffSaid)
            {
                s_shedOffSaid = true;
                Platform::Print("caches: memory is short (%u MB free) but the engine's way to throw sounds out was not found; "
                                "the sound cache is left alone\n",
                    freeMb);
            }
            return;
        }
        s_soundShort = true;
        Platform::Print("caches: memory is short (%u MB free): the sound cache gives memory back, from %u MB down towards "
                        "%u MB, a little at a time\n",
            freeMb, *s_soundHeld / kMb, settings.shortLimitBytes / kMb);
    }
    const unsigned held = *s_soundHeld;
    const unsigned bytes = SoundShed::BytesToThrowOut(true, freeMb, held, settings);
    if (bytes)
    {
        if (!CallEvict(bytes))
        {
            // It faulted: never call it again, and put the full limit back.
            s_evict = nullptr;
            s_soundShort = false;
            s_shedOffSaid = true;
            *s_soundLimit = settings.fullLimitBytes;
            Platform::Print("caches: throwing sounds out failed; the sound cache is left alone from now on\n");
            return;
        }
        const unsigned after = *s_soundHeld;
        if (after < held)
        {
            s_shedThrownKb += (held - after) / 1024;
        }
        ++s_shedGoes;
    }
    const unsigned want = SoundShed::LimitFor(true, *s_soundHeld, settings);
    if (*s_soundLimit != want)
    {
        *s_soundLimit = want;
    }
}

// SOUNDS GIVEN BACK AT THE MAIN MENU (22 Dec 2026). The why and the sums are
// in client_sound_shed.h. StartSoundGiveBack is called by the menu clear
// (FlushModelsAtMenu) once per visit to the main menu after a match;
// StopSoundGiveBack as soon as a map is loading or being played, so nothing
// is ever thrown out by this during a match. The same checked engine function
// as above does the work, on the game's main thread.
//
// Before every go the engine itself is asked whether a map is being played,
// joined or loaded (GameIsBusy, written in the menu clear's part file where
// the engine's table is known). The menu clear only looks every five seconds,
// which would let a player who starts a match straight after the clear lose
// sounds just loaded for the new map (review of 22 Dec 2026).
bool GameIsBusy();
bool s_menuGive;            // giving back now
DWORD s_menuGiveCheckedAt;
unsigned s_menuGiveFromKb, s_menuGiveGoes;
char s_menuGiveAfter[64];

// At the main menu after a map: starts giving sound memory back, a bit at a
// time.
void StartSoundGiveBack(const char *playedMap)
{
    if (!s_soundLimit || s_soundOff || s_shedOffSaid)
    {
        return;
    }
    const unsigned limit = *s_soundLimit;
    if (limit == 0 || limit == 0xFFFFFFFFu)
    {
        return;
    }
    const int keepMb = GetConfig().SoundCacheMenuMb();
    if (keepMb <= 0 || *s_soundHeld <= static_cast<unsigned>(keepMb) * kMb)
    {
        return; // switched off, or nothing to give
    }
    if (!FixSoundEvictor() || !FindEvictFn())
    {
        Platform::Print("caches: at the main menu: the engine's way to throw sounds out was not found; the sound cache is "
                        "left alone\n");
        return;
    }
    s_menuGive = true;
    s_menuGiveCheckedAt = 0;
    s_menuGiveFromKb = *s_soundHeld / 1024;
    s_menuGiveGoes = 0;
    strncpy_s(s_menuGiveAfter, playedMap ? playedMap : "", _TRUNCATE);
}

void StopSoundGiveBack(const char *why)
{
    if (!s_menuGive)
    {
        return;
    }
    s_menuGive = false;
    Platform::Print("caches: at the main menu after %s: sounds given back, %u MB down to %u MB in %u goes (%s)\n",
        s_menuGiveAfter, s_menuGiveFromKb / 1024, *s_soundHeld / kMb, s_menuGiveGoes, why);
}

// One step of giving sound memory back at the menu.
void GiveSoundsBackAtMenu(DWORD now)
{
    if (!s_menuGive)
    {
        return;
    }
    if (s_menuGiveCheckedAt && now - s_menuGiveCheckedAt < kShedCheckMs)
    {
        return;
    }
    s_menuGiveCheckedAt = now ? now : 1;
    if (!s_evict || !s_soundLimit)
    {
        s_menuGive = false;
        return;
    }
    if (GameIsBusy())
    {
        StopSoundGiveBack("a map is loading or a match started");
        return;
    }
    const unsigned keep = static_cast<unsigned>(GetConfig().SoundCacheMenuMb()) * kMb;
    const unsigned held = *s_soundHeld;
    const unsigned bytes = SoundShed::MenuBytesToThrowOut(held, keep);
    if (!bytes)
    {
        StopSoundGiveBack("done");
        return;
    }
    if (!CallEvict(bytes))
    {
        // It faulted: never call it again, here or when memory is short.
        s_evict = nullptr;
        s_shedOffSaid = true;
        s_menuGive = false;
        Platform::Print("caches: throwing sounds out at the menu failed; the sound cache is left alone from now on\n");
        return;
    }
    ++s_menuGiveGoes;
    const unsigned after = *s_soundHeld;
    if (!SoundShed::MenuKeepGoing(held, after, keep, s_menuGiveGoes))
    {
        StopSoundGiveBack(after <= keep ? "done" : "the rest is in use");
    }
}
