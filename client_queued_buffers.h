#pragma once

// Smaller drawing buffers for the multi-core renderer (20 Dec 2026).
//
// materialsystem.dll sets aside four buffers of 16 MB each in the game's
// 4 GB as it loads; 0.2 to 0.7 MB of each is ever used. With
// "queued_buffers_mb" in config.txt (8) they are set aside smaller, which
// gives the difference back to every player for the whole run: 32 MB at 8,
// 48 MB at 4. 0 or 16 leaves the engine's own size.
//
// The size is written into materialsystem.dll's code, so StartEarly (from
// InstallGC, before the engine starts) asks Windows to say when that file
// is loaded and changes the two numbers before any of its code has run. If
// the code is not exactly what is expected, nothing is changed. Report,
// called from the game's main thread, says once in gc_log.txt what happened.
//
// 32-bit Windows game only; empty elsewhere.

namespace ClientQueuedBuffers
{

void StartEarly();
void Report();

} // namespace ClientQueuedBuffers
