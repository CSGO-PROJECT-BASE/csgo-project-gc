// Part of client_stickers.cpp: The optional test file, csgo_gc/sticker_place.txt, and putting the stickers on
// again when it changes
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// --- the file -----------------------------------------------------------------

bool ReadPlacementFile(bool quiet)
{
    FILE *file = fopen(kPlacementFile, "r");
    if (!file)
    {
        return false;
    }

    for (Placement &placement : s_slot)
    {
        placement = Placement{};
    }
    s_all = Placement{};
    s_spray = false;
    s_push = 0.0f;
    s_log = false;
    s_logAll = false;
    s_spotMaterialsOwn = false;
    s_genModels = true; // (the default, see its declaration)
    s_genLift = 0.015f;
    s_genCacheMb = 256.0f;
    s_gridDefault = true;
    s_gridStep = 0.25f;
    s_menuOwnMaterials = true;
    s_menuAllDecals = false;
    s_firstPerson = true;
    s_fpThirdMaterial = false;
    s_genDecalFlag = true;
    s_tight = true;
    s_border = true;
    s_snap = true;
    s_aoFlat = true;
    s_spots.clear(); // worked out under the old settings
    s_facing = -0.05f;
    s_depth = 0.0f;
    s_lift = 0.005f;
    s_smooth = 1.0f;
    s_shade = 0.45f;
    s_freeTurn = 1;
    s_turnInvert = false;

    char line[256];
    while (fgets(line, sizeof(line), file))
    {
        char *hash = strchr(line, '#');
        if (hash)
        {
            *hash = 0;
        }
        char *slashes = strstr(line, "//");
        if (slashes)
        {
            *slashes = 0;
        }

        char word[32] = {};
        Placement placement;
        placement.set = true;
        int read = sscanf(line, "%31s %f %f %f %f", word, &placement.across, &placement.up, &placement.rotate,
            &placement.size);
        if (placement.size <= 0.0f)
        {
            placement.size = 1.0f; // 0 (or nothing) = the game's size
        }
        if (read < 1)
        {
            continue;
        }

        if (!_stricmp(word, "spray"))
        {
            s_spray = read >= 2 && placement.across != 0.0f;
            s_push = read >= 3 ? placement.up : 0.0f;
        }
        else if (!_stricmp(word, "log"))
        {
            s_log = read >= 2 && placement.across != 0.0f;
            s_logAll = read >= 2 && placement.across >= 2.0f;
        }
        else if (!_stricmp(word, "ownmaterials"))
        {
            s_spotMaterialsOwn = read >= 2 && placement.across != 0.0f;
        }
        else if (!_stricmp(word, "genmodels"))
        {
            s_genModels = read >= 2 && placement.across != 0.0f;
        }
        else if (!_stricmp(word, "genlift"))
        {
            s_genLift = read >= 2 ? placement.across : 0.015f;
        }
        else if (!_stricmp(word, "gencache"))
        {
            s_genCacheMb = read >= 2 && placement.across > 0.0f ? placement.across : 256.0f;
        }
        else if (!_stricmp(word, "grid"))
        {
            s_gridDefault = read < 2 || placement.across != 0.0f;
            s_grid = s_gridDefault;
        }
        else if (!_stricmp(word, "gridstep"))
        {
            s_gridStep = read >= 2 && placement.across >= 0.05f && placement.across <= 2.0f ? placement.across : 0.25f;
        }
        else if (!_stricmp(word, "menuown"))
        {
            s_menuOwnMaterials = read < 2 || placement.across != 0.0f;
        }
        else if (!_stricmp(word, "menualldecals"))
        {
            s_menuAllDecals = read < 2 || placement.across != 0.0f;
        }
        else if (!_stricmp(word, "firstperson"))
        {
            s_firstPerson = read < 2 || placement.across != 0.0f;
        }
        else if (!_stricmp(word, "fpmaterial"))
        {
            s_fpThirdMaterial = read >= 2 && placement.across == 3.0f;
        }
        else if (!_stricmp(word, "charmswing"))
        {
            s_charmSwing = read < 2 || placement.across != 0.0f;
        }
        else if (!_stricmp(word, "charmthird"))
        {
            s_charmThird = read < 2 || placement.across != 0.0f;
        }
        else if (!_stricmp(word, "charmfirstdraw"))
        {
            s_charmFirstDraw = read < 2 || placement.across != 0.0f;
        }
        else if (!_stricmp(word, "charmbig"))
        {
            s_charmBig = read >= 2 && placement.across >= 1.0f && placement.across <= 50.0f ? placement.across : 1.0f;
        }
        else if (!_stricmp(word, "gendecalflag"))
        {
            s_genDecalFlag = read < 2 || placement.across != 0.0f;
        }
        else if (!_stricmp(word, "tight"))
        {
            s_tight = read < 2 || placement.across != 0.0f;
        }
        else if (!_stricmp(word, "border"))
        {
            s_border = read < 2 || placement.across != 0.0f;
        }
        else if (!_stricmp(word, "facing"))
        {
            s_facing = read >= 2 && placement.across > -1.0f && placement.across < 1.0f ? placement.across : -0.05f;
        }
        else if (!_stricmp(word, "lift"))
        {
            s_lift = read >= 2 && placement.across >= 0.0f && placement.across <= 1.0f ? placement.across : 0.005f;
        }
        else if (!_stricmp(word, "depth"))
        {
            s_depth = read >= 2 && placement.across >= 0.0f && placement.across < 64.0f ? placement.across : 0.0f;
        }
        else if (!_stricmp(word, "smooth"))
        {
            s_smooth = read >= 2 && placement.across >= -1.0f && placement.across <= 8.0f ? placement.across : 1.0f;
        }
        else if (!_stricmp(word, "shade"))
        {
            s_shade = read >= 2 && placement.across >= 0.0f && placement.across <= 1.0f ? placement.across : 0.45f;
        }
        else if (!_stricmp(word, "invert"))
        {
            s_turnInvert = read < 2 || placement.across != 0.0f;
        }
        else if (!_stricmp(word, "free"))
        {
            s_freeTurn = read < 2 ? 1 : (placement.across == 0.0f ? 0 : (placement.across == 2.0f ? 2 : 1));
        }
        else if (!_stricmp(word, "flatao"))
        {
            s_aoFlat = read < 2 || placement.across != 0.0f;
        }
        else if (!_stricmp(word, "snap"))
        {
            s_snap = read < 2 || placement.across != 0.0f;
        }
        else if (!_stricmp(word, "all"))
        {
            s_all = placement;
        }
        else if (word[0] >= '0' && word[0] < '0' + kSlots && word[1] == 0)
        {
            s_slot[word[0] - '0'] = placement;
        }
        else if (!quiet)
        {
            Platform::Print("stickers: %s: did not understand \"%s\"\n", kPlacementFile, word);
        }
    }

    fclose(file);
    ApplyLift();

    if (!quiet)
    {
        Platform::Print("stickers: build 180; placement read (spray %d push %.2f, log %d)\n", s_spray ? 1 : 0,
            static_cast<double>(s_push), s_log ? 1 : 0);
        for (int i = 0; i <= kSlots; i++)
        {
            const Placement &placement = i < kSlots ? s_slot[i] : s_all;
            if (placement.set)
            {
                Platform::Print("stickers:   %s %d: across %.2f up %.2f rotate %.0f size %.2f\n",
                    i < kSlots ? "slot" : "all (-1)", i < kSlots ? i : -1, static_cast<double>(placement.across),
                    static_cast<double>(placement.up), static_cast<double>(placement.rotate),
                    static_cast<double>(placement.size));
            }
        }
    }

    return true;
}

