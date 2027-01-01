#pragma once

// The rule for the left-over server (client_leftover_server.h, 25 Dec 2026):
// whether the game's own server may be stopped now. Pure, so
// tools/leftover_server_rules_tests.cpp can test it on any computer.
namespace LeftoverServer
{

constexpr int kServerRunning = 2;    // engine: 2 or more = a map is running on this PC
constexpr int kHostRun = 4;          // engine host state: nothing being started, changed or stopped
constexpr int kNotConnecting = 0;    // engine signon state: not in, and not on the way into, any server
constexpr unsigned kLookEveryMs = 250;
constexpr int kLooksInARow = 5;      // about 1.25 s of the same answer
constexpr unsigned kLongGapMs = 2000; // the game stood still between two looks: start counting again
constexpr unsigned kStopWaitMs = 5000;
constexpr int kMostTries = 3;        // for the whole session, when stopping did not work

struct Facts
{
    bool readable = false;      // every address was found and checked
    int serverState = 0;
    int hostState = -1;
    int hostNextState = -1;
    int signonState = -1;       // of the player in this game
    bool inGame = true;
    bool loadingScreen = true;
    bool playingDemo = true;
};

// A server running on this PC with its own player gone, and nothing going on.
inline bool IsLeftOver(const Facts &f)
{
    return f.readable && f.serverState >= kServerRunning && f.hostState == kHostRun && f.hostNextState == kHostRun
        && f.signonState == kNotConnecting && !f.inGame && !f.loadingScreen && !f.playingDemo;
}

enum class Act
{
    Nothing,
    Stop,      // ask the engine to stop it now
    Stopped,   // it stopped after we asked
    StillThere // it did not stop in time
};

class Watch
{
public:
    // Called every kLookEveryMs or later.
    Act Look(const Facts &f, unsigned now)
    {
        if (m_asked)
        {
            if (f.readable && f.serverState < kServerRunning)
            {
                m_asked = false;
                m_looks = 0;
                m_failed = 0;
                return Act::Stopped;
            }
            if (now - m_askedAt < kStopWaitMs)
            {
                return Act::Nothing;
            }
            m_asked = false;
            m_looks = 0;
            // a new map may have been started meanwhile: that is no failure
            if (!IsLeftOver(f))
            {
                return Act::Nothing;
            }
            m_failed++;
            return Act::StillThere;
        }
        const bool gap = m_looks && now - m_lastLook > kLongGapMs;
        m_lastLook = now;
        if (!IsLeftOver(f) || gap)
        {
            m_looks = 0;
            return Act::Nothing;
        }
        if (m_failed >= kMostTries || ++m_looks < kLooksInARow)
        {
            return Act::Nothing;
        }
        m_looks = 0;
        m_asked = true;
        m_askedAt = now;
        return Act::Stop;
    }

    // told to stop, and not seen to have stopped yet
    bool Asked() const { return m_asked; }

private:
    int m_looks = 0;
    int m_failed = 0;
    unsigned m_lastLook = 0;
    unsigned m_askedAt = 0;
    bool m_asked = false;
};

// For gc_log.txt: says when the facts are worth writing down, so a fix that
// does nothing tells why. A server on this PC, its player not in it, and the
// same facts for five seconds. Each different set of facts once in a row.
class FactsNote
{
public:
    bool Due(const Facts &f, unsigned now)
    {
        if (!f.readable || f.serverState < kServerRunning || f.inGame)
        {
            m_since = 0;
            return false;
        }
        if (!m_since || !Same(f, m_seen))
        {
            m_seen = f;
            m_since = now ? now : 1;
            return false;
        }
        if (now - m_since < kSameForMs || (m_haveSaid && Same(f, m_said)))
        {
            return false;
        }
        m_said = f;
        m_haveSaid = true;
        return true;
    }

private:
    static constexpr unsigned kSameForMs = 5000;
    static bool Same(const Facts &a, const Facts &b)
    {
        return a.serverState == b.serverState && a.hostState == b.hostState && a.hostNextState == b.hostNextState
            && a.signonState == b.signonState && a.loadingScreen == b.loadingScreen && a.playingDemo == b.playingDemo;
    }
    Facts m_seen;
    Facts m_said;
    unsigned m_since = 0;
    bool m_haveSaid = false;
};

} // namespace LeftoverServer
