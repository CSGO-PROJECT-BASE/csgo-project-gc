#pragma once

// The sound cache gives memory back when a PC runs short (20 Dec 2026).
//
// The sound cache's limit went from 128 to 300 MB on 18 Dec 2026 because 128
// ran full five minutes into a match and big gunfights then threw sounds out
// and read them from disk again. That is right for a PC with room. But 3 game
// runs in 100 end with the game's 4 GB full, and on those PCs up to 172 MB
// of it is sounds that could be read again.
//
// So: while the game has plenty of its address space free nothing here does
// anything, and the limit stays what config.txt says. When free memory falls
// under "sound_cache_short_free_mb" the GC has the engine throw out the
// sounds used longest ago, a few MB every quarter second, until the cache is
// down to "sound_cache_short_mb", and holds the limit there. When free
// memory is back above the start figure plus kResumeMoreMb the full limit
// returns.
//
// WHY NOT JUST LOWER THE LIMIT. Read from engine.dll (20 Dec 2026): when a new
// sound would take the cache over its limit, the engine frees only as many
// bytes as the new sound needs (engine + 0x5D999), looks again, and if the
// cache is still over the limit the sound is not loaded at all. With the
// limit far under what the cache holds, every new sound would fail to load
// until the cache had drained. So the limit is never set under what the
// cache holds: the GC calls the engine's own throwing-out function
// (engine + 0x5DED0, the one the 2 Dec fix is in) for a small amount at a
// time, and only then brings the limit down after it.
//
// Only sums in this file, no Windows and no engine calls, so the same code
// is built into a test program (tools/sound_shed_tests).

namespace SoundShed
{

constexpr unsigned kMb = 1024u * 1024u;

// How far the engine's throwing-out function starts before the seven bytes
// the 2 Dec fix replaces, and how that function starts. Checked before it is
// ever called; the test program checks both against the real engine.dll.
constexpr unsigned kEvictorStartBack = 0xB6;
constexpr unsigned char kEvictorStartBytes[] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x10, 0x53, 0xFF, 0x15 };

constexpr unsigned kResumeMoreMb = 200;   // full limit again at the start figure plus this much free (or more, see ResumeFreeMb)
constexpr unsigned kLimitMarginMb = 2;    // the limit is kept this far above what the cache holds while it drains
constexpr unsigned kBiteMb = 4;           // thrown out per quarter second at most
constexpr unsigned kUrgentBiteMb = 16;    // the same once free memory is under kUrgentFreeMb
constexpr unsigned kUrgentFreeMb = 400;

struct Settings
{
    unsigned fullLimitBytes = 0;  // the limit on a PC with room (sound_cache_mb)
    unsigned shortLimitBytes = 0; // the limit while short (sound_cache_short_mb)
    unsigned startFreeMb = 0;     // short means less free than this (sound_cache_short_free_mb); 0 = never
};

// Nothing to do when it is switched off, or the short limit is not under the
// full one.
inline bool Enabled(const Settings &settings)
{
    return settings.startFreeMb > 0 && settings.shortLimitBytes > 0 && settings.shortLimitBytes < settings.fullLimitBytes;
}

// Free memory above which the full limit returns: the start figure plus
// kResumeMoreMb, and always more than the start figure plus everything the
// cache can give back, whatever the two limits are set to.
inline unsigned ResumeFreeMb(const Settings &settings)
{
    const unsigned canGiveMb = (settings.fullLimitBytes - settings.shortLimitBytes) / kMb + 1;
    const unsigned more = canGiveMb + 16 > kResumeMoreMb ? canGiveMb + 16 : kResumeMoreMb;
    return settings.startFreeMb + more;
}

// Short or not, with a gap between the two figures so it cannot flip back
// and forth: giving back the most there is (full less short limit) must not
// by itself lift free memory over the resume figure.
inline bool NowShort(bool wasShort, unsigned freeMb, const Settings &settings)
{
    if (!Enabled(settings))
    {
        return false;
    }
    if (!wasShort)
    {
        return freeMb < settings.startFreeMb;
    }
    return freeMb <= ResumeFreeMb(settings);
}

// How many bytes to have the engine throw out now (0 = nothing).
inline unsigned BytesToThrowOut(bool isShort, unsigned freeMb, unsigned heldBytes, const Settings &settings)
{
    if (!isShort || heldBytes <= settings.shortLimitBytes)
    {
        return 0;
    }
    const unsigned over = heldBytes - settings.shortLimitBytes;
    const unsigned bite = (freeMb < kUrgentFreeMb ? kUrgentBiteMb : kBiteMb) * kMb;
    return over < bite ? over : bite;
}

// The limit to set, given what the cache holds now. With room: the full
// limit. Short: the short limit, but never under what the cache still holds
// (see WHY NOT JUST LOWER THE LIMIT) and never over the full limit.
inline unsigned LimitFor(bool isShort, unsigned heldBytes, const Settings &settings)
{
    if (!isShort)
    {
        return settings.fullLimitBytes;
    }
    unsigned limit = settings.shortLimitBytes;
    if (heldBytes > limit)
    {
        // still draining: a little above what it holds, so a sound another
        // thread loads between two looks is not refused
        limit = heldBytes + kLimitMarginMb * kMb;
    }
    if (limit > settings.fullLimitBytes)
    {
        limit = settings.fullLimitBytes;
    }
    return limit;
}

// SOUNDS GIVEN BACK AT THE MAIN MENU (22 Dec 2026). Measured on 22 Dec, eight
// games in one session: the sound cache held 102 MB after the first game and
// 267 MB after the eighth, and never shrank at the menu. Stock CS:GO does the
// same. So once a match is over and the player is back at the main menu, the
// GC has the engine throw out the sounds used longest ago, a bite every
// quarter second, until the cache is down to "sound_cache_menu_mb". The limit
// itself is not touched, and nothing is thrown out during a match. The next
// match reads its sounds from disk as they are first played, exactly as the
// first match after starting the game does.
constexpr unsigned kMenuBiteMb = 16;  // thrown out per quarter second at the menu
constexpr unsigned kMenuMaxGoes = 80; // never more goes than this in one visit to the menu (20 s)

// How many bytes to have the engine throw out now at the menu (0 = done).
// keepBytes 0 means the menu give-back is switched off.
inline unsigned MenuBytesToThrowOut(unsigned heldBytes, unsigned keepBytes)
{
    if (keepBytes == 0 || heldBytes <= keepBytes)
    {
        return 0;
    }
    const unsigned over = heldBytes - keepBytes;
    const unsigned bite = kMenuBiteMb * kMb;
    return over < bite ? over : bite;
}

// Whether to go on after a go: stop when the cache is down, when a go freed
// nothing (everything left is held or still loading), or after too many goes.
inline bool MenuKeepGoing(unsigned heldBefore, unsigned heldAfter, unsigned keepBytes, unsigned goes)
{
    if (keepBytes == 0 || heldAfter <= keepBytes)
    {
        return false;
    }
    if (heldAfter >= heldBefore)
    {
        return false;
    }
    return goes < kMenuMaxGoes;
}

} // namespace SoundShed
