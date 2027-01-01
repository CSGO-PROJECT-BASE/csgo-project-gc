# CS:GO Project GC: code guide

The GC is one DLL. On a player's PC it is loaded before the game (`main.cpp`), takes the place of Valve's game coordinator, and also changes things inside the running game. On a Linux match server the same code is built as csgo_gc.so.

Every file also says at the top what it does, and the bigger functions have a note above them. Three words in capitals have a fixed meaning in the code:

- **UNFINISHED** - not done. The code is commented out, and the note says what is missing.
- **NOT CONNECTED** - it works, but nothing in this release uses it. Most of it was called by our staff screens, which are not in here.
- **NOT USED** - old code that was replaced, kept because a test or another file still mentions it.

Dates in the notes are the day something was made or changed. "Review" means a second person read the change.

Some notes mention a file that is not in this release: our own plans (names in capitals that end in .md) and the scripts for our own servers. You don't need them.

## How it is built up

- **`steam_hook.cpp`** is the door. The game thinks it talks to Steam's game coordinator, but it talks to us. Everything that has to run every frame is called from here too.
- **`gc_client.cpp` and the gc_client_ files** answer the player's game: cases, stickers, name tags, the shop, stats.
- **`gc_server.cpp`** does the same on the match server, and checks that a player really owns what they show.
- **`mint_bridge.cpp`** is the line to the launcher. No item is ever made in here: the host rolls it and the GC only shows it.
- **`inventory.cpp`, `item_schema.cpp`** hold the items and the game's item list.
- **The client_ files** change the player's game. Each is one feature or one fix.
- **`refund.cpp` and its parts, `silent_reload.cpp`, `grenade_swap.cpp`** change the match server's game.
- **A .cpp with .inc files of the same name** is one big file in pieces. Only the .cpp is built.

## Where to change common things

| You want to | Go to |
| --- | --- |
| Turn a feature on or off | `config.txt`. Every switch has a note. `config.cpp` reads it |
| Change the odds of cases | `config.cpp`, the table near the top. Build the GC and the host again after it, because the host does the real roll |
| Change what a rating looks like on the scoreboard | `client_progress_scoreboard_ratings.inc` for the number, and csgo-project-game-files, menu/pbin_ranks_xp.py, for the look |
| Change the time of a silent reload | `config.txt`, the lines starting with silent_reload |
| Change the refund rules | `refund_purchases.inc` and `refund_take_back.inc` |
| Add a change to the game | copy a small one such as `client_paused_frames.cpp`, call its Update from `steam_hook.cpp`, and add it to `CMakeLists.txt` |
| See what the GC did | gc_log.txt in the game folder |
| Know why something in the game was changed | "WHAT EACH DLL DOES.md" in csgo-project-game-files |

## Every file

Pictures, fonts, other people's code and generated word lists are left out.

### The top folder

