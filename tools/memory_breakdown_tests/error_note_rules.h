#pragma once

// The game's fatal error note (client_error_note.cpp, 22 Dec 2026): the rule
// that keeps one message from being written twice when the listener ends up
// registered twice in the same logging state (once at start-up, once at the
// first frame). Pure C++, tested by tools/error_note_rules_tests.cpp.

#include <cstdint>

namespace ErrorNoteRules
{

struct Seen
{
    uint32_t thread = 0;
    uint32_t key = 0; // TextKey of the message; 0 = nothing seen yet
};

// FNV-1a of the text, never 0.
inline uint32_t TextKey(const char *text)
{
    uint32_t hash = 2166136261u;
    for (; text && *text; ++text)
    {
        hash ^= static_cast<unsigned char>(*text);
        hash *= 16777619u;
    }
    return hash ? hash : 1u;
}

// True when this note is the one just written again: same thread, same text,
// with nothing in between. Two copies of the listener are called one after
// the other for the same line, so that is exactly the double.
inline bool IsRepeat(const Seen &last, const Seen &now)
{
    return last.key != 0 && last.thread == now.thread && last.key == now.key;
}

} // namespace ErrorNoteRules
