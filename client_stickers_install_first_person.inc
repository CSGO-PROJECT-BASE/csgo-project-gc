// Part of client_stickers.cpp: Finding first person's and the attributes' code in client.dll
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// --- install ---------------------------------------------------------------------

// Every place the text (with its terminator) appears in read-only data. Some
// may be the tail of a longer string; the caller keeps only the one the code
// points at. (The byte before a string cannot be used to tell: it is often
// the last byte of a pointer, which Windows rewrites when client.dll is not
// loaded at its preferred address -- the first version of this file was
// caught out by exactly that.)
int FindStrings(const char *text, uint8_t **found, int max)
{
    const size_t length = strlen(text) + 1;
    int count = 0;
    for (int range = 0; range < s_constDataCount; range++)
    {
        const Range &r = s_constData[range];
        for (uint8_t *at = r.begin; at + length <= r.end; at++)
        {
            if (at[0] != static_cast<uint8_t>(text[0]) || memcmp(at, text, length) != 0)
            {
                continue;
            }

            if (count == max)
            {
                return -1;
            }
            found[count++] = at;
        }
    }
    return count;
}

// The first-person half. Failing here leaves third person on.
bool ResolveFirstPerson(uint8_t *apply, uint8_t *loop, uint8_t *decalCall)
{
    // AddViewmodelStickers, around where it adds a new model to the list:
    //   mov eax,[eax+184h] (InitializeAsClientEntity) / call eax / test al,al /
    //   je ... / mov esi,[ebp-4] / push [esi+count] / lea ecx,[esi+list] / call
    const uint16_t kAddToList[] = { 0x8B, 0x80, W, W, 0x00, 0x00, 0xFF, 0xD0, 0x84, 0xC0, 0x0F, 0x84, W, W, W, W,
        0x8B, 0x75, 0xFC, 0xFF, 0xB6, W, W, 0x00, 0x00, 0x8D, 0x8E, W, W, 0x00, 0x00, 0xE8 };
    uint8_t *addToList = FindUnique(kAddToList, s_codeBegin, s_codeEnd);
    if (!addToList)
    {
        Platform::Print("stickers: first person: AddViewmodelStickers not found, first person off\n");
        return false;
    }
    memcpy(&s_offVmStickerCount, addToList + 21, 4);
    memcpy(&s_offVmStickerList, addToList + 27, 4);

    // its start: push ebp / mov ebp,esp / sub esp,0Ch / push ebx/esi/edi /
    // push [ebp+0Ch] / mov ebx,ecx
    static const uint8_t kPrologue[] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x0C, 0x53, 0x56, 0x57, 0xFF, 0x75, 0x0C, 0x8B,
        0xD9 };
    uint8_t *addVm = nullptr;
    for (uint8_t *at = addToList; at > addToList - 0x200 && at > s_codeBegin; at--)
    {
        if (!memcmp(at, kPrologue, sizeof(kPrologue)) && (at[-1] == 0xCC || at[-1] == 0xC3))
        {
            addVm = at;
            break;
        }
    }

    // jne ... / mov ecx,ebx / call RemoveViewmodelStickers
    const uint16_t kRemove[] = { 0x0F, 0x85, W, W, W, W, 0x8B, 0xCB, 0xE8 };
    if (!addVm || FindUnique(kRemove, addVm + 0x18, addVm + 0x18 + sizeof(kRemove) / 2) != addVm + 0x18)
    {
        Platform::Print("stickers: first person: AddViewmodelStickers does not start as expected, first person off\n");
        return false;
    }
    s_removeVmStickers = reinterpret_cast<RemoveVmStickersFn>(CallTarget(addVm + 0x20));

    uint8_t *end = addToList + 0x100;
    // mov ecx,esi / call GetStaticData / mov ecx,eax / test ecx,ecx / je / mov eax,[ecx] / call [eax+slots]
    const uint16_t kSlotsCode[] = { 0x8B, 0xCE, 0xE8, W, W, W, W, 0x8B, 0xC8, 0x85, 0xC9, 0x74, 0x08, 0x8B, 0x01, 0xFF,
        0x90, W, W, 0x00, 0x00 };
    // push ebx / call [eax+geometry] / mov ecx,eax
    const uint16_t kGeometry[] = { 0x53, 0xFF, 0x90, W, W, 0x00, 0x00, 0x8B, 0xC8 };
    // mov ecx,[edi+material] / cmp ecx,esi
    const uint16_t kMaterial[] = { 0x8B, 0x8F, W, W, 0x00, 0x00, 0x3B, 0xCE };
    // push 10h / mov ecx,edi / mov byte ptr [edi+x],1 / call AddEffects
    const uint16_t kEffects[] = { 0x6A, 0x10, 0x8B, 0xCF, 0xC6, 0x87, W, W, 0x00, 0x00, 0x01, 0xE8 };
    // the item's list, as this function reads it
    const uint16_t kCount[] = { 0x8B, 0x96, W, W, 0x00, 0x00, 0x33, 0xC0, 0x85, 0xD2 };
    const uint16_t kList[] = { 0x8B, 0xBE, W, W, 0x00, 0x00, 0x8D, 0x4F, 0x08 };

    uint8_t *slots = FindUnique(kSlotsCode, addVm, end);
    uint8_t *geometry = FindUnique(kGeometry, addVm, end);
    uint8_t *material = FindUnique(kMaterial, addVm, end);
    uint8_t *effects = FindUnique(kEffects, addVm, end);
    uint8_t *count = FindUnique(kCount, addVm, end);
    uint8_t *list = FindUnique(kList, addVm, end);
    if (!slots || !geometry || !material || !effects || !count || !list)
    {
        Platform::Print("stickers: first person: AddViewmodelStickers is not the shape expected (%d%d%d%d%d%d), "
                        "first person off\n",
            slots != nullptr, geometry != nullptr, material != nullptr, effects != nullptr, count != nullptr,
            list != nullptr);
        return false;
    }

    uint32_t itemCount, itemList;
    memcpy(&itemCount, count + 2, 4);
    memcpy(&itemList, list + 2, 4);
    memcpy(&s_vtNumStickerSlots, slots + 17, 4);
    memcpy(&s_vtStickerGeometry, geometry + 3, 4);
    memcpy(&s_offAttachMaterial, material + 2, 4);
    s_itemStaticData = reinterpret_cast<ThisPtrFn>(CallTarget(slots + 2));
    s_addEffects = reinterpret_cast<AddEffectsFn>(CallTarget(effects + 11));
    if (itemCount != s_offStickerCount || itemList != s_offStickerList || s_vtStickerGeometry != s_vtNumStickerSlots + 4
        || s_offVmStickerList + 12 != s_offVmStickerCount || s_offAttachMaterial < 0x100 || s_offAttachMaterial > 0x4000
        || !InCode(reinterpret_cast<uint8_t *>(s_itemStaticData)) || !InCode(reinterpret_cast<uint8_t *>(s_addEffects))
        || !InCode(reinterpret_cast<uint8_t *>(s_removeVmStickers)))
    {
        Platform::Print("stickers: first person: offsets look wrong (%x %x %x %x %x), first person off\n",
            s_vtNumStickerSlots, s_vtStickerGeometry, s_offAttachMaterial, s_offVmStickerList, s_offVmStickerCount);
        return false;
    }

    // its one caller, UpdateAllViewmodelAddons
    uint8_t *caller = nullptr;
    for (uint8_t *at = s_codeBegin; at + 5 <= s_codeEnd; at++)
    {
        if (at[0] == 0xE8 && CallTarget(at) == addVm)
        {
            if (caller)
            {
                Platform::Print("stickers: first person: AddViewmodelStickers has more than one caller, first person off\n");
                return false;
            }
            caller = at;
        }
    }
    if (!caller)
    {
        Platform::Print("stickers: first person: nothing calls AddViewmodelStickers, first person off\n");
        return false;
    }

    // From ApplyThirdPersonStickers: LookupBone, SetupBones + GetBoneTransform, gpGlobals.
    //   push [esp+eax*4+x] / call LookupBone
    const uint16_t kLookup[] = { 0xFF, 0xB4, 0x84, W, W, W, W, 0xE8 };
    //   push -1 / push 0 / call [edx+34h] (SetupBones) / mov ecx,[esp+x] /
    //   lea eax,[esp+x] / push eax / push [esp+x] / call GetBoneTransform
    const uint16_t kBone[] = { 0x6A, 0xFF, 0x6A, 0x00, 0xFF, 0x52, 0x34, 0x8B, 0x4C, 0x24, W, 0x8D, 0x44, 0x24, W,
        0x50, 0xFF, 0x74, 0x24, W, 0xE8 };
    //   mov ecx,[gpGlobals] / mov edx,[eax] / movss xmm0,[ecx+10h]
    const uint16_t kGlobals[] = { 0x8B, 0x0D, W, W, W, W, 0x8B, 0x10, 0xF3, 0x0F, 0x10, 0x41, 0x10 };
    uint8_t *lookup = FindUnique(kLookup, loop, loop + 0x100);
    uint8_t *bone = nullptr;
    uint8_t *globals = nullptr;
    for (uint8_t *at = loop; at < decalCall && (!bone || !globals); at++)
    {
        if (!bone && FindUnique(kBone, at, at + sizeof(kBone) / 2) == at)
        {
            bone = at;
        }
        if (!globals && FindUnique(kGlobals, at, at + sizeof(kGlobals) / 2) == at)
        {
            globals = at;
        }
    }

    if (!lookup || !bone || !globals)
    {
        Platform::Print("stickers: first person: bone functions not found (%d%d%d), first person off\n",
            lookup != nullptr, bone != nullptr, globals != nullptr);
        return false;
    }
    s_lookupBone = reinterpret_cast<LookupBoneFn>(CallTarget(lookup + 7));
    s_getBoneTransform = reinterpret_cast<GetBoneTransformFn>(CallTarget(bone + 20));
    memcpy(&s_globalsPointer, globals + 2, 4);
    if (!InCode(reinterpret_cast<uint8_t *>(s_lookupBone)) || !InCode(reinterpret_cast<uint8_t *>(s_getBoneTransform))
        || !Readable(s_globalsPointer, 4))
    {
        return false;
    }
    ClientFreezeWatch::WatchDrawnFrames(s_globalsPointer); // a paused recording is not a freeze (21 Dec 2026)
    (void)apply;

    // The model cache (datacache.dll), for the sticker patches' vertices.
    HMODULE datacache = GetModuleHandleA("datacache.dll");
    using CreateInterfaceFn = void *(*)(const char *, int *);
    auto factory = datacache ? reinterpret_cast<CreateInterfaceFn>(
                                   reinterpret_cast<void *>(GetProcAddress(datacache, "CreateInterface")))
                             : nullptr;
    s_mdlCache = factory ? factory("MDLCache004", nullptr) : nullptr;
    if (!s_mdlCache)
    {
        Platform::Print("stickers: first person: no model cache, first person off\n");
        return false;
    }

    // GetVertexData: two cvar checks, then GetStudioHdr (+38h) for a model
    // whose vertices are not loaded yet; one argument.
    const uint8_t *getVertexData = Read<const uint8_t *>(Read<void *>(s_mdlCache, 0), kMdlVertexData);
    static const uint8_t kCallStudioHdr[] = { 0xFF, 0x50, 0x38 };
    static const uint8_t kRet4[] = { 0xC2, 0x04, 0x00 };
    if (!Readable(getVertexData, 0x70) || getVertexData[0] != 0x55 || getVertexData[3] != 0xA1
        || !FindBytes(kCallStudioHdr, 3, const_cast<uint8_t *>(getVertexData), const_cast<uint8_t *>(getVertexData) + 0x70)
        || !FindBytes(kRet4, 3, const_cast<uint8_t *>(getVertexData), const_cast<uint8_t *>(getVertexData) + 0x70))
    {
        Platform::Print("stickers: first person: the model cache is not the version expected, first person off\n");
        return false;
    }

    // The game's file system (filesystem_stdio.dll), for the guns' triangle
    // lists (GunTriangles). Without it a moved sticker stays on its patch's
    // plane, as before.
    HMODULE fileSystem = GetModuleHandleA("filesystem_stdio.dll");
    auto fsFactory = fileSystem ? reinterpret_cast<CreateInterfaceFn>(
                                      reinterpret_cast<void *>(GetProcAddress(fileSystem, "CreateInterface")))
                                : nullptr;
    s_baseFileSystem = fsFactory ? fsFactory("VBaseFileSystem011", nullptr) : nullptr;
    if (!s_baseFileSystem || !Readable(Read<void *>(s_baseFileSystem, 0), 8 * sizeof(void *)))
    {
        s_baseFileSystem = nullptr;
        Platform::Print("stickers: no file system interface: moved stickers stay on their patch's plane\n");
    }

    s_ogAddVmStickers = reinterpret_cast<AddVmStickersFn>(addVm);
    if (!RedirectCall(caller, reinterpret_cast<void *>(&ViewmodelStickersThunk)))
    {
        Platform::Print("stickers: first person: could not open the call for writing, first person off\n");
        return false;
    }

    Platform::Print("stickers: first person on (AddViewmodelStickers +%x, list +%x/+%x)\n",
        static_cast<unsigned>(reinterpret_cast<uintptr_t>(addVm) - reinterpret_cast<uintptr_t>(GetModuleHandleA("client.dll"))),
        s_offVmStickerList, s_offVmStickerCount);
    return true;
}

