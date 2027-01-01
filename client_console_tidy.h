#pragma once

// Settings the game saves but cannot read back (14 Nov 2026).
//
// Every start the console printed, when the game ran the player's saved
// settings (config.cfg):
//
//     Unknown command "cl_thirdperson"
//     Unknown command "tr_best_course_time"
//     Unknown command "tr_completed_training"
//     Valid options: 1 = Desktop, 2 = Couch, 3 = Classic.
//     Unknown command "weapon_accuracy_logging"
//
// The first four are settings this release of the game hides from the
// console (developer-only) but still marks "save to config.cfg". So the game
// writes them out on every exit and refuses them on every start. The
// "Valid options" line is viewmodel_presetpos: setting your own view model
// offsets saves it as 0, which is not a preset, so reading it back
// complains. The offsets themselves are saved on their own lines.
//
// The fix takes the "save to config.cfg" mark off these five, once, when
// the game starts. The game rewrites config.cfg a few seconds after it
// starts and again when it closes, so the lines are gone from the file
// from then on: the first start with this still prints them once, after
// that they are gone. Nothing else about the settings changes: they still
// work as they did for anything that sets them while the game runs.
//
// Windows 32-bit game only; empty everywhere else.
namespace ClientConsoleTidy
{
// Called every frame from the client's SteamAPI_RunCallbacks hook. Does its
// work once, as soon as the game's cvars exist, and then nothing.
void Update();
} // namespace ClientConsoleTidy
