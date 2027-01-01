#pragma once

// Sound that follows the Windows playback device (22 Dec 2026): the parts
// that are only sums and byte reading, so tools\sound_device_tests can check
// them without the game. client_sound_device.h has the why.

#include <cstdint>
#include <cstring>

namespace SoundDeviceRules
{

// --- the engine's own "restart the sound device" flag -----------------------
//
// engine.dll (2023 build, the same file as stock CS:GO) restarts its sound
// device by itself when XAudio2 reports an error: both of its error callbacks
// write 1 to one number of the engine's data, and the engine's sound update
// on the main thread reads it, puts it back to 0 and runs the same restart
// as the snd_restart console command. As read from the file:
//
//   error callback (engine + 0x2F7780)      voice error callback (+ 0x2F7720)
//     55 8B EC 83 E4 F8                       the same, with FF 75 10 and
//     B8 01 00 00 00      mov eax, 1          its own text
//     B9 <flag>           mov ecx, flag
//     87 01               xchg eax, [ecx]
//     FF 75 0C            push [ebp+0Ch]
//     A1 <flag>           mov eax, [flag]
//     68 <text>           push "Xaudio2 Error %x"
//
//   the reader (engine + 0x2DD50)
//     55 8B EC 83 EC 08
//     33 C0               xor eax, eax
//     B9 <flag>           mov ecx, flag
//     53 56
//     87 01               xchg eax, [ecx]
//
// The flag is only used when all three are found exactly once and name the
// same address, and that address lies in the dll's own data. Anything else
// (another build of the engine) finds nothing and the feature stays off.
//
// The engine does this by itself when the device it plays on is switched off
// (measured 22 Dec 2026: sound was back on the new default within 3 s). What
// it never does is notice that the Windows default moved to another device.

inline uint32_t ReadU32(const uint8_t *at)
{
    uint32_t value;
    memcpy(&value, at, sizeof(value));
    return value;
}

// One site: the fixed bytes before the address, the fixed bytes after it.
// Returns how many times it was found; the address named by the last one
// found goes in *named.
inline unsigned CountSite(const uint8_t *image, uint32_t codeStart, uint32_t codeEnd, const uint8_t *before,
    uint32_t beforeLength, const uint8_t *after, uint32_t afterLength, uint32_t *named)
{
    unsigned found = 0;
    const uint32_t whole = beforeLength + 4 + afterLength;
    if (codeEnd < codeStart || codeEnd - codeStart < whole)
    {
        return 0;
    }
    for (uint32_t at = codeStart; at + whole <= codeEnd; at++)
    {
        if (image[at] != before[0] || memcmp(image + at, before, beforeLength) != 0)
        {
            continue;
        }
        if (memcmp(image + at + beforeLength + 4, after, afterLength) != 0)
        {
            continue;
        }
        *named = ReadU32(image + at + beforeLength);
        found++;
    }
    return found;
}

// The engine's list of playback devices sits in the same data, and the reader
// names it a few bytes on (it compares the list's "last built" number):
//
//   +23h  83 3D <device>       cmp [device], 0
//         00 88 5D FC C6 05 <flag 2> 00 74 ??
//   +36h  81 3D <list + 1Ch>   cmp [list + 1Ch], 100h
//         00 01 00 00
//
// The list (read only, see EngineDeviceId): +04h the entries, +10h how many,
// +18h which one is the Windows default as the engine last saw it, +34h
// whether the player picked a device, +38h that device's Windows id. An
// entry is 304h bytes and starts with the device's Windows id (wide text,
// 100h letters).

struct EngineSound
{
    uint32_t flag = 0; // 0 = not found
    uint32_t list = 0;
};

constexpr uint32_t kListEntries = 0x04;
constexpr uint32_t kListCount = 0x10;
constexpr uint32_t kListDefault = 0x18;
constexpr uint32_t kListStamp = 0x1C;
constexpr uint32_t kListPicked = 0x34;
constexpr uint32_t kListPickedId = 0x38;
constexpr uint32_t kListSize = 0x238; // up to the end of the picked id
constexpr uint32_t kEntrySize = 0x304;
constexpr uint32_t kIdLetters = 0x100;
constexpr uint32_t kMostDevices = 256;

// image: engine.dll as it sits in memory (sections at their own places),
// imageSize its size there, loadedAt the address it was loaded at.
// codeStart and codeEnd: the part of it to search (its code), counted from
// the start of the image. dataStart and dataEnd: its writable data, the
// same way. Returns the flag's and the list's addresses as the code names
// them, or zeros.
inline EngineSound FindEngineSound(const uint8_t *image, uint32_t imageSize, uint32_t loadedAt, uint32_t codeStart,
    uint32_t codeEnd, uint32_t dataStart, uint32_t dataEnd)
{
    static const uint8_t kSetBefore[] = { 0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF8, 0xB8, 0x01, 0x00, 0x00, 0x00, 0xB9 };
    static const uint8_t kErrorAfter[] = { 0x87, 0x01, 0xFF, 0x75, 0x0C, 0xA1 };
    static const uint8_t kVoiceAfter[] = { 0x87, 0x01, 0xFF, 0x75, 0x10, 0xA1 };
    static const uint8_t kReadBefore[] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x08, 0x33, 0xC0, 0xB9 };
    static const uint8_t kReadAfter[] = { 0x53, 0x56, 0x87, 0x01 };
    const EngineSound none;
    if (!image || codeEnd > imageSize || dataEnd > imageSize || dataEnd < dataStart || dataEnd - dataStart < kListSize)
    {
        return none;
    }
    uint32_t error = 0;
    uint32_t voice = 0;
    uint32_t reader = 0;
    if (CountSite(image, codeStart, codeEnd, kSetBefore, sizeof(kSetBefore), kErrorAfter, sizeof(kErrorAfter), &error) != 1
        || CountSite(image, codeStart, codeEnd, kSetBefore, sizeof(kSetBefore), kVoiceAfter, sizeof(kVoiceAfter), &voice) != 1
        || CountSite(image, codeStart, codeEnd, kReadBefore, sizeof(kReadBefore), kReadAfter, sizeof(kReadAfter), &reader) != 1)
    {
        return none;
    }
    if (error != voice || error != reader)
    {
        return none;
    }
    // inside the dll's own writable data, whole, and on a 4-byte boundary
    if (error < loadedAt || (error & 3) != 0)
    {
        return none;
    }
    const uint32_t flagInImage = error - loadedAt;
    if (flagInImage < dataStart || flagInImage > dataEnd - 4)
    {
        return none;
    }
    // the reader again, for the list it names 36h bytes in
    uint32_t readerAt = 0;
    for (uint32_t at = codeStart; at + 0x40 <= codeEnd; at++)
    {
        if (memcmp(image + at, kReadBefore, sizeof(kReadBefore)) == 0
            && memcmp(image + at + sizeof(kReadBefore) + 4, kReadAfter, sizeof(kReadAfter)) == 0)
        {
            readerAt = at;
            break;
        }
    }
    static const uint8_t kDeviceTest[] = { 0x83, 0x3D };
    static const uint8_t kBetween[] = { 0x00, 0x88, 0x5D, 0xFC, 0xC6, 0x05 };
    static const uint8_t kListTest[] = { 0x81, 0x3D };
    static const uint8_t kListValue[] = { 0x00, 0x01, 0x00, 0x00 };
    const uint8_t *code = image + readerAt;
    if (!readerAt || memcmp(code + 0x23, kDeviceTest, 2) != 0 || memcmp(code + 0x29, kBetween, 6) != 0
        || code[0x33] != 0x00 || code[0x34] != 0x74 || memcmp(code + 0x36, kListTest, 2) != 0
        || memcmp(code + 0x3C, kListValue, 4) != 0)
    {
        return none;
    }
    const uint32_t stamp = ReadU32(code + 0x38);
    if (stamp < loadedAt + kListStamp || (stamp & 3) != 0)
    {
        return none;
    }
    const uint32_t listInImage = stamp - kListStamp - loadedAt;
    if (listInImage < dataStart || listInImage > dataEnd - kListSize)
    {
        return none;
    }
    EngineSound found;
    found.flag = error;
    found.list = stamp - kListStamp;
    return found;
}

