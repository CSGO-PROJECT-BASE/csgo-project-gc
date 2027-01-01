// Part of client_stickers.cpp: Which faces take a sticker, how far it stands off the gun, and the guard
// against decal batches too big to draw
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// --- the engine's rules for which faces take a sticker ------------------------------
//
// studiorender's AddDecal (CStudioRender::AddDecal, r_studiodecal.cpp) decides
// per vertex whether it is "front-facing" (its normal within an angle of the
// sticker's direction) and, with noPokethru, whether it is "in the valid
// area" (within m_flMaxDepth = max(radius, 8) of the ray's start along the
// sticker's direction). A triangle needs all three corners front-facing and
// at least one in the valid area. With the player-spray flag it also throws
// out every vertex more than the radius below the ray's start -- harsh: a
// triangle with one such corner goes, and that cut stickers short on scopes
// and left slivers of gun showing through them on bevels (14 Oct 2026).
//
// So the player-spray flag is not used any more. Instead, while one of our
// stickers is being wrapped, the two constants are changed in place:
//   facing  0.1 (84 degrees) -> s_facing (default -0.05, a shade past 90:
//           every face turned towards the sticker at all takes it, so the
//           rounded bevels along a panel line are covered rather than left
//           as strips of gun showing through -- 0.2 did that, 14 Oct);
//   depth   8 -> half the sticker's half-size (or s_depth, if set) either
//           side of the surface: what keeps a sticker on a tube, a rail or a
//           grip from going on round the side. (The 8 is the value taken whenever the
//           radius is under 8 -- the compare is against a copy of it
//           elsewhere -- so what goes in here is the depth itself, not a
//           floor: 0 drew nothing, 14 Oct.)
// Both are put back straight after, so the game's own decals are untouched.
//
//   10005DC3  C7 45 D4 00 00 00 41   mov [ebp-2Ch], 8.0      ; m_flMaxDepth floor
//   10005DCA  8A 55 13               mov dl, [ebp+13h]       ; player spray?
//   10005DCD  C7 45 D8 00 00 80 3E   mov [ebp-28h], 0.25     ; cosine, spray
//   10005DD4  84 D2 / 75 07          test dl, dl / jne
//   10005DD8  C7 45 D8 CD CC CC 3D   mov [ebp-28h], 0.1      ; cosine, otherwise
float s_facing = -0.05f;
float s_depth = 0.0f; // 0: half the half-size

struct DecalRules
{
    uint8_t *site;  // studiorender.dll + 5DC3h, or null
    bool looked;
};
DecalRules s_rules;

// Finds the numbers in the drawing DLL that limit how many stickers can be
// drawn.
void FindDecalRules()
{
    if (s_rules.looked)
    {
        return;
    }
    s_rules.looked = true;
    static const uint8_t kSite[] = { 0xC7, 0x45, 0xD4, 0x00, 0x00, 0x00, 0x41, 0x8A, 0x55, 0x13, 0xC7, 0x45, 0xD8,
        0x00, 0x00, 0x80, 0x3E, 0x84, 0xD2, 0x75, 0x07, 0xC7, 0x45, 0xD8, 0xCD, 0xCC, 0xCC, 0x3D };
    HMODULE module = GetModuleHandleA("studiorender.dll");
    uint8_t *at = module ? reinterpret_cast<uint8_t *>(module) + 0x5DC3 : nullptr;
    if (at && Readable(at, sizeof(kSite)) && !memcmp(at, kSite, sizeof(kSite)))
    {
        s_rules.site = at;
    }
    else
    {
        Platform::Print("stickers: studiorender's decal rules not found; stickers wrap with the game's own rules\n");
    }
}

