// Part of client_stickers.cpp: The grid shown in the apply view
// Not built on its own: client_stickers.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// --- the grid in the apply view (19 Oct 2026) ---------------------------------
//
// the owner: gridlines for judging a sticker's placement (not a wireframe), over
// the whole weapon. Two decals of our own on the inspect copy, under the
// stickers, about the slot's OWN spot:
//
//   * the grid, kGridHalf units each way: lines s_gridStep apart along the
//     slot's across and up (the units the placement is in: a nudge is half
//     a line), a heavier line
//     every four. Its texture is one tile of four lines, repeated across
//     the decal by $basetexturetransform (a 2048-wide picture of the whole
//     would be the alternative), the heavy line through the tile's middle,
//     which lands on the slot's spot;
//   * the axes: the slot's across and up through its spot, in another
//     colour, kAxesHalf units each way.
// Both with decal rules of their own (kGridFacing, kGridDepth: FlushMenuDecals).
//
// They stay put as the sticker is moved, so the offset and the turn can be
// read against them. The textures are drawn here (WriteBgraVtf) and go with
// their .vmts through a pack of our own; made once per step.
void *s_gridMaterial;
void *s_axesMaterial;
float s_gridMaterialStep;

// Draws the see-through grid shown on the gun while a sticker is placed.
bool GridMaterials(void *&grid, void *&axes)
{
    const float step = s_gridStep >= 0.05f && s_gridStep <= 2.0f ? s_gridStep : 0.25f;
    if (s_gridMaterial && s_axesMaterial && s_gridMaterialStep == step)
    {
        grid = s_gridMaterial;
        axes = s_axesMaterial;
        return true;
    }
    grid = axes = nullptr;
    if (!s_materials)
    {
        return false;
    }
    s_gridMaterialStep = step;
    s_gridMaterial = s_axesMaterial = nullptr; // (an earlier step's stay referenced; found again by name if it comes back)

    // the tile: four cells of the step, the heavy line through the middle
    // (32 texels a cell: a line is 3 texels, the heavy one 5)
    constexpr int kTile = 128;
    std::vector<uint8_t> tile(static_cast<size_t>(kTile) * kTile * 4, 0);
    auto tileLine = [&](int texel, int &kind) {
        // kind 0 none, 1 a line, 2 the heavy one
        const int middle = kTile / 2;
        const int fromMiddle = ((texel - middle) % kTile + kTile) % kTile; // 0 at the heavy line
        if (fromMiddle <= 2 || fromMiddle >= kTile - 2)
        {
            kind = 2;
            return true;
        }
        const int cell = kTile / 4;
        const int fromLine = fromMiddle % cell;
        if (fromLine <= 1 || fromLine >= cell - 1)
        {
            kind = 1;
            return true;
        }
        kind = 0;
        return false;
    };
    for (int y = 0; y < kTile; y++)
    {
        for (int x = 0; x < kTile; x++)
        {
            int kx = 0, ky = 0;
            const bool onX = tileLine(x, kx), onY = tileLine(y, ky);
            if (!onX && !onY)
            {
                continue;
            }
            uint8_t *p = &tile[(static_cast<size_t>(y) * kTile + x) * 4];
            if ((kx > ky ? kx : ky) == 2)
            {
                p[0] = 170; p[1] = 245; p[2] = 190; p[3] = 190; // every fourth line: brighter green
            }
            else
            {
                p[0] = 150; p[1] = 230; p[2] = 160; p[3] = 120; // the lines
            }
        }
    }
    // the axes: kAxesHalf each way from the spot, 512 texels, a line 6 texels
    // wide (0.09 of a unit; they were the grid's whole width at 1024 texels,
    // 4 MB of texture and as many of the gun's faces again, 19 Oct 2026)
    constexpr int kAxes = 512;
    std::vector<uint8_t> cross(static_cast<size_t>(kAxes) * kAxes * 4, 0);
    for (int i = 2; i < kAxes - 2; i++)
    {
        for (int k = -3; k <= 2; k++)
        {
            uint8_t *row = &cross[(static_cast<size_t>(kAxes / 2 + k) * kAxes + i) * 4];
            uint8_t *col = &cross[(static_cast<size_t>(i) * kAxes + kAxes / 2 + k) * 4];
            row[0] = col[0] = 90;  // orange
            row[1] = col[1] = 190;
            row[2] = col[2] = 255;
            row[3] = col[3] = 235;
        }
    }

    const int stepThousandths = static_cast<int>(std::lround(step * 1000.0f));
    const float tileUnits = 4.0f * step;                       // one tile across, in game units
    const float tiles = 2.0f * kGridHalf / tileUnits;           // across the decal
    char gridStem[48], axesStem[48], transform[128];
    snprintf(gridStem, sizeof(gridStem), "grid_%d", stepThousandths);
    snprintf(axesStem, sizeof(axesStem), "gridaxes");
    snprintf(transform, sizeof(transform), "center .5 .5 scale %.4f %.4f rotate 0 translate 0 0", static_cast<double>(tiles),
        static_cast<double>(tiles));
    std::vector<PackFile> files(4);
    files[0].path = std::string("materials/stickers/generated/") + gridStem + ".vmt";
    {
        std::string vmt = "\"UnlitGeneric\"\n{\n\t\"$basetexture\" \"stickers/generated/";
        vmt += gridStem;
        vmt += "\"\n\t\"$basetexturetransform\" \"";
        vmt += transform;
        vmt += "\"\n\t\"$translucent\" \"1\"\n\t\"$decal\" \"1\"\n\t\"$model\" \"1\"\n}\n";
        files[0].data.assign(vmt.begin(), vmt.end());
    }
    files[1].path = std::string("materials/stickers/generated/") + gridStem + ".vtf";
    files[1].data = WriteBgraVtf(tile, kTile, false);
    files[2].path = std::string("materials/stickers/generated/") + axesStem + ".vmt";
    {
        std::string vmt = "\"UnlitGeneric\"\n{\n\t\"$basetexture\" \"stickers/generated/";
        vmt += axesStem;
        vmt += "\"\n\t\"$translucent\" \"1\"\n\t\"$decal\" \"1\"\n\t\"$model\" \"1\"\n}\n";
        files[2].data.assign(vmt.begin(), vmt.end());
    }
    files[3].path = std::string("materials/stickers/generated/") + axesStem + ".vtf";
    files[3].data = WriteBgraVtf(cross, kAxes, true);
    const char *why = "";
    if (!MountGenerated(files, why))
    {
        Platform::Print("stickers: grid: the pack could not be mounted; no grid\n");
        return false;
    }
    void *found[2] = {};
    const char *stems[2] = { gridStem, axesStem };
    for (int k = 0; k < 2; k++)
    {
        char name[96];
        snprintf(name, sizeof(name), "stickers/generated/%s", stems[k]);
        found[k] = VFunc<FindMaterialFn>(s_materials, kFindMaterial)(s_materials, name, "Model textures", false, nullptr);
        if (!found[k] || !Readable(found[k], 4) || VFunc<bool(__thiscall *)(void *)>(found[k], kMaterialIsError)(found[k]))
        {
            Platform::Print("stickers: grid: the material system did not take %s; no grid\n", name);
            return false;
        }
    }
    for (void *material : found)
    {
        VFunc<void(__thiscall *)(void *)>(material, kMaterialAddRef)(material);
    }
    s_gridMaterial = grid = found[0];
    s_axesMaterial = axes = found[1];
    if (s_log)
    {
        Platform::Print("stickers: grid: ready (lines %.3f apart, %.0f tiles across)\n", static_cast<double>(step),
            static_cast<double>(tiles));
    }
    return true;
}