| File | What it does |
| --- | --- |
| appid.cpp | Chooses the Steam app number and rewrites steam.inf when needed. |
| appid.h | What other files may use from appid.cpp. |
| build-game.bat | Builds csgc.dll and CSGO Project.exe for players. |
| case_opening.cpp | Picks the item out of a case by the odds in config.cpp, and holds the host-only admin multiplier. |
| case_opening.h | Picks the item out of a case by the odds in config.cpp, and holds the host- only admin multiplier. |
| charm_patterns.h | The sums that turn a CS2 charm's pattern number into its colours. |
| charm_placement.h | Which charm hangs on a gun and where, packed into item attributes. |
| clean_exit_rules.h | The rule for when it may do that. |
| client_cache_limits.cpp | The game's model and sound stores kept in check, in parts, looked at every five seconds. |
| client_cache_limits.h | The game's model cache and sound cache kept smaller. |
| client_cache_limits_fatal_error_guard.inc | Not a store: a fatal error on another thread closes the game instead of freezing it. |
| client_cache_limits_find_and_model_limit.inc | Finds the two stores, and the model limit. |
| client_cache_limits_menu_flush.inc | Throws models out once at the main menu after a match. |
| client_cache_limits_models_on_demand.inc | Models read when first drawn, not all at map load. |
| client_cache_limits_no_restore_at_load.inc | Stops every model being read again when a local map starts or the screen changes. |
| client_cache_limits_sound.inc | The fix for a full sound store that froze the game, and its limit. |
| client_clean_exit.cpp | Ends the game once everything is saved, before the old shut-down that could crash. |
| client_clean_exit.h | The clean exit. |
| client_console_tidy.cpp | Stops the game saving settings it cannot read back. |
| client_console_tidy.h | Settings the game saves but cannot read back. |
| client_error_note.cpp | Keeps the game's last fatal message for the crash report. Also watches free memory and holds the 128 MB safety net. |
| client_error_note.h | A copy made by build.bat. Edit the real one. |
| client_fast_cores.cpp | Keeps the game's main thread on the processor's fastest cores. |
| client_fast_cores.h | The game's main thread kept on the processor's fastest cores. |
| client_fast_sincos.cpp | Faster angle sums for players, guns and bones. |
| client_fast_sincos.h | Faster sines and cosines in the game's two busiest maths functions. |
| client_film_smoothing.cpp | Keeps the camera gliding while a film is made slower than real time, so montages do not flicker. Only while a recording plays and host_framerate is set. |
| client_film_smoothing.h | NO CAMERA FLICKER IN FILMS. |
| client_first_shot_ready.cpp | Draws the 42 effect materials of a shot once, in a corner of 2 by 2 dots, in the first pictures of a map, so the driver has them ready before the first shot. |
| client_first_shot_ready.h | THE FIRST SHOT'S EFFECTS MADE READY WHEN THE MAP HAS LOADED, engine and performance). |
| client_fps_measure.cpp | Counts how the game runs on this PC, one line a map for the launcher. Left out of a build unless CSGC_FPS_MEASURE is on. |
| client_fps_measure.h | How the game ran on this player's PC. |
| client_frame_bench.cpp | See client_frame_bench.h. |
| client_frame_bench.h | The FPS benchmark. Test only: it does nothing unless the benchmark's own config starts it, so players never run it. |
| client_freeze_watch.cpp | Writes a small dump when no picture has been drawn for a while. |
| client_freeze_watch.h | The freeze watch. |
| client_held_map.cpp | A map asked for in the first second after a refusal is kept until the left-over server is gone, then started. Same switch. |
| client_held_map.h | A map asked for in the first second after a refusal. |
| client_inventory_order.cpp | Makes "Newest" in the inventory go by when the player got the item. |
| client_inventory_order.h | The in-game inventory's "Newest" order. |
| client_item_prewarm.cpp | Makes other players' skins and stickers in quiet moments before they are seen. Shipped off, for memory. |
| client_item_prewarm.h | Engine perf: other players' skins and sticker materials made before anyone sees them. |
| client_leftover_server.cpp | Stops this PC's own server at the menu after a refused map load, so the next map does not stick on the loading screen. |
| client_leftover_server.h | The left-over server. |
| client_memory_breakdown.h | The one line in a crash report that says who held the memory. |
| client_memory_map.cpp | Test only: a full map of who asked for each big piece of memory. |
| client_memory_map.h | A map of what fills the game's 4 GB, for finding what to cut. |
| client_model_error_repair.h | Repairs the red ERROR models after that clear. |
| client_movie_layers.cpp | Green screen, depth and see-through layers for the Montage Maker. |
| client_movie_layers.h | CS:GO Project's own movie layers, for the launcher's Montage Maker. |
| client_operation.cpp | Switches the game's operation pages on and packs the pass and star numbers for them. |
| client_operation.h | The custom operation, stage 1 of the CS2 ports shop; see the project notes CUSTOM_OPERATION_RESEARCH.md and CUSTOM_OPERATION_PLAN.md). |
| client_panorama_fps.cpp | TEST BUILD ONLY: hidden menu and thread settings made usable in the console. |
| client_panorama_fps.h | The menus and HUD (Panorama) drawn at their own frame cap. |
| client_paused_frames.cpp | Runs our picture work while a recording is paused, and is the place that sees each drawn picture. |
| client_paused_frames.h | GC picture work kept going while a recording is paused. |
| client_playerid.cpp | Checks who is under the crosshair 60 times a second instead of every picture. |
| client_playerid.h | The player-ID trace, run less often. |
| client_progress.cpp | Level, XP, rating and rank inside the running game: fills in what the menu and the scoreboard show. Its bigger parts are in the client_progress_ files. |
| client_progress.h | XP and ratings inside the player's game. |
| client_progress_coach_cvars.inc | The after-match coach's text, and the helpers that find the launcher's settings. |
| client_progress_duel_watch_armory.inc | Duel buttons, the Watch tab and the Armory's answer. |
| client_progress_replay_bar.inc | The marks on the replay bar. |
| client_progress_scoreboard_ratings.inc | Writes each player's rating into the scoreboard once a second, and start-up. |
| client_progress_watch_case_view.inc | Keeps the view on the Suspect in a Case Watch case. |
| client_queued_buffers.cpp | Smaller drawing buffers, 32 MB given back. |
| client_queued_buffers.h | A copy made by build.bat. Edit the real one. |
| client_queued_buffers_place.h | Finds the place to change, with no Windows in it. |
| client_quit_timer.cpp | On a real quit, waits until every file is written, then ends a game still closing 5 seconds later. Also the wait in front of the clean exit. |
| client_quit_timer.h | The quit timer. |
| client_scope_size.cpp | Looks four times a second in a map, changes no game bytes, one line in gc_log.txt each time it puts it right. Not seen in a game yet. |
| client_scope_size.h | THE SNIPER SCOPE'S FRAME KEPT AS BIG AS THE SCREEN. |
| client_so_index.cpp | Quick item look-up, the cure for the long black screen with big inventories. |
| client_so_index.h | Item lookups in the game's SO cache by an index. |
| client_sound_device.cpp | Sound follows the Windows playback device. |
| client_sound_device.h | Sound that follows the Windows playback device. |
| client_sound_device_rules.h | The rules for that, with no game in them. |
| client_sound_shed.h | The rules for giving sound memory back when a PC runs short, and at the menu. |
| client_stats_look.cpp | The stats screen's blue body picture and the weapon graph's scale. |
| client_stats_look.h | Two small changes to how the game draws the CS:GO Project Stats screen, made in the player's own game because both are drawn by client.dll itself and no style file reaches them:. |
| client_stickers.cpp | Placed stickers, sticker slabs and charms: pulls the parts in and holds the every-picture driver. |
| client_stickers.h | PROTOTYPE: free sticker placement, third and first person. |
| client_stickers_apply_editor.inc | Placing a sticker with the mouse and keys while applying it. |
| client_stickers_apply_grid.inc | The grid lines in that view. |
| client_stickers_charm_drawing.inc | Draws charms in third person, inspect and the main menu. |
| client_stickers_charm_first_person.inc | Adds the charm to the gun in hand, and starts the first person sticker work. |
| client_stickers_charm_hands.inc | Keeps a charm out of the hands. |
| client_stickers_charm_materials.inc | The materials of charms and slabs. |
| client_stickers_charm_meshes.inc | The shapes, made here or read from the CS2 models. |
| client_stickers_charm_models.inc | Makes a charm's models on the gun. |
| client_stickers_charm_on_item.inc | Which charm an item has. |
| client_stickers_charm_patterns.inc | Makes the coloured pictures for a charm's pattern. |
| client_stickers_charm_pendulum.inc | The swing's sums, moved on once a picture. |
| client_stickers_charm_rigid_models.inc | The models for third person, inspect and menu. |
| client_stickers_charm_swing.inc | The swing in first person. |
| client_stickers_charm_swing_limits.inc | How far a charm can swing without going into the gun. |
| client_stickers_cs2_overlays.inc | The CS2 skins' extra layer in first person (glitter, holo, chrome), and the hooks that swap in our sticker models. |
| client_stickers_decal_rules.inc | Which faces take a sticker, how far it stands off, and the guard against batches too big to draw. |
| client_stickers_first_person.inc | Puts placed stickers on the gun in hand and hands over to the made models. |
| client_stickers_first_person_state.inc | What was found for the gun in hand, its settings and totals. |
| client_stickers_generated_models.inc | Remembers made models, tells the engine about them, keeps them between sessions. |
| client_stickers_gun_normals.inc | Smooths the gun's light under a sticker, and puts it back. |
| client_stickers_gun_surface.inc | The gun's triangles and the surface under a moved sticker. |
| client_stickers_inspect_live.inc | The inspect view live: the sticker being applied. |
| client_stickers_inspect_prepare.inc | Gets the inspect view ready each time, and its CS2 layers. |
| client_stickers_inspect_stickers.inc | Placed stickers in the inventory and inspect view. |
| client_stickers_inspect_zoom_and_turn.inc | Mouse wheel zoom and turning in the inspect view. |
| client_stickers_install.inc | Ten sticker slots, and the hooks for third person. |
| client_stickers_install_first_person.inc | Finds the first person code and the attribute code. |
| client_stickers_memory.inc | Safe reading and writing of memory, finding code in the game and redirecting its calls. |
| client_stickers_model_files.inc | Writes the three model files. |
| client_stickers_model_maker.inc | Makes the models on a thread of its own. |
| client_stickers_model_shading.inc | The shading baked into a made model, and its textures written. |
| client_stickers_pack_files.inc | Hands made files to the game through a pack of our own, and the pure-server check for it. |
| client_stickers_patch_mesh.inc | The shape of a made sticker model, cut from the gun's triangles. |
| client_stickers_placements.inc | Where each sticker sits, from the item and from the GC. |
| client_stickers_prewarm.inc | Makes the models before anybody sees the gun. |
| client_stickers_shading_bake.inc | Bakes a placed sticker's shading for its spot. |
| client_stickers_shading_textures.inc | Each placed sticker's own shading picture. |
| client_stickers_spot_materials.inc | A material of its own for each sticker spot. |
| client_stickers_stock_sticker_models.inc | The sticker models the game makes itself: hides them and works out where each sat. |
| client_stickers_test_file.inc | The optional test file sticker_place.txt, read again when it changes. |
| client_stickers_texture_edges.inc | A see-through edge on sticker pictures so they do not smear. |
| client_stickers_texture_reload_watch.inc | Notices the game loading all textures again, and keeps room for it. |
| client_stickers_third_person.inc | Stickers on guns seen from outside. |
| client_stickers_wrap_worker.inc | The slow part of wrapping a sticker, off the game's thread. |
| client_texture_reload_room.h | Changing texture detail or screen size in a match must not fill the memory. |
| client_tidy_and_highlights.cpp | Two old CS:GO faults: the memory tidy-up that overran a small thread, and recordings read again at every step. |
| client_tidy_and_highlights.h | Two stock CS:GO faults. The rules and why are in tidy_and_highlight_rules.h. |
| client_winchance.cpp | "Your Team's Win Chance" at the end of a round, in parts. Also tells other features whether a round is live. |
| client_winchance.h | "Your Team's Win Chance": the graph on the round-end panel that shows how each kill, the bomb going down and the bomb being defused moved the round. |
| client_winchance_game_events.inc | Listens to the round. |
| client_winchance_install.inc | Finds the game's code, and the hook for a map change that others use. |
| client_winchance_round.inc | The sums and the message, with no game in them. |
| cloud_files.cpp | Answers Steam Cloud from the folder csgo_gc\cloud, so weapon shuffle lists can be saved. |
| cloud_files.h | Steam Cloud, answered locally (C2, 2026-09-11). |
| CMakeLists.txt | The build list: every .cpp, the test options, and the host's csgo_gc_mint library. A new .cpp must be added here, a new .inc must not. |
| composite_fix.cpp | Two things: stops the crash when a skin is thrown away while still waiting to be painted, and keeps finished skins for the next gun with the same look. |
| composite_fix.h | A copy made by build.bat. Edit the real one. |
| composite_mips.cpp | The sums that make a skin's smaller sizes, shared over several threads. |
| composite_mips.h | Mip chains for the game's weapon-skin composites. |
| config.cpp | Reads config.txt (all switches) and holds the fixed case odds table. |
| config.h | Stand-in for this test. |
| config.txt | The shipped switches, each with a note (see part 3). |
| crypto_warmup.cpp | Gets Windows' random numbers ready before anything else, which cures the 1 in 25 start that hung. |
| crypto_warmup.h | Windows crypto warmed up on the game's main thread before anything else. |
| cs2_items.cpp | Makes CS2-shaped guns work: extra item entries, gun data, the right price and buy counts, colours by pattern number. Windows and the Linux servers. |
| cs2_items.h | CS2 ports' item schema entries from a file of their own. |
| demo_timeline.cpp | Reads the kills, deaths and rounds out of a recording. |
| demo_timeline.h | KILLS, DEATHS AND ROUNDS ON THE REPLAY BAR. |
| error_note_rules.h | Stops one message being written twice. |
| fps_measure_rules.h | The counting and its rules. |
| freeze_load_gate.h | Tells a map load or screen change from a real freeze. |
| game_stats.cpp | Turns the host's match numbers into the message the stats screen reads. |
| game_stats.h | The in-game CS:GO Project Stats screen. |
| gc_client.cpp | The player's GC: takes every message from the game (HandleMessage) and answers. Also welcome, equip, stickers applied, item deleted, inventory read again. |
| gc_client.h | Stand-in for this test. |
| gc_client_caskets.cpp | The messages for putting items in and out of storage units. |
| gc_client_gifts.cpp | Gifts to other players in the match. |
| gc_client_mint.cpp | Asks the host for an item and takes the answer: cases, trade-ups, store, gifts, pass claims. |
| gc_client_names.cpp | The messages for adding and removing name tags. |
| gc_client_shared_looks.cpp | Passes sticker places, other players' looks and the menu charm on, so they are ready before they are seen. |
| gc_client_stats_screen.cpp | Asks the host for those numbers and answers the game. |
| gc_client_store.cpp | The in-game store's messages. |
| gc_client_unbox_and_craft.cpp | Opening a case and trade-up contracts: checked here, then asked of the host. |
| gc_client_waves.cpp | Sends all item changes of one action in one go, so the inventory does not blink empty. |
| gc_const.h | GC numbers that belong to no one game. |
| gc_const_csgo.h | CS:GO's own numbers: message ids, item limits, rank ids. |
| gc_duel.cpp | Honour duels asked for in the game, passed to the launcher. |
| gc_lfp.cpp | Looking to Play in the game, tied to the launcher's list. |
| gc_lfp.h | Looking to Play, see gc_lfp.cpp. |
| gc_link_rules.h | The rule for when a server's link is refused or closed after the player leaves. |
| gc_message.cpp | Reads and writes one GC message, protobuf or old plain layout. |
| gc_message.h | Reads and writes one GC message, protobuf or old plain layout. |
| gc_progress.cpp | XP, ratings, reports, commends and Case Watch, all through the launcher. |
| gc_server.cpp | The match server's GC: takes each player's equipped items, checks the host's signature, trims them to what the network can carry and passes sticker places and looks to the others. |
| gc_server.h | An item a client is showing the match, as its sticker sheet is checked against (ServerGC::PublishStickerSheet). |
| gc_shared.cpp | What the player's GC and the server's GC share: the worker thread, the two queues, the message names. |
| gc_shared.h | What the player's GC and the server's GC share: the worker thread, the two queues, the message names. |
| graffiti.cpp | Signs a player's spray so the server takes it. We have no graffiti items, this is only the signature. |
| graffiti.h | Signs a player's spray so the server takes it. |
| grenade_swap.cpp | A grenade let go is still thrown when the player swaps at once. Server side. |
| grenade_swap.h | A grenade let go and then swapped away from is still thrown. |
| held_map_rules.h | The rule for when a map is kept, and when it is let go. |
| hitreg_probe.cpp | TEST BUILD ONLY: writes down the game's own bullet marks for the hit registration test. |
| hitreg_probe.h | BOT HITREG TEST BUILD ONLY, the hitreg/FPS sweep). |
| hotspot_sampler.cpp | Writes to the log where the game spends a very long GC message. |
| hotspot_sampler.h | Where the game spends a long GC message. |
| inventory.cpp | The player's item list: add, equip, remove, "new" tags, StatTrak counts. Every item number comes from AllocateItem here. |
| inventory.h | The player's item list: add, equip, remove, "new" tags, StatTrak counts. |
| inventory_caskets.cpp | Storage units, and setting one attribute on an item. |
| inventory_file.cpp | Reads and writes inventory.txt and the small files beside it, and takes in what the launcher writes while the game runs. |
| inventory_internal.h | File names, item number ranges and small helpers for the inventory files only. |
| inventory_mint.cpp | Checks before a case or trade-up, uses up the old items, adds the item the host sent. Never makes one up. |
| inventory_names.cpp | Name tags on items. |
| inventory_operation.cpp | The pass block in inventory.txt, and the host's answer after a claim or a redeem. |
| inventory_placements.cpp | Sticker places kept with each item and made ready for the match. |
| inventory_stickers.cpp | Applying and scraping stickers on an item. |
| inventory_test_items.cpp | TEST BUILD ONLY: CS2 items from a list, and the Armory and pass without launcher or host. Empty in players' builds. |
| item_looks.h | The message that tells everybody what each player's equipped items look like. |
| item_schema.cpp | Reads items_game.txt and answers questions about items, skins, stickers and music kits. |
| item_schema.h | Reads items_game.txt and answers questions about items, skins, stickers and music kits. |
| item_schema_attributes.cpp | Reads and sets one attribute on an item. |
| item_schema_create_item.cpp | Fills in a new item, and a souvenir's stickers. |
| item_schema_cs2.cpp | Which gun model a skin is shown on, its colours by pattern number and its overlay. |
| item_schema_loot_lists.cpp | What each case and collection holds, what a trade-up can give, the rare specials. |
| keyvalue.cpp | Reads and writes Valve's text files (config.txt, inventory.txt, items_game.txt). |
| keyvalue.h | Reads and writes Valve's text files (config.txt, inventory.txt, items_game.txt). |
| leftover_server_rules.h | The rule for when it may do that, and when its facts go in the log. |
| main.cpp | Where our dll starts (InstallGC). Checks the launcher started the game, warms up Windows crypto, starts the pieces that must be there before the engine. |
| mint_bridge.cpp | The line to the player's launcher on this PC: we ask, it answers. The only way an item is ever made, also used for ratings, duels, stats and Looking to Play. |
| mint_bridge.h | The first bidirectional channel between the game GC and the launcher. |
| mint_platform_host.cpp | Printing and errors for the host's copy of the roll. |
| mint_platform_host.h | Installed once by the launcher so the shared roll library's diagnostics land in the host's own log. |
| mint_roll.cpp | THE roll: case, trade-up, red trade-up, gift, store, and the Armory and pass rewards. Runs on the host, not in the game. |
| mint_roll.h | The roll, as a library. |
| networking_client.cpp | The player's side of the link between the player's GC and the match server's GC: joins, tries again, keep-alives. |
| networking_client.h | What other files may use from networking_client.cpp, the player's side of the link between the game and the server. |
| networking_server.cpp | The match server's side of the link between the game and the server: joins, tries again, keep-alives, and limits for each player. |
| networking_server.h | What other files may use from networking_server.cpp, the match server's side of the link between the game and the server. |
| networking_shared.h | The message numbers both sides of the link between the game and the server use. |
| patch_jump_check.h | The one check that no jump of the game lands inside a spot we change. Skips addresses Windows fills in and our own earlier changes. |
| paused_frame_gate.h | The rule for when it does. |
| platform.h | The few things that differ between Windows and Linux, such as printing to the log. |
| platform_unix.cpp | Everything that is different on Linux, for the match servers: the log file, loading libraries and finding files. |
| platform_windows.cpp | Everything that is different on Windows: gc_log.txt, the console, error boxes and finding Steam. |
| profile.h | The marks that time our code. Empty in a normal build. |
| quick_memory_check.h | Asks "may this be read?" without waiting for Windows. |
| quick_table_look.h | A LOOK THROUGH THE GAME'S NETWORK TABLES WITHOUT ASKING WINDOWS, WITH THE OLD WAY AS THE WAY BACK. |
| quit_timer_rules.h | When the timer may start and end the game, and the wait with its limit. |
| random.cpp | The random numbers behind every roll, started from Windows' or Linux's own secure source. |
| random.h | The generator every roll in this tree draws from. |
| refund.cpp | Weapon refunds in the buy menu, and the server hooks many other features ride on. |
| refund.h | CS2-style weapon refund, implemented in-process next to the GC so it works on listen servers and offline play without a server plugin. |
| refund_button.inc | Tells each player what they can refund. |
| refund_buy_again.inc | A buy the game refused: refund first, then buy again. |
| refund_edict_list.inc | Finds the server's list of things without waiting for a map load. |
| refund_enemy_voice.inc | Both teams hear each other at half time and at the end. |
| refund_entity_handles.inc | The thing a handle names, and only that thing. |
| refund_game_events.inc | The one hook on the server's game events, and what it left to do each frame. |
| refund_game_state.inc | The round, the buy time and reading cvars. |
| refund_ground_pickup.inc | The buy menu's list of guns on the ground, and picking one up. |
| refund_install.inc | Finds everything and puts the hooks in. |
| refund_interfaces.inc | The server's interfaces, and turning places in its list into things and back. |
| refund_kick_queue.inc | Carries out kicks asked for by other threads. |
| refund_kill_icon.inc | Part of refund.cpp: The in-air kill icon Not built on its own: refund.cpp includes the parts in order, as one file, so they share their variables. |
| refund_memory.inc | Reading memory safely. |
| refund_netvars.inc | Finds the game's networked values. |
| refund_purchases.inc | What each player bought: guns, armour, kit, grenades. |
| refund_sdk.h | The few game layouts we need, taken from the public hl2sdk. |
| refund_server_access.inc | What other files use to reach the server. |
| refund_take_back.inc | The refund itself. |
| refund_team_items.inc | What the team already has, shown in the buy menu. |
| refund_user_messages.inc | The hook on messages to players: hides the drop message, lets silent reload choose who hears. |
| scope_size_rules.h | WHEN THE SNIPER SCOPE'S FRAME MAY BE PUT RIGHT. |
| server_stats.h | The counters behind the server's one-line summary in its log. |
| silent_reload.cpp | Hold R for a silent reload, in parts. Also carries the noise ring. |
| silent_reload.h | Stand-in for this test. |
| silent_reload_client_hook.inc | Game: the hook every sound goes through, so keep it cheap. |
| silent_reload_client_sound.inc | Game: whose sounds to turn down. |
| silent_reload_radar_noise.inc | The noise ring on the radar. A feature of its own that listens through the same hook. |
| silent_reload_server_hearing.inc | Server: who is sent the sounds. |
| silent_reload_server_watch.inc | Server: sees R held and makes the reload silent. |
| skin_quality.cpp | Player's own skins kept without loss and with sharper smaller sizes. Four changes in the material system. |
| skin_quality.h | Skin quality: the player's weapon-skin composites stored lossless and mip-mapped properly. docs/SKIN_QUALITY.md has the whole story; the short version:. |
| skin_refill.cpp | Puts the player's own skins back at once after a screen or texture change, instead of black for a second or two. |
| skin_refill.h | The player's own skins put back at once after a texture reload. |
| skin_refill_rules.h | The sums for that, with no game in them. |
| stdafx.h | The list of common headers built once for speed. |
| steam_hook.cpp | The bridge between the game and our GC. Puts our versions in front of Steam's, and Hk_SteamAPI_RunCallbacks runs every feature's Update once a picture: the list of what runs each picture is there. |
| steam_hook.h | The bridge between the game and our GC. Puts our versions in front of Steam's, and Hk_SteamAPI_RunCallbacks runs every feature's Update once a picture: the list of what runs each picture is there. |
| steam_hook_callbacks.inc | Steam's callbacks and answers, the real ones and the ones we make. |
| steam_hook_client_proxy.inc | ISteamClient, which hands out all our stand-ins. |
| steam_hook_coordinator_proxy.inc | ISteamGameCoordinator: the way every GC message comes in and goes out. |
| steam_hook_frame_watch.inc | Watches the time between pictures and writes long messages and stalls to gc_log.txt. |
| steam_hook_game_server_proxy.inc | ISteamGameServer, for the match servers. |
| steam_hook_matchmaking_proxies.inc | The server browser and lobby stand-ins, with the invites for Looking to Play. |
| steam_hook_user_proxy.inc | Part of steam_hook.cpp: ISteamUser Not built on its own: steam_hook.cpp includes the parts in order, as one file, so they share their variables. |
| steam_hook_user_stats_proxy.inc | ISteamUserStats, and stats Steam does not have for us. |
| steam_hook_utils_proxy.inc | ISteamUtils, with the answer to the file signature check. |
| sticker_placement.h | How one sticker's place is packed into an item attribute. |
| sticker_sheet.h | The exact sticker places sent to the rest of the match. |
| test_build_marks.h | The start line and fixed NOT-FOR-PLAYERS text of the two test builds of, paint log); empty in an ordinary build. |
| test_small_picture_paint.inc | TEST BUILD ONLY (CSGC_TEST_SMALL_PICTURE): one log line for every skin the game paints, to find the greenish small pictures. |
| tidy_and_highlight_rules.h | The rules for those two. |
| unusual_loot_lists.txt | The knives and gloves each case can give. |
| voucher.cpp | The host's signed list of what a player owns: made on the host, carried by the player, checked by the match server. |
| voucher.h | : for MatchIndex below. |