// Which entry of the engine's list holds the device it plays on, from the
// list's own numbers: -1 when the player picked a device (its id is then at
// the list's +38h), -2 when the numbers make no sense, else the entry.
inline int EngineDeviceEntry(uint32_t count, uint32_t defaultEntry, uint8_t picked)
{
    if (picked)
    {
        return -1;
    }
    if (count == 0 || count > kMostDevices || defaultEntry >= count)
    {
        return -2;
    }
    return static_cast<int>(defaultEntry);
}

// --- when to restart ---------------------------------------------------------
//
// Windows sends several notes for one change (one per role, and a headset
// that drops sends "lost" and "default changed" together), so nothing is done
// until the notes have stopped for kQuietMs. Two kinds of change:
//
//   gone:   the game has no playback device at all and Windows has one
//           now, so the game is silent: the restart comes as soon as the
//           notes have stopped, whatever the round is doing. (A device the
//           game was playing on being LOST is not this and never brings a
//           restart from here: the engine restarts by itself for that, and
//           the caller leaves it alone. client_sound_device.h says why.)
//   moved:  the Windows default is another device now but the old one still
//           works, so the game can still be heard. The restart waits for a
//           quiet moment (no round being played, or the player not in a
//           match at all), but never longer than kMovedLongestWaitMs.
//           That limit is only a backstop for a round that is never seen
//           to end. The longest real round is 1:55 plus a 40 second bomb,
//           about 155 seconds, and RoundLive ends by itself 90 seconds
//           after round time, so 240 seconds cannot fall inside a round
//           (it was 150, shorter than a round: review round 1).
//
// After a restart nothing more is done for kRestMs, so a device that flaps
// cannot restart the sound in a loop.

