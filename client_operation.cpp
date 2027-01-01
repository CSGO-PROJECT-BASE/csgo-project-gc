#include "stdafx.h"
#include "client_operation.h"
#include "keyvalue.h"
#include "platform.h"

// WHAT THE GAME DOES (client.dll, 2023 build; offsets from the image base)
//
// GameTypesAPI.GetActiveSeasionIndexValue is registered from 0x5C8E40 (name
// string 0xC6DBBC); its V8 callback, 0x5CA4A0, makes the one call there is to
//
//     5C7A90  55                 push ebp
//     5C7A91  8B EC              mov  ebp, esp
//     5C7A93  8B 4D 08           mov  ecx, [ebp+8]        ; the JS return helper
//     5C7A96  6A FF              push -1                  ; <- the answer JS gets
//     5C7A98  FF 75 0C           push [ebp+0Ch]           ; FunctionCallbackInfo
//     5C7A9B  8B 01              mov  eax, [ecx]
//     5C7A9D  FF 50 38           call [eax+38h]           ; helper->SetReturnInt(args, -1)
//     5C7AA0  5D                 pop  ebp
//     5C7AA1  C2 08 00           ret  8
//     5C7AA4  CC x 12                                     ; padding
//     5C7AB0  55 8B EC 8B 4D 08 6A 01 68 ...              ; GetActiveSeasionCodeName (returns "")
//
// (call site 0x5CA4DC, file offset of the 6A FF 0x5C6E96). The search below
// takes all 41 bytes from 5C7A90 up to the push's relocated address at
// 5C7AB9, so it matches only this function, and checks that exactly one
// call leads to it. Changing the immediate at 5C7A97 changes the number
// handed to JS and nothing else.

namespace ClientOperation
{

namespace
{
std::atomic<uint32_t> s_wantedSeason{ 0 };

// The client.dll side (below; nothing outside the Windows game): bring the
// game's answer in line with s_wantedSeason now, if client.dll is there.
void ApplyNow();

// A whole unsigned number, or 0 (logged) -- not FromString, which asserts on
// a bad value, and a hand-edited test file is allowed to be wrong.
uint32_t Number(const KeyValue &block, std::string_view key, const char *what)
{
    const std::string_view text = block.GetString(key);
    if (text.empty())
    {
        return 0;
    }
    uint32_t value = 0;
    const std::from_chars_result parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size())
    {
        Platform::Print("operation: %s: \"%.*s\" \"%.*s\" is not a whole number, read as 0\n", what,
            static_cast<int>(key.size()), key.data(), static_cast<int>(text.size()), text.data());
        return 0;
    }
    return value;
}

// "cases": six whole numbers separated by spaces (the lap's case defs, slot
// order); "cs2cases" (20 Dec 2026, the new track): three. Anything else is
// logged and read as all 0 (the schema's cases).
template <int N>
void Cases(const KeyValue &block, const char *key, const char *what, uint32_t (&cases)[N])
{
    const std::string_view text = block.GetString(key);
    if (text.empty())
    {
        return;
    }
    uint32_t read[N] = {};
    const char *at = text.data();
    const char *const end = text.data() + text.size();
    int count = 0;
    bool bad = false;
    while (at < end && !bad)
    {
        while (at < end && (*at == ' ' || *at == '\t'))
        {
            at++;
        }
        if (at == end)
        {
            break;
        }
        uint32_t value = 0;
        const std::from_chars_result parsed = std::from_chars(at, end, value);
        if (parsed.ec != std::errc{} || count == N || (parsed.ptr < end && *parsed.ptr != ' ' && *parsed.ptr != '\t'))
        {
            bad = true;
            break;
        }
        read[count++] = value;
        at = parsed.ptr;
    }
    if (bad || count != N)
    {
        Platform::Print("operation: %s: \"%s\" \"%.*s\" is not %d whole numbers, read as none\n", what, key,
            static_cast<int>(text.size()), text.data(), N);
        return;
    }
    for (int i = 0; i < N; i++)
    {
        cases[i] = read[i];
    }
}
} // namespace