### cloud/cfg

| File | What it does |
| --- | --- |
| csgo_saved_item_shuffles.txt | An empty list of weapon shuffles, so the game finds the file it looks for. |

### docs

| File | What it does |
| --- | --- |
| GRENADE_SWAP.md | Grenade thrown while swapping. |
| LOD_BIAS.md | An idea for sharper skins in hand, never built. |
| SILENT_RELOAD.md | How the silent reload works. |
| SKIN_QUALITY.md | How skins are kept sharp. |

### examples

| File | What it does |
| --- | --- |
| config.txt | An example settings file, not the shipped one. |
| price_sheet.txt | The old CS:GO store price list from 2022, from the original project. |
| unusual_loot_lists.txt | The knives and gloves each case can give. |

### launcher

| File | What it does |
| --- | --- |
| CMakeLists.txt | Builds that starter. |
| launcher.rc | Microsoft Visual C++ generated resource script. |
| launcher_unix.cpp | The small starter program for Linux and Mac, from the original csgo_gc project. |
| launcher_win.cpp | The small starter program "CSGO Project.exe" that loads the game with our dll. Not our big launcher. |
| resource.h | The numbers for its icon. |

### steamworks

| File | What it does |
| --- | --- |
| CMakeLists.txt | The build list: every .cpp, the test options, and the host's csgo_gc_mint library. A new .cpp must be added here, a new .inc must not. |