constexpr uint32_t kQuietMs = 1500;
constexpr uint32_t kRestMs = 5000;
constexpr uint32_t kMovedLongestWaitMs = 240000; // longer than any round with its bomb

enum class Change
{
    None,
    Moved, // the default is another device now and the game's device still works: wait for the round
    Gone,  // the game has no playback device at all and Windows has one now: nothing to wait for
           // (a LOST device is never a reason to ask: the caller leaves that to the engine)
};

struct State
{
    Change waiting = Change::None;
    uint32_t lastNoteMs = 0;    // when Windows last told us anything about the change waiting
    uint32_t firstNoteMs = 0;   // when the change waiting was first noted
    uint32_t lastRestartMs = 0; // 0 = never
    bool restarted = false;
};

// A note from Windows, already sorted into moved or gone by the caller.
// Gone outranks moved; a later note of the lesser kind only keeps it waiting.
inline void Note(State &state, Change change, uint32_t nowMs)
{
    if (change == Change::None)
    {
        return;
    }
    if (state.waiting == Change::None)
    {
        state.firstNoteMs = nowMs;
    }
    if (change == Change::Gone || state.waiting == Change::None)
    {
        state.waiting = change;
    }
    state.lastNoteMs = nowMs;
}

// The change turned out to need nothing (the default is the device the game
// is already on again).
inline void Forget(State &state)
{
    state.waiting = Change::None;
}

// Once a frame. True when the restart should be asked for now; the caller
// then calls Restarted. Never while a map is loading: the restart reads the
// map's sounds again, so it waits for the load to end.
inline bool RestartNow(const State &state, uint32_t nowMs, bool roundLive, bool loading)
{
    if (state.waiting == Change::None || loading)
    {
        return false;
    }
    if (nowMs - state.lastNoteMs < kQuietMs)
    {
        return false;
    }
    if (state.restarted && nowMs - state.lastRestartMs < kRestMs)
    {
        return false;
    }
    if (state.waiting == Change::Gone)
    {
        return true;
    }
    return !roundLive || nowMs - state.firstNoteMs >= kMovedLongestWaitMs;
}

inline void Restarted(State &state, uint32_t nowMs)
{
    state.waiting = Change::None;
    state.lastRestartMs = nowMs;
    state.restarted = true;
}

// --- going back to a device that was lost ------------------------------------
//
// A plain default change (the old device still works) costs nothing and is
// always followed. Going BACK to a device the game lost earlier is different:
// every time the game sits on that device again, its next drop is one more
// real loss for XAudio2 2.7, and about 1 loss in 18 locks XAudio2 up for
// good (22 and 23 Dec 2026: 2 in about 36, both in quick unplug series; the
// game is then silent until it is restarted and hangs when the match is
// left). The stock game never goes back, so it meets one loss a game at
// most. So going back is done only when the device has been steady (no drop
// and no return) for kSteadyMs, and at most kMostFollowBacks times a game.
// After that the game stays where it is, exactly as the stock game does.

constexpr uint32_t kSteadyMs = 20000;
constexpr int kMostFollowBacks = 2;

enum class FollowBack
{
    Plain, // the device asked for was never lost this game: follow as always
    Wait,  // it was lost and is not steady yet: keep the change waiting
    Go,    // it was lost, is steady, and the limit is not reached: follow, and count it
    Never, // the limit is reached: leave the sound where it is, as the stock game does
};

// targetWasLost: the game was playing on the device now asked for when
// Windows said it was lost, at some point this game. targetLastChangeMs: when
// that device last dropped or came back.
//
// This is asked for EVERY restart, whatever brought it (review of 23 Dec):
// also when the game had no device at all and the only one Windows has now is
// the headset that dropped (hasSound false), and when a device is picked in
// the game's settings. Otherwise a PC with one flaky headset would be put
// back on it at once every time, which is the unplug series that locks up.
//
// roundLive: going back is never done while a round is played and the game
// has sound, however long the change has waited (RestartNow's longest wait
// is for plain changes only): a device that keeps dropping and returning can
// hold a change here for minutes, and it must not then land mid-round.
inline FollowBack MayFollowBack(bool targetWasLost, uint32_t nowMs, uint32_t targetLastChangeMs, int followBacksDone,
    bool roundLive, bool hasSound)
{
    if (!targetWasLost)
    {
        return FollowBack::Plain;
    }
    if (followBacksDone >= kMostFollowBacks)
    {
        return FollowBack::Never;
    }
    if (nowMs - targetLastChangeMs < kSteadyMs)
    {
        return FollowBack::Wait;
    }
    if (roundLive && hasSound)
    {
        return FollowBack::Wait;
    }
    return FollowBack::Go;
}

} // namespace SoundDeviceRules
