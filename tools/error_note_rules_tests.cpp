// Tests for error_note_rules.h (22 Dec 2026): one fatal message is noted once
// even when the listener is registered twice in one logging state.
// Build: g++ -std=c++17 -I.. error_note_rules_tests.cpp (or cl /EHsc /I..)
#include "error_note_rules.h"
#include <cstdio>

static int s_failed, s_passed;

static void Check(bool ok, const char *what)
{
    if (ok)
    {
        s_passed++;
    }
    else
    {
        s_failed++;
        std::printf("FAIL: %s\n", what);
    }
}

int main()
{
    using namespace ErrorNoteRules;
    const uint32_t a = TextKey("Failed to create D3D device");
    const uint32_t b = TextKey("Unable to find a video mode");
    Check(a != 0 && b != 0 && a != b, "keys: never 0, different texts differ");
    Check(TextKey("") != 0 && TextKey(nullptr) != 0, "keys: empty and missing text are not 0");
    Check(a == TextKey("Failed to create D3D device"), "keys: same text, same key");

    Seen none;
    Check(!IsRepeat(none, Seen{ 7, a }), "first note of the run is written");
    Check(IsRepeat(Seen{ 7, a }, Seen{ 7, a }), "second copy of the listener, same line: skipped");
    Check(!IsRepeat(Seen{ 7, a }, Seen{ 8, a }), "same text from another thread: written");
    Check(!IsRepeat(Seen{ 7, a }, Seen{ 7, b }), "another message on the same thread: written");

    // Two listeners, one fatal message, then a second different one: 2 notes.
    Seen last;
    int notes = 0;
    const Seen calls[] = { { 7, a }, { 7, a }, { 7, b }, { 7, b } };
    for (const Seen &now : calls)
    {
        if (!IsRepeat(last, now))
        {
            notes++;
        }
        last = now;
    }
    Check(notes == 2, "two messages seen by two listeners each: two notes");

    std::printf("%d passed, %d failed\n", s_passed, s_failed);
    return s_failed ? 1 : 0;
}
