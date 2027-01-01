#include "stdafx.h"
#include "skin_quality.h"
#include "composite_mips.h"
#include "patch_jump_check.h"
#include "config.h"
#include "platform.h"

// WHAT THE GAME DOES (materialsystem.dll, 2023 build; offsets from the image
// base; 2019 source materialsystem/composite_texture.cpp)
//
// A CCompositeTexture keeps its size as log2 at +214h (9 = 512 .. 11 = 2048),
// its kind at +218h (1 = the DXT1 kind: the exponent map; 5 = the DXT5 kind:
// diffuse, bump, masks), sRGB at +220h (only the diffuse), its result VTF at
// +258h and the shared scratch VTF it composites into at +274h.
//
// The format of the stored texture is chosen three times from +218h, always
// as IMAGE_FORMAT_DXT1_RUNTIME (41h) or DXT5_RUNTIME (42h):
//
//   A  Finalize (fn 0x3FA60): the GPU texture, CreateProceduralTexture
//        3FABF  33 C0 / 83 BF 18 02 00 00 05 / 0F 94 C0 / 83 C0 41    ; 41h + (kind == 5)
//   B  the result VTF's Init (fn 0x3EC70), the copy kept in system memory
//        3ED56  33 C0 / 8B CF / 83 FE 01 / 6A 01 / 0F 95 C0 / 83 C0 41  ; 41h + (kind != 1)
//   C  the compress loop (fn 0x3F020, the thread's state 10), one
//      ConvertImageFormat per mip from the scratch VTF into the result VTF
//        3F11B  33 C0 / 83 FB 01 / 0F 95 C0 / 33 D2 / 83 C0 41         ; 41h + (kind != 1)
//
// and just before that loop the scratch VTF's mip chain is made:
//
//   D    3F098  8B 8E 74 02 00 00   mov ecx, [esi+274h]   ; the scratch VTF (IVTFTexture)
//        3F09E  57 / 8B 01
//        3F0A1  FF 90 B4 00 00 00   call [eax+0B4h]       ; IVTFTexture::GenerateMipmaps, slot 45
//
// A, B and C become calls into ChooseFormat(texture, site). For the composites
// the rule in the header picks, A and B answer BGRA8888 (12): the GPU texture
// and its system-memory copy. C answers RGBA8888 (0), and that is not a slip:
//
//   The scratch VTF is labelled RGBA8888 but holds B,G,R,A bytes. The
//   compositing render target is asked for as RGBA8888, every 8888 format
//   funnels to D3DFMT_A8R8G8B8 (colorformatdx8.cpp), the CTexture keeps the
//   label it was asked for, and ReadPixelsAsync copies the target back as
//   "RGBA8888 to RGBA8888" -- a memcpy. The game's DXT path never notices
//   because ConvertToDXTRuntime's RGBA8888 branch swaps R and B before
//   stb_dxt (colorconversion.cpp), which is exactly the correction the
//   mislabel needs. Any other destination gets the honest converter: asked
//   for RGBA8888 -> BGRA8888 it swaps R and B on bytes that were BGRA all
//   along, and every lossless skin came out red-for-blue (found 31 Oct 2026).
//   So C asks for a copy (source label == destination label is the memcpy
//   fast path) into the result VTF, whose BGRA8888 label is then the truth;
//   the regenerator copies BGRA8888 to BGRA8888, and the A8R8G8B8 texture
//   reads right. The alpha channel is byte 3 in both orders and was never
//   touched. (C keeps the game's "add eax, 41h", so its stub answers
//   format - 41h: the full 13 bytes there cannot be replaced because a byte of
//   the next instruction reads as a short jump into them, which NothingJumpsInto
//   rightly refuses.)
//
// Otherwise ChooseFormat answers the game's own value; the three answers for
// one texture agree because they are a function of the texture's fields and
// of settings fixed at install. A's texture is created with the flags the
// game pushed: CTexture::InitProceduralTexture derives EIGHTBITALPHA from the
// format's alpha bits itself, so BGRA8888 keeps its alpha without help.
//
// D becomes a call into MipsHook(vtf, texture): composite_mips.cpp for the
// diffuse (sRGB, sharpened) and the exponent map (linear, unsharpened), the
// game's own GenerateMipmaps for anything else (the gloves' bump and masks
// maps) or whenever ours is off or has faulted. The scratch VTF is four bytes
// a texel (B,G,R,A, see above; the filter treats the three colour channels
// alike and alpha as linear, so the order does not matter to it) with every
// mip allocated, read and written through the public IVTFTexture slots
// (Width 14, Height 15, MipCount 17, Format 20, ImageData(frame, face, mip)
// 38 -- the slots the loop at C itself uses).

#if defined(_WIN32) && !defined(_WIN64) && defined(_MSC_VER)

#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <thread>
#include <windows.h>

