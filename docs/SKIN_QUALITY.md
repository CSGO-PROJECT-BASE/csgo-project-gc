# Skin quality: lossless composites and sharper mips

Work order for `csgo_gc` (31 Oct 2026). Two changes to how the game's weapon-skin
composites are stored and mip-mapped, plus three small extras, all in the player's
own game, all cosmetic, all behind config keys. Written after the 31 Oct
investigation that showed the held weapon already composites at 2048 on high
settings (`client_viewmodel_skins`, since removed): size was never the loss; the
losses are the runtime DXT compression and the box-filtered mip chain.

Status of the pieces:

| Piece | State |
|---|---|
| `composite_mips.cpp/.h` | **Written and tested** offline (`tools/composite_mips_test.cpp`, `composite_mips_compare.png`). Drop in as is |
| `tools/find_composite_sites.py` | Run 31 Oct 2026; the sites are recorded at the top of `skin_quality.cpp` |
| `skin_quality.cpp/.h` (the hooks) | **Written** 31 Oct 2026 against the confirmed sites (A 0x3FABF, B 0x3ED5F, C 0x3F11B, D 0x3F0A1 in materialsystem.dll) |
| Extras (exponent map, inspect panel 2048) | **UNFINISHED**, never written. The places in the DLL are known |

## 1. What the game does

`materialsystem.dll`, 2019 source `materialsystem/composite_texture.cpp`:

1. `CCompositeTexture` is made with a size (log2: 9 = 512 .. 11 = 2048), a format
   enum (`COMPOSITE_TEXTURE_FORMAT_DXT5` for the diffuse, bump and masks maps,
   `_DXT1` for the phong exponent map), the material param id, an sRGB flag and
   `bIgnorePicMip`. `m_nActualSize = (1 << size) >> mat_picmip`.
2. Its GPU texture is created in `Finalize` as **DXT5_RUNTIME or DXT1_RUNTIME**
   (66 / 65): `CreateProceduralTexture(name, "Composited Textures", 1<<size,
   1<<size, format, PROCEDURAL|SINGLECOPY|ANISOTROPIC|[SRGB]|SKIP_INITIAL_DOWNLOAD)`
   (:632) with a `CCompositeTextureResult` regenerator attached.
3. The compositing shader renders pattern, wear and masks over several passes
   into a shared RGBA8888 render target of that size, which is read back into the
   per-size **scratch VTF** (RGBA8888, all mips allocated).
4. On the composite worker thread (the one `composite_fix.cpp` already guards):
   `m_pScratchVTF->GenerateMipmaps()` (:314), a 2x2 box filter in sRGB space; then
   every mip is converted with the **runtime DXT compressor** into the **result
   VTF**, initialised as `IMAGE_FORMAT_DXT5_RUNTIME` / `DXT1_RUNTIME` (:230, :335).
   The result VTF stays in system memory for the texture's lifetime (re-upload
   after a device reset).
5. When the texture is next needed, `RegenerateTextureBits` (:101) copies the
   result VTF's mips into the texture's VTF with `ImageLoader::ConvertImageFormat`
   per mip -- a memcpy when the formats match, a conversion otherwise.

Steps 3-5 are format-agnostic. Only the three choices in bold change.

Composites are matched (shared between the inventory view, the weapon entity and
the preview panels) by paint kit, seed, wear, weapon, material param id, size and
the composite's **format enum** -- which this work does not change, so nothing is
duplicated and no material lookups move.

## 2. Change A: lossless composites

**Where.** Two format decisions in `materialsystem.dll` become calls into
`csgc.dll` (the shape every patch in this repo uses: a `call` into our DLL, found
by the bytes around it, nothing in fresh memory; `NothingJumpsInto()` checked as in
`composite_fix.cpp`):

* Site A -- the procedural texture's format in `Finalize` (:632).
  `ChooseFormat(texture)` returns `IMAGE_FORMAT_BGRA8888` (12; the D3D9-native
  32-bit layout) when the rule below applies, else the game's own 65/66.
