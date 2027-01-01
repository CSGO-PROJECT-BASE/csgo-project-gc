#pragma once
// Stand-in for the GC config.h, for the drawing buffers test only.
struct GCConfig
{
    int queuedBuffersMb = 8;
    int QueuedBuffersMb() const { return queuedBuffersMb; }
};
const GCConfig &GetConfig();
