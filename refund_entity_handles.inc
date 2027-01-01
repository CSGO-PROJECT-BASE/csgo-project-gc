// Every entity keeps its own handle (m_RefEHandle). Where it sits is read out
// of the game's own one line function for it, IHandleEntity::GetRefEHandle,
// which is never run: if that function does not look exactly as it should,
// nothing is trusted and every handle finds nothing.

// "return this + offset", as each compiler wrote it (checked 20 Dec 2026 in
// server.dll, +0x2F4, and server.so, +0x308). -1 for anything else.
int HandleOffsetFrom(const void *getter)
{
    uint8_t code[12];
    if (!IsReadable(getter, sizeof(code)))
    {
        return -1;
    }
    memcpy(code, getter, sizeof(code));

    static const uint8_t kWindows[] = { 0x8D, 0x81 };                               // lea eax, [ecx + offset]
    static const uint8_t kLinux[] = { 0x55, 0x89, 0xE5, 0x8B, 0x45, 0x08, 0x5D, 0x05 }; // eax = this; add eax, offset
    int32_t offset = -1;
    if (!memcmp(code, kWindows, sizeof(kWindows)) && code[6] == 0xC3)
    {
        memcpy(&offset, code + sizeof(kWindows), sizeof(offset));
    }
    else if (!memcmp(code, kLinux, sizeof(kLinux)))
    {
        uint8_t ret = 0;
        if (IsReadable(static_cast<const uint8_t *>(getter) + sizeof(code), 1))
        {
            memcpy(&ret, static_cast<const uint8_t *>(getter) + sizeof(code), 1);
        }
        if (ret == 0xC3)
        {
            memcpy(&offset, code + sizeof(kLinux), sizeof(offset));
        }
    }
    return offset > 0 && offset < 0x1000 && offset % 4 == 0 ? offset : -1;
}

// An entity's own handle, serial number and all. InvalidEHandleIndex when it
// cannot be read. Only for an entity the game has just given us.
uint32_t EntityOwnHandle(const void *entity)
{
    if (!entity)
    {
        return InvalidEHandleIndex;
    }

    // every entity shares the one function, so it is only looked into once
    static const void *s_getter;
    static int s_offset = -1;
    const void *const *vtable = *static_cast<const void *const *const *>(entity);
    const void *getter = vtable[VTable::GetRefEHandle];
    if (getter != s_getter)
    {
        s_getter = getter;
        s_offset = HandleOffsetFrom(getter);
        static int s_said;
        if (s_said < 3)
        {
            s_said++;
            Platform::Print(s_offset > 0 ? "refund: entity handles are read at +0x%x\n"
                                         : "refund: entity handles cannot be read on this build (%d): refunds and the "
                                           "silent reload stay off\n",
                s_offset);
        }
    }
    if (s_offset <= 0)
    {
        return InvalidEHandleIndex;
    }

    uint32_t handle;
    memcpy(&handle, static_cast<const uint8_t *>(entity) + s_offset, sizeof(handle));
    return handle;
}

// Turns an entity number from the game into the entity itself.
edict_t *EdictFromHandle(uint32_t handle)
{
    if (handle == InvalidEHandleIndex || !s_edictList)
    {
        return nullptr;
    }

    int index = static_cast<int>(handle & EntEntryMask);

    // no upper bound from ServerActivate's edictCount: that is only the count
    // at level start, and weapons bought mid-round land above it
    if (index <= 0 || index >= MaxEdicts)
    {
        return nullptr;
    }

    edict_t *edict = s_edictList + index;
    if (edict->IsFree() || !edict->IsFull())
    {
        return nullptr;
    }

    // something else has that place now: the one the handle named is gone
    if (EntityOwnHandle(EdictToBaseEntity(edict)) != handle)
    {
        return nullptr;
    }

    return edict;
}
