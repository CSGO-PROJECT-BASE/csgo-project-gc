// Part of client_stickers.cpp: Ten sticker slots, and finding and redirecting third person's code in
// client.dll
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// --- a sixth sticker slot and beyond (14 Oct 2026) --------------------------
//
// The game's code knows five slots by bone: ApplyThirdPersonStickers builds a
// five-entry table of bone names ("sticker_a".."sticker_e") on its stack and
// the inspect view's decal function has one in its data, and both index them
// by slot with no check -- a sixth slot would hand LookupBone whatever lies
// past the table. So the third-person LookupBone call is redirected to
// BoneThunk, which answers "no bone" for slot 5 and up (eax holds the slot
// there), and the inspect view's table load is pointed at s_boneNames, ten
// names long. With no bone the game falls back to the schema's
// worldmodel_decal_pos for the slot (the prefab's "5" block, which borrows
// slot 0's patch and spot), and the placement on the item moves it from
// there. Such a slot is placement-only: the editor starts it moved.
void *s_ogLookupBone;

// --- the sticker attributes of ten slots (14 Oct 2026) -----------------------
//
// The client finds a slot's attributes ("sticker slot N id", wear, scale,
// rotation) through GetStickerAttributeDefHandle(slot, kind): four static
// tables of six handles, each handle { name, definition, schema version },
// looked up by name the first time and whenever the schema's version moves
// on (so a handle starts as { name, null, 0 }). The function's four table
// loads -- mov eax,[ecx*4+table] -- are pointed at tables of our own, ten
// long, whose handles name the slots 0-9 ("sticker slot 6 id" is attribute
// 300 in items_game.txt, see sticker_placement.h). Two checks of "slot < 6"
// in the preview code become "< 10".
struct StickerHandle
{
    const char *name;
    const void *definition;
    int version;
};
constexpr int kSchemaSlots = 6; // handles the game's own tables have
StickerHandle s_stickerHandles[4][kSlots];
StickerHandle *s_stickerTables[4][kSlots];
char s_stickerNames[4][kSlots][32];