// Reading the placement attribute (see "placement stored on the item").
bool ResolveAttributes(uint8_t *addVm)
{
    // AddViewmodelStickers' first look at the item goes through its
    // IEconItemInterface: mov eax,[esi+x] / lea ecx,[esi+x] / mov eax,[eax+38h] / call eax
    const uint16_t kInterface[] = { 0x8B, 0x46, W, 0x8D, 0x4E, W, 0x8B, 0x40, 0x38, 0xFF, 0xD0 };
    uint8_t *iface = FindUnique(kInterface, addVm, addVm + 0x60);
    if (!iface || iface[2] != iface[5] || iface[2] > 0x40)
    {
        Platform::Print("stickers: the item interface was not found, placements on items not read\n");
        return false;
    }
    s_offItemInterface = iface[2];

    // The game's FindAttribute helpers: mov eax,[ecx] / mov [esp+4],edx /
    // lea edx,[esp] / push edx / mov [esp+4],<iterator vtable> /
    // mov byte ptr [esp+10h],0 / call [eax+IterateAttributes]
    const uint16_t kFind[] = { 0x8B, 0x01, 0x89, 0x54, 0x24, 0x04, 0x8D, 0x14, 0x24, 0x52, 0xC7, 0x44, 0x24, 0x04, W, W,
        W, W, 0xC6, 0x44, 0x24, 0x10, 0x00, 0xFF, 0x50, W };
    const size_t kFindLength = sizeof(kFind) / sizeof(kFind[0]);
    int matches = 0;
    uint8_t offset = 0;
    void **iteratorVtable = nullptr;
    for (uint8_t *at = s_codeBegin; at + kFindLength <= s_codeEnd; at++)
    {
        if (at[0] != 0x8B || FindUnique(kFind, at, at + kFindLength) != at)
        {
            continue;
        }
        if (matches++ == 0)
        {
            offset = at[25];
            memcpy(&iteratorVtable, at + 14, 4);
        }
        else if (at[25] != offset)
        {
            Platform::Print("stickers: the attribute lookups disagree, placements on items not read\n");
            return false;
        }
    }

    // ... and their iterator: entries 1-3 "mov al,1 / ret 8" (the overloads
    // it ignores), entry 4 the integer one that does the work.
    static const uint8_t kIgnore[] = { 0xB0, 0x01, 0xC2, 0x08, 0x00 };
    bool layoutOk = matches > 0 && Readable(iteratorVtable, 5 * sizeof(void *));
    for (int i = 1; layoutOk && i <= 3; i++)
    {
        layoutOk = Readable(iteratorVtable[i], sizeof(kIgnore)) && !memcmp(iteratorVtable[i], kIgnore, sizeof(kIgnore));
    }
    if (layoutOk)
    {
        layoutOk = Readable(iteratorVtable[4], sizeof(kIgnore))
            && memcmp(iteratorVtable[4], kIgnore, sizeof(kIgnore)) != 0;
    }

    if (!layoutOk || offset < 0x20 || offset > 0xFC)
    {
        Platform::Print("stickers: the attribute iterator is not the shape expected (%d, %x), placements on items "
                        "not read\n",
            matches, offset);
        return false;
    }

    s_vtIterateAttributes = offset;
    Platform::Print("stickers: placements on items read (attributes %u-%u, interface +%x, iterate +%x)\n",
        StickerPlacement::AttributeSlot0, StickerPlacement::AttributeSlot0 + StickerPlacement::Slots - 1,
        s_offItemInterface, s_vtIterateAttributes);
    return true;
}

