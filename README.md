# CS:GO Project game coordinator

CS:GO Project is CS:GO as if it had never stopped being worked on: our own launcher with matchmaking, our own game coordinator, a server plugin, a Discord bot and a website.

This part is the file the game loads, `csgc.dll`, and `csgo_gc.so` for Linux game servers. It answers everything the game would normally ask Valve's game coordinator, and it holds most of our changes inside the game:

- Items, cases, trade-ups, storage units, name tags, StatTrak and the store
- CS2 skins, gloves, stickers and charms, free sticker placement, and sharper skins
- Silent reload, noise rings on the radar, a faster swap after a grenade, and an icon for kills made in the air
- A win chance graph, a replay bar and our own stats, ranks and XP inside the game
- The grid buy menu with refunds, team items and guns on the ground
- Higher FPS, less memory use, and fixes for a long list of crashes and freezes

**New to the code? Start with CODE GUIDE.md.** It says how this part is built up, where to change the common things, and what every file does.

## Thank you

Whether you played one match with us or hundreds, thank you. We wanted to make CS:GO as if it had never stopped being worked on. For a few months, with you lot, we got to find out what that looks like.

- **Everyone who played.** You gave your evenings to a game that was still being built, and you told us what was broken.
- **Our staff, past and present.** You answered the tickets, read the appeals, tested things late at night, and got very little for it.
- **BreeL**, for making a video about us when nobody had asked and nobody had paid. Those were the busiest days we ever had. Спасибо, BreeL!
- **Everyone who donated.** You helped cover the costs and kept the servers on for everybody else.
- **The people whose work this stands on.** They are named further down this page.

If we ever let you down or upset you, sorry.

## If you use any of this code

You are welcome to use it. There are two things we ask for.

**1. Say where it came from.** If you use any of our code, your app, your game or your website must have a section that people can find, which says that it was used from [our GitHub](https://github.com/CSGO-PROJECT-BASE) and thanks Eibson and Diah for it. For example:

> Parts of this project come from the CS:GO Project GitHub. Thank you to Eibson and Diah.

Put this link next to it: https://github.com/CSGO-PROJECT-BASE

**2. One percent for veterans.** The code is free to use, and that includes using it commercially. If you receive payments or donations, you must donate 1% of the income that uses our code to any UK veterans charity. You pick the charity.

The full wording is in TERMS.md.

## What you need

- Visual Studio 2022 with "Desktop development with C++", and Git
- The Steamworks SDK from [partner.steamgames.com](https://partner.steamgames.com). Use a version that has `SteamUser022` in `isteamuser.h`. Put its `public` and `redistributable_bin` folders in `steamworks/sdk`.
- Your own CS:GO from Steam (app 4465480)
- For the server file: Linux or WSL with `gcc-multilib` and `g++-multilib`

## Building it and setting it up

1. Double-click `build-game.bat`. It makes `csgc.dll` and the game's start program.
2. For Linux game servers, run `bash tools/build_so_32.sh`.
3. The changes to the game's menus, the small changes to two of the game's DLLs and the film materials are in csgo-project-game-files. Double-click the .bat files there to put them into your own copy of the game.

`config.txt` lists every setting and says what it does. The `docs` folder explains how some of the features work.

Many of these changes only work with the exact CS:GO version they were made for (1.38.8.1). Each one checks the game's files before it changes anything, and stays off if they are different.

## Other people's work in here

- [csgo_gc](https://github.com/mikkokko/csgo_gc) by **Mikko Kokko** and **Theeto**, which all of this is built on. It has the BSD licence in the LICENSE file. You must keep that file.
- [Crypto++](https://github.com/weidai11/cryptopp), [funchook](https://github.com/kubo/funchook), [diStorm3](https://github.com/gdabah/distorm) and [protobuf](https://github.com/protocolbuffers/protobuf), which are downloaded when you build, each with its own licence

## What is not in here

- **Valve's files.** You need your own copy of CS:GO from Steam. No game files, maps, models, sounds or pictures from Valve are included.
- **Settings and passwords.** Everything that belonged to our own servers was taken out. Where you see `example.com`, `127.0.0.1`, `YOUR_SERVER_ID` or a number such as `100000000000000001`, put your own in.
- **Our pictures.** The logos and screenshots are plain placeholders with the same names and sizes. Swap in your own.
- **Some of our features.** A few things we worked hard on are held back. In this part that means grenades going through the skybox, how smokes work with grenades and bullets, the team intro and winners screen, the film after the match, and the bots' hands.

We are not looking after this code any more, so there is no support and there will be no updates.

## The other parts

Each part is its own project. Put them next to each other in one folder, with these names, because some of them look for each other.

| Part | What it is |
|---|---|
| [csgo-project](https://github.com/CSGO-PROJECT-BASE/csgo-project) | The front page |
| [csgo-project-launcher](https://github.com/CSGO-PROJECT-BASE/csgo-project-launcher) | The app players open, and the host program that runs the community |
| [csgo-project-gc](https://github.com/CSGO-PROJECT-BASE/csgo-project-gc) | The game coordinator: items, cases, skins, stickers, charms and most of the changes inside the game |
| [csgo-project-game-files](https://github.com/CSGO-PROJECT-BASE/csgo-project-game-files) | Our changes to the game folder: the menus, what each DLL does, and what we found out |
| [csgo-project-server-plugin](https://github.com/CSGO-PROJECT-BASE/csgo-project-server-plugin) | The game server plugin, with Honour Duels and Ghost Hunt |
| [csgo-project-website](https://github.com/CSGO-PROJECT-BASE/csgo-project-website) | The website |
| [csgo-project-discord-bot](https://github.com/CSGO-PROJECT-BASE/csgo-project-discord-bot) | The Discord bot |
| [csgo-project-installer](https://github.com/CSGO-PROJECT-BASE/csgo-project-installer) | The installer and updater |
| [csgo-project-manifest-builder](https://github.com/CSGO-PROJECT-BASE/csgo-project-manifest-builder) | The tool that puts a new update out |
| [csgo-project-rank-helper](https://github.com/CSGO-PROJECT-BASE/csgo-project-rank-helper) | The helper that reads a player's Premier rank for the Discord bot |
| [csgo-project-recording-reader](https://github.com/CSGO-PROJECT-BASE/csgo-project-recording-reader) | The tool that reads match recordings for the stats, clips and replays |

