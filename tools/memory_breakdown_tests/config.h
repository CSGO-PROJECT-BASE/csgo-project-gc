#pragma once
// Stand-in for the GC's config.h, for the memory breakdown test only.
struct GCConfig
{
    int MemorySafetyNetMb() const { return 0; }
    bool EarlyErrorNote() const { return true; }
};
const GCConfig &GetConfig();
