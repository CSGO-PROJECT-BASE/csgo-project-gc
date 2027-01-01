#pragma once
// Stand-in for the GC's platform.h, for the memory breakdown test only.
namespace Platform
{
void Print(const char *format, ...);
bool PrintFromFatalListener(const char *line);
}
