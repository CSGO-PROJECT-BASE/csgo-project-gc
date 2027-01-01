#pragma once

// Changing texture detail, screen size or window mode in a match must not
// fill the game's 4 GB (22 Dec 2026, the owner: "rectify the crash fault").
//
// WHAT HAPPENS. Measured 22 Dec 2026 on the live files and on stock
// 2023 CS:GO alike:
// when the game loads every texture again while a map is loaded (a new
// texture detail in the video settings, mat_reloadtextures), free room falls
// from about 900 MB to under 100 MB in two seconds and the game closes at
// tier0 + 0x29314. At the main menu the same reload costs nothing.
//
// WHY. Read from shaderapidx9.dll (22 Dec 2026). To put a texture on the
// card the game first makes a copy of it in normal memory (device table
// + 0x5C, pool 2 = system memory, at shaderapidx9 + 0x36149), fills it, and
// hands it to the card (+ 0x7C at + 0x36232). Then, at + 0x362FB:
//
//     cmp byte ptr [switch], 0
//     je  release it now              (+ 0x3631E: call [eax+8])
//     put it on a list, release later (+ 0x36310)
//
// The list is emptied once a frame, two frames late (+ 0x2A550, table slot
// 276 of "ShaderApi029"; slot 277 at + 0x2A510 is the game's own way of
// setting the switch). In normal play a frame loads a few textures, so the
// copies kept for two frames are small. A reload of everything is ONE frame:
// every copy of every texture is kept until it is over. Those copies are the
// 1 to 1.6 GB (blocks of 0.67, 1.34 and 5.34 MB, the sizes of 1024 and 2048
// textures with their smaller levels).
//
// THE FIX. The game already has the other way built in: with the switch at 0
// each copy is released as soon as the card has been handed it. So when the
// GC's reload watch (client_stickers_texture_reload_watch.inc) is asked for
// its first texture of a reload of everything, the switch is set to 0, and a
// couple of frames later it is put back to what it was. Nothing is hooked
// and no game code is changed: one byte of the game's own data, the same
// byte its own slot 277 writes. The copies already on the list are released
// by the game's own once-a-frame step as always.
//
// Only sums and byte checks in this file, no Windows and no engine calls, so
// the same code is built into a test program (tools/texture_reload_room_tests)
// that checks it against the real shaderapidx9.dll read as a plain file.

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace TextureReloadRoom
{

// Where the "keep or release" choice sits in shaderapidx9.dll, as an offset
// from where the file is loaded, and how many bytes of it are checked.
constexpr uint32_t kChoiceAt = 0x362FB;
constexpr uint32_t kChoiceLength = 41;

// The list sits this far before the switch in the game's own data.
constexpr uint32_t kListBeforeSwitch = 0x4C;

// How many frames after the reload the switch is put back. The reload itself
// is inside one frame; two more are waited so the game's own once-a-frame
// step has emptied both of its two lists first.
constexpr int kFramesHeld = 3;

inline uint32_t ReadU32(const uint8_t *at)
{
    uint32_t value;
    memcpy(&value, at, sizeof(value));
    return value;
}

// Looks at the choice in a loaded (or file-mapped) shaderapidx9.dll and gives
// back the address of the switch as the code itself names it, or 0 when the
// code is not exactly the code that was read on 22 Dec 2026.
//
//   image        the bytes of the dll laid out as loaded
//   imageSize    how many of them there are
//   loadedAt     the address the dll's code believes it is loaded at (the
//                real address in the game; the file's own base in the test)
inline uint32_t FindSwitch(const uint8_t *image, size_t imageSize, uint32_t loadedAt)
{
    if (!image || imageSize < kChoiceAt + kChoiceLength)
    {
        return 0;
    }
    const uint8_t *code = image + kChoiceAt;
    // cmp byte ptr [switch],0 / mov [ebp-24h],edi / je +17h / lea eax,[ebp-24h]
    // / mov ecx,list / push eax / call (add to the list) / pop edi / pop esi
    // / mov esp,ebp / pop ebp / mov esp,ebx / pop ebx / ret
    // / mov eax,[edi] / push edi / call [eax+8]
    static const uint8_t kStart[] = { 0x80, 0x3D };
    static const uint8_t kAfterSwitch[] = { 0x00, 0x89, 0x7D, 0xDC, 0x74, 0x17, 0x8D, 0x45, 0xDC, 0xB9 };
    static const uint8_t kAfterList[] = { 0x50, 0xE8 };
    static const uint8_t kEnd[] = { 0x5F, 0x5E, 0x8B, 0xE5, 0x5D, 0x8B, 0xE3, 0x5B, 0xC3, 0x8B, 0x07, 0x57, 0xFF, 0x50, 0x08 };
    if (memcmp(code, kStart, sizeof(kStart)) != 0 || memcmp(code + 6, kAfterSwitch, sizeof(kAfterSwitch)) != 0 ||
        memcmp(code + 20, kAfterList, sizeof(kAfterList)) != 0 || memcmp(code + 26, kEnd, sizeof(kEnd)) != 0)
    {
        return 0;
    }
    const uint32_t switchAt = ReadU32(code + 2);
    const uint32_t listAt = ReadU32(code + 16);
    // both must be the game's own data inside this dll, after its code, and
    // the list must sit where it sat when the code was read
    if (switchAt < loadedAt || switchAt - loadedAt >= imageSize || switchAt - loadedAt < kChoiceAt + kChoiceLength)
    {
        return 0;
    }
    if (listAt + kListBeforeSwitch != switchAt)
    {
        return 0;
    }
    return switchAt;
}

// When the switch goes back. heldSinceFrame is the frame it was set to 0 in.
inline bool PutBackNow(long heldSinceFrame, long frame)
{
    return frame < heldSinceFrame || frame - heldSinceFrame >= kFramesHeld;
}

// What to write when it goes back: what it was, but never over a value the
// game itself has written in the meantime (anything but our 0).
inline bool ShouldWriteBack(uint8_t valueNow, uint8_t valueBefore)
{
    return valueNow == 0 && valueBefore != 0;
}

} // namespace TextureReloadRoom