// The rules changed for the length of a scope, then put back.
class ScopedDecalRules
{
public:
    explicit ScopedDecalRules(float halfSize)
    {
        Change(s_depth > 0.0f ? s_depth : 0.5f * halfSize, s_facing);
    }
    // rules of the caller's own (the grid's: far fewer of the gun's faces)
    ScopedDecalRules(float depth, float facing, bool)
    {
        Change(depth, facing);
    }
    ~ScopedDecalRules()
    {
        if (!m_on)
        {
            return;
        }
        static const float eight = 8.0f, tenth = 0.1f;
        memcpy(s_rules.site + 3, &eight, sizeof(float));
        memcpy(s_rules.site + 24, &tenth, sizeof(float));
        FlushInstructionCache(GetCurrentProcess(), s_rules.site, 32);
        VirtualProtect(s_rules.site, 32, m_oldProtect, &m_oldProtect);
    }

private:
    void Change(float depth, float facing)
    {
        FindDecalRules();
        if (!s_rules.site || !s_tight)
        {
            return;
        }
        if (!VirtualProtect(s_rules.site, 32, PAGE_EXECUTE_READWRITE, &m_oldProtect))
        {
            return;
        }
        m_on = true;
        memcpy(s_rules.site + 3, &depth, sizeof(float));
        memcpy(s_rules.site + 24, &facing, sizeof(float));
        FlushInstructionCache(GetCurrentProcess(), s_rules.site, 32);
    }

    bool m_on = false;
    DWORD m_oldProtect = 0;
};


// --- how far a sticker stands off the gun --------------------------------------------
//
// studiorender draws a model decal's vertices 0.1 units out along their
// normals (r_studiodecal.cpp, DrawMultiBoneDecals and the flexed and
// single-bone versions: "a little extra offset for hardware skinning"). At a
// hard edge the gun's vertices are doubled with different normals, so the two
// sides of the sticker are pushed apart and the gun shows through the gap as a
// thin line. "lift <units>" (default 0.005, next to nothing: our sticker
// materials are flagged as decals instead, which gives them a depth bias --
// DecalBias) sets that distance for every model decal: the three loads of
// the 0.1 are pointed at s_lift instead.
//   10006979 / 100071B2 / 1000772A:  F3 0F 10 0D E8 AD 07 10   movss xmm1, [0.1f]
float s_lift = 0.005f;
alignas(16) float s_liftValue = 0.1f; // what the patched loads read

// Studiorender keeps at most 2048 decal indices per material on a model
// (MAX_DECAL_INDICES_PER_MODEL, r_studiodecal.cpp) and retires that
// material's oldest decals to stay under it. A wrapped sticker on a dense
// gun is 4,000-8,000 indices, so the same sticker in several slots (one
// material) lost its earlier copies as later ones went on: the 6th and 7th
// vanished when the 8th or 9th was applied (15 Oct 2026). The two compares
// of that loop ("cmp [eax+10h], 800h", at the loop's head and foot) are
// pointed into csgc.dll (6 Dec 2026): 16384 for sticker materials only, the
// game's own 2048 for every other decal (it was 32767 for all from 15 Oct).
//
// WHY NOT 32767: THE FREEZE ON DUST 2 AND INFERNO (6 Dec 2026). The loop
// runs BEFORE the new decal is added, so a material can hold the budget plus
// one whole decal. Every model decal of one material is drawn in a single
// dynamic mesh, and shaderapidx9's dynamic index buffer holds 32768 indices:
// one more ("too many indices for index buffer. . tell a programmer
// (34716>32768)") is a fatal Error(). That error is raised on the material
// system's drawing thread, and the engine's error handler minimises the game
// window from there (ShowWindow), which needs the main thread, which is
// waiting for the drawing thread: the game freezes for good and has to be
// ended in Task Manager. With the budget at 32767 any door or prop that
// collected enough bullet holes, scorch marks or blood of one material did
// this (caught on Inferno's door_a in a bot game, 6 Dec 2026, and the same
// freeze players had on Dust 2). 16384 leaves room for one more decal of up
// to 16384 indices, doors and props are back to the game's own 2048, and
// GuardDecalDraws below skips drawing any material
// that still comes out over 32768, so that can never freeze the game again.
void GuardDecalDraws();
// Which budget a decal material gets (6 Dec 2026): the game's own 2,048 for
// everything (bullet holes, scorch marks and blood on doors, props, players),
// and 16,384 only for sticker materials (shader WeaponDecal), which is what
// the higher budget was ever for.
constexpr int kStockDecalBudget = 2048;
constexpr int kStickerDecalBudget = 16384;
volatile LONG s_stickerBudgetUses;

int s_decalBudgetTestAll; // TEST ONLY: csgo_gc/decal_freeze_test.txt puts every decal back to the old 32767 (to check the fatal error guard)