bool FileStamp(FILETIME &time, DWORD &size)
{
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (!GetFileAttributesExA(kPlacementFile, GetFileExInfoStandard, &data))
    {
        return false;
    }
    time = data.ftLastWriteTime;
    size = data.nFileSizeLow;
    return true;
}

// Takes every sticker the game has put on a gun off again and has the game
// put them back at once (its own ApplyThirdPersonStickers, which comes through
// PlaceDecal with the new placement). Runs on the main thread, outside drawing,
// as the game's own calls from OnDataChanged do.
void ReapplyAll()
{
    void *modelRender = ModelRender();
    if (!modelRender)
    {
        return;
    }

    using RemoveAllFn = void(__thiscall *)(void *, int);
    int redone = 0;
    std::vector<Target> alive;
    for (const Target &known : s_targets)
    {
        void *target = EntityFromHandle(known.target);
        void *weapon = EntityFromHandle(known.weapon);
        if (!target || !weapon || !Readable(target, s_offInstance + 2))
        {
            continue; // gone; forgotten
        }
        alive.push_back(known);

        const int instance = Read<uint16_t>(target, s_offInstance);
        if (instance != 0xFFFF)
        {
            VFunc<RemoveAllFn>(modelRender, s_vtRemoveAllDecals)(modelRender, instance);
        }

        if (known.worldFlag && Readable(static_cast<uint8_t *>(target) + s_offWorldFlag, 1))
        {
            static_cast<uint8_t *>(target)[s_offWorldFlag] = 0;
        }

        s_passEntity = nullptr;
        s_passItem = nullptr;
        s_ogApply(weapon, nullptr, target);
        redone++;
    }

    s_targets.swap(alive);
    Platform::Print("stickers: re-applied stickers on %d model(s)\n", redone);
}