* Site B -- the result VTF's `Init` format (:230), and Site C -- the destination
  format of the per-mip `ConvertImageFormat` in the compress loop (:335): the
  same `ChooseFormat`, so the convert loop writes BGRA8888 into a result VTF made
  as BGRA8888, and `RegenerateTextureBits` copies it into the texture unchanged.
  (In the binary the three choices are separate inline computations, hence
  three small patches; all three agree because the answer is a function of the
  texture's fields and settings fixed at install.) The regenerator's mip-offset
  logic for picmip changes only looks at widths and is unaffected.

The game's texture flags, name, group, sRGB flag and regenerator are untouched.
sRGB on an uncompressed texture is an ordinary sampler-state sRGB read.

**The rule** (`skins_lossless`, config.txt, default 1):

* 0 -- off, the game's DXT.
* 1 -- lossless when the composite is the diffuse map (DXT5 kind, sRGB),
  `size >= 1024` (the player's own weapons and gloves, and the inventory/inspect
  panels; never other players' 512s), and `gpu_mem_level > 0` (the game's own
  "texture memory: Low" tier keeps DXT; read the ConVar the way
  `CheckCustomMaterial` does, `FindVar("gpu_mem_level")`).
* 2 -- as 1 but every map of those composites (gloves' bump and masks, the
  exponent map), and no `gpu_mem_level` gate. For the player who wants everything.

**Cost.** 2048 diffuse: DXT5 ~5.3 MB -> BGRA8888 ~21.3 MB with mips, in VRAM and
once more in system RAM (the result VTF). Full loadout plus knife ~6 composites
~130 MB; the inspect panel's LRU of three adds up to 60 MB. CPU: the runtime DXT
compression (~100 ms per 2048 on the worker thread) goes away, so generation gets
faster, which pays for change B. Per frame: nothing measurable.

**What it fixes.** Runtime DXT5 is the fast compressor: two endpoint colours per
4x4 block. On saturated fine patterns that is the block seams and hue shifts seen
in inspect at 1:1. Lossless removes them completely, and it is the one change that
improves the inspect view as much as the in-hand view.

**Confirm before writing** (all from the 2019 tree): `IMAGE_FORMAT_DXT1_RUNTIME` /
`DXT5_RUNTIME` values in `public/bitmap/imageformat.h` (consecutive; pass the first
to `find_composite_sites.py --runtime`); that `ConvertImageFormat` handles
RGBA8888 -> BGRA8888 with mips < 4 wide (it does for every 8-bit format);
`CreateProceduralTexture`'s argument order in the 2023 binary matches :632.

## 3. Change B: sharper mips

**Where.** The one `GenerateMipmaps()` call at :314, a virtual call on the scratch
`IVTFTexture` (`mov eax,[ecx] / call [eax+slot]`, six bytes), becomes a call into
`csgc.dll`. The stub receives the VTF in `ecx` and the owning `CCompositeTexture`
in whatever register the game keeps it (to read from the disassembly), reads the
composite's material param id and sRGB flag, and:

* diffuse (`MATERIAL_PARAM_ID_BASE_DIFFUSE_TEXTURE`) -> `CompositeMips::Generate`
  with `srgb = true`, `sharpen = skins_mip_sharpen` (default 0.3), `sharpenMips = 3`;
* exponent map -> `Generate` with `srgb = false`, `sharpen = 0`;
* bump map and masks (gloves) -> jumps to the game's own `GenerateMipmaps`
  (normal maps need renormalising, not worth it in v1).

`Generate` reads and writes the VTF through the public `IVTFTexture` interface
(`Width`, `Height`, `MipCount`, `ImageData(frame, face, mip)`); confirm those slots
against `public/vtf/vtf.h` and the thread's own calls to them in the same function.
The scratch VTF is only ever touched by the worker thread, so no locking. The stub
runs `Generate` under SEH: a fault logs once, calls the game's function instead,
and turns the feature off for the session.

**What `composite_mips.cpp` does** (header comment has the detail): mip 1 from
mip 0 and every later mip from the previous one, through a Kaiser-windowed sinc
(alpha 4, three lobes -- vtex's "nice" filter), colour in linear light with sRGB in
and out, then an unsharp mask (3x3, amount 0.3) on mips 1-3 of the diffuse only,
never on alpha (the shader reads it as a mask).

Measured offline on a 2048 chain of a skin-like test image (one core, no SIMD, a
cloud vCPU -- a desktop core is faster):

| | time | PSNR vs every-mip-from-source | mean brightness, mip 3 |
|---|---|---|---|
| game's box chain | 7 ms | 22 dB | 117 (darkens: sRGB-space averaging) |
| ours, mip 1 from source, rest iterative | 120 ms (+25 ms with sharpen) | 44 dB (~1.6/255 RMS) | 130 (correct) |
| every mip from source | 850 ms | -- | 130 |

`composite_mips_compare.png` shows the difference on stripes, line work and
lettering at mips 1 and 2: the box chain aliases 2-3 texel stripes into bands,
loses 1-texel lines and darkens; ours resolves them cleanly and keeps brightness.
The pitch-2 pattern vanishes exactly (the kernel's response at the alias frequency
is zero), -46 dB at 1.5x cutoff.

**Cost.** ~100 ms per 2048 composite on the worker thread, ~6 ms per 512, i.e.
about what the DXT compression removed by change A cost. If a Superluminal zone
(`gc.skins.Mips`) says it matters, the two inner loops are trivially SSE'd.

**Config.** `skins_mip_filter` (default 1; 0 = the game's box), `skins_mip_sharpen`
(default 0.3; 0 = off; above 1 rings). Test switch `skins_dump_composites 1` writes
mips 0-3 of every composite to `csgo_gc/composites/<name>_mipN.tga` (game's chain
and ours side by side when both are available) for offline A/B.

## 4. Extras (small, same session)

* **Exponent map size.** `CWeaponCSBase::CheckCustomMaterial` (client.dll
  0x6A5CD0) sizes the phong exponent composite from the paint kit's
  `view_model_exponent_override_size`, default 256, even for a 2048 diffuse: that
  is the gloss detail, and foils, anodized multicolour and gunsmith paints get
  smeared highlights from it. The log2 is computed at 0x6A5F76-0x6A5F83 (`mov eax,
  [eax+0E0h] / shr` loop) and stored at 0x6A5F8D (`mov [eax+ebx*4+4], edi`). Raise
  it to at least `skins_exponent_size` (default 1024) the way the removed
  `client_viewmodel_skins` raised the diffuse size (a thunk on the store). DXT1, so
  ~0.7 MB each; lossless under `skins_lossless 2`.
* **Inspect panel at 2048.** `CUI_ItemPreviewPanel::sm_defaultCompositeTextureSize`
  is 1024; the Panorama JS can call `SetEconItemTextureSize(2048)` on the
  inventory/inspect preview panel. One line in the `pbin_*` tooling. With A this is
  where the difference is most obvious.
* **Floor for everyone (optional, previously built and removed):** AF 16x as a
  launcher default, `mat_picmip` ignored for own-weapon composites, composite size
  >= 1024 regardless of `gpu_level`/`gpu_mem_level`. Only matters for players on
  Low settings; `client_viewmodel_skins.cpp` from 31 Oct is the reference.

## 5. Files and wiring

* `composite_mips.cpp/.h` -- as delivered; no engine includes, compiles on the
  Linux server too (nothing calls it there). Add to `CMakeLists.txt` next to
  `composite_fix.cpp`.
* `skin_quality.cpp/.h` -- new: the two format stubs, the mip stub, the install
  (pattern scan of `materialsystem.dll` once it is loaded, from the per-frame hook
  like `CompositeFix::Update`), the dump switch, logging. Windows x86 only; empty
  `SkinQuality::Update()` elsewhere.
* `config.h/.cpp` -- `skins_lossless`, `skins_mip_filter`, `skins_mip_sharpen`,
  `skins_exponent_size`, `skins_dump_composites`.
* `steam_hook.cpp` -- `SkinQuality::Update()` after `CompositeFix::Update()`
  (same DLL, same trigger).
* `tools/composite_mips_test.cpp`, `tools/composite_mips_testimage.py`,
  `tools/composite_mips_compare.py`, `tools/find_composite_sites.py` -- as delivered.

Log lines: `skin quality: lossless composites on (rule N), mips Kaiser+0.30,
exponent 1024` at install; the first lossless composite with its size and bytes;
the first of our mip chains with its time; `skin quality: ... left as it is` with
the reason for anything not found.

## 6. Order of work and acceptance

1. Link the game root (`bin\materialsystem.dll`) and the 2019 tree; read
   `imageformat.h` (RUNTIME values) and `vtf.h` (IVTFTexture slots); run
   `find_composite_sites.py --runtime <value>`; confirm the three sites by eye
   against the source.
2. Change B first with `skins_dump_composites 1`: compare dumps of a fine-line
   kit (Asiimov), a gradient kit (Fade) and a foil/anodized kit against the game's
   chain; then look in game. Tune `skins_mip_sharpen` on those three.
3. Change A; `mat_texture_list` to confirm formats and memory; alt-tab in
   exclusive fullscreen (device reset) and confirm the re-upload; map change and
   `mat_reloadallmaterials` for leaks (composite count returns to baseline).
4. Extras.
5. Soak: a full match with 10 skinned players, FrameWatch spikes compared against
   the 22 Oct baseline, `gc_log.txt` clean.

Done when: block artifacts gone in inspect at 2048; held weapon visibly crisper on
the mip-2 kits at normal viewmodel distance; no new frame spikes; every key's off
value restores the game's behaviour without a rebuild.

## 7. Found in testing (31 Oct 2026)

* **The scratch VTF is labelled RGBA8888 but holds B,G,R,A bytes**, and that
  is the whole story of the "colour shift": every lossless skin had red and
  blue swapped. The chain, all from the 2019 tree: the compositing render
  target is asked for as `IMAGE_FORMAT_RGBA8888` (composite_texture.cpp), but
  every 8888 format funnels to `D3DFMT_A8R8G8B8` (shaderapidx9/
  colorformatdx8.cpp) while the `CTexture` keeps the label it was asked for;
  `ReadPixelsAsync` takes that label as the source format, so the copy back
  into the scratch is "RGBA8888 to RGBA8888", a memcpy of BGRA bytes. The
  game never notices because `ConvertToDXTRuntime`'s RGBA8888 branch
  (bitmap/colorconversion.cpp) swaps R and B before `stb_dxt` -- the
  correction the mislabel needs, hidden in the compressor. Any other
  destination gets the honest converter: our first build asked for
  RGBA8888 -> BGRA8888 at the compress loop, which swapped R and B on bytes
  that were BGRA already. Fix: the compress loop now asks for RGBA8888 ->
  RGBA8888 (the memcpy fast path) into the result VTF, whose BGRA8888 label is
  then true; the regenerator copies BGRA8888 to BGRA8888 and the A8R8G8B8
  texture reads right. Alpha is byte 3 in both orders and was never affected.
  Lesson: a Source "RGBA8888" buffer that came from a render target is BGRA;
  check the D3D format, not the label.
* A wrong turn on the way, recorded so nobody repeats it: the shift was first
  read as lost alpha (the specular mask) and `TEXTUREFLAGS_EIGHTBITALPHA` was
  added to the texture flags. That was a no-op: `CTexture::
  InitProceduralTexture` derives the alpha flag from the format's own alpha
  bits, so BGRA8888 had it all along. Reverted; `Stub_TextureFormat` only
  answers the format.
* The held weapon does composite at 2048 on this machine: the log of the
  23:00 session lists `composite_texture_0_2048_5_*` lossless receipts, so no
  size floor is needed (the removed `client_viewmodel_skins.cpp` stays in
  `_to_delete/`).
* The mip chain's linear-light filtering is a visible change on saturated
  paints (brighter, more saturated mips, as the full-size composite is);
  `skins_mip_linear 0` keeps the Kaiser sharpness in the game's sRGB space.
* The first-16 receipts were all the inventory panel's 1024 previews; receipts
  now also list every 2048 composite and the summary tallies by size.
* `skins_dump_composites 1` writes the scratch's bytes straight into the TGA
  (TGA is BGRA), so the dumps show true colours; a swapped dump would have
  found this in one look.
