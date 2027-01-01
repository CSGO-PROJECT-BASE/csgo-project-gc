// Platform::Print for the standalone keyvalue test. The real implementations
// talk to the game console; this one goes to stderr so a parse refusal is
// visible in the test output.
#include "stdafx.h"

#include <cstdarg>

namespace Platform {

void Print(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    std::fputs("    [gc] ", stderr);
    std::vfprintf(stderr, format, args);
    va_end(args);
}

void Error(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    std::vfprintf(stderr, format, args);
    va_end(args);
    std::abort();
}

}  // namespace Platform