// How many triangles a sticker with this material may use.
int __cdecl DecalBudgetFor(void *material)
{
    if (s_decalBudgetTestAll)
    {
        return s_decalBudgetTestAll;
    }
    if (!material)
    {
        return kStockDecalBudget;
    }
    __try
    {
        void **table = *reinterpret_cast<void ***>(material);
        using NameFn = const char *(__thiscall *)(void *);
        const char *shader = reinterpret_cast<NameFn>(table[49])(material); // IMaterial::GetShaderName
        if (shader && !_strnicmp(shader, "WeaponDecal", 11)) // runs as "WeaponDecal_dx9"
        {
            InterlockedIncrement(&s_stickerBudgetUses);
            return kStickerDecalBudget;
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    return kStockDecalBudget;
}

// Replaces "cmp dword ptr [eax+10h], 800h" (eax: the DecalMaterial_t, its
// first field the IMaterial): the same compare against that material's
// budget, flags left for the jle / jg after it.
__declspec(naked) void DecalBudgetCompare()
{
    __asm
    {
        push ecx
        push edx
        push eax
        push dword ptr [eax]
        call DecalBudgetFor
        add esp, 4
        mov ecx, eax
        pop eax
        cmp dword ptr [eax + 0x10], ecx
        pop edx
        pop ecx
        ret
    }
}

bool PatchCallSite(uint8_t *site, size_t length, void *target);

// Raises the engine's limit for stickers in one draw.
void RaiseDecalBudget()
{
    static bool s_tried;
    if (s_tried)
    {
        return;
    }
    HMODULE module = GetModuleHandleA("studiorender.dll");
    if (!module)
    {
        return;
    }
    s_tried = true;
    static const uint32_t kSites[] = { 0x5F6E, 0x5FA3 };
    static const uint8_t kHead[] = { 0x81, 0x78, 0x10, 0x00, 0x08, 0x00, 0x00, 0x7E }; // cmp / jle
    static const uint8_t kFoot[] = { 0x81, 0x78, 0x10, 0x00, 0x08, 0x00, 0x00, 0x7F }; // cmp / jg
    uint8_t *head = reinterpret_cast<uint8_t *>(module) + kSites[0];
    uint8_t *foot = reinterpret_cast<uint8_t *>(module) + kSites[1];
    if (!Readable(head, sizeof(kHead)) || memcmp(head, kHead, sizeof(kHead)) != 0 || !Readable(foot, sizeof(kFoot))
        || memcmp(foot, kFoot, sizeof(kFoot)) != 0)
    {
        Platform::Print("stickers: studiorender's decal budget not found; the same sticker in many slots may lose its "
                        "earlier copies\n");
        GuardDecalDraws();
        return;
    }
    const bool ok = PatchCallSite(head, 7, reinterpret_cast<void *>(&DecalBudgetCompare)) &&
                    PatchCallSite(foot, 7, reinterpret_cast<void *>(&DecalBudgetCompare));
    Platform::Print("stickers: studiorender's decal budget: %d indices a material for stickers, the game's own %d for every "
                    "other decal%s\n",
        kStickerDecalBudget, kStockDecalBudget, ok ? "" : " -- could not be changed");
    GuardDecalDraws();
}

// --- no model decal batch too big to draw (6 Dec 2026) ---------------------
//
// See RaiseDecalBudget. studiorender draws a material's model decals in
// three places, each starting a dynamic mesh with that material's index
// count; each is pointed into csgc.dll first, and a material over 32768
// indices is skipped for that frame (counted, and said once a minute at
// most). The next decal on that model retires the old ones back under the
// budget.
//   7C14  8B 47 10 89 44 24 18 85 C0   mov eax,[edi+10h] / mov [esp+18h],eax / test eax,eax   (one decal material)
//   79C5  8B 44 24 14 8D 4C 24 20 0F B7 58 2A 8B 78 10   (array draw, first loop; skip goes to 7A75)
//   7B0F  the same 15 bytes                               (array draw, second loop; skip goes to 7BC9)
constexpr int kMaxDecalDrawIndices = 32768; // shaderapidx9's dynamic index buffer
volatile LONG s_decalDrawSkips;
volatile LONG s_decalDrawSkipsArray1;
volatile LONG s_decalDrawSkipsArray2;
LONG s_decalDrawLimit = 32768; // TEST ONLY: csgo_gc/decal_limit_test.txt makes it 1500, to see the skips work
LONG s_decalDrawSkipsSaid;
volatile LONG s_decalDrawMax; // the most indices of one decal material seen at a draw
LONG s_decalDrawMaxSaid;
uintptr_t s_arrayDecalSkip1;
uintptr_t s_arrayDecalSkip2;
bool s_decalDrawsGuarded;

__declspec(naked) void DecalMaterialCountCheck()
{
    __asm
    {
        mov eax, dword ptr [edi + 0x10]
        cmp eax, dword ptr [s_decalDrawMax]
        jle notmax
        mov dword ptr [s_decalDrawMax], eax
    notmax:
        cmp eax, dword ptr [s_decalDrawLimit]
        jle fits
        lock inc dword ptr [s_decalDrawSkips]
        xor eax, eax
    fits:
        mov dword ptr [esp + 0x1C], eax
        test eax, eax
        ret
    }
}

// Checks the count before the engine's array draw, first place. Assembler,
// because it sits inside an engine function.
__declspec(naked) void ArrayDecalCountCheck1()
{
    __asm
    {
        mov eax, dword ptr [esp + 0x18]
        lea ecx, [esp + 0x24]
        movzx ebx, word ptr [eax + 0x2A]
        mov edi, dword ptr [eax + 0x10]
        cmp edi, dword ptr [s_decalDrawMax]
        jle notmax
        mov dword ptr [s_decalDrawMax], edi
    notmax:
        cmp edi, dword ptr [s_decalDrawLimit]
        jg skip
        ret
    skip:
        lock inc dword ptr [s_decalDrawSkips]
        lock inc dword ptr [s_decalDrawSkipsArray1]
        add esp, 4
        jmp dword ptr [s_arrayDecalSkip1]
    }
}

// Checks the count before the engine's array draw, second place.
__declspec(naked) void ArrayDecalCountCheck2()
{
    __asm
    {
        mov eax, dword ptr [esp + 0x18]
        lea ecx, [esp + 0x24]
        movzx ebx, word ptr [eax + 0x2A]
        mov edi, dword ptr [eax + 0x10]
        cmp edi, dword ptr [s_decalDrawMax]
        jle notmax
        mov dword ptr [s_decalDrawMax], edi
    notmax:
        cmp edi, dword ptr [s_decalDrawLimit]
        jg skip
        ret
    skip:
        lock inc dword ptr [s_decalDrawSkips]
        lock inc dword ptr [s_decalDrawSkipsArray2]
        add esp, 4
        jmp dword ptr [s_arrayDecalSkip2]
    }
}

bool PatchCallSite(uint8_t *site, size_t length, void *target)
{
    DWORD oldProtect;
    if (!VirtualProtect(site, length, PAGE_EXECUTE_READWRITE, &oldProtect))
    {
        return false;
    }
    const int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(target) - (reinterpret_cast<uintptr_t>(site) + 5));
    site[0] = 0xE8;
    memcpy(site + 1, &rel, 4);
    memset(site + 5, 0x90, length - 5);
    VirtualProtect(site, length, oldProtect, &oldProtect);
    FlushInstructionCache(GetCurrentProcess(), site, length);
    return true;
}

// Stops a draw that would go past the graphics card's index limit, which used to
// be a fatal error.
void GuardDecalDraws()
{
    static bool s_tried;
    if (s_tried)
    {
        return;
    }
    HMODULE module = GetModuleHandleA("studiorender.dll");
    if (!module)
    {
        return;
    }
    s_tried = true;
    uint8_t *base = reinterpret_cast<uint8_t *>(module);
    static const uint8_t kOne[] = { 0x8B, 0x47, 0x10, 0x89, 0x44, 0x24, 0x18, 0x85, 0xC0, 0x0F, 0x84 };
    static const uint8_t kArray[] = { 0x8B, 0x44, 0x24, 0x14, 0x8D, 0x4C, 0x24, 0x20, 0x0F, 0xB7, 0x58, 0x2A, 0x8B, 0x78, 0x10, 0xE8 };
    static const uint8_t kSkip1[] = { 0x8B, 0x5C, 0x24, 0x0C, 0x8B, 0x44, 0x24, 0x10, 0x8B, 0x55, 0x18 }; // 7A75
    static const uint8_t kSkip2[] = { 0x8B, 0x5C, 0x24, 0x10, 0x8B, 0x44, 0x24, 0x0C, 0x8B, 0x55, 0x18 }; // 7BC9
    uint8_t *one = base + 0x7C14;
    uint8_t *array1 = base + 0x79C5;
    uint8_t *array2 = base + 0x7B0F;
    uint8_t *skip1 = base + 0x7A75;
    uint8_t *skip2 = base + 0x7BC9;
    if (!Readable(one, sizeof(kOne)) || memcmp(one, kOne, sizeof(kOne)) || !Readable(array1, sizeof(kArray)) ||
        memcmp(array1, kArray, sizeof(kArray)) || !Readable(array2, sizeof(kArray)) || memcmp(array2, kArray, sizeof(kArray)) ||
        !Readable(skip1, sizeof(kSkip1)) || memcmp(skip1, kSkip1, sizeof(kSkip1)) || !Readable(skip2, sizeof(kSkip2)) ||
        memcmp(skip2, kSkip2, sizeof(kSkip2)))
    {
        Platform::Print("stickers: studiorender's decal drawing is not as expected; model decals are not guarded against "
                        "the 32768 index limit\n");
        return;
    }
    if (GetFileAttributesA("csgo_gc/decal_freeze_test.txt") != INVALID_FILE_ATTRIBUTES)
    {
        s_decalBudgetTestAll = 32767;
        s_decalDrawLimit = 0x7FFFFFFF;
        Platform::Print("stickers: TEST: every model decal back to the old 32767 budget and nothing skipped (csgo_gc/decal_freeze_test.txt)\n");
    }
    if (GetFileAttributesA("csgo_gc/decal_limit_test.txt") != INVALID_FILE_ATTRIBUTES)
    {
        s_decalDrawLimit = 1500;
        Platform::Print("stickers: TEST: model decal materials over 1500 indices are skipped (csgo_gc/decal_limit_test.txt)\n");
    }
    s_arrayDecalSkip1 = reinterpret_cast<uintptr_t>(skip1);
    s_arrayDecalSkip2 = reinterpret_cast<uintptr_t>(skip2);
    bool ok = PatchCallSite(one, 9, reinterpret_cast<void *>(&DecalMaterialCountCheck));
    ok = PatchCallSite(array1, 15, reinterpret_cast<void *>(&ArrayDecalCountCheck1)) && ok;
    ok = PatchCallSite(array2, 15, reinterpret_cast<void *>(&ArrayDecalCountCheck2)) && ok;
    s_decalDrawsGuarded = ok;
    Platform::Print("stickers: model decals over %d indices of one material are no longer drawn (the game froze on them)%s\n",
        kMaxDecalDrawIndices, ok ? "" : " -- not all three places could be changed");
}

// Writes to the log how many draws were skipped for being over the limit.
void ReportDecalDrawSkips()
{
    const LONG most = s_decalDrawMax;
    if (most >= s_decalDrawMaxSaid + 2048)
    {
        Platform::Print("stickers: the most indices of one model decal material drawn so far: %ld (the limit is %d; "
                        "sticker budget used %ld times)\n",
            static_cast<long>(most), kMaxDecalDrawIndices, static_cast<long>(s_stickerBudgetUses));
        s_decalDrawMaxSaid = most;
    }
    const LONG skips = s_decalDrawSkips;
    if (skips != s_decalDrawSkipsSaid)
    {
        Platform::Print("stickers: %ld model decal draws skipped so far for being over %ld indices of one material (would have frozen the game; "
                        "%ld of them in the array draw's first loop, %ld in its second)\n",
            static_cast<long>(skips), static_cast<long>(s_decalDrawLimit), static_cast<long>(s_decalDrawSkipsArray1),
            static_cast<long>(s_decalDrawSkipsArray2));
        s_decalDrawSkipsSaid = skips;
    }
}

// Lifts stickers a hair off the gun, so they do not flicker into it.
void ApplyLift()
{
    static bool s_patched, s_tried;
    if (!s_tried)
    {
        HMODULE module = GetModuleHandleA("studiorender.dll");
        if (!module)
        {
            return; // not loaded yet: again at the first placement
        }
        s_tried = true;
        // The load's address is absolute, so it moves with the module (ASLR
        // put studiorender somewhere else one run and the lift was "not
        // found", leaving hairline gaps along hard edges, 14 Oct 2026):
        // matched as the opcode plus the address relative to the module.
        static const uint32_t kSites[] = { 0x6979, 0x71B2, 0x772A };
        static const uint8_t kLoad[] = { 0xF3, 0x0F, 0x10, 0x0D };
        constexpr uint32_t kTenthOffset = 0x7ADE8; // the 0.1f, from the module's base
        bool ok = module != nullptr;
        for (uint32_t site : kSites)
        {
            const uint8_t *at = module ? reinterpret_cast<uint8_t *>(module) + site : nullptr;
            ok = ok && Readable(at, sizeof(kLoad) + 4) && !memcmp(at, kLoad, sizeof(kLoad))
                && Read<uint32_t>(at, 4) == reinterpret_cast<uint32_t>(module) + kTenthOffset
                && Readable(reinterpret_cast<uint8_t *>(module) + kTenthOffset, 4)
                && Read<float>(module, kTenthOffset) == 0.1f;
        }
        if (ok)
        {
            const float *value = &s_liftValue;
            for (uint32_t site : kSites)
            {
                uint8_t *at = reinterpret_cast<uint8_t *>(module) + site + 4;
                DWORD oldProtect;
                if (VirtualProtect(at, 4, PAGE_EXECUTE_READWRITE, &oldProtect))
                {
                    memcpy(at, &value, 4);
                    VirtualProtect(at, 4, oldProtect, &oldProtect);
                    FlushInstructionCache(GetCurrentProcess(), at, 4);
                }
            }
            s_patched = true;
        }
        else
        {
            Platform::Print("stickers: studiorender's decal lift not found; stickers stand 0.1 off the gun\n");
        }
    }
    if (s_patched)
    {
        s_liftValue = s_lift;
    }
    RaiseDecalBudget();
}

// "flatao 0" keeps a moved sticker's slot shading (see NeutralAo)
bool s_aoFlat = true;
bool s_aoFlatOnly;    // making shading textures failed once: flat from then on

constexpr uint32_t kTextureFlagBorder = 0x20000000; // TEXTUREFLAGS_BORDER
constexpr uint32_t kMaterialFindVar = 0x2C;         // IMaterial::FindVar (11)
constexpr uint32_t kVarGetTexture = 0x00;           // IMaterialVar::GetTextureValue (0)
constexpr uint32_t kVarSetTexture = 15 * 4;         // IMaterialVar::SetTextureValue (15)
constexpr uint32_t kTextureGetName = 0 * 4;         // CTexture vtable: add ecx,10h / jmp
constexpr uint32_t kTextureGetFlags = 27 * 4;       // mov eax,[ecx+20h] / ret
constexpr uint32_t kTextureSetClamping = 47 * 4;    // SetFilteringAndClampingMode
constexpr uint32_t kTextureFrameCount = 0x3E;        // CTexture: frames (word), as that function reads it
constexpr uint32_t kTextureHandles = 0x50;           //   ... and its shader API handles

bool CodeStartsWith(const void *code, const uint8_t *bytes, size_t count)
{
    return Readable(code, count) && !memcmp(code, bytes, count);
}

bool ReadGameFile(const char *path, std::vector<uint8_t> &data, const char *pathId = "GAME");

constexpr uint32_t kTextureFlagClampS = 0x4;          // TEXTUREFLAGS_CLAMPS
constexpr uint32_t kTextureFlagClampT = 0x8;          // TEXTUREFLAGS_CLAMPT
constexpr uint32_t kTextureActualWidth = 3 * 4;       // movzx eax, word ptr [ecx+36h]
constexpr uint32_t kTextureImageFormat = 19 * 4;      // mov eax, [ecx+2Ch]
constexpr uint32_t kShaderModifyTexture = 128 * 4;    // IShaderAPI::ModifyTexture
constexpr uint32_t kShaderTexImage2D = 129 * 4;       // IShaderAPI::TexImage2D (ret 24h)
constexpr uint8_t kAddressClamp = 3;                  // D3DTADDRESS_CLAMP
constexpr int kFormatRGBA8888 = 0, kFormatBGRA8888 = 12, kFormatDXT1 = 13, kFormatDXT5 = 15,
              kFormatDXT1OneBitAlpha = 20;