bool ResolveStickerHandles(uint8_t *client)
{
    // the function: the one that formats "sticker slot %d id" from a loop
    // counter (push esi / push name / push eax / call)
    uint8_t *names[4];
    const int nameCount = FindStrings("sticker slot %d id", names, 4);
    uint8_t *site = nullptr;
    for (uint8_t *at = s_codeBegin; nameCount > 0 && !site && at + 12 <= s_codeEnd; at++)
    {
        for (int n = 0; n < nameCount && !site; n++)
        {
            if (at[0] == 0x56 && at[1] == 0x68 && Read<uint8_t *>(at, 2) == names[n] && at[6] == 0x50 && at[7] == 0xE8)
            {
                site = at;
            }
        }
    }
    if (!site)
    {
        Platform::Print("stickers: the sticker attribute tables were not found: six slots only\n");
        return false;
    }
    // the four loads: mov eax,[ecx*4+table] / mov esp,ebp / pop ebp / ret,
    // within the function, after the site; tables 18h apart
    static const uint16_t kLoad[] = { 0x8B, 0x04, 0x8D, W, W, W, W, 0x8B, 0xE5, 0x5D, 0xC3 };
    uint8_t *loads[4] = {};
    uint8_t *from = site;
    for (int i = 0; i < 4; i++)
    {
        loads[i] = FindUnique(kLoad, from, from + 0x400);
        if (!loads[i])
        {
            // not unique or not there: scan by hand for the next one
            for (uint8_t *at = from; at + 11 <= from + 0x400; at++)
            {
                bool match = true;
                for (size_t k = 0; match && k < sizeof(kLoad) / sizeof(kLoad[0]); k++)
                {
                    match = kLoad[k] == W || at[k] == kLoad[k];
                }
                if (match)
                {
                    loads[i] = at;
                    break;
                }
            }
        }
        if (!loads[i])
        {
            Platform::Print("stickers: the sticker attribute tables' loads were not found (%d): six slots only\n", i);
            return false;
        }
        from = loads[i] + 11;
    }
    const uint32_t first = Read<uint32_t>(loads[0], 3);
    for (int i = 0; i < 4; i++)
    {
        if (Read<uint32_t>(loads[i], 3) != first + static_cast<uint32_t>(i) * kSchemaSlots * 4
            || !Readable(reinterpret_cast<void *>(first), 4 * kSchemaSlots * 4))
        {
            Platform::Print("stickers: the sticker attribute tables are not the shape expected: six slots only\n");
            return false;
        }
    }

    static const char *const kKinds[4] = { "id", "wear", "scale", "rotation" };
    for (int kind = 0; kind < 4; kind++)
    {
        for (int slot = 0; slot < kSlots; slot++)
        {
            snprintf(s_stickerNames[kind][slot], sizeof(s_stickerNames[kind][slot]), "sticker slot %d %s", slot,
                kKinds[kind]);
            s_stickerHandles[kind][slot] = { s_stickerNames[kind][slot], nullptr, 0 };
            s_stickerTables[kind][slot] = &s_stickerHandles[kind][slot];
        }
    }
    for (int kind = 0; kind < 4; kind++)
    {
        StickerHandle **table = s_stickerTables[kind];
        DWORD oldProtect;
        if (!VirtualProtect(loads[kind] + 3, 4, PAGE_EXECUTE_READWRITE, &oldProtect))
        {
            Platform::Print("stickers: the sticker attribute tables could not be changed: six slots only\n");
            return false;
        }
        memcpy(loads[kind] + 3, &table, 4);
        VirtualProtect(loads[kind] + 3, 4, oldProtect, &oldProtect);
        FlushInstructionCache(GetCurrentProcess(), loads[kind] + 3, 4);
    }

    // "slot < 6" in the preview: cmp eax,6 / jge (the attribute preview
    // setter, which also formats "sticker slot %d id"), and inc esi / mov
    // [ebp-8],esi / cmp esi,6 / jl (the preview data block's sticker loop)
    static const uint16_t kSetter[] = { 0x83, 0xF8, 0x06, 0x0F, 0x8D, W, W, W, W, 0x8B, 0x4B, 0x0C, 0x85, 0xC9 };
    static const uint16_t kBlock[] = { 0x46, 0x89, 0x75, 0xF8, 0x83, 0xFE, 0x06, 0x0F, 0x8C };
    uint8_t *setter = FindUnique(kSetter, s_codeBegin, s_codeEnd);
    uint8_t *block = FindUnique(kBlock, s_codeBegin, s_codeEnd);
    int widened = 0;
    for (uint8_t *at : { setter ? setter + 2 : nullptr, block ? block + 6 : nullptr })
    {
        DWORD oldProtect;
        if (at && VirtualProtect(at, 1, PAGE_EXECUTE_READWRITE, &oldProtect))
        {
            *at = static_cast<uint8_t>(kSlots);
            VirtualProtect(at, 1, oldProtect, &oldProtect);
            FlushInstructionCache(GetCurrentProcess(), at, 1);
            widened++;
        }
    }
    Platform::Print("stickers: sticker attributes for %d slots (tables at +%x, %d of 2 slot checks widened)\n", kSlots,
        static_cast<unsigned>(loads[0] - client), widened);
    return true;
}

__declspec(naked) void BoneThunk()
{
    __asm
    {
        cmp eax, kBoneSlots
        jb original
        mov eax, -1
        ret 4
    original:
        jmp dword ptr [s_ogLookupBone]
    }
}

