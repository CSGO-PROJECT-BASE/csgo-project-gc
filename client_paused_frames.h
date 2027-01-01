#pragma once

// GC picture work kept going while a recording is paused (21 Dec 2026).
//
// While a recording is paused the game goes on drawing pictures but stops
// calling the Steam callbacks, which is where all of the GC's every-frame
// work runs (steam_hook.cpp). So the Montage Maker's hold while the skins are
// painted (demo_pause for 8 s, then 3 s) painted nothing: charms, stickers,
// other players' skins and bots' gun skins all waited for the recording to
// carry on.
//
// This puts one hook on the game client's FrameStageNotify (VClient018 table
// entry 37), and at the end of each drawn picture (FRAME_RENDER_END) runs four
// pieces of that work, and only these four:
//   ClientMovieLayers::Update, ClientItemPrewarm::Update,
//   ClientStickers::Update
// and only while a recording is playing and three pictures in a row were drawn
// without the callbacks, with no callbacks for a quarter of a second
// (paused_frame_gate.h; the callbacks run once per tick, so normal playback
// draws several pictures between them). In normal play the hook just
// passes the call on. If the table entry or the game's function are not what
// is expected, nothing is hooked and everything works as before.
//
// The callbacks hook asks SkipPictureWork() once a run: true only when the
// picture path just ran the four and no picture was drawn since, so none of
// them runs twice in a row with nothing drawn in between.
namespace ClientPausedFrames
{
// From the Steam callbacks hook, each run, before the four pieces. Puts the
// hook in when client.dll is there (tried every 500 ms). True: leave the four
// pieces out this run.
bool SkipPictureWork();
} // namespace ClientPausedFrames
