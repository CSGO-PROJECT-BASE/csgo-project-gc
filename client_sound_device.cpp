#include "stdafx.h"
#include "client_sound_device.h"
#include "client_sound_device_rules.h"
#include "client_winchance.h"
#include "config.h"
#include "platform.h"

// See client_sound_device.h (22 Dec 2026).

#if defined(_WIN32) && !defined(_WIN64) && defined(_MSC_VER)

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <windows.h>
#include <mmdeviceapi.h>
#include <audiopolicy.h>
#include <endpointvolume.h>

namespace ClientSoundDevice
{

namespace
{

constexpr DWORD kWaitMs = 8000; // after the first call: the engine's sound is up by then
constexpr size_t kIdCount = 120; // a Windows device id is about 55 letters

// --- what Windows tells us ---------------------------------------------------
//
// Windows calls these on threads of its own, so they only write a short note
// into a small fixed list under a lock; the game's thread reads the list on
// its next frame. A note that does not fit is dropped and counted, and the
// game's thread then treats the game's own device as lost (ReadNotes): a
// dropped note may have been the one that said so, and wrongly "lost" only
// costs a wait, where a missed loss could cost a freeze (LeftToTheGame).

enum class NoteKind : uint8_t
{
    DefaultIs, // the default playback device is now this one (empty = there is none)
    Lost,      // this device was unplugged, switched off or removed, or its sound format was changed
    Back,      // this device works again
};

struct DeviceNote
{
    NoteKind kind;
    wchar_t id[kIdCount];
};

constexpr int kMaxNotes = 16;
std::mutex s_noteLock;
DeviceNote s_notes[kMaxNotes];
int s_noteCount;
volatile LONG s_notesWaiting; // read once a frame without the lock
volatile LONG s_notesDropped;

// The one device property that matters here: the sound format set for the
// device in Windows' sound settings (PKEY_AudioEngine_DeviceFormat, written
// out so no extra header or library is needed). Changing it makes Windows
// close every open stream on the device, the same as a loss, and no "state
// changed" note comes for it.
const GUID kDeviceFormatId = { 0xf19f064d, 0x082c, 0x4e27, { 0xbc, 0x73, 0x68, 0x82, 0xa1, 0xbb, 0x8e, 0x4c } };
constexpr DWORD kDeviceFormatNumber = 0;

void AddNote(NoteKind kind, const wchar_t *id)
{
    std::lock_guard<std::mutex> lock(s_noteLock);
    if (s_noteCount >= kMaxNotes)
    {
        InterlockedIncrement(&s_notesDropped);
        InterlockedExchange(&s_notesWaiting, 1);
        return;
    }
    DeviceNote &note = s_notes[s_noteCount++];
    note.kind = kind;
    note.id[0] = 0;
    if (id)
    {
        wcsncpy_s(note.id, id, _TRUNCATE);
    }
    InterlockedExchange(&s_notesWaiting, 1);
}

struct Listener final : IMMNotificationClient
{
    // made once and never freed, so the counts mean nothing
    ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override
    {
        if (!out)
        {
            return E_POINTER;
        }
        if (iid == __uuidof(IUnknown) || iid == __uuidof(IMMNotificationClient))
        {
            *out = static_cast<IMMNotificationClient *>(this);
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR id, DWORD state) override
    {
        if (state != DEVICE_STATE_ACTIVE)
        {
            AddNote(NoteKind::Lost, id);
        }
        else
        {
            AddNote(NoteKind::Back, id); // only used to time how long a device that was lost has been steady
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR id) override
    {
        AddNote(NoteKind::Lost, id);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR id) override
    {
        // playback only, and one role only: Windows sends the same change once per role
        if (flow == eRender && role == eConsole)
        {
            AddNote(NoteKind::DefaultIs, id);
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR id, const PROPERTYKEY key) override
    {
        // Windows sends many of these (names, levels, effects); only a format change is kept
        if (key.pid == kDeviceFormatNumber && IsEqualGUID(key.fmtid, kDeviceFormatId))
        {
            AddNote(NoteKind::Lost, id);
        }
        return S_OK;
    }
};

Listener s_listener;

// --- the game's thread only from here on --------------------------------------

DWORD s_firstCall;
bool s_started;
bool s_listening;
IMMDeviceEnumerator *s_devices; // kept for the whole run
volatile LONG *s_restartFlag;   // the engine's own flag, null when its code is not as read
const uint8_t *s_engineList;    // the engine's own list of playback devices (read only)
HMODULE s_engineModule;
void *s_engine; // VEngineClient014
SoundDeviceRules::State s_state;
unsigned s_restarts;
bool s_saidWaiting; // the "waits for the round" line was written for the change waiting now
// The device the engine was playing on when Windows said that device was lost
// (empty = none). While the engine is still on it, it has not restarted its
// sound by itself yet, and nothing is asked for: see LeftToTheGame.
wchar_t s_lost[120];
bool s_saidLost;
DWORD s_lastAsked;  // when Windows was last asked about the game's device (LeftToTheGame)
bool s_askedOnce;

// The devices the game was playing on when Windows said they were lost, this
// game (SoundDeviceRules::MayFollowBack): going back to one of these is
// limited. A fixed handful: a player has one or two headsets. When full, the
// oldest entry is reused.
struct LostDevice
{
    wchar_t id[120];
    DWORD lastChange; // when it last dropped or came back
};
constexpr int kMostLostDevices = 6;
LostDevice s_lostDevices[kMostLostDevices];
int s_lostDeviceCount;
int s_followBacks;      // times the sound was moved back onto a device that had been lost
bool s_saidFollowLimit; // the "limit reached" line was written
DWORD s_lastTry;        // when the restart was last weighed up (not every frame)
bool s_triedOnce;

LostDevice *FindLost(const wchar_t *id)
{
    for (int i = 0; i < s_lostDeviceCount; i++)
    {
        if (_wcsicmp(s_lostDevices[i].id, id) == 0)
        {
            return &s_lostDevices[i];
        }
    }
    return nullptr;
}

// Remembers a sound device that went away, and when.
void RememberLost(const wchar_t *id, DWORD now)
{
    LostDevice *device = FindLost(id);
    if (!device)
    {
        if (s_lostDeviceCount < kMostLostDevices)
        {
            device = &s_lostDevices[s_lostDeviceCount++];
        }
        else
        {
            device = &s_lostDevices[0];
            for (int i = 1; i < kMostLostDevices; i++)
            {
                if (static_cast<LONG>(s_lostDevices[i].lastChange - device->lastChange) < 0)
                {
                    device = &s_lostDevices[i];
                }
            }
        }
        wcsncpy_s(device->id, id, _TRUNCATE);
    }
    device->lastChange = now;
}

// While a change waits, Windows is asked about the game's device this often
// (and always once more right before a restart), not every frame: each ask
// is a few calls into Windows' sound service.
constexpr DWORD kAskEveryMs = 250;
// A device that was lost and is back with the game still on it: how long a
// waiting change is kept while listening for the game's sound on it (see
// HeardOn) before the change is dropped.
constexpr DWORD kHeardWaitMs = 30000;

// ole32 by name, so the dll's link line does not change
using CoCreateInstanceFn = HRESULT(WINAPI *)(REFCLSID, LPUNKNOWN, DWORD, REFIID, LPVOID *);
using CoTaskMemFreeFn = void(WINAPI *)(LPVOID);
using CoIncrementMTAUsageFn = HRESULT(WINAPI *)(void **);
CoTaskMemFreeFn s_taskFree;

// The Windows default playback device's id, or an empty text when there is none.
void DefaultDevice(wchar_t *out, size_t count)
{
    out[0] = 0;
    IMMDevice *device = nullptr;
    if (!s_devices || FAILED(s_devices->GetDefaultAudioEndpoint(eRender, eConsole, &device)) || !device)
    {
        return;
    }
    LPWSTR id = nullptr;
    if (SUCCEEDED(device->GetId(&id)) && id)
    {
        wcsncpy_s(out, count, id, _TRUNCATE);
        s_taskFree(id);
    }
    device->Release();
}

// What the game is doing: in a map, loading one, or at the menu. Asked of the
// engine (the same three questions client_cache_limits_menu_flush.inc asks).
// When it cannot be asked the answer is "loading", so nothing is restarted.
void GameNow(bool &inGame, bool &loading)
{
    inGame = false;
    loading = true;
    if (!s_engine)
    {
        using CreateInterfaceFn = void *(*)(const char *, int *);
        auto factory = s_engineModule
            ? reinterpret_cast<CreateInterfaceFn>(reinterpret_cast<void *>(GetProcAddress(s_engineModule, "CreateInterface")))
            : nullptr;
        s_engine = factory ? factory("VEngineClient014", nullptr) : nullptr;
        if (!s_engine)
        {
            return;
        }
    }
    __try
    {
        using BoolFn = bool(__thiscall *)(void *);
        BoolFn *table = *reinterpret_cast<BoolFn **>(s_engine);
        inGame = table[26](s_engine);                                // IsInGame
        loading = !inGame && (table[27](s_engine) || table[28](s_engine)); // IsConnected, IsDrawingLoadingImage
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        inGame = false;
        loading = true;
    }
}

// The engine's own restart flag and device list, found by the code that
// uses them. False when engine.dll is not the build that was read.
bool FindEngine(HMODULE engine)
{
    __try
    {
        const uint8_t *image = reinterpret_cast<const uint8_t *>(engine);
        const uint32_t header = SoundDeviceRules::ReadU32(image + 0x3C);
        if (header > 0xF00 || memcmp(image + header, "PE\0\0", 4) != 0)
        {
            return false;
        }
        const uint16_t sections = static_cast<uint16_t>(image[header + 6] | (image[header + 7] << 8));
        const uint16_t optional = static_cast<uint16_t>(image[header + 20] | (image[header + 21] << 8));
        const uint32_t imageSize = SoundDeviceRules::ReadU32(image + header + 0x50);
        uint32_t codeStart = 0, codeEnd = 0, dataStart = 0, dataEnd = 0;
        for (uint16_t i = 0; i < sections && i < 32; i++)
        {
            const uint8_t *section = image + header + 24 + optional + 40 * i;
            const uint32_t size = SoundDeviceRules::ReadU32(section + 8);
            const uint32_t at = SoundDeviceRules::ReadU32(section + 12);
            if (memcmp(section, ".text\0\0\0", 8) == 0)
            {
                codeStart = at;
                codeEnd = at + size;
            }
            else if (memcmp(section, ".data\0\0\0", 8) == 0)
            {
                dataStart = at;
                dataEnd = at + size;
            }
        }
        if (!codeEnd || !dataEnd)
        {
            return false;
        }
        const SoundDeviceRules::EngineSound found = SoundDeviceRules::FindEngineSound(image, imageSize,
            static_cast<uint32_t>(reinterpret_cast<uintptr_t>(image)), codeStart, codeEnd, dataStart, dataEnd);
        if (!found.flag || !found.list)
        {
            return false;
        }
        MEMORY_BASIC_INFORMATION info{};
        if (!VirtualQuery(reinterpret_cast<void *>(static_cast<uintptr_t>(found.flag)), &info, sizeof(info))
            || info.State != MEM_COMMIT || (info.Protect & 0xFF) != PAGE_READWRITE)
        {
            return false;
        }
        if (!VirtualQuery(reinterpret_cast<void *>(static_cast<uintptr_t>(found.list)), &info, sizeof(info))
            || info.State != MEM_COMMIT || (info.Protect & 0xFF) != PAGE_READWRITE)
        {
            return false;
        }
        s_restartFlag = reinterpret_cast<volatile LONG *>(static_cast<uintptr_t>(found.flag));
        s_engineList = reinterpret_cast<const uint8_t *>(static_cast<uintptr_t>(found.list));
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

// The Windows id of the device the engine's sound was last started on, read
// from the engine's own list (the way its own code picks the device: the
// player's pick if there is one, else the entry it marked as the default).
// False when the list cannot be read or makes no sense; picked says whether
// the player chose a device in the game's sound settings.
bool EngineDevice(wchar_t *out, size_t count, bool &picked)
{
    out[0] = 0;
    picked = false;
    __try
    {
        using namespace SoundDeviceRules;
        const uint8_t pickedByte = s_engineList[kListPicked];
        const int entry = EngineDeviceEntry(ReadU32(s_engineList + kListCount), ReadU32(s_engineList + kListDefault), pickedByte);
        const wchar_t *id = nullptr;
        if (entry == -1)
        {
            picked = true;
            id = reinterpret_cast<const wchar_t *>(s_engineList + kListPickedId);
        }
        else if (entry >= 0)
        {
            const uint8_t *entries = reinterpret_cast<const uint8_t *>(static_cast<uintptr_t>(ReadU32(s_engineList + kListEntries)));
            if (!entries)
            {
                return false;
            }
            id = reinterpret_cast<const wchar_t *>(entries + static_cast<size_t>(entry) * kEntrySize);
        }
        else
        {
            return false;
        }
        size_t length = 0;
        while (length < kIdLetters && id[length])
        {
            length++;
        }
        if (length == 0 || length >= kIdLetters || length >= count)
        {
            return false;
        }
        memcpy(out, id, length * sizeof(wchar_t));
        out[length] = 0;
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        out[0] = 0;
        return false;
    }
}

// Asks Windows to tell us when a sound device comes or goes.
bool StartListening()
{
    HMODULE ole = GetModuleHandleA("ole32.dll");
    if (!ole)
    {
        ole = LoadLibraryA("ole32.dll");
    }
    auto create = ole ? reinterpret_cast<CoCreateInstanceFn>(reinterpret_cast<void *>(GetProcAddress(ole, "CoCreateInstance"))) : nullptr;
    s_taskFree = ole ? reinterpret_cast<CoTaskMemFreeFn>(reinterpret_cast<void *>(GetProcAddress(ole, "CoTaskMemFree"))) : nullptr;
    if (!create || !s_taskFree)
    {
        Platform::Print("sound device: Windows' device functions were not found, nothing changed\n");
        return false;
    }
    void *made = nullptr;
    HRESULT result = create(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER, __uuidof(IMMDeviceEnumerator), &made);
    if (result == CO_E_NOTINITIALIZED)
    {
        // this thread has not told Windows how it uses such objects: ask for
        // the shared way for the whole program (Windows 8 and later), which
        // changes nothing for threads that have chosen
        HMODULE combase = GetModuleHandleA("combase.dll");
        auto usage = combase
            ? reinterpret_cast<CoIncrementMTAUsageFn>(reinterpret_cast<void *>(GetProcAddress(combase, "CoIncrementMTAUsage")))
            : nullptr;
        void *cookie = nullptr;
        if (usage && SUCCEEDED(usage(&cookie)))
        {
            result = create(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER, __uuidof(IMMDeviceEnumerator), &made);
        }
    }
    if (FAILED(result) || !made)
    {
        Platform::Print("sound device: Windows would not list its sound devices (error %08lX), nothing changed\n",
            static_cast<unsigned long>(result));
        return false;
    }
    s_devices = static_cast<IMMDeviceEnumerator *>(made);
    result = s_devices->RegisterEndpointNotificationCallback(&s_listener);
    if (FAILED(result))
    {
        Platform::Print("sound device: Windows would not report device changes (error %08lX), nothing changed\n",
            static_cast<unsigned long>(result));
        s_devices->Release();
        s_devices = nullptr;
        return false;
    }
    return true;
}

// Starts following the sound device. A game that was started to film a clip is
// left alone.
void Start()
{
    if (!GetConfig().SoundDeviceFollow())
    {
        Platform::Print("sound device: following the Windows playback device is switched off (sound_device_follow 0)\n");
        return;
    }
    // A game the Montage Maker started for filming (CS_MOVIE_FILMING is 1 in
    // its environment for that one start, the same check as
    // client_movie_layers.cpp) is left exactly as stock: a sound restart in
    // the middle of a take would cut the clip's sound.
    char filming[8] = {};
    if (GetEnvironmentVariableA("CS_MOVIE_FILMING", filming, sizeof(filming)) == 1 && filming[0] == '1')
    {
        Platform::Print("sound device: this game was started for filming, so the sound device is left alone\n");
        return;
    }
    s_engineModule = GetModuleHandleA("engine.dll");
    if (!s_engineModule || !FindEngine(s_engineModule))
    {
        Platform::Print("sound device: the game's sound restart was not found where it was read, nothing changed\n");
        return;
    }
    if (!StartListening())
    {
        return;
    }
    wchar_t playing[kIdCount];
    wchar_t wanted[kIdCount];
    bool picked = false;
    const bool known = EngineDevice(playing, kIdCount, picked);
    DefaultDevice(wanted, kIdCount);
    s_listening = true;
    Platform::Print("sound device: the game's sound now follows the Windows playback device (right now it plays on %s)\n",
        !known ? "a device that could not be read" : picked ? "the device picked in the game's sound settings"
        : !wanted[0] ? "nothing: Windows has no playback device" : _wcsicmp(playing, wanted) == 0 ? "the Windows default"
        : "a device that is not the Windows default");
}

// Sorts what Windows said into "the device the game plays on was lost" (kept
// in s_lost, never a reason to ask for a restart) and "the default is another
// device now". Which device the game plays on is asked of the
// engine each time, so a restart the engine did by itself is seen.
// A format change on the game's device arrives as Lost too. Notes that did
// not fit in the list count as a loss of the game's device, and as a default
// change as well, so Windows itself is asked where things stand.
void ReadNotes(DWORD now)
{
    const LONG dropped = InterlockedExchange(&s_notesDropped, 0);
    DeviceNote notes[kMaxNotes];
    int count;
    {
        std::lock_guard<std::mutex> lock(s_noteLock);
        count = s_noteCount;
        memcpy(notes, s_notes, sizeof(DeviceNote) * count);
        s_noteCount = 0;
        InterlockedExchange(&s_notesWaiting, 0);
    }
    wchar_t playing[kIdCount];
    bool picked = false;
    const bool known = EngineDevice(playing, kIdCount, picked);
    for (int i = 0; i < count; i++)
    {
        const DeviceNote &note = notes[i];
        if (note.kind == NoteKind::Lost)
        {
            if (known && note.id[0] && _wcsicmp(note.id, playing) == 0)
            {
                wcsncpy_s(s_lost, playing, _TRUNCATE);
                s_saidLost = false;
                RememberLost(playing, now);
            }
            else if (LostDevice *device = note.id[0] ? FindLost(note.id) : nullptr)
            {
                device->lastChange = now; // dropped again while the game was elsewhere: not steady
            }
        }
        else if (note.kind == NoteKind::Back)
        {
            if (LostDevice *device = note.id[0] ? FindLost(note.id) : nullptr)
            {
                device->lastChange = now;
            }
        }
        else if (!picked && note.id[0])
        {
            // a new default (with a device picked in the game the default does not matter).
            // If the engine has no device at all it is silent, so this one is as urgent as "gone".
            SoundDeviceRules::Note(s_state, known ? SoundDeviceRules::Change::Moved : SoundDeviceRules::Change::Gone, now);
        }
    }
    if (dropped)
    {
        Platform::Print("sound device: %ld device notes came too fast to keep, so the game's device is treated as lost\n", dropped);
        if (known)
        {
            wcsncpy_s(s_lost, playing, _TRUNCATE);
            s_saidLost = false;
            RememberLost(playing, now);
            if (!picked)
            {
                SoundDeviceRules::Note(s_state, SoundDeviceRules::Change::Moved, now);
            }
        }
    }
}

bool Works(const wchar_t *id)
{
    IMMDevice *device = nullptr;
    DWORD state = 0;
    const bool works = s_devices && SUCCEEDED(s_devices->GetDevice(id, &device)) && device
        && SUCCEEDED(device->GetState(&state)) && state == DEVICE_STATE_ACTIVE;
    if (device)
    {
        device->Release();
    }
    return works;
}

// Whether this game's own sound is coming out of that device right now:
// Windows' level meter for this program's sound session on the device reads
// above nothing. Only asked for a device that was lost and is back with the
// game still on it. Sound reaching Windows there after the loss means
// XAudio2's mixing thread is running on a new stream, so XAudio2 did not
// lock itself up over the loss (a locked-up one mixes nothing, for good).
// Silence proves nothing either way, so the caller asks again.
bool HeardOn(const wchar_t *id)
{
    bool heard = false;
    IMMDevice *device = nullptr;
    IAudioSessionManager2 *manager = nullptr;
    IAudioSessionEnumerator *each = nullptr;
    int count = 0;
    if (s_devices && SUCCEEDED(s_devices->GetDevice(id, &device)) && device
        && SUCCEEDED(device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, reinterpret_cast<void **>(&manager)))
        && manager && SUCCEEDED(manager->GetSessionEnumerator(&each)) && each && SUCCEEDED(each->GetCount(&count)))
    {
        const DWORD self = GetCurrentProcessId();
        for (int i = 0; i < count && i < 64 && !heard; i++)
        {
            IAudioSessionControl *control = nullptr;
            if (FAILED(each->GetSession(i, &control)) || !control)
            {
                continue;
            }
            IAudioSessionControl2 *control2 = nullptr;
            IAudioMeterInformation *meter = nullptr;
            DWORD owner = 0;
            float peak = 0.0f;
            if (SUCCEEDED(control->QueryInterface(__uuidof(IAudioSessionControl2), reinterpret_cast<void **>(&control2))) && control2
                && SUCCEEDED(control2->GetProcessId(&owner)) && owner == self
                && SUCCEEDED(control->QueryInterface(__uuidof(IAudioMeterInformation), reinterpret_cast<void **>(&meter))) && meter
                && SUCCEEDED(meter->GetPeakValue(&peak)) && peak > 0.0f)
            {
                heard = true;
            }
            if (meter)
            {
                meter->Release();
            }
            if (control2)
            {
                control2->Release();
            }
            control->Release();
        }
    }
    if (each)
    {
        each->Release();
    }
    if (manager)
    {
        manager->Release();
    }
    if (device)
    {
        device->Release();
    }
    return heard;
}

// A lost device is the engine's own business. XAudio2 reports the loss and
// the engine restarts its sound by itself (measured: on the new device within
// a second, every time it worked). The one time in 22 Dec 2026's tests that it
// did not, XAudio2 2.7 had locked itself up over the loss (its Windows
// "session disconnected" thread waiting for its mixing thread, the mixing
// thread waiting for a lock), no error was reported, and the restart this
// file then asked for froze the game inside the voice's Stop. So: from the
// moment the engine's device is lost until the engine is seen on another
// device, nothing is asked for, and never while the engine's device is not a
// working one. A game left silent by that lock-up stays silent, as it does
// without this file; it is not frozen by us.
//
// One more way out (review round 1, 22 Dec 2026): a device that drops and is
// back so fast that the engine restarts on the SAME device (or a format
// change, which does the same) never shows the engine "on another device",
// and following would stay off until the game is closed. So when the lost
// device works again and the engine is still on it, the game's sound is
// listened for on it (HeardOn). Heard: XAudio2 is mixing on a new stream, it
// is healthy, the loss is over. Not heard: nothing is known, the change
// waits and is asked about again.
enum class Left
{
    No,   // nothing in the way: the change waiting can be acted on
    Yes,  // the device is lost or not working: drop the change, the engine does this one
    Wait, // lost, back, the game's sound not heard on it yet: keep the change, do nothing now
};

// True when the game found a working device by itself, so nothing has to be
// done.
Left LeftToTheGame()
{
    wchar_t playing[kIdCount];
    bool picked = false;
    const bool known = EngineDevice(playing, kIdCount, picked);
    if (s_lost[0])
    {
        if (!known || _wcsicmp(playing, s_lost) != 0)
        {
            s_lost[0] = 0; // the engine has restarted its sound by itself since
        }
        else if (Works(playing))
        {
            if (!HeardOn(playing))
            {
                return Left::Wait;
            }
            s_lost[0] = 0;
            Platform::Print("sound device: the playback device the game was using dropped and is back, and the game is heard "
                            "on it again\n");
            return Left::No;
        }
        else
        {
            if (!s_saidLost)
            {
                s_saidLost = true;
                Platform::Print("sound device: the playback device the game was using was lost; the game restarts its own sound "
                                "for that, so nothing is asked for until it has\n");
            }
            return Left::Yes;
        }
    }
    if (known && !Works(playing))
    {
        if (!s_saidLost)
        {
            s_saidLost = true;
            Platform::Print("sound device: the playback device the game is using is not working right now; left to the game's own restart\n");
        }
        return Left::Yes;
    }
    return Left::No;
}

// Asks LeftToTheGame and acts on the answer. True when the change waiting
// must not be acted on now (it was dropped, or it waits).
bool HeldBack(DWORD now)
{
    s_lastAsked = now;
    s_askedOnce = true;
    const Left left = LeftToTheGame();
    if (left == Left::No)
    {
        return false;
    }
    if (left == Left::Wait && now - s_state.lastNoteMs < kHeardWaitMs)
    {
        return true; // still listening for the game's sound on the device that came back
    }
    if (left == Left::Wait)
    {
        Platform::Print("sound device: the playback device the game was using dropped and is back, but the game was not heard "
                        "on it since, so the device change is left alone\n");
    }
    SoundDeviceRules::Forget(s_state);
    s_saidWaiting = false;
    return true;
}

// Whether the engine's sound is already on the device it should be on: the
// device picked in the game's settings while that one works, else the
// Windows default. noDevice: there is nothing to play on at all.
bool OnTheRightDevice(bool &noDevice, bool &picked)
{
    noDevice = false;
    wchar_t playing[kIdCount];
    wchar_t wanted[kIdCount];
    const bool known = EngineDevice(playing, kIdCount, picked);
    DefaultDevice(wanted, kIdCount);
    if (!wanted[0])
    {
        noDevice = true;
        return false;
    }
    if (!known)
    {
        return false;
    }
    if (!picked)
    {
        return _wcsicmp(playing, wanted) == 0;
    }
    // picked in the game: right for as long as Windows lists it as working
    return Works(playing);
}

} // namespace

// Called every tick: moves the game's sound to the new device when the old one
// was unplugged.
void Update()
{
    if (!s_started)
    {
        const DWORD now = GetTickCount();
        if (s_firstCall == 0)
        {
            s_firstCall = now ? now : 1;
            return;
        }
        if (now - s_firstCall < kWaitMs)
        {
            return;
        }
        s_started = true;
        Start();
        return;
    }
    if (!s_listening)
    {
        return;
    }
    if (!s_notesWaiting && s_state.waiting == SoundDeviceRules::Change::None)
    {
        return; // every frame but the few after a change ends here
    }
    const DWORD now = GetTickCount();
    if (s_notesWaiting)
    {
        ReadNotes(now);
    }
    if (s_state.waiting == SoundDeviceRules::Change::None)
    {
        s_saidWaiting = false;
        return;
    }
    // A few times a second, not every frame: a change can wait a whole round.
    bool askedNow = false;
    if (now - s_state.lastNoteMs >= SoundDeviceRules::kQuietMs && (!s_askedOnce || now - s_lastAsked >= kAskEveryMs))
    {
        askedNow = true;
        if (HeldBack(now))
        {
            return;
        }
    }
    if (s_lost[0] && !askedNow)
    {
        return; // a loss is still open: nothing is done on a frame Windows was not asked
    }
    bool inGame = false;
    bool loading = true;
    GameNow(inGame, loading);
    const bool roundLive = inGame && ClientWinChance::RoundLive() && !ClientWinChance::PlayingDemo();
    if (!SoundDeviceRules::RestartNow(s_state, now, roundLive, loading))
    {
        if (!s_saidWaiting && roundLive && s_state.waiting == SoundDeviceRules::Change::Moved
            && now - s_state.lastNoteMs >= SoundDeviceRules::kQuietMs)
        {
            // once per change, as the wait for the round begins: is there anything to wait for?
            bool none = false;
            bool pick = false;
            if (OnTheRightDevice(none, pick))
            {
                SoundDeviceRules::Forget(s_state);
                Platform::Print("sound device: a device change was reported and the game is already playing on the right device, nothing to do\n");
                return;
            }
            s_saidWaiting = true;
            Platform::Print("sound device: Windows' default playback device changed while a round is being played; "
                            "the old device still works, so the sound restarts when the round is over\n");
        }
        return;
    }
    // From here on Windows is asked several things, so not on every frame
    // (a change can sit here for the 20 seconds a returned device must be steady).
    if (s_triedOnce && now - s_lastTry < kAskEveryMs)
    {
        return;
    }
    s_triedOnce = true;
    s_lastTry = now;
    // Once more right before the restart, whatever was asked a moment ago:
    // the device may have dropped since.
    if (!askedNow && HeldBack(now))
    {
        return;
    }
    s_saidWaiting = false;
    const bool gone = s_state.waiting == SoundDeviceRules::Change::Gone;
    bool noDevice = false;
    bool chosen = false;
    if (OnTheRightDevice(noDevice, chosen))
    {
        // the engine restarted its sound by itself (it does when XAudio2 reports the device lost), or the default went back
        SoundDeviceRules::Forget(s_state);
        Platform::Print("sound device: a device change was reported and the game is already playing on the right device, nothing to do\n");
        return;
    }
    if (noDevice)
    {
        // nothing to play on: no restart now, the note of a new default device brings one
        SoundDeviceRules::Forget(s_state);
        Platform::Print("sound device: the playback device is gone and Windows has no other; the sound restarts when one appears\n");
        return;
    }
    // Going back to a device the game lost earlier is limited (MayFollowBack says why).
    // Asked for every restart: also when the game had no device, and when one is picked in the game's settings
    // (the restart lands on Windows' default in each case).
    bool followBack = false;
    {
        wchar_t wanted[kIdCount];
        DefaultDevice(wanted, kIdCount);
        const LostDevice *device = wanted[0] ? FindLost(wanted) : nullptr;
        const SoundDeviceRules::FollowBack may = SoundDeviceRules::MayFollowBack(device != nullptr, now,
            device ? device->lastChange : 0, s_followBacks, roundLive, !gone);
        if (may == SoundDeviceRules::FollowBack::Wait)
        {
            return; // not steady yet: the change keeps waiting
        }
        if (may == SoundDeviceRules::FollowBack::Never)
        {
            SoundDeviceRules::Forget(s_state);
            if (!s_saidFollowLimit)
            {
                s_saidFollowLimit = true;
                Platform::Print("sound device: the sound has gone back to a device that dropped %d times this game; from now on it "
                                "stays where it is when that happens, as the game always did (restart the game to move it)\n",
                    SoundDeviceRules::kMostFollowBacks);
            }
            return;
        }
        followBack = may == SoundDeviceRules::FollowBack::Go;
    }
    if (GetModuleHandleA("engine.dll") != s_engineModule)
    {
        s_listening = false;
        return;
    }
    InterlockedExchange(s_restartFlag, 1); // exactly what the engine's own XAudio2 error callbacks write
    SoundDeviceRules::Restarted(s_state, now);
    s_restarts++;
    if (followBack)
    {
        s_followBacks++;
    }
    char back[80] = "";
    if (followBack)
    {
        snprintf(back, sizeof(back), "; back to a device that had dropped, %d of %d", s_followBacks, SoundDeviceRules::kMostFollowBacks);
    }
    Platform::Print("sound device: %s, so the game's own sound restart was asked for (%s; restart %u this run%s%s)\n",
        gone ? "the game had no playback device and Windows has one now" : "Windows' default playback device changed",
        !inGame ? "at the menu" : roundLive ? "in a round" : "between rounds",
        s_restarts, chosen ? "; a device is picked in the game's sound settings" : "", back);
}

} // namespace ClientSoundDevice

#else

namespace ClientSoundDevice
{
void Update()
{
}
} // namespace ClientSoundDevice

#endif
