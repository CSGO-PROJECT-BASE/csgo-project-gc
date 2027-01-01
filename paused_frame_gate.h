#pragma once

// When the GC's picture work runs from a drawn picture instead of from the
// Steam callbacks (client_paused_frames.h, 21 Dec 2026). Plain logic only, no
// game calls, so tools/paused_frame_gate_tests.cpp can try every order.
//
// The game calls the Steam callbacks (our every-frame hook, steam_hook.cpp)
// once a frame, except while a recording is paused: then it goes on drawing
// pictures but calls no callbacks. The gate says:
//   * at the end of a drawn picture: run the work now? Only while a recording
//     plays, and only once three pictures in a row were drawn with no
//     callbacks in between AND no callbacks came for a quarter of a second.
//     In normal play the answer is always no.
//
// Why the quarter second (21 Dec 2026, measured in the game): the callbacks
// run once per game tick, not once per drawn picture. A recording plays at
// its own tick rate (128 a second), so at 300 to 450 pictures a second three
// or more pictures in a row with no callbacks happen all the time in NORMAL
// playback, and the picture path ran 50 to 230 times a second, starting about
// a second after a recording opened (and its "paused recording" log line with
// it, 9 to 35 s on slower PCs). At demo_timescale 0.2 (the Montage Maker's slow
// stretch) the callbacks still come every 40 ms. Only a pause stops them for
// longer: seconds, as long as it lasts.
//   * at the callbacks: leave the work out this once? Only when the picture
//     path ran it and no picture has been drawn since, so a piece never runs
//     twice with nothing drawn in between (the frame the recording carries on).
//     In normal play the answer is always no, as the picture path never ran.
struct PausedFrameGate
{
    static constexpr int kDrawsWithoutCallbacks = 3;
    static constexpr unsigned kQuietMs = 250; // no callbacks for this long (see above)

    int drawsWithout = 0;      // pictures drawn since the callbacks last ran
    bool ranSinceDraw = false; // the picture path ran, and nothing was drawn since
    bool heard = false;        // the callbacks have run at least once
    unsigned lastCallbacksMs = 0; // clock (ms) at the last callbacks

    // From the Steam callbacks hook, each time it runs, with a millisecond
    // clock (GetTickCount; wrapping round is fine). True: leave the picture
    // work out this time.
    bool Callbacks(unsigned nowMs)
    {
        heard = true;
        lastCallbacksMs = nowMs;
        drawsWithout = 0;
        const bool skip = ranSinceDraw;
        ranSinceDraw = false;
        return skip;
    }

    // From the end of each drawn picture, with the same clock. True: run the
    // picture work now. recordingPlays() is asked only once three pictures in
    // a row were drawn with no callbacks for a quarter of a second, so in
    // normal play the game is never asked.
    template <typename AskRecording>
    bool DrawEnd(unsigned nowMs, AskRecording recordingPlays)
    {
        ranSinceDraw = false;
        if (drawsWithout < kDrawsWithoutCallbacks)
        {
            drawsWithout++; // stops counting there, so it never runs over
        }
        if (drawsWithout < kDrawsWithoutCallbacks || !heard || nowMs - lastCallbacksMs < kQuietMs ||
            !recordingPlays())
        {
            return false;
        }
        ranSinceDraw = true;
        return true;
    }
};
