// Part of client_stickers.cpp: Which charm an item has, from its attributes or the test file
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// --- what a gun has -----------------------------------------------------------------

struct CharmOnItem
{
    uint32_t id = 0;
    uint32_t sticker = 0;
    CharmPlacement::Value where;
};

struct CharmIterator
{
    void **vtable;
    uint32_t id, sticker, placement;
};

void *__fastcall CharmIterDestroy(void *self, void *, int)
{
    return self;
}

bool __fastcall CharmIterIgnore(void *, void *, const void *, uint32_t)
{
    return true;
}

// Reads one number of an item's attributes, for the charm.
bool __fastcall CharmIterValue(CharmIterator *self, void *, const void *definition, uint32_t value)
{
    if (definition)
    {
        void *def = const_cast<void *>(definition);
        switch (VFunc<uint16_t(__thiscall *)(void *)>(def, 0)(def))
        {
        case CharmPlacement::AttributeId:
            self->id = value;
            break;
        case CharmPlacement::AttributeSticker:
            self->sticker = value;
            break;
        case CharmPlacement::AttributePlacement:
            self->placement = value;
            break;
        default:
            break;
        }
    }
    return true;
}

void *s_charmIterVtable[5] = { reinterpret_cast<void *>(&CharmIterDestroy), reinterpret_cast<void *>(&CharmIterIgnore),
    reinterpret_cast<void *>(&CharmIterIgnore), reinterpret_cast<void *>(&CharmIterIgnore),
    reinterpret_cast<void *>(&CharmIterValue) };

// The test file (see "THE TEST FILE" above)
CharmOnItem s_charmFile;
bool s_charmFileLog;
FILETIME s_charmFileTime;
DWORD s_charmFileSize = 0xFFFFFFFF;
Clock::time_point s_charmFileCheckedAt;

void PollCharmFile()
{
    const Clock::time_point now = Clock::now();
    if (now < s_charmFileCheckedAt + std::chrono::seconds{ 1 })
    {
        return;
    }
    s_charmFileCheckedAt = now;
    WIN32_FILE_ATTRIBUTE_DATA data;
    char path[MAX_PATH];
    snprintf(path, sizeof(path), "%s", kCharmFile);
    if (!GetFileAttributesExA(path, GetFileExInfoStandard, &data))
    {
        if (s_charmFile.id)
        {
            Platform::Print("charms: %s is gone; the guns' own charms again\n", kCharmFile);
        }
        s_charmFile = CharmOnItem{};
        s_charmFileSize = 0xFFFFFFFF;
        return;
    }
    if (data.nFileSizeLow == s_charmFileSize && CompareFileTime(&data.ftLastWriteTime, &s_charmFileTime) == 0)
    {
        return;
    }
    s_charmFileSize = data.nFileSizeLow;
    s_charmFileTime = data.ftLastWriteTime;
    FILE *file = fopen(path, "r");
    if (!file)
    {
        return;
    }
    CharmOnItem read;
    read.where = CharmPlacement::Default();
    bool log = false;
    char line[256];
    while (fgets(line, sizeof(line), file))
    {
        char word[32];
        double value = 0.0;
        if (line[0] == '#' || sscanf(line, "%31s %lf", word, &value) != 2)
        {
            continue;
        }
        if (_stricmp(word, "charm") == 0)
            read.id = value > 0.0 ? static_cast<uint32_t>(value) : 0;
        else if (_stricmp(word, "sticker") == 0 || _stricmp(word, "pattern") == 0) // a CS2 charm's pattern rides in the same place
            read.sticker = value > 0.0 ? static_cast<uint32_t>(value) : 0;
        else if (_stricmp(word, "slot") == 0)
            read.where.anchor = static_cast<int>(value);
        else if (_stricmp(word, "across") == 0)
            read.where.across = static_cast<float>(value);
        else if (_stricmp(word, "up") == 0)
            read.where.up = static_cast<float>(value);
        else if (_stricmp(word, "rotate") == 0)
            read.where.rotate = static_cast<float>(value);
        else if (_stricmp(word, "out") == 0)
            read.where.out = static_cast<float>(value);
        else if (_stricmp(word, "log") == 0)
            log = value != 0.0;
    }
    fclose(file);
    // through the item's own packing, so the file can only do what an item can
    CharmPlacement::Decode(CharmPlacement::Encode(read.where), read.where);
    s_charmFile = read;
    s_charmFileLog = log;
    Platform::Print("charms: %s: charm %u, sticker %u, slot %d, across %.3f, up %.3f, rotate %.1f, out %.1f\n", kCharmFile,
        read.id, read.sticker, read.where.anchor + 1, static_cast<double>(read.where.across),
        static_cast<double>(read.where.up), static_cast<double>(read.where.rotate), static_cast<double>(read.where.out));
}

// Works out which charm is on an item, with its place and look.
bool CharmOf(void *item, CharmOnItem &out)
{
    PollCharmFile();
    if (s_charmFile.id)
    {
        out = s_charmFile;
        return true;
    }
    out = CharmOnItem{};
    if (!s_attrEnabled || !item)
    {
        return false;
    }
    // asked every frame: the item's attributes read again only for another
    // item, or every two seconds (a charm put on while in a match)
    static void *s_lastItem;
    static uint64_t s_lastId;
    static CharmOnItem s_lastCharm;
    static Clock::time_point s_lastRead;
    const uint64_t itemId = ItemId(item);
    const Clock::time_point now = Clock::now();
    if (item == s_lastItem && itemId == s_lastId && now < s_lastRead + std::chrono::seconds{ 2 })
    {
        out = s_lastCharm;
        return out.id != 0;
    }
    s_lastItem = item;
    s_lastId = itemId;
    s_lastRead = now;
    s_lastCharm = CharmOnItem{};
    void *iface = static_cast<uint8_t *>(item) + s_offItemInterface;
    if (!Readable(iface, 4))
    {
        return false;
    }
    CharmIterator iterator = { s_charmIterVtable, 0, 0, 0 };
    VFunc<void(__thiscall *)(void *, void *)>(iface, s_vtIterateAttributes)(iface, &iterator);
    if (!iterator.id)
    {
        return false;
    }
    out.id = iterator.id;
    out.sticker = iterator.sticker;
    CharmPlacement::Decode(iterator.placement, out.where);
    s_lastCharm = out;
    return true;
}