// Reads a cs_operation block. No block, season 0, or a season above kMaxSeason
// is "off" (an off block keeps only its "host"). `what` names the file in log
// lines.
State FromBlock(const KeyValue *block, const char *what)
{
    State state;
    if (!block)
    {
        return state;
    }
    state.season = Number(*block, "season", what);
    state.balance = Number(*block, "balance", what);
    state.earned = Number(*block, "earned", what);
    state.premium = Number(*block, "premium", what) != 0;
    state.lap = Number(*block, "lap", what);
    state.claimed = Number(*block, "claimed", what);
    Cases(*block, "cases", what, state.cases);
    state.host = Number(*block, "host", what) != 0;
    state.track = Number(*block, "track", what);
    Cases(*block, "cs2cases", what, state.cs2Cases);
    if (state.season > kMaxSeason)
    {
        Platform::Print("operation: %s: season %u is above %u, which the game cannot be handed; the operation is off\n",
            what, state.season, kMaxSeason);
        state.season = 0;
    }
    if (!state.On())
    {
        const bool host = state.host;
        state = State{}; // off is off: no stray balance
        state.host = host; // but the host's "off" still wins over operation_test.txt
    }
    return state;
}

// The pass page's numbers (pbin_operation_battle_pass.py _ReadHost), packed into
// SO 40 by Inventory's FillOperationObject (20 Dec 2026): Cs2CaseIndex: the five
// CS2 cases the new track can give, 1-5 in the page's CS_PASS_CS2_CASES order
// (Kilowatt 4904, Fever 7007, Gallery 7003, Genesis 5176, Dead Hand 5181); 0 for
// anything else.
uint32_t Cs2CaseIndex(uint32_t defIndex)
{
    switch (defIndex)
    {
    case 4904: return 1; // Kilowatt Case
    case 7007: return 2; // Fever Case
    case 7003: return 3; // Gallery Case (not in the pass until it is in the game)
    case 5176: return 4; // Genesis Case
    case 5181: return 5; // Dead Hand Case
    default: return 0;
    }
}

uint32_t PackPassCase(uint32_t defIndex)
{
    if (defIndex > 4000 && defIndex - 4000 < 1019)
    {
        return defIndex - 4000;
    }
    const uint32_t cs2 = Cs2CaseIndex(defIndex);
    return cs2 ? 1018 + cs2 : 0;
}

uint32_t PassPremiumTiers(const State &state)
{
    uint32_t premium = 1u | ((state.claimed & 0xFFFFFu) << 1);
    if (state.track >= 2)
    {
        premium |= 1u << 21;
        premium |= Cs2CaseIndex(state.cs2Cases[0]) << 22 | Cs2CaseIndex(state.cs2Cases[1]) << 25 |
            Cs2CaseIndex(state.cs2Cases[2]) << 28;
    }
    return premium;
}

void Publish(uint32_t season)
{
    s_wantedSeason.store(season <= kMaxSeason ? season : 0, std::memory_order_relaxed);
    // At once rather than at the next frame: the GC reads inventory.txt while
    // client.dll asks Steam for the game coordinator, before Panorama builds
    // the main menu, and a page that reads -1 there gives up until reloaded.
    ApplyNow();
}

} // namespace ClientOperation

#if defined(_WIN32) && !defined(_WIN64) && defined(_MSC_VER)

#include <chrono>
#include <cstring>
#include <mutex>
#include <windows.h>

namespace ClientOperation
{

namespace
{

// Publish (the GC, on whichever thread it is on) and Update (the game
// thread) both find and change the function, so each holds this.
std::mutex s_mutex;
uint8_t *s_immediate;  // the FF of `push -1`, once found
bool s_givenUp;
std::chrono::steady_clock::time_point s_nextTry;
uint32_t s_applied;    // the season the game answers now; 0 = its own -1

// GetActiveSeasionIndexValue's worker, its padding and the first bytes of
// the next function (see above). Must match exactly once in client.dll's code.
const uint8_t kSeasonIndexFunction[] = {
    0x55, 0x8B, 0xEC, 0x8B, 0x4D, 0x08, 0x6A, 0xFF, 0xFF, 0x75, 0x0C, 0x8B, 0x01, 0xFF, 0x50, 0x38,
    0x5D, 0xC2, 0x08, 0x00, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC,
    0x55, 0x8B, 0xEC, 0x8B, 0x4D, 0x08, 0x6A, 0x01, 0x68,
};
constexpr size_t kImmediateOffset = 7; // the FF of 6A FF

// Finds where the code part of a loaded DLL starts and ends.
bool CodeRange(HMODULE module, uint8_t *&begin, uint8_t *&end)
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
            begin = const_cast<uint8_t *>(base) + section->VirtualAddress;
            end = begin + section->Misc.VirtualSize;
            return true;
        }
    }
    return false;
}

