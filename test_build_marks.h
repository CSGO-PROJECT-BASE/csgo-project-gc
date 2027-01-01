#pragma once

// Marks for the two test-only parts of 29 Dec 2026, so a file made for a test
// can never pass for a players' file: a line in gc_log.txt at every start, and
// a fixed text that can be searched for in csgc.dll. Both are empty in an
// ordinary build. The build options are in CMakeLists.txt, off by default:
//   CSGC_TEST_QUIT_HOLD      closing is held for 90 s (steam_hook_coordinator_proxy.inc)
//   CSGC_TEST_SMALL_PICTURE  one log line for every paint (test_small_picture_paint.inc)
// Before a release: "NOT-FOR-PLAYERS" must be in csgc.dll 0 times.
#include "platform.h"

namespace TestBuildMarks
{

inline void Print()
{
#ifdef CSGC_TEST_QUIT_HOLD
    Platform::Print("test build: TEST-ONLY-QUIT-HOLD-NOT-FOR-PLAYERS\n");
#endif
#ifdef CSGC_TEST_SMALL_PICTURE
    Platform::Print("test build: TEST-ONLY-SMALL-PICTURE-NOT-FOR-PLAYERS\n");
#endif
}

} // namespace TestBuildMarks
