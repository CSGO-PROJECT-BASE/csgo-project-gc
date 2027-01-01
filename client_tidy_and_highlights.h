#pragma once

// Two stock CS:GO faults (22 Dec 2026). The rules and why are in
// tidy_and_highlight_rules.h.
//
// 1. The game closed with a stack overflow at "record" or "playdemo"
//    (0xC00000FD at tier0.dll+0x3B839): tier0's tidy-up of its full small-piece
//    store ran on panorama's 64 KB helper thread. Now a thread other than the
//    main thread tidies only when its stack has room for the biggest pool
//    (so the last-chance tidy before an out-of-memory close still runs where
//    it can); one without room hands the tidy-up to our helper thread (1 MB
//    stack) and waits for it, so the store is tidied as stock. Switch
//    "tidy_main_thread_only" in config.txt ("0" = stock).
// 2. Recordings with no kills or round events played at about one picture
//    every 5 seconds and never ended: the engine re-read the whole recording
//    for highlights on every step. Now that scan runs once per playback.
//    Switch "highlight_scan_once" in config.txt ("0" = stock).
namespace ClientTidyAndHighlights
{
// From the Steam callbacks hook on the client (main thread): puts the hooks
// in once tier0.dll and engine.dll are there, and writes the tidy-up count.
void Update();
} // namespace ClientTidyAndHighlights