// ReapplyAll for the models wearing these items' stickers only: another
// player's sheet moved them (SetOthersPlacements). A model not drawn yet has
// no item noted, and needs nothing: it reads the placements when it is.
void ReapplyItems(const std::vector<uint64_t> &items)
{
    void *modelRender = ModelRender();
    if (!modelRender || items.empty())
    {
        return;
    }
    using RemoveAllFn = void(__thiscall *)(void *, int);
    int redone = 0;
    for (const Target &known : s_targets)
    {
        if (!known.itemId || std::find(items.begin(), items.end(), known.itemId) == items.end())
        {
            continue;
        }
        void *target = EntityFromHandle(known.target);
        void *weapon = EntityFromHandle(known.weapon);
        if (!target || !weapon || !Readable(target, s_offInstance + 2))
        {
            continue;
        }
        const int instance = Read<uint16_t>(target, s_offInstance);
        if (instance != 0xFFFF)
        {
            VFunc<RemoveAllFn>(modelRender, s_vtRemoveAllDecals)(modelRender, instance);
        }
        if (known.worldFlag && Readable(static_cast<uint8_t *>(target) + s_offWorldFlag, 1))
        {
            static_cast<uint8_t *>(target)[s_offWorldFlag] = 0;
        }
        s_passEntity = nullptr;
        s_passItem = nullptr;
        s_ogApply(weapon, nullptr, target);
        redone++;
    }
    if (s_log && redone)
    {
        Platform::Print("stickers: another player's placements: re-applied stickers on %d model(s)\n", redone);
    }
}

void PollFile()
{
    GC_ZONE("gc.stickers.PollFile"); // profiling build only
    const auto now = Clock::now();
    if (now < s_nextPoll)
    {
        return;
    }
    s_nextPoll = now + std::chrono::milliseconds{ 250 };

    FILETIME time;
    DWORD size;
    if (!FileStamp(time, size))
    {
        return; // deleted: keep the last placement
    }

    if (CompareFileTime(&time, &s_fileTime) == 0 && size == s_fileSize)
    {
        return;
    }

    s_fileTime = time;
    s_fileSize = size;
    if (ReadPlacementFile(false))
    {
        s_inspectDirty = true; // the open inspect view, on its next Paint
        ReapplyAll();
        if (s_fpEnabled)
        {
            RedoFirstPerson();
        }
    }
}

