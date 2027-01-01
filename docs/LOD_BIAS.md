# Skin LOD bias: the "inspect look" at hold distance, in the engine, for skins only

**UNFINISHED: this is only a plan. None of it is in the code.** What is missing is the one change in shaderapidx9.dll it describes, and a setting for it.

Work order for `csgo_gc` (scoped 1 Nov 2026, after `SKIN_QUALITY.md` shipped).
One call redirect in `shaderapidx9.dll`; off by default; nothing else changes.

## 0. What it is, in one paragraph

At hold distance the gun in hand is drawn from mips 0-1 of its 2048
composite; inspect looks sharper only because it is magnified. A negative
texture LOD bias makes the GPU pick a finer mip than the pixel footprint
asks for -- the same thing the NVIDIA driver's "LOD bias" does, which is
what players who want crisp skins set by hand. The driver setting is global
(walls shimmer too) and per-PC. This does it inside the engine, **only for
the skin composites**, for every player, with one setting. Cost: the
sharpness comes with some sparkle on movement on fine high-contrast
patterns; -0.5 is nearly free of it, -1.0 is the "driver trick" look.

## 1. What the engine does (2019 source + the 2023 `shaderapidx9.dll`)

There is no LOD bias anywhere in this engine. The only mention in
`shaderapidx8.cpp` is a `#if 0` block in `ResetRenderState`; the 360 used
`MAXMIPLEVEL`. On PC the sampler's `D3DSAMP_MIPMAPLODBIAS` (= 8) is left at
the device default of 0 forever, except on AMD hardware with Fetch4, where
the game writes the `GET4`/`GET1` fourccs into that same state to toggle
Fetch4 on shadow-depth samplers (`ATISAMP_FETCH4 == D3DSAMP_MIPMAPLODBIAS`,
`shaderapidx8.h:22`).

Every texture bind goes through one function:

```
CShaderAPIDx8::SetTextureState( Sampler_t sampler, TextureBindFlags_t flags, Texture_t *tex, bool force )
    2023: 0x10021230 (image base 0x10000000); this = the shader API object, esi = &m_SamplerState[sampler] (stride 2Ch)
    early out if the sampler already holds this texture with these flags
    WouldBeOverTextureLimit( tex ) -> unbind
    m_SamplerState[sampler].m_BoundTexture = tex
    if ( !IsDeactivated() )                                       ; device not lost  (vtable slot 98h of the device base, 0x100118C0)
        Dx9Device()->SetSamplerState( sampler, D3DSAMP_SRGBTEXTURE (0Bh), flags >> 31 )     <-- our site
    m_SamplerState[sampler].m_nTextureBindFlags = flags
    Dx9Device()->SetTexture( sampler, tex->m_pTexture )          ; recorded (cmd 3) or direct, inline
    per-frame counters on tex
    if ( HardwareConfig()->SupportsFetch4() )  SetSamplerState( sampler, 8, GET4/GET1 ) when it changes   ; AMD only
    min/mag/mip filter and anisotropy, mirrored in m_SamplerState
```

`Dx9Device()` is not the D3D device: it is a wrapper at `this+800h` that
either **records** the call into a command buffer (`[wrapper+18h] != 0`:
16-byte entries `{14h, sampler, type, value}`, flushed through
`0x10005420`/`0x100052D0` when full) or calls `IDirect3DDevice9::
SetSamplerState` (vtable +114h) directly. Which one depends on the queue
mode and the frame. **So an added sampler state must go through the same
wrapper, on the same thread, at the same point** -- never straight to the
D3D device -- or it lands on the wrong thread or out of order with the
`SetTexture` it belongs to. The wrapper's `SetSamplerState` is a real
function:

```
0x10013A90  SetSamplerState: ecx = wrapper, edx = sampler, [esp+4] = type, [esp+8] = value; caller cleans (add esp, 8); keeps ebx/esi/edi
```

`Texture_t` (what the shader API keeps per texture; `edi` in
SetTextureState), the fields we read, all confirmed from `SetupTextureGroup`
(0x10021FC8, which writes them) and SetTextureState (which reads them):

```
+08h  byte  m_NumCopies        +09h byte m_CurrentCopy     +0Ch  m_pTexture / m_ppTexture
+1Eh  word  m_TextureGroupName (CUtlSymbol)
+20h  int  *m_pTextureGroupCounterGlobal   = g_VProfCurrentProfile.FindOrCreateCounter( "TexGroup_global_<group>", 2 )
+24h  int  *m_pTextureGroupCounterFrame    = ...( "TexGroup_frame_<group>", 3 )
+28h  int   m_SizeBytes        +2Ch int m_SizeTexels      +30h m_LastBoundFrame  +34h/+38h bind counts
```