bool WriteImmediate(uint8_t value)
{
    DWORD oldProtect;
    if (!VirtualProtect(s_immediate, 1, PAGE_EXECUTE_READWRITE, &oldProtect))
    {
        return false;
    }
    *s_immediate = value;
    VirtualProtect(s_immediate, 1, oldProtect, &oldProtect);
    FlushInstructionCache(GetCurrentProcess(), s_immediate, 1);
    return true;
}

// s_mutex held.
void Install()
{
    HMODULE client = GetModuleHandleA("client.dll");
    if (!client)
    {
        return; // not loaded yet
    }
    s_givenUp = true; // one attempt once the module is there; a failure is logged, not retried

    uint8_t *begin = nullptr, *end = nullptr;
    if (!CodeRange(client, begin, end))
    {
        Platform::Print("operation: client.dll has no readable code section; the operation pages stay off\n");
        return;
    }

    // The function, exactly once.
    uint8_t *function = nullptr;
    for (uint8_t *at = begin; at + sizeof(kSeasonIndexFunction) <= end; at++)
    {
        if (*at != kSeasonIndexFunction[0] || memcmp(at, kSeasonIndexFunction, sizeof(kSeasonIndexFunction)) != 0)
        {
            continue;
        }
        if (function)
        {
            Platform::Print("operation: GetActiveSeasionIndexValue was found twice; the operation pages stay off\n");
            return;
        }
        function = at;
    }
    if (!function)
    {
        Platform::Print("operation: GetActiveSeasionIndexValue was not found (a different client.dll?); the operation pages stay off\n");
        return;
    }

    // ... and called from exactly one place (the Panorama binding).
    unsigned calls = 0;
    for (uint8_t *at = begin; at + 5 <= end; at++)
    {
        if (*at != 0xE8)
        {
            continue;
        }
        int32_t relative;
        memcpy(&relative, at + 1, sizeof(relative));
        if (at + 5 + relative == function)
        {
            calls++;
        }
    }
    if (calls != 1)
    {
        Platform::Print("operation: GetActiveSeasionIndexValue is called from %u places, not the 1 expected; the operation pages stay off\n",
            calls);
        return;
    }

    s_immediate = function + kImmediateOffset;
    Platform::Print("operation: found GameTypesAPI.GetActiveSeasionIndexValue at client.dll+0x%X\n",
        static_cast<unsigned>(function - reinterpret_cast<uint8_t *>(client)));
}

// s_mutex held. Brings the answer in line with the published season.
void Apply()
{
    const uint32_t wanted = s_wantedSeason.load(std::memory_order_relaxed);
    if (wanted == s_applied)
    {
        return;
    }
    const uint8_t value = wanted ? static_cast<uint8_t>(wanted) : 0xFF;
    if (!WriteImmediate(value))
    {
        Platform::Print("operation: could not change GetActiveSeasionIndexValue (VirtualProtect failed); it is left answering %d\n",
            s_applied ? static_cast<int>(s_applied) : -1);
        s_immediate = nullptr; // s_givenUp is already set: nothing more is tried
        return;
    }
    if (wanted)
    {
        Platform::Print("operation: GetActiveSeasionIndexValue() now answers %u (the operation is on)\n", wanted);
    }
    else
    {
        Platform::Print("operation: GetActiveSeasionIndexValue() answers -1 again (the operation is off)\n");
    }
    s_applied = wanted;
}

void ApplyNow()
{
    std::lock_guard<std::mutex> lock(s_mutex);
    if (!s_immediate && !s_givenUp)
    {
        Install(); // a no-op until client.dll is loaded
    }
    if (s_immediate)
    {
        Apply();
    }
}

} // namespace

// Called every tick: makes the menu show the season pass as an active operation.
void Update()
{
    std::lock_guard<std::mutex> lock(s_mutex);
    if (s_immediate)
    {
        Apply();
        return;
    }
    if (s_givenUp)
    {
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (now < s_nextTry)
    {
        return;
    }
    s_nextTry = now + std::chrono::seconds{ 2 };
    Install();
    if (s_immediate)
    {
        Apply();
    }
}

} // namespace ClientOperation

#else

namespace ClientOperation
{
namespace
{
void ApplyNow()
{
}
} // namespace

void Update()
{
}
} // namespace ClientOperation

#endif