namespace SkinQuality
{

namespace
{

using Clock = std::chrono::steady_clock;

// CCompositeTexture
constexpr size_t kTexSizeLog2 = 0x214;
constexpr size_t kTexKind = 0x218;
constexpr size_t kTexSrgb = 0x220;
constexpr int kKindDxt1 = 1; // the exponent map
constexpr int kKindDxt5 = 5; // diffuse, bump, masks
constexpr uint32_t kTexGetName = 3 * 4; // ICompositeTexture::GetName

// ImageFormat
constexpr int kFormatBgra8888 = 12;
constexpr int kFormatRgba8888 = 0;
constexpr int kFormatDxt1Runtime = 0x41;
constexpr int kFormatDxt5Runtime = 0x42;

// IVTFTexture
constexpr uint32_t kVtfWidth = 14 * 4;
constexpr uint32_t kVtfHeight = 15 * 4;
constexpr uint32_t kVtfMipCount = 17 * 4;
constexpr uint32_t kVtfFormat = 20 * 4;
constexpr uint32_t kVtfImageData = 38 * 4; // ImageData(frame, face, mip)
constexpr uint32_t kVtfGenerateMipmaps = 45 * 4;

// ICvar / ConVar, as client_stickers.cpp and refund.cpp use them
constexpr uint32_t kCvarFindVar = 16 * 4;
constexpr uint32_t kConVarGetInt = 13 * 4;

// --- the four sites -------------------------------------------------------------

// A: Finalize, from the flags choice to the size shifts.
const int16_t kSiteA[] = {
    0xBA, 0x10, 0x08, 0x0C, 0x01,                   // mov edx, 10C0810h  (flags with SRGB)
    0x80, 0xBF, 0x20, 0x02, 0x00, 0x00, 0x00,       // cmp byte [edi+220h], 0
    0x8B, 0x8F, 0x14, 0x02, 0x00, 0x00,             // mov ecx, [edi+214h]  (size log2)
    0x56, 0x8B, 0x30,                               // push esi / mov esi, [eax]
    0xB8, 0x10, 0x08, 0x04, 0x01,                   // mov eax, 1040810h
    0x0F, 0x45, 0xC2,                               // cmovne eax, edx
    0xBA, 0x01, 0x00, 0x00, 0x00,                   // mov edx, 1
    0x50,                                           // push eax (flags)
    0x33, 0xC0,                                     // +35 xor eax, eax            <- patch, 15 bytes
    0x83, 0xBF, 0x18, 0x02, 0x00, 0x00, 0x05,       //     cmp [edi+218h], 5
    0x0F, 0x94, 0xC0,                               //     sete al
    0x83, 0xC0, 0x41,                               //     add eax, 41h
    0x50, 0x8B, 0xC2, 0xD3, 0xE2, 0xD3, 0xE0,       // push eax / mov eax, edx / shl edx, cl / shl eax, cl
};
constexpr size_t kSiteAPatch = 35, kSiteAPatchLength = 15;

// B: the result VTF's Init.
const int16_t kSiteB[] = {
    0x8B, 0xB7, 0x18, 0x02, 0x00, 0x00,             // mov esi, [edi+218h]  (kind)
    0x89, 0x87, 0x58, 0x02, 0x00, 0x00,             // mov [edi+258h], eax  (the new result VTF)
    0x8B, 0xBF, 0x74, 0x02, 0x00, 0x00,             // mov edi, [edi+274h]  (the scratch VTF)
    0x8B, 0xCF, 0x53, 0x8B, 0x18, 0x8B, 0x07,       // mov ecx, edi / push ebx / mov ebx, [eax] / mov eax, [edi]
    0xFF, 0x50, 0x44, 0x50,                         // call [eax+44h] (MipCount) / push eax
    0x33, 0xC0, 0x8B, 0xCF, 0x83, 0xFE, 0x01,       // xor eax, eax / mov ecx, edi / cmp esi, 1
    0x6A, 0x01,                                     // push 1 (frames)
    0x0F, 0x95, 0xC0,                               // +38 setne al                <- patch, 6 bytes
    0x83, 0xC0, 0x41,                               //     add eax, 41h
    0x68, 0x00, 0x04, 0x00, 0x00, 0x50,             // push 400h (ALL_MIPS) / push eax (format)
};
constexpr size_t kSiteBPatch = 38, kSiteBPatchLength = 6;

// C: the compress loop's destination format.
const int16_t kSiteC[] = {
    0x8B, 0x4D, 0xF4, 0x50,                         // mov ecx, [ebp-0Ch] (the scratch mip) / push eax (width)
    0x33, 0xC0,                                     // +4  xor eax, eax             <- patch, 8 bytes
    0x83, 0xFB, 0x01,                               //     cmp ebx, 1
    0x0F, 0x95, 0xC0,                               //     setne al
    0x33, 0xD2,                                     // xor edx, edx (source format RGBA8888)
    0x83, 0xC0, 0x41,                               // add eax, 41h
    0x50, 0xFF, 0x75, 0xF8, 0xE8,                   // push eax / push [ebp-8] (the result mip) / call ConvertImageFormat
};
constexpr size_t kSiteCPatch = 4, kSiteCPatchLength = 8;

// D: GenerateMipmaps on the scratch VTF.
const int16_t kSiteD[] = {
    0x8B, 0x8E, 0x74, 0x02, 0x00, 0x00,             // mov ecx, [esi+274h]
    0x57, 0x8B, 0x01,                               // push edi / mov eax, [ecx]
    0xFF, 0x90, 0xB4, 0x00, 0x00, 0x00,             // +9  call [eax+0B4h]          <- patch, 6 bytes
    0x8B, 0x8E, 0x74, 0x02, 0x00, 0x00, 0x33, 0xFF, // mov ecx, [esi+274h] / xor edi, edi
};
constexpr size_t kSiteDPatch = 9, kSiteDPatchLength = 6;

// --- state ------------------------------------------------------------------------

bool s_installed, s_givenUp;
Clock::time_point s_nextTry;
uint8_t *s_codeBegin, *s_codeEnd;
PatchJumpCheck::Addresses s_addresses; // what Windows filled in when it loaded materialsystem.dll

// settings, fixed at install (ChooseFormat must give one answer per texture)
int s_lossless;          // 0 off, 1 the rule, 2 everything 1024 and up
int s_losslessMaxLog2 = 10; // the biggest size stored lossless (skins_lossless_max): 10 = 1024, 11 = 2048
bool s_memLevelOk = true; // gpu_mem_level > 0 (or unknown)
bool s_mipFilter;
int s_mipMax = 1024;      // 5 Dec 2026: the biggest composite our filter does (skins_mip_max)
double s_mipBudgetMs = 40.0; // ...and our filter's milliseconds a second at most (skins_mip_budget_ms; 0 = no limit)
bool s_mipLinear;   // filter the diffuse in linear light (true) or in the game's sRGB space (false)
float s_mipSharpen;
bool s_dump;

// counters (the composite thread and the game thread both touch them; a
// torn count in a log line is harmless)
bool s_mipsBroken;
uint32_t s_losslessMade, s_mipsMade, s_dumped;
bool s_loggedDiffuseChain, s_loggedExponentChain;
uint32_t s_diffuseChains;
uint32_t s_losslessBySize[16]; // by size log2 (9 = 512 .. 11 = 2048)
uint32_t s_chainsBySize[16];
uint32_t s_largeReceipts;      // 2048-and-up lossless composites listed so far
uint32_t s_cappedMade;         // composites over skins_lossless_max left as DXT (1 Dec 2026)
uint32_t s_gameMipsBig;        // 5 Dec 2026: composites over skins_mip_max given the game's own mips
uint32_t s_gameMipsBudget;     // ...and ones given the game's own because our budget was used up
// 5 Dec 2026: the compress loop's ConvertImageFormat, one call per mip,
// shared across cores (see ConvertHook).
void *s_gameConvert;           // the game's ImageLoader::ConvertImageFormat
bool s_compressShared;         // the call is ours
bool s_compressWarm;           // one DXT conversion has run alone (stb_dxt sets up its tables on first use)
uint32_t s_compressSharedCount; // conversions cut into bands
uint32_t s_compressFallbacks;  // ...and ones where a band faulted and the game redid the whole mip itself
// The budget's window (the composite thread only).
Clock::time_point s_budgetWindowStart;
double s_budgetUsedMs;
Clock::time_point s_nextReport;

template <typename Fn>
Fn VFunc(void *object, uint32_t offset)
{
    return *reinterpret_cast<Fn *>(*reinterpret_cast<uint8_t **>(object) + offset);
}

template <typename T>
T Read(const void *base, size_t offset)
{
    T value;
    memcpy(&value, static_cast<const uint8_t *>(base) + offset, sizeof(value));
    return value;
}

// 5 Dec 2026: a guarded read of each page instead of VirtualQuery. VirtualQuery
// costs about a millisecond a call in this game (sometimes five, see
// client_stickers.cpp), it ran three or four times for every composite, and
// the freeze dump of 5 Dec 2026 caught the composite thread inside it while
// the game's main thread waited. The objects checked here are heap objects,
// never a thread's stack, so touching a page cannot trip a stack guard page.
bool ProbeReadByte(const volatile uint8_t *at)
{
    __try
    {
        (void)*at;
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

// True when that piece of memory can be read without crashing.
bool Readable(const void *address, size_t size)
{
    if (!address || size == 0)
    {
        return address != nullptr;
    }
    const uintptr_t begin = reinterpret_cast<uintptr_t>(address);
    const uintptr_t last = begin + size - 1;
    if (last < begin)
    {
        return false; // wraps around
    }
    for (uintptr_t page = begin & ~static_cast<uintptr_t>(0xFFF);; page += 0x1000)
    {
        if (!ProbeReadByte(reinterpret_cast<const volatile uint8_t *>(page < begin ? begin : page)))
        {
            return false;
        }
        if (page + 0x1000 > last || page + 0x1000 < page)
        {
            break;
        }
    }
    return true;
}

// --- the format rule -------------------------------------------------------------

// The game's own answer for this texture: the two RUNTIME DXT formats.
int GameFormat(const uint8_t *texture)
{
    return Read<int>(texture, kTexKind) == kKindDxt1 ? kFormatDxt1Runtime : kFormatDxt5Runtime;
}

// site: 0 = Finalize (A), 1 = the result VTF's Init (B, the first of the
// three in time, on the composite thread), 2 = the compress loop (C).
// A lossless answer is BGRA8888 for the texture and its copy, RGBA8888 for the
// copy loop -- the same label as the source, so the bytes move unchanged (the
// header says why they must).
int __cdecl ChooseFormat(const uint8_t *texture, int site)
{
    if (s_lossless <= 0 || !Readable(texture, 0x280))
    {
        return GameFormat(texture);
    }
    const int sizeLog2 = Read<int>(texture, kTexSizeLog2);
    const int kind = Read<int>(texture, kTexKind);
    const bool srgb = Read<uint8_t>(texture, kTexSrgb) != 0;
    if (sizeLog2 < 10)
    {
        return GameFormat(texture); // other players' 512s stay as they are
    }
    if (sizeLog2 > s_losslessMaxLog2)
    {
        // Over the size cap (1 Dec 2026): a 2048 lossless composite keeps
        // ~21 MB in the game's 4 GB against ~5 MB as DXT5, plus a second
        // copy of the same size for a moment each time it is uploaded. The
        // game was running out of memory, so 2048s stay DXT5 (the sharper
        // mips still apply) unless skins_lossless_max is 2048.
        if (site == 1)
        {
            s_cappedMade++;
        }
        return GameFormat(texture);
    }
    bool lossless;
    if (s_lossless >= 2)
    {
        lossless = true;
    }
    else
    {
        lossless = (kind == kKindDxt5) && srgb && s_memLevelOk; // the diffuse map, when texture memory is not Low
    }
    if (!lossless)
    {
        return GameFormat(texture);
    }
    if (site == 1)
    {
        s_losslessMade++;
        if (sizeLog2 >= 0 && sizeLog2 < 16)
        {
            s_losslessBySize[sizeLog2]++;
        }
        const bool large = sizeLog2 >= 11 && ++s_largeReceipts <= 16;
        if (s_losslessMade <= 16 || large)
        {
            const unsigned texels = 1u << (2 * sizeLog2);
            const unsigned kbLossless = texels * 4 / 1024 * 4 / 3;                            // 4 bytes a texel, plus mips
            const unsigned kbDxt = (kind == kKindDxt1 ? texels / 2 : texels) / 1024 * 4 / 3; // DXT1 half a byte, DXT5 one
            const char *name = VFunc<const char *(__thiscall *)(const void *)>(const_cast<uint8_t *>(texture), kTexGetName)(texture);
            Platform::Print("skin quality: lossless composite #%u: %s, %d x %d %s, ~%u KB instead of ~%u KB\n", s_losslessMade,
                name && Readable(name, 64) ? name : "?", 1 << sizeLog2, 1 << sizeLog2,
                srgb ? "diffuse" : (kind == kKindDxt1 ? "exponent" : "bump/masks"), kbLossless, kbDxt);
        }
    }
    return site == 2 ? kFormatRgba8888 : kFormatBgra8888;
}

// --- the mip chain ---------------------------------------------------------------

void CallGameMipmaps(void *vtf)
{
    VFunc<void(__thiscall *)(void *)>(vtf, kVtfGenerateMipmaps)(vtf);
}

// No objects with destructors in this frame: it holds the SEH try.
bool GuardedGenerate(const uint8_t *mip0, int width, int height, uint8_t *const *mips, int mipCount,
    const CompositeMips::Options *options)
{
    __try
    {
        return CompositeMips::Generate(mip0, width, height, mips, mipCount, *options);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

// The scratch's bytes are B,G,R,A (see the header), which is TGA's own order:
// written as they are.
void WriteTga(const char *path, const uint8_t *bgra, int width, int height)
{
    FILE *file = fopen(path, "wb");
    if (!file)
    {
        return;
    }
    uint8_t header[18] = { 0 };
    header[2] = 2; // uncompressed true colour
    header[12] = uint8_t(width & 0xFF);
    header[13] = uint8_t(width >> 8);
    header[14] = uint8_t(height & 0xFF);
    header[15] = uint8_t(height >> 8);
    header[16] = 32;
    header[17] = 0x28; // top-left origin, 8 alpha bits
    fwrite(header, 1, sizeof(header), file);
    fwrite(bgra, 1, size_t(width) * height * 4, file);
    fclose(file);
}

// Tool: writes a painted skin's picture to disk, to compare quality.
void DumpChain(const uint8_t *texture, int width, int height, uint8_t *const *mips, int mipCount, const char *who)
{
    if (s_dumped >= 64)
    {
        return;
    }
    const char *name = nullptr;
    if (Readable(texture, 0x280))
    {
        name = VFunc<const char *(__thiscall *)(const void *)>(const_cast<uint8_t *>(texture), kTexGetName)(texture);
    }
    char base[128];
    snprintf(base, sizeof(base), "%s", name && Readable(name, 64) ? name : "composite");
    for (char *c = base; *c; c++)
    {
        if (!isalnum(static_cast<unsigned char>(*c)) && *c != '_' && *c != '-')
        {
            *c = '_';
        }
    }
    CreateDirectoryA("csgo_gc/composites", nullptr);
    for (int i = 0; i < mipCount && i <= 3; i++)
    {
        char path[256];
        snprintf(path, sizeof(path), "csgo_gc/composites/%s_%s_mip%d.tga", base, who, i);
        WriteTga(path, mips[i], width >> i > 0 ? width >> i : 1, height >> i > 0 ? height >> i : 1);
    }
    s_dumped++;
    Platform::Print("skin quality: dumped %s (%s) mips 0-3 to csgo_gc/composites/\n", base, who);
}

// 5 Dec 2026: the filter's work is shared with a few worker threads
// (composite_mips.cpp). Each piece runs in a structured exception guard of
// its own, as GuardedGenerate guards the composite thread's share: a texture
// freed under a worker must not take the game down. A fault makes Generate
// return false and the game's own filter is used, as before.
bool __cdecl GuardedTask(CompositeMips::TaskFn fn, void *context, int index)
{
    __try
    {
        fn(context, index);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

// Each worker thread, once, as it starts: below normal priority, so it only
// gets the processor when the game's own threads leave it free.
void WorkerStarted()
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
}

// --- the compress loop, shared across cores (5 Dec 2026) ----------------------------
//
// After the mips are made, the compress loop (C above, fn 0x3F020) turns each
// mip of the scratch VTF into DXT1 or DXT5 with one call to the game's
// ImageLoader::ConvertImageFormat (fn 0x5BFE0, call at 3F12C), which ends in
// stb_dxt one 4 x 4 block at a time. For a 2048 diffuse that is the biggest
// piece of the composite thread's work after the mips. Blocks do not depend on
// each other, so a mip can be cut into bands of rows (a multiple of 4) and
// each band handed to the same function, on the worker pool composite_mips.cpp
// already keeps: the bytes come out exactly as the one call makes them.
//
// Read before it was written (materialsystem.dll, 2023 build): for a source of
// RGBA8888 and a destination of DXT1_RUNTIME or DXT5_RUNTIME it calls
// ConvertToDXTRuntime (fn 0x5AE30), which works through a 64-byte block on its
// own stack and keeps no state between calls except stb_dxt's "set up the
// tables" flag (0x100BCB60), cleared after the first use. So the first DXT
// conversion of the game always runs alone, and only after that are bands
// shared. Lossless composites (C answers RGBA8888, a plain copy) and anything
// that is not RGBA8888 into DXT are passed straight to the game.
//
// The game's function takes the source in ecx, its format in edx, then
// dst, dst format, width, height and two strides on the stack, which the
// caller removes.
__declspec(naked) bool __cdecl CallGameConvert(const uint8_t *, int, uint8_t *, int, int, int, int, int)
{
    __asm
    {
        push ebp
        mov ebp, esp
        push dword ptr [ebp + 24h] // dst stride
        push dword ptr [ebp + 20h] // src stride
        push dword ptr [ebp + 1Ch] // height
        push dword ptr [ebp + 18h] // width
        push dword ptr [ebp + 14h] // dst format
        push dword ptr [ebp + 10h] // dst
        mov ecx, dword ptr [ebp + 8]    // src
        mov edx, dword ptr [ebp + 0Ch]  // src format
        call dword ptr [s_gameConvert]
        add esp, 18h
        pop ebp
        ret
    }
}

struct CompressJob
{
    const uint8_t *src = nullptr;
    uint8_t *dst = nullptr;
    int format = 0;
    int width = 0;
    int height = 0;
    int rowsPerPiece = 0;
    int blockBytes = 0;
};

void CompressPiece(void *context, int index)
{
    const CompressJob &job = *static_cast<const CompressJob *>(context);
    const int y0 = index * job.rowsPerPiece;
    if (y0 >= job.height)
    {
        return;
    }
    const int rows = (std::min)(job.rowsPerPiece, job.height - y0); // brackets: windows.h has a min macro
    const size_t blocksPerRow = static_cast<size_t>(job.width + 3) / 4;
    CallGameConvert(job.src + static_cast<size_t>(y0) * job.width * 4, kFormatRgba8888,
        job.dst + static_cast<size_t>(y0 / 4) * blocksPerRow * job.blockBytes, job.format, job.width, rows, 0, 0);
}

// Runs on the composite thread, in place of the compress loop's call.
bool __cdecl ConvertHook(const uint8_t *src, int srcFormat, uint8_t *dst, int dstFormat, int width, int height,
    int srcStride, int dstStride)
{
    constexpr int kMinRowsPerPiece = 64; // smaller mips are quicker alone than handed out
    const bool dxt = dstFormat == kFormatDxt1Runtime || dstFormat == kFormatDxt5Runtime;
    int pieces = 1;
    if (dxt && s_compressWarm && srcFormat == kFormatRgba8888 && srcStride == 0 && dstStride == 0 && width >= 16
        && (height & 3) == 0)
    {
        pieces = CompositeMips::PiecesFor(height, kMinRowsPerPiece);
    }
    if (pieces <= 1)
    {
        const bool converted = CallGameConvert(src, srcFormat, dst, dstFormat, width, height, srcStride, dstStride);
        if (dxt)
        {
            s_compressWarm = true; // stb_dxt's tables are set up now
        }
        return converted;
    }
    CompressJob job;
    job.src = src;
    job.dst = dst;
    job.format = dstFormat;
    job.width = width;
    job.height = height;
    job.rowsPerPiece = ((height + pieces - 1) / pieces + 3) & ~3; // a whole number of block rows
    job.blockBytes = dstFormat == kFormatDxt1Runtime ? 8 : 16;
    pieces = (height + job.rowsPerPiece - 1) / job.rowsPerPiece;
    if (CompositeMips::RunShared(pieces, &CompressPiece, &job))
    {
        s_compressSharedCount++;
        return true;
    }
    // A band faulted (its guard caught it): the game does the whole mip itself,
    // exactly as it would have without us.
    s_compressFallbacks++;
    return CallGameConvert(src, srcFormat, dst, dstFormat, width, height, srcStride, dstStride);
}

// Runs on the composite worker thread, in place of the game's GenerateMipmaps.
void __cdecl MipsHook(void *vtf, const uint8_t *texture)
{
    if (!s_mipFilter || s_mipsBroken || !vtf || !Readable(vtf, 8) || !Readable(texture, 0x280))
    {
        CallGameMipmaps(vtf);
        return;
    }
    const int format = VFunc<int(__thiscall *)(void *)>(vtf, kVtfFormat)(vtf);
    const int width = VFunc<int(__thiscall *)(void *)>(vtf, kVtfWidth)(vtf);
    const int height = VFunc<int(__thiscall *)(void *)>(vtf, kVtfHeight)(vtf);
    const int mipCount = VFunc<int(__thiscall *)(void *)>(vtf, kVtfMipCount)(vtf);
    if (format != kFormatRgba8888 || width < 4 || height < 4 || mipCount < 2 || mipCount > 16
        || mipCount > CompositeMips::MipCountFor(width, height))
    {
        CallGameMipmaps(vtf);
        return;
    }

    // 5 Dec 2026: the freezes when a player joins or a round starts. The game
    // makes every composite on this one thread, and its main thread can wait
    // for it; a burst of a player's whole loadout took up to 17 s, and the
    // dump caught this thread in our filter. Ours costs about 120 ms for a
    // 2048 chain (tools/composite_mips_test.cpp), several times the game's own
    // box filter, so the biggest ones get the game's filter, and in a burst
    // ours stops after skins_mip_budget_ms in any one second.
    if (width > s_mipMax || height > s_mipMax)
    {
        s_gameMipsBig++;
        CallGameMipmaps(vtf);
        return;
    }
    const auto budgetNow = Clock::now();
    if (budgetNow - s_budgetWindowStart >= std::chrono::seconds{ 1 })
    {
        s_budgetWindowStart = budgetNow;
        s_budgetUsedMs = 0.0;
    }
    if (s_mipBudgetMs > 0.0 && s_budgetUsedMs >= s_mipBudgetMs)
    {
        s_gameMipsBudget++;
        CallGameMipmaps(vtf);
        return;
    }

    const int kind = Read<int>(texture, kTexKind);
    const bool srgb = Read<uint8_t>(texture, kTexSrgb) != 0;
    CompositeMips::Options options;
    if (srgb)
    {
        options.srgb = s_mipLinear; // the diffuse map: in linear light, or in the game's sRGB space
        options.sharpen = s_mipSharpen;
        options.sharpenMips = 3;
    }
    else if (kind == kKindDxt1)
    {
        options.srgb = false; // the exponent map: linear, no sharpening
        options.sharpen = 0.0f;
    }
    else
    {
        CallGameMipmaps(vtf); // bump and masks (gloves): the game's own, for now
        return;
    }

    uint8_t *mips[16];
    for (int i = 0; i < mipCount; i++)
    {
        mips[i] = VFunc<uint8_t *(__thiscall *)(void *, int, int, int)>(vtf, kVtfImageData)(vtf, 0, 0, i);
        if (!mips[i])
        {
            CallGameMipmaps(vtf);
            return;
        }
    }

    const auto started = Clock::now();
    if (!GuardedGenerate(mips[0], width, height, mips, mipCount, &options))
    {
        s_mipsBroken = true;
        Platform::Print("skin quality: our mip chain failed on a %d x %d composite; the game's filter from now on\n", width, height);
        CallGameMipmaps(vtf);
        return;
    }
    const double ms = std::chrono::duration<double, std::milli>(Clock::now() - started).count();
    s_budgetUsedMs += ms;
    s_mipsMade++;
    if (srgb)
    {
        s_diffuseChains++;
    }
    for (int i = 0; i < 16; i++)
    {
        if ((1 << i) == width)
        {
            s_chainsBySize[i]++;
        }
    }
    bool &logged = srgb ? s_loggedDiffuseChain : s_loggedExponentChain;
    if (!logged || (srgb && s_diffuseChains <= 16))
    {
        logged = true;
        const char *name = VFunc<const char *(__thiscall *)(const void *)>(const_cast<uint8_t *>(texture), kTexGetName)(texture);
        Platform::Print("skin quality: %s mip chain #%u: %s, %d x %d, %d levels, in %.1f ms (Kaiser, %s%s)\n",
            srgb ? "diffuse" : "exponent", srgb ? s_diffuseChains : 1u, name && Readable(name, 64) ? name : "?", width, height,
            mipCount, ms, options.srgb ? "linear light" : "sRGB space", srgb && s_mipSharpen > 0.0f ? ", sharpened" : "");
    }
    if (s_dump)
    {
        DumpChain(texture, width, height, mips, mipCount, "ours");
    }
}

// --- the stubs ---------------------------------------------------------------------

void *s_chooseFormat = reinterpret_cast<void *>(&ChooseFormat);
void *s_mipsHook = reinterpret_cast<void *>(&MipsHook);
void *s_convertHook = reinterpret_cast<void *>(&ConvertHook);

// A: this in edi; ecx (the size) and edx (1) are live after us; eax = the
// format. The texture flags the game pushed just before us are left alone.
__declspec(naked) void Stub_TextureFormat()
{
    __asm
    {
        push ecx
        push edx
        push 0
        push edi
        call dword ptr [s_chooseFormat]
        add esp, 8
        pop edx
        pop ecx
        ret
    }
}

// B: this at [ebp-4] (the game's frame); ecx (the scratch VTF) is live after us; eax = the format.
__declspec(naked) void Stub_ResultFormat()
{
    __asm
    {
        push ecx
        push edx
        push 1
        push dword ptr [ebp - 4]
        call dword ptr [s_chooseFormat]
        add esp, 8
        pop edx
        pop ecx
        ret
    }
}

// C: this in esi; ecx (the scratch mip) is live after us; the game adds 41h
// to eax itself, so we answer format - 41h (RGBA8888 is 0, so -41h, which
// the add brings back to 0).
__declspec(naked) void Stub_ConvertFormat()
{
    __asm
    {
        push ecx
        push edx
        push 2
        push esi
        call dword ptr [s_chooseFormat]
        add esp, 8
        pop edx
        pop ecx
        sub eax, 41h
        ret
    }
}

// D: the scratch VTF in ecx, this in esi. Nothing of eax/ecx/edx is live after.
__declspec(naked) void Stub_Mips()
{
    __asm
    {
        push esi
        push ecx
        call dword ptr [s_mipsHook]
        add esp, 8
        ret
    }
}

// The compress loop's ConvertImageFormat call: source in ecx, its format in
// edx, six arguments on the stack that the game removes after we return.
// ebx, esi, edi and ebp are kept (ConvertHook is an ordinary function).
__declspec(naked) void Stub_Compress()
{
    __asm
    {
        push ebp
        mov ebp, esp
        push dword ptr [ebp + 1Ch] // dst stride
        push dword ptr [ebp + 18h] // src stride
        push dword ptr [ebp + 14h] // height
        push dword ptr [ebp + 10h] // width
        push dword ptr [ebp + 0Ch] // dst format
        push dword ptr [ebp + 8]   // dst
        push edx                   // src format
        push ecx                   // src
        call dword ptr [s_convertHook]
        add esp, 20h
        pop ebp
        ret
    }
}

// --- finding and writing -------------------------------------------------------------

bool Matches(const uint8_t *at, const int16_t *pattern, size_t length)
{
    for (size_t i = 0; i < length; i++)
    {
        if (pattern[i] >= 0 && at[i] != static_cast<uint8_t>(pattern[i]))
        {
            return false;
        }
    }
    return true;
}

uint8_t *FindOnce(const int16_t *pattern, size_t length)
{
    uint8_t *found = nullptr;
    for (uint8_t *at = s_codeBegin; at + length <= s_codeEnd; at++)
    {
        if (*at != static_cast<uint8_t>(pattern[0]) || !Matches(at, pattern, length))
        {
            continue;
        }
        if (found)
        {
            return nullptr;
        }
        found = at;
    }
    return found;
}

// Finds the code part of a loaded DLL.
bool CodeRange(HMODULE module)
{
    const uint8_t *base = reinterpret_cast<const uint8_t *>(module);
    const IMAGE_DOS_HEADER *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE)
    {
        return false;
    }
    const IMAGE_NT_HEADERS *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE)
    {
        return false;
    }
    const IMAGE_SECTION_HEADER *section = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; i++, section++)
    {
        if (memcmp(section->Name, ".text", 5) == 0)
        {
            s_codeBegin = const_cast<uint8_t *>(base) + section->VirtualAddress;
            s_codeEnd = s_codeBegin + section->Misc.VirtualSize;
            s_addresses = PatchJumpCheck::FindAddresses(base);
            return true;
        }
    }
    return false;
}

// No jump anywhere in the code may land inside a patch (its first byte is
// fine). See patch_jump_check.h.
bool NothingJumpsInto(const uint8_t *patch, size_t length)
{
    return PatchJumpCheck::NothingJumpsInto(s_codeBegin, s_codeEnd, patch, length, s_addresses);
}

// Writes a call to one of our functions over the engine's code.
bool WriteCall(uint8_t *site, const void *to, size_t length)
{
    uint8_t bytes[16];
    if (length < 5 || length > sizeof(bytes))
    {
        return false;
    }
    memset(bytes, 0x90, sizeof(bytes));
    bytes[0] = 0xE8;
    const int32_t relative = static_cast<int32_t>(static_cast<const uint8_t *>(to) - (site + 5));
    memcpy(bytes + 1, &relative, sizeof(relative));
    DWORD oldProtect;
    if (!VirtualProtect(site, length, PAGE_EXECUTE_READWRITE, &oldProtect))
    {
        return false;
    }
    memcpy(site, bytes, length);
    VirtualProtect(site, length, oldProtect, &oldProtect);
    FlushInstructionCache(GetCurrentProcess(), site, length);
    PatchJumpCheck::Remember(site, length);
    return true;
}

// gpu_mem_level through the engine's ICvar; true when it cannot be read.
bool TextureMemoryNotLow()
{
    HMODULE vstdlib = GetModuleHandleA("vstdlib.dll");
    using CreateInterfaceFn = void *(*)(const char *, int *);
    auto factory = vstdlib ? reinterpret_cast<CreateInterfaceFn>(reinterpret_cast<void *>(GetProcAddress(vstdlib, "CreateInterface")))
                           : nullptr;
    void *cvar = factory ? factory("VEngineCvar007", nullptr) : nullptr;
    if (!cvar)
    {
        Platform::Print("skin quality: no VEngineCvar007; taking texture memory as not Low\n");
        return true;
    }
    void *var = VFunc<void *(__thiscall *)(void *, const char *)>(cvar, kCvarFindVar)(cvar, "gpu_mem_level");
    if (!var || !Readable(var, 0x40))
    {
        Platform::Print("skin quality: gpu_mem_level not found; taking texture memory as not Low\n");
        return true;
    }
    const int level = VFunc<int(__thiscall *)(void *)>(var, kConVarGetInt)(var);
    return level > 0;
}

// Makes painted skins full size and better packed. All three changes go in or
// none.
void Install(HMODULE module)
{
    const GCConfig &config = GetConfig();
    s_lossless = config.SkinsLossless();
    s_losslessMaxLog2 = config.SkinsLosslessMax() >= 2048 ? 11 : 10;
    s_mipFilter = config.SkinsMipFilter();
    s_mipMax = config.SkinsMipMax();
    s_mipBudgetMs = static_cast<double>(config.SkinsMipBudgetMs());
    CompositeMips::SetTaskGuard(&GuardedTask);
    CompositeMips::SetWorkerStartHook(&WorkerStarted);
    CompositeMips::SetWorkers(config.SkinsMipThreads());
    s_mipLinear = config.SkinsMipLinear();
    s_mipSharpen = config.SkinsMipSharpen();
    s_dump = config.SkinsDumpComposites();
    if (s_lossless <= 0 && !s_mipFilter)
    {
        Platform::Print("skin quality: off (skins_lossless 0, skins_mip_filter 0)\n");
        return;
    }
    if (!CodeRange(module))
    {
        Platform::Print("skin quality: materialsystem.dll has no readable code section; left as it is\n");
        return;
    }

    uint8_t *a = FindOnce(kSiteA, sizeof(kSiteA) / sizeof(kSiteA[0]));
    uint8_t *b = FindOnce(kSiteB, sizeof(kSiteB) / sizeof(kSiteB[0]));
    uint8_t *c = FindOnce(kSiteC, sizeof(kSiteC) / sizeof(kSiteC[0]));
    uint8_t *d = FindOnce(kSiteD, sizeof(kSiteD) / sizeof(kSiteD[0]));

    if (s_lossless > 0)
    {
        const char *missing = nullptr;
        if (!a)
            missing = "Finalize's texture format";
        else if (!b)
            missing = "the result VTF's format";
        else if (!c)
            missing = "the compress loop's format";
        else if (!NothingJumpsInto(a + kSiteAPatch, kSiteAPatchLength) || !NothingJumpsInto(b + kSiteBPatch, kSiteBPatchLength)
                 || !NothingJumpsInto(c + kSiteCPatch, kSiteCPatchLength))
            missing = "a format site something jumps into";
        if (missing)
        {
            Platform::Print("skin quality: lossless composites: %s was not found exactly once (a different materialsystem.dll?); composites stay DXT\n",
                missing);
            s_lossless = 0;
        }
        else
        {
            if (s_lossless == 1)
            {
                s_memLevelOk = TextureMemoryNotLow();
            }
            // all three or none: the texture, its system-memory copy and the
            // compress loop must agree on the format
            if (!WriteCall(a + kSiteAPatch, reinterpret_cast<const void *>(&Stub_TextureFormat), kSiteAPatchLength))
            {
                Platform::Print("skin quality: could not change Finalize; composites stay DXT\n");
                s_lossless = 0;
            }
            else if (!WriteCall(b + kSiteBPatch, reinterpret_cast<const void *>(&Stub_ResultFormat), kSiteBPatchLength)
                     || !WriteCall(c + kSiteCPatch, reinterpret_cast<const void *>(&Stub_ConvertFormat), kSiteCPatchLength))
            {
                // Finalize is already ours: with s_lossless 0 it answers the game's format, so the three still agree
                Platform::Print("skin quality: could not change the result VTF's format; composites stay DXT\n");
                s_lossless = 0;
            }
            else
            {
                Platform::Print("skin quality: lossless composites on (rule %d%s): the %s composites of 1024%s are stored as BGRA8888\n",
                    s_lossless, s_lossless == 1 && !s_memLevelOk ? ", but texture memory is Low so none qualify" : "",
                    s_lossless >= 2 ? "diffuse, exponent, bump and masks" : "diffuse",
                    s_losslessMaxLog2 >= 11 ? " and 2048" : " (2048s stay DXT5 to save memory; skins_lossless_max 2048 changes that)");
            }
        }
    }

    if (s_mipFilter)
    {
        if (!d)
        {
            Platform::Print("skin quality: the GenerateMipmaps call was not found exactly once (a different materialsystem.dll?); the game's mips stay\n");
            s_mipFilter = false;
        }
        else if (!NothingJumpsInto(d + kSiteDPatch, kSiteDPatchLength))
        {
            Platform::Print("skin quality: something jumps into the GenerateMipmaps call; the game's mips stay\n");
            s_mipFilter = false;
        }
        else if (!WriteCall(d + kSiteDPatch, reinterpret_cast<const void *>(&Stub_Mips), kSiteDPatchLength))
        {
            Platform::Print("skin quality: could not change the GenerateMipmaps call; the game's mips stay\n");
            s_mipFilter = false;
        }
        else
        {
            Platform::Print("skin quality: composite mips: Kaiser in %s, unsharp %.2f on the diffuse's mips 1-3, up to %d x %d and %.0f ms a second (the game's own filter past that), shared with %d extra thread(s)%s\n",
                s_mipLinear ? "linear light" : "the game's sRGB space", s_mipSharpen, s_mipMax, s_mipMax, s_mipBudgetMs,
                config.SkinsMipThreads() >= 0 ? config.SkinsMipThreads()
                    : (std::max)(0, (std::min)(3, static_cast<int>(std::thread::hardware_concurrency()) / 2 - 1)),
                s_dump ? "; dumping the first 64 chains to csgo_gc/composites/" : "");
        }
    }
    // The compress loop's call, shared across cores (5 Dec 2026). Off with
    // skins_mip_threads 0, which leaves the pool with no workers.
    if (config.SkinsMipThreads() != 0)
    {
        constexpr size_t kCallAt = 21; // the E8 at the end of site C
        uint8_t *call = c ? c + kCallAt : nullptr;
        const uint8_t *target = nullptr;
        if (call && call[0] == 0xE8)
        {
            int32_t relative;
            memcpy(&relative, call + 1, sizeof(relative));
            target = call + 5 + relative;
        }
        // push ebp / mov ebp, esp / sub esp, 1Ch: the function read on 5 Dec 2026
        const bool looksRight = target && target >= s_codeBegin && target + 6 <= s_codeEnd && target[0] == 0x55
                                && target[1] == 0x8B && target[2] == 0xEC && target[3] == 0x83 && target[4] == 0xEC
                                && target[5] == 0x1C;
        if (!looksRight)
        {
            Platform::Print("skin quality: the compress loop's ConvertImageFormat was not found as expected; its compression stays on one thread\n");
        }
        else if (!NothingJumpsInto(call, 5))
        {
            Platform::Print("skin quality: something jumps into the compress loop's call; its compression stays on one thread\n");
        }
        else
        {
            s_gameConvert = const_cast<uint8_t *>(target);
            if (WriteCall(call, reinterpret_cast<const void *>(&Stub_Compress), 5))
            {
                s_compressShared = true;
                Platform::Print("skin quality: the composites' DXT compression is shared across the same worker threads (mips of 64 rows and up)\n");
            }
            else
            {
                Platform::Print("skin quality: could not change the compress loop's call; its compression stays on one thread\n");
            }
        }
    }

    s_installed = s_lossless > 0 || s_mipFilter || s_compressShared;
    s_nextReport = Clock::now() + std::chrono::minutes{ 5 };
}

} // namespace

// Called every tick: puts it in once the DLL is loaded and writes one line to
// the log.
void Update()
{
    if (s_installed)
    {
        const auto now = Clock::now();
        if (now >= s_nextReport)
        {
            s_nextReport = now + std::chrono::minutes{ 5 };
            if (s_compressSharedCount || s_compressFallbacks)
            {
                Platform::Print("skin quality: %u mip compressions shared across cores so far (%u redone by the game after a fault)\n",
                    s_compressSharedCount, s_compressFallbacks);
            }
            if (s_losslessMade || s_mipsMade || s_gameMipsBig || s_gameMipsBudget)
            {
                Platform::Print("skin quality: %u lossless composites (%u at 2048, %u at 1024), %u left DXT by the size cap, %u mip chains of ours (%u at 2048, %u at 1024, %u at 512) so far; the game's own mips for %u over %d and %u over the %.0f ms a second budget\n",
                    s_losslessMade, s_losslessBySize[11], s_losslessBySize[10], s_cappedMade, s_mipsMade, s_chainsBySize[11],
                    s_chainsBySize[10], s_chainsBySize[9], s_gameMipsBig, s_mipMax, s_gameMipsBudget, s_mipBudgetMs);
            }
        }
        return;
    }
    if (s_givenUp)
    {
        return;
    }
    const auto now = Clock::now();
    if (now < s_nextTry)
    {
        return;
    }
    s_nextTry = now + std::chrono::seconds{ 2 }; // not every frame: GetModuleHandle takes the loader lock
    HMODULE module = GetModuleHandleA("materialsystem.dll");
    if (!module)
    {
        return; // not loaded yet (a dedicated server never loads it)
    }
    s_givenUp = true; // one attempt once the module is there; a failure is logged, not retried
    Install(module);
    if (const char *line = PatchJumpCheck::PartDone(module))
    {
        Platform::Print("%s", line);
    }
}

} // namespace SkinQuality

#else // not the 32-bit Windows game

namespace SkinQuality
{
void Update()
{
}
} // namespace SkinQuality

#endif