The composites are created with `TEXTURE_GROUP_COMPOSITE` = `"Composited
Textures"` (string present in the 2023 materialsystem.dll), so every
composite's `+20h` is the **one** counter pointer tier0 hands out for
`"TexGroup_global_Composited Textures"`, and nothing else's is. tier0.dll
exports both halves of that lookup (`g_VProfCurrentProfile`,
`?FindOrCreateCounter@CVProfile@@QAEPAHPBDW4CounterGroup_t@@@Z`), so we can
ask for the same pointer at install. One pointer compare per bind decides
"is this a skin".

## 2. The change

### 2.1 One redirect

The sRGB sampler call inside SetTextureState becomes a call into
csgc.dll. Site (unique in the 2023 `.text`, found by bytes):

```
8B 45 0C                 mov eax, [ebp+0Ch]            ; flags
8D 8B 00 08 00 00        lea ecx, [ebx+800h]           ; the wrapper
8B 55 08                 mov edx, [ebp+8]              ; sampler
C1 E8 1F                 shr eax, 1Fh                  ; TEXTURE_BINDFLAGS_SRGBREAD
50                       push eax
6A 0B                    push 0Bh                      ; D3DSAMP_SRGBTEXTURE
E8 ?? ?? ?? ??           call SetSamplerState          <-- rel32 at site+13h becomes ours (0x100212B8 in this build)
83 C4 08                 add esp, 8
8B 45 0C                 mov eax, [ebp+0Ch]
89 86 EC 1B 00 00        mov [esi+1BECh], eax          ; m_nTextureBindFlags
8D B3 00 08 00 00        lea esi, [ebx+800h]
```

`RedirectCall` as the other patches: the rel32 lives at an address that is
4-byte aligned here (0x100212B8), so the write is a single aligned store --
atomic for the render thread that may be inside this function while we
install (nicer than the 5-byte `WriteCall`s elsewhere). The install reads
the original target from the rel32, checks its first bytes against the
wrapper's prologue (`55 8B EC 56 8B F1 57 8B FA 83 7E 18 00`), and keeps it
as `s_setSamplerState`.

### 2.2 The stub

```
Stub_BindSampler:                       ; ecx wrapper, edx sampler, [esp+4] type, [esp+8] value, edi = Texture_t*
    push ecx
    push edx
    push dword ptr [esp+16]             ; value
    push dword ptr [esp+16]             ; type (0Bh)
    call dword ptr [s_setSamplerState]  ; the game's own sRGB call, unchanged
    add esp, 8
    pop edx
    pop ecx
    push edi                            ; texture
    push edx                            ; sampler
    push ecx                            ; wrapper
    call dword ptr [s_onBind]           ; cdecl OnBind(wrapper, sampler, texture)
    add esp, 12
    ret                                 ; the game's add esp, 8 follows
```

eax is dead after the call (the game reloads `[ebp+0Ch]`); ebx/esi/edi are
preserved by the wrapper and by cdecl.

```cpp
void __cdecl OnBind(void *wrapper, int sampler, const uint8_t *tex)
{
    if (unsigned(sampler) >= 16 || !tex) return;
    const bool skin = Read<int *>(tex, 0x20) == s_compositeCounter
                   && Read<int>(tex, 0x2C) >= s_minTexels;        // 2048 x 2048 by default: the held weapons
    if (skin)
    {
        s_mirror[sampler] = s_bias;                                  // always re-set: survives a device reset for free
        CallSetSamplerState(wrapper, sampler, 8 /*MIPMAPLODBIAS*/, bits(s_bias));
        s_skinBinds++;
    }
    else if (s_mirror[sampler] != 0.0f)
    {
        s_mirror[sampler] = 0.0f;                                    // undo once, for whatever is bound next
        CallSetSamplerState(wrapper, sampler, 8, bits(0.0f));
    }
}
```

`CallSetSamplerState` is a four-line naked thunk (ecx, edx, two pushes,
call, add esp 8). Everything runs on the thread that called
SetTextureState, through the game's recorder, in order with its
`SetTexture`: the three properties the design needs. The "always re-set for
skins" rule costs one 16-byte recorded command per skin bind (the viewmodel
is a handful per frame) and makes device resets and the game's own default
state loop (`0x10038CA0`, which rewrites sampler state after a reset)
irrelevant: the next skin bind restores the bias.

### 2.3 Settings (config.txt; launcher slider "Weapon skin sharpness")