### tools

| File | What it does |
| --- | --- |
| ack_atomicity_tests.cpp | The checks for that. |
| armour_refund_tests.cpp | The checks for that. |
| before_after.py | One before and after picture of the skin work. |
| build_so_32.sh | Builds the match servers' csgo_gc.so in Ubuntu. |
| case_odds_tests.cpp | The checks for that. |
| chacha_block.inc | A piece of random.cpp the test pulls out. |
| charm_place.example.txt | Example of the charm test file. |
| clean_exit_rules_tests.cpp | The clean exit rule. |
| composite_fix_emu_test.py | Runs the game's skin loop with our crash fix, outside the game. |
| composite_mips_compare.py | Puts the results side by side. |
| composite_mips_test.cpp | Times and measures our smaller skin sizes against the game's. |
| composite_mips_testimage.py | Makes the test picture for it. |
| crypto_warmup_test_dll.cpp | Plays Steam's part in that. |
| crypto_warmup_tests.cpp | Brings the hang back, and shows it gone. |
| demo_timeline_tests.cpp | The checks for that. |
| error_note_rules_tests.cpp | One fatal message, one note. |
| error_note_tier0_check.cpp | The early listener against the game's real tier0.dll. |
| find_composite_sites.py | Finds the three places skin_quality.cpp changes. |
| freeze_load_gate_tests.cpp | Loads are not freezes, freezes still are. |
| game_stats_sample.txt | A sample of the host's lines. |
| game_stats_tests.cpp | The checks for that. |
| gc_high_item_id.inc | The same, another piece. |
| gc_link_rules_tests.cpp | The link closes after leaving. |
| gc_write_ack_block.inc | A piece of inventory code the test pulls out by itself. Never edit. |
| get_rarity_weight.inc | The same: one look-up. |
| held_map_rules_tests.cpp | The kept map rule. |
| hold_file_open_test.py | Makes the next program that opens a file wait, for the stuck disk test of the quit timer. Test copy only. |
| join_parts.py | Puts a file kept in parts back into one piece. |
| keyvalue_platform_stub.cpp | Printing for that test. |
| keyvalue_stub_stdafx.h | Header stand-in for that test. |
| keyvalue_truncation_tests.cpp | The checks for that. |
| leftover_server_rules_tests.cpp | The left-over server rule. |
| make_cs_sans_font.py | Makes our text font for the game's screens. |
| operation_pack_tests.cpp | The checks for that. |
| paused_frame_gate_tests.cpp | Picture work while paused. |
| quit_timer_rules_tests.cpp | The quit timer on made-up times. |
| random_rarity.inc | A piece of code that test pulls out by itself. |
| rarity_table.inc | The same: the odds table. |
| run_ack_atomicity_tests.sh | Small inventory files are swapped whole, never cut short (Ubuntu only). |
| run_armour_refund_tests.sh | Armour and kit refunds. |
| run_case_odds_tests.sh | Runs that older copy. Use tools\run_case_odds_tests.sh. |
| run_crypto_warmup_tests.cmd | Builds and runs the hung start tests. |
| run_demo_timeline_tests.sh | The replay bar's marks. |
| run_game_stats_tests.sh | The stats screen's message (Ubuntu only). |
| run_keyvalue_truncation_tests.sh | A half written text file is refused. |
| run_new_tag_tests.sh | Reads the code: new skins can go in storage and trade-ups. |
| run_operation_pack_tests.sh | The pass page's numbers. |
| run_seed_prediction_tests.sh | Nobody can guess the next roll. |
| run_voucher_matcher_tests.sh | The quick matcher against the old one. |
| run_voucher_tests.sh | The signed item list. |
| run_wave_batch_tests.sh | One action, one message, removals first. |
| run_wave_discipline_tests.sh | Reads the code: every item change goes in a wave. |
| run_win_chance_tests.sh | The win chance graph. |
| scope_size_rules_tests.cpp | Tests for scope_size_rules.h. Build from the GC folder's tools folder with any C++17 compiler. |
| seed_prediction_tests.cpp | The checks for that. |
| skin_demo.py | The same on a real skin picture. |
| so_wave_batch.inc | A piece of code the test pulls out. |
| so_wave_class.inc | The same, the class. |
| so_wave_stub_protobuf.h | Stand-ins for the message types. |
| sticker_place.example.txt | Example of the sticker test file. |
| sticker_placement.py | Adds and reads the sticker place attributes in items_game.txt. |
| tidy_and_highlight_rules_tests.cpp | The two old CS:GO faults. |
| voucher_matcher_tests.cpp | The checks for that. |
| voucher_stub_stdafx.h | Header stand-in for both. |
| voucher_tests.cpp | The checks for that. |
| wave_batch_tests.cpp | The checks for that. |
| win_chance_tests.cpp | The checks for that. |

