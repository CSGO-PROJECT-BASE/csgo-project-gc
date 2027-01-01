#pragma once

// WHEN THE SNIPER SCOPE'S FRAME MAY BE PUT RIGHT (26 Dec 2026). The rule only, no game code, so it can be
// tested on a desk (tools/scope_size_rules_tests.cpp). Used by client_scope_size.cpp.
//
// The game draws the scope for the whole screen, but only the part inside the scope's own frame can be seen.
// The frame should start at 0,0 and be as big as the screen. It is put right only when:
//   - we are in a map, not loading one
//   - the window and the picture the game draws into have the same size (the game's "screen size" is really
//     the size of what it draws into at that moment, which can be a smaller picture)
//   - the screen has had the same size for a second, so a real change of resolution is left to the game
//   - the frame was wrong at two looks in a row

#include <cstdint>

namespace ScopeSize
{

constexpr uint32_t kLookEveryMs = 250;
constexpr uint32_t kScreenCalmMs = 1000;
constexpr int kWrongLooks = 2;
constexpr int kSmallestWide = 320; // a smaller "screen" is no screen (window put away, or not known yet)
constexpr int kSmallestTall = 200;

struct Look
{
    uint32_t now; // milliseconds, may run over the end and start at 0 again
    bool inMap;
    int screenWide, screenTall; // what the game draws into now
    int windowWide, windowTall; // the game's window
    int x, y, wide, tall; // the scope's frame
};

inline bool FrameIsFull(const Look &look)
{
    return look.x == 0 && look.y == 0 && look.wide == look.windowWide && look.tall == look.windowTall;
}

// Whether the size the game draws into is the whole window.
inline bool WholeScreen(int screenWide, int screenTall, int windowWide, int windowTall)
{
    return screenWide == windowWide && screenTall == windowTall && windowWide >= kSmallestWide &&
           windowTall >= kSmallestTall;
}

class Judge
{
public:
    // True: put the frame right now.
    bool Decide(const Look &look)
    {
        if (!look.inMap || !WholeScreen(look.screenWide, look.screenTall, look.windowWide, look.windowTall))
        {
            Forget();
            return false;
        }
        if (!m_known || look.screenWide != m_wide || look.screenTall != m_tall)
        {
            m_known = true;
            m_wide = look.screenWide;
            m_tall = look.screenTall;
            m_since = look.now;
            m_wrong = 0;
            return false;
        }
        if (look.now - m_since < kScreenCalmMs)
        {
            return false;
        }
        if (FrameIsFull(look))
        {
            m_wrong = 0;
            return false;
        }
        if (++m_wrong < kWrongLooks)
        {
            return false;
        }
        m_wrong = 0;
        return true;
    }

    // Nothing could be looked at: start again.
    void Forget()
    {
        m_known = false;
        m_wrong = 0;
    }

    // How long the screen has been the same, for the log line.
    uint32_t CalmFor(uint32_t now) const { return m_known ? now - m_since : 0; }

private:
    bool m_known{ false };
    int m_wide{ 0 }, m_tall{ 0 };
    uint32_t m_since{ 0 };
    int m_wrong{ 0 };
};

} // namespace ScopeSize
