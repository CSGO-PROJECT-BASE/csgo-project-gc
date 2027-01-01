#pragma once

// The game's own fatal error message, kept for the crash report (19 Nov 2026).
//
// About 6 in every 100 game runs on launcher 2.5.1 ended with Windows code
// 0xC0000409, and a quarter of all game exits during a match. That code is
// the game stopping ITSELF: the engine hit something it will not carry on
// from, said what in an "Engine Error" message, and ended the program. The
// message is the whole answer (the Vertigo generator crash of 11 Nov was
// "too many indices for index buffer"), but nothing kept it: the game's own
// crash files came back empty from every player and Windows' crash file only
// says "tier0.dll", which is just where the stopping is done.
//
// So the GC listens to the game's log for the one kind of line that ends
// the program (severity "error") and writes it to cs_engine_error.txt in the
// game folder: the time on the first line, the message on the second. The
// launcher reads that file when the game ends badly, puts the message in
// its GAME CRASH log and sends it with the exit report, so the numbers
// export names what is actually stopping games.
//
// Nothing is written unless the game is already ending with an error.
//
// It also keeps an eye on memory, because the crash this was written for
// turned out to be the game running out of it, and that message never
// reaches the game's log: how much of the game's 4 GB is in use goes to
// gc_log.txt once a minute ("memory: ..."), and when under 300 MB is left
// the same file gets "low on memory: ...", which the launcher reports as
// the reason if the game then dies.
//
// And it holds a memory safety net (9 Dec 2026, "memory_safety_net_mb" in
// config.txt): a block of the game's address space set aside at start and
// handed back the moment the game's free memory is short or only in small
// pieces, so the next big picture or model still has room.
//
// Windows 32-bit game only; empty everywhere else.
namespace ClientErrorNote
{
// Called every frame from the client's SteamAPI_RunCallbacks hook. Starts
// listening once, as soon as tier0.dll is there; after that it is one clock
// read a frame and one question to Windows every five seconds.
// 22 Dec 2026: from InstallGC (the game's WinMain), so a fatal message from
// before the engine starts is kept too. Never from a DllMain.
void StartEarly();
void Update();

// The memory breakdown written when memory runs short (20 Dec 2026, see
// client_memory_breakdown.h) names the map and what the game's caches hold.
// The game thread hands those figures over here as it learns them; the
// thread that writes the breakdown only reads them. Cheap: a few stores.
void NoteMap(const char *map); // "" at the main menu
void NoteCaches(long modelMb, long modelItems, long soundMb, long soundLimitMb); // -1 for one that is not known
} // namespace ClientErrorNote