### tools/fps_measure_tests

| File | What it does |
| --- | --- |
| build.bat | Builds and runs. |
| fps_measure_tests.cpp | Desk tests for fps_measure_rules.h. |

### tools/gc_root

| File | What it does |
| --- | --- |
| CMakeLists.txt | The top level of the build: C++ version, the libraries, then this folder. |

### tools/memory_breakdown_tests

| File | What it does |
| --- | --- |
| build.bat | Copies the real files in, builds and runs. |
| client_error_note.cpp | A copy made by build.bat. Edit the real one. |
| client_error_note.h | A copy made by build.bat. Edit the real one. |
| client_memory_breakdown.h | A copy made by build.bat. Edit the real one. |
| composite_fix.h | A copy made by build.bat. Edit the real one. |
| config.h | Stand-in for this test. |
| error_note_rules.h | Stops one message being written twice. |
| memory_breakdown_tests.cpp | The crash report's memory line. |
| platform.h | Stand-in for this test. |
| stdafx.h | Stand-in for this test. |

### tools/model_error_repair_tests

| File | What it does |
| --- | --- |
| build.bat | Builds and runs. |
| model_error_repair_tests.cpp | The ERROR model repair. |

### tools/patch_jump_tests

| File | What it does |
| --- | --- |
| build.bat | Builds and runs. |
| patch_jump_tests.cpp | The check before a change, at every loading place and with planted jumps. Not run yet, Windows refused to start it on 29 Dec. |