| key | default | meaning |
|---|---|---|
| `skins_lod_bias` | 0 | mip bias for skin composites; 0 = off (nothing patched). Clamp [-2, 0]. Suggested presets: Off, Mild -0.5, Strong -1.0 |
| `skins_lod_bias_min_size` | 2048 | only composites of this size and up (texels compared); 1024 includes the inventory panel's previews, 0 everything incl. other players' 512s |

Read at install; a change needs a restart (as every key in this family).

### 2.4 Hardware gate

`HardwareConfig()->SupportsFetch4()` -- the shader API's own global
(`0x100894F0`, read from the instruction `A1 F0 94 08 10` that follows the
site; vtable slot 0D0h) -- is true on AMD. There the game uses
`MIPMAPLODBIAS` as the Fetch4 switch, so v1 **leaves the feature off and
logs it** rather than share a sampler state with a driver hack whose
interaction with a real bias nobody has measured. v2 for AMD: hook the
Fetch4 call (`E8` to `0x10013B30` at 0x100213FD, args `sampler, 8,
fourcc`) as well and re-issue the bias after it, which is the only ordering
that is safe there. NVIDIA and Intel report no Fetch4.

NVIDIA's driver profile may be set to **"Negative LOD bias: Clamp"** (the
driver then ignores negative values). The default is Allow; players who
followed an "AF 16x in the driver" guide may have Clamp. Say so in the
launcher's tooltip; nothing we can do from inside.

## 3. Files and wiring

* `skin_lod_bias.cpp/.h` -- new (its own file: a different DLL, its own
  install lifecycle). Windows x86 only; empty `SkinLodBias::Update()`
  elsewhere. Install once `shaderapidx9.dll` is loaded, from the per-frame
  hook next to `SkinQuality::Update()` in `steam_hook.cpp`. tier0 lookup,
  pattern, redirect, stub, thunk, `OnBind`, counters, the 5-minute line.
* `config.h/.cpp` -- the two keys.
* `CMakeLists.txt` -- the source. 
  `shaderapidx9.dll` joins the list of patched modules (one call redirect).
* `docs/LOD_BIAS.md` -- this file, with "found in testing" appended.

Log lines: `lod bias: skin composites of %d and up at %.2f (bind site %p,
group counter %p)` at install; `lod bias: off on this GPU (Fetch4 uses the
same sampler state)`; `lod bias: ... not found exactly once (a different
shaderapidx9.dll?); off`; after 60 s once, then every 5 minutes with the
others: `lod bias: %u skin binds, %u undo writes`.

## 4. Acceptance

1. Log shows the install line; after a round, skin binds > 0 and undo
   writes small (tens per second at most).
2. `skins_lod_bias -1` vs `0`, AF 16x, FXAA off, same hold: the Printstream's
   lettering and the Asiimov's lines resolve at hold distance; a wall and a
   player model are pixel-identical between the two (the bias is per skin
   texture, nothing else moves).
3. Sway/run shimmer judged at -0.5 and -1.0 on a fine pattern; the shipped
   "Mild" preset is the larger value that stays clean on the Asiimov.
4. Alt-tab in exclusive fullscreen (device reset), map change,
   `mat_queue_mode 0 / 2`: still biased after, no warning spam.
5. `skins_lod_bias_min_size 1024`: inventory previews sharpen too, judge
   whether that is wanted (likely not: 1024 at panel scale aliases).
6. An AMD machine: the Fetch4 line, nothing patched.
7. FrameWatch: no change (one recorded command per skin bind).

## 5. Alternatives looked at and why not

* **Driver LOD bias / driver sharpening** -- per-PC, global to the frame,
  cannot ship; stays the answer for anyone who wants more than we give.
* **`tex2Dbias` in the customweapon pixel shader** -- the right place in
  principle, but it means recompiling `customweapon_ps20b` against the 2023
  game's combos with Valve's shader pipeline; a tooling project with a
  silent-failure mode.
* **Hooking the D3D9 device vtable (`SetTexture`)** -- runs on the D3D
  thread with the real device, but it is what overlays and cheats do, and
  deciding "is this a skin" there needs a side table of D3D texture
  pointers kept in sync with creation, reset and reuse. The bind site
  already has the `Texture_t`.
* **Clamping the chain (`MAXMIPLEVEL`) or dropping mips** -- bias without
  the filtering: aliasing, not sharpness.
* **Doing it in the mip chain** -- a mip cannot hold more texels than its
  level; sharpening (`skins_mip_sharpen`) is the most a chain can do, and we
  already do it.