bool Resolve(HMODULE client)
{
    // 1. ApplyThirdPersonStickers: the only code that writes the address of
    //    "sticker_a" into its stack (mov dword ptr [esp+x], offset "sticker_a").
    //    Just before it: mov edi,[esp+x] / xor esi,esi -- the item goes into
    //    edi and stays there for the whole loop.
    uint8_t *candidates[16];
    const int candidateCount = FindStrings("sticker_a", candidates, 16);
    if (candidateCount <= 0)
    {
        Platform::Print("stickers: \"sticker_a\" not found in client.dll (%d), staying off\n", candidateCount);
        return false;
    }

    uint8_t *loop = nullptr;
    for (int i = 0; i < candidateCount; i++)
    {
        uint8_t address[4];
        memcpy(address, &candidates[i], 4);
        const uint16_t kTableStore[] = { 0x8B, 0x7C, 0x24, W, 0x33, 0xF6, 0xC7, 0x84, 0x24, W, W, W, W, address[0],
            address[1], address[2], address[3] };
        uint8_t *match = FindUnique(kTableStore, s_codeBegin, s_codeEnd);
        if (!match)
        {
            continue;
        }

        if (loop)
        {
            Platform::Print("stickers: ApplyThirdPersonStickers found twice, staying off\n");
            return false;
        }
        loop = match;
    }

    if (!loop)
    {
        Platform::Print("stickers: ApplyThirdPersonStickers not found (%d copies of \"sticker_a\"), staying off\n",
            candidateCount);
        return false;
    }

    // its start: the int3/ret padding before "push ebp / mov ebp,esp / and esp,-10h"
    uint8_t *apply = nullptr;
    for (uint8_t *at = loop; at > loop - 0x200 && at > s_codeBegin; at--)
    {
        if (at[0] == 0x55 && at[1] == 0x8B && at[2] == 0xEC && at[3] == 0x83 && at[4] == 0xE4 && at[5] == 0xF0
            && (at[-1] == 0xCC || at[-1] == 0xC3 || at[-1] == 0x90))
        {
            apply = at;
            break;
        }
    }

    if (!apply)
    {
        Platform::Print("stickers: the start of ApplyThirdPersonStickers was not found, staying off\n");
        return false;
    }

    // the item's sticker material list, as the loop reads it:
    //   mov edx,[edi+count] / xor eax,eax / test edx,edx
    //   mov ecx,[edi+list] / add ecx,8
    const uint16_t kCount[] = { 0x8B, 0x97, W, W, 0x00, 0x00, 0x33, 0xC0, 0x85, 0xD2 };
    const uint16_t kList[] = { 0x8B, 0x8F, W, W, 0x00, 0x00, 0x83, 0xC1, 0x08 };
    uint8_t *count = FindUnique(kCount, loop, loop + 0x80);
    uint8_t *list = FindUnique(kList, loop, loop + 0x80);
    if (!count || !list)
    {
        Platform::Print("stickers: the item's sticker list was not found, staying off\n");
        return false;
    }
    memcpy(&s_offStickerCount, count + 2, 4);
    memcpy(&s_offStickerList, list + 2, 4);

    // the decal call: mov ecx,[esp+x] / push eax / mov eax,[ecx] /
    // call [eax+1Ch] (GetBaseEntity) / mov ecx,eax / call AddStudioMaterialDecal
    const uint16_t kDecalCall[] = { 0x8B, 0x4C, 0x24, W, 0x50, 0x8B, 0x01, 0x8B, 0x40, 0x1C, 0xFF, 0xD0, 0x8B,
        0xC8, 0xE8 };
    uint8_t *decalCallAt = FindUnique(kDecalCall, loop, loop + 0x700);
    if (!decalCallAt)
    {
        Platform::Print("stickers: the decal call was not found, staying off\n");
        return false;
    }
    uint8_t *decalCall = decalCallAt + 14;
    uint8_t *decal = CallTarget(decalCall);
    if (!InCode(decal))
    {
        return false;
    }

    // Nothing between the loop's start and the call may write edi. Read from
    // the file, not memory (ModuleFileBytes); failing that, from memory.
    std::vector<uint8_t> fileBytes = ModuleFileBytes(client, loop + 6, static_cast<size_t>(decalCall - (loop + 6)));
    const uint8_t *scan = fileBytes.size() == static_cast<size_t>(decalCall - (loop + 6)) ? fileBytes.data() : loop + 6;
    for (size_t i = 0; i + 1 < static_cast<size_t>(decalCall - (loop + 6)); i++)
    {
        const uint8_t *at = scan + i;
        if ((at[0] == 0x8B && (at[1] & 0x38) == 0x38 && at[1] >= 0x40) // mov edi, r/m (with memory)
            || (at[0] == 0x8B && at[1] == 0xF8) || (at[0] == 0x5F))     // mov edi,eax / pop edi
        {
            // a false positive only costs the feature, never a crash
            Platform::Print("stickers: something may change edi before the decal call (+%x), staying off\n",
                static_cast<unsigned>(i + 6));
            return false;
        }
    }

    // RemoveAllDecals, as the function itself calls it before re-applying:
    //   movzx eax,ax / push eax / call [esi+RemoveAllDecals]
    const uint16_t kRemoveAll[] = { 0x0F, 0xB7, 0xC0, 0x50, 0xFF, 0x56, W };
    uint8_t *removeAll = FindUnique(kRemoveAll, apply, loop);
    if (!removeAll)
    {
        Platform::Print("stickers: RemoveAllDecals was not found, staying off\n");
        return false;
    }
    s_vtRemoveAllDecals = removeAll[6];

    // 2. AddStudioMaterialDecal itself.
    const uint16_t kDecalHead[] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x10, 0xA1, W, W, W, W, 0x56, 0x8B, 0xF1, 0xB9, W,
        W, W, W, 0x89, 0x75, 0xFC, 0x8B, 0x40, 0x34, 0xFF, 0xD0, 0x85, 0xC0, 0x0F, 0x84, W, W, W, W, 0x57, 0x8B,
        0x7D, 0x0C, 0x85, 0xFF, 0x0F, 0x84, W, W, W, W, 0x8B, 0x46, 0x04, 0x8D, 0x4E, 0x04, 0xFF, 0x50, W, 0xF3,
        0x0F, 0x10, 0x0D, W, W, W, W, 0xF3, 0x0F, 0x10, 0x45, 0x10, 0xA1, W, W, W, W };
    if (FindUnique(kDecalHead, decal, decal + sizeof(kDecalHead) / sizeof(kDecalHead[0])) != decal)
    {
        Platform::Print("stickers: AddStudioMaterialDecal does not look as expected, staying off\n");
        return false;
    }

    uint32_t cvar1, cvar2, modelRender1, modelRender2;
    memcpy(&cvar1, decal + 7, 4);
    memcpy(&cvar2, decal + 15, 4);
    memcpy(&modelRender1, decal + 70, 4);
    s_vtCreateInstance = decal[55];

    // ... mov eax,[eax+body] / call eax / mov ecx,[modelrender] / push eax /
    // push -1 / lea eax,[ebp-10h] / push eax / push [ebp+8] /
    // movzx eax,word ptr [edi+instance] / push eax / call [esi+AddDecal]
    const uint16_t kDecalTail[] = { 0x8B, 0x80, W, W, 0x00, 0x00, 0xFF, 0xD0, 0x8B, 0x0D, W, W, W, W, 0x50, 0x6A,
        0xFF, 0x8D, 0x45, 0xF0, 0x50, 0xFF, 0x75, 0x08, 0x0F, 0xB7, 0x87, W, W, 0x00, 0x00, 0x50, 0xFF, 0x56, W };
    uint8_t *tail = FindUnique(kDecalTail, decal, decal + 0xC0);
    // and the fixed half-size, twice: mov dword ptr [esp(+4)], 1.2f
    static const uint8_t kHalfSize[] = { 0x9A, 0x99, 0x99, 0x3F };
    if (!tail || !FindBytes(kHalfSize, sizeof(kHalfSize), decal, decal + 0xC0))
    {
        Platform::Print("stickers: the end of AddStudioMaterialDecal does not look as expected, staying off\n");
        return false;
    }

    memcpy(&s_vtBody, tail + 2, 4);
    memcpy(&modelRender2, tail + 10, 4);
    memcpy(&s_offInstance, tail + 27, 4);
    s_vtAddDecal = tail[34];

    if (cvar1 != cvar2 || modelRender1 != modelRender2 || s_vtAddDecal + 4 != s_vtRemoveAllDecals
        || s_vtBody > 0x1000 || s_offInstance < 0x100 || s_offInstance > 0x1000 || s_offStickerList > 0x1000
        || s_offStickerCount > 0x1000 || s_vtCreateInstance > 0x200)
    {
        Platform::Print("stickers: offsets look wrong (%x %x %x %x %x %x), staying off\n", s_vtBody, s_offInstance,
            s_vtAddDecal, s_vtRemoveAllDecals, s_offStickerList, s_offStickerCount);
        return false;
    }

    s_cvarModelDecals = reinterpret_cast<void *>(cvar1);
    s_modelRenderGlobal = reinterpret_cast<void **>(modelRender1);
    if (!Readable(s_cvarModelDecals, 4) || !Readable(s_modelRenderGlobal, 4))
    {
        return false;
    }

    // 3. The world model's one-off call (C_BaseWeaponWorldModel's draw):
    //   cmp byte ptr [esi+flag],0 / jne / push edi / mov ecx,ebx /
    //   mov byte ptr [esi+flag],1 / call ApplyThirdPersonStickers
    // with edi = esi - 8 (lea edi,[esi-8]) the world model itself.
    const uint16_t kWorldCall[] = { 0x80, 0xBE, W, W, 0x00, 0x00, 0x00, 0x75, W, 0x57, 0x8B, 0xCB, 0xC6, 0x86, W,
        W, 0x00, 0x00, 0x01, 0xE8 };
    uint8_t *world = FindUnique(kWorldCall, s_codeBegin, s_codeEnd);
    static const uint8_t kEdiFromEsi[] = { 0x8D, 0x7E, 0xF8 };
    uint32_t flag1 = 0, flag2 = 0;
    if (world)
    {
        memcpy(&flag1, world + 2, 4);
        memcpy(&flag2, world + 14, 4);
    }

    if (!world || flag1 != flag2 || CallTarget(world + 19) != apply
        || !FindBytes(kEdiFromEsi, sizeof(kEdiFromEsi), world - 0x80, world))
    {
        Platform::Print("stickers: the world model's sticker call was not found, staying off\n");
        return false;
    }
    s_offWorldFlag = flag1 + 8;
    uint8_t *worldCall = world + 19;

    // The other calls to ApplyThirdPersonStickers, all the shape
    // "push reg / mov ecx,reg / call" (three in this build, besides the one
    // above). Anything else that happens to decode to a call there is left
    // alone.
    uint8_t *applyCalls[8];
    int applyCallCount = 0;
    applyCalls[applyCallCount++] = worldCall;
    for (uint8_t *at = s_codeBegin + 3; at + 5 <= s_codeEnd; at++)
    {
        if (at[0] != 0xE8 || at == worldCall || CallTarget(at) != apply)
        {
            continue;
        }

        const bool shape = at[-3] >= 0x50 && at[-3] <= 0x57 && at[-2] == 0x8B && at[-1] >= 0xC8 && at[-1] <= 0xCF;
        if (!shape)
        {
            continue;
        }

        if (applyCallCount == 8)
        {
            Platform::Print("stickers: more calls to ApplyThirdPersonStickers than expected, staying off\n");
            return false;
        }
        applyCalls[applyCallCount++] = at;
    }

    // 4. Interfaces.
    using CreateInterfaceFn = void *(*)(const char *, int *);
    auto clientFactory = reinterpret_cast<CreateInterfaceFn>(
        reinterpret_cast<void *>(GetProcAddress(client, "CreateInterface")));
    s_entityList = clientFactory ? clientFactory("VClientEntityList003", nullptr) : nullptr;
    if (!s_entityList)
    {
        Platform::Print("stickers: no entity list, staying off\n");
        return false;
    }

    // 5. Redirect the two calls. Only the main thread runs either, and this is
    //    the main thread, so the four bytes can simply be written.
    s_ogDecal = reinterpret_cast<DecalFn>(decal);
    s_ogApply = reinterpret_cast<ApplyFn>(apply);
    if (!RedirectCall(decalCall, reinterpret_cast<void *>(&DecalThunk)))
    {
        Platform::Print("stickers: could not open the decal call for writing, staying off\n");
        return false;
    }

    for (int i = 0; i < applyCallCount; i++)
    {
        void *thunk = applyCalls[i] == worldCall ? reinterpret_cast<void *>(&WorldFlagApplyThunk)
                                                 : reinterpret_cast<void *>(&ApplyThunk);
        if (!RedirectCall(applyCalls[i], thunk))
        {
            for (int j = 0; j < i; j++)
            {
                RedirectCall(applyCalls[j], apply); // put them back
            }
            RedirectCall(decalCall, decal);
            Platform::Print("stickers: could not open a sticker call for writing, staying off\n");
            return false;
        }
    }

    s_fpEnabled = ResolveFirstPerson(apply, loop, decalCall);
    s_attrEnabled = s_fpEnabled && ResolveAttributes(reinterpret_cast<uint8_t *>(s_ogAddVmStickers));

    // The bone lookup in the loop: mov eax,[esp+14h] (the slot) / mov
    // ecx,[esp+18h] / push [esp+eax*4+0B0h] (the name) / call LookupBone.
    // After ResolveFirstPerson, which reads that same call for LookupBone
    // (redirected first, it found our thunk and gave up, 16:32 14 Oct 2026).
    const uint16_t kBoneCall[] = { 0x8B, 0x44, 0x24, 0x14, 0x8B, 0x4C, 0x24, 0x18, 0xFF, 0xB4, 0x84, 0xB0, 0x00,
        0x00, 0x00, 0xE8 };
    uint8_t *boneCallAt = FindUnique(kBoneCall, loop, decalCall);
    uint8_t *boneCall = boneCallAt ? boneCallAt + 15 : nullptr;
    if (boneCall && InCode(CallTarget(boneCall)))
    {
        s_ogLookupBone = CallTarget(boneCall);
        if (!RedirectCall(boneCall, reinterpret_cast<void *>(&BoneThunk)))
        {
            s_ogLookupBone = nullptr;
        }
    }
    if (!s_ogLookupBone)
    {
        Platform::Print("stickers: the third-person bone lookup was not found: no sixth slot in third person\n");
    }
    ResolveStickerHandles(reinterpret_cast<uint8_t *>(client));

    const uintptr_t base = reinterpret_cast<uintptr_t>(client);
    s_menuEnabled = ResolveMenu(base); // failing leaves the rest on
    Platform::Print("stickers: free placement PROTOTYPE on (apply +%x with %d callers, decal +%x, list +%x/+%x, "
                    "world flag +%x)\n",
        static_cast<unsigned>(reinterpret_cast<uintptr_t>(apply) - base), applyCallCount,
        static_cast<unsigned>(reinterpret_cast<uintptr_t>(decal) - base), s_offStickerList, s_offStickerCount,
        s_offWorldFlag);
    return true;
}