### tools/queued_buffers_tests

| File | What it does |
| --- | --- |
| build.bat | Copies the real files in, builds and runs. |
| client_queued_buffers.cpp | Smaller drawing buffers, 32 MB given back. |
| client_queued_buffers.h | A copy made by build.bat. Edit the real one. |
| client_queued_buffers_place.h | A copy made by build.bat. Edit the real one. |
| config.h | Stand-in for this test. |
| platform.h | Stand-in for this test. |
| queued_buffers_tests.cpp | The smaller buffers against the real materialsystem.dll. |
| stdafx.h | Stand-in for this test. |

### tools/quick_memory_tests

| File | What it does |
| --- | --- |
| build.bat | Builds and runs the memory check test. |
| quick_memory_tests.cpp | The checks for that. |

### tools/skin_refill_tests

| File | What it does |
| --- | --- |
| build.bat | Builds and runs. |
| skin_refill_tests.cpp | The skin refill sums. |

### tools/sound_device_tests

| File | What it does |
| --- | --- |
| build.bat | Builds and runs. |
| sound_device_tests.cpp | Following the playback device. |

### tools/sound_shed_tests

| File | What it does |
| --- | --- |
| build.bat | Builds and runs. |
| sound_shed_tests.cpp | Sound memory given back. |

### tools/texture_reload_room_tests

| File | What it does |
| --- | --- |
| build.bat | Builds and runs. |
| texture_reload_room_tests.cpp | Room for a texture reload. |
