project(csgo_gc)

# G3: build stamp — git short hash of this tree, printed at InstallGC so a
# player's gc_log identifies the exact source state (refreshes on reconfigure).
execute_process(
    COMMAND git rev-parse --short HEAD
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    OUTPUT_VARIABLE CS_GC_GIT_HASH
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET)
if(NOT CS_GC_GIT_HASH)
    set(CS_GC_GIT_HASH "unversioned")
endif()
execute_process(
    COMMAND git status --porcelain
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    OUTPUT_VARIABLE CS_GC_GIT_DIRTY
    ERROR_QUIET)
if(CS_GC_GIT_DIRTY)
    set(CS_GC_GIT_HASH "${CS_GC_GIT_HASH}+")
endif()
# 20 Dec 2026: the server file says which source package it was made from, so an old one is
# noticed before it is sent (tools/build_so_32.sh gives this, "Check the returned server GC file.bat" reads it)
if(CS_GC_PACKAGE)
    set(CS_GC_GIT_HASH "package-${CS_GC_PACKAGE}")
endif()
message(STATUS "csgo_gc build stamp: ${CS_GC_GIT_HASH}")

add_library(csgo_gc SHARED
    # One feature per file (19 Dec 2026): client_stickers, refund and
    # steam_hook keep theirs in <name>_<feature>.inc, pulled in by <name>.cpp and not listed here.
    appid.cpp
    case_opening.cpp
    cloud_files.cpp
    config.cpp
    # The in-game CS:GO Project Stats screen (4 Oct 2026): turns the
    # host's match analysis into the message the game's stats screen reads.
    game_stats.cpp
    gc_client.cpp
    gc_client_unbox_and_craft.cpp
    gc_client_store.cpp
    gc_client_shared_looks.cpp
    gc_client_waves.cpp
    gc_client_gifts.cpp
    gc_client_stats_screen.cpp
    gc_client_names.cpp
    gc_client_caskets.cpp
    gc_client_mint.cpp
    gc_message.cpp
    gc_server.cpp
    gc_shared.cpp
    graffiti.cpp
    inventory.cpp
    inventory_file.cpp
    inventory_placements.cpp
    inventory_operation.cpp
    inventory_mint.cpp
    inventory_stickers.cpp
    inventory_names.cpp
    inventory_caskets.cpp
    inventory_test_items.cpp
    item_schema.cpp
    item_schema_attributes.cpp
    item_schema_loot_lists.cpp
    item_schema_create_item.cpp
    item_schema_cs2.cpp
    keyvalue.cpp
    crypto_warmup.cpp
    main.cpp
    mint_bridge.cpp
    mint_roll.cpp
    random.cpp
    networking_client.cpp
    networking_server.cpp
    steam_hook.cpp
    voucher.cpp
    # The skin texture thread crash guard (restored 27 Sep 2026). Does real
    # work only in the 32-bit Windows game build; everywhere else, including
    # the Linux server .so, it compiles to an empty CompositeFix::Update(),
    # which steam_hook.cpp calls every frame.
    composite_fix.cpp
    # The round-end "Your Team's Win Chance" graph (4 Oct 2026). Real work
    # only in the 32-bit Windows game; an empty ClientWinChance::Update()
    # everywhere else.
    client_winchance.cpp
    # XP, ratings, reports, commends and Case Watch (2 Nov 2026):
    # gc_progress.cpp is the GC worker's half (every platform builds it, the
    # server never calls it); client_progress.cpp the game thread's half, real
    # work only in the 32-bit Windows game.
    gc_progress.cpp
    client_progress.cpp
    # Kills, deaths and rounds on the replay bar (11 Dec 2026): reads the
    # recording being played. Plain C++, so it builds everywhere; only
    # client_progress.cpp in the 32-bit Windows game uses it.
    demo_timeline.cpp
    # Looking to Play in the game, linked to the launcher's list (2 Nov 2026).
    gc_lfp.cpp
    gc_duel.cpp
    # The stats screen's body picture in blue and its weapon graph scaled to
    # the best weapon (4 Oct 2026). 32-bit Windows game only; empty elsewhere.
    client_stats_look.cpp
    # Free sticker placement (from 13 Oct 2026): placed stickers in first and
    # third person, the apply view and the generated sticker models. Real
    # work only in the 32-bit Windows game, for everyone (placements are
    # stored on items); an empty ClientStickers::Update() everywhere else.
    client_stickers.cpp
    # The in-game inventory's "Newest" sort ranked by acquisition time, so it
    # lists items in the launcher's order (20 Oct 2026). 32-bit Windows game
    # only; the table it is fed compiles everywhere, the hook to nothing.
    client_inventory_order.cpp
    # Where the game spends a long GC message: a small sampler that writes
    # the busiest spots in client.dll to gc_log.txt (14 Nov 2026, the black
    # screen with big inventories). 32-bit Windows game only; empty elsewhere.
    hotspot_sampler.cpp
    # Item lookups in the game's SO cache from an index instead of a walk over
    # every item (14 Nov 2026): the fix for the long black screen with big
    # inventories. 32-bit Windows game only; empty elsewhere.
    client_so_index.cpp
    # Five settings the game saves to config.cfg but refuses to read back
    # ("Unknown command" in the console at every start) are no longer saved
    # (14 Nov 2026). 32-bit Windows game only; empty elsewhere.
    client_console_tidy.cpp
    # The game's own fatal error message ("Engine Error") written to
    # cs_engine_error.txt for the launcher's crash report (19 Nov 2026).
    # 32-bit Windows game only; empty elsewhere.
    client_error_note.cpp
    # The game's model cache and sound cache held to model_cache_mb and
    # sound_cache_mb (2 Dec 2026). 32-bit Windows game only; empty elsewhere.
    client_cache_limits.cpp
    # The multi-core renderer's four drawing buffers set aside smaller
    # ("queued_buffers_mb", 20 Dec 2026). 32-bit Windows game only; empty elsewhere.
    client_queued_buffers.cpp
    # Test only, off unless "memory_map" "1": a map of what fills the game's
    # memory, with who asked for each big block (2 Dec 2026).
    client_memory_map.cpp
    # Test only: the FPS benchmark, started by its own config with "cs_bench 1"
    # (2 Dec 2026). 32-bit Windows game only; empty elsewhere.
    client_frame_bench.cpp
    # The game's main thread kept on the fastest cores ("fast_cores", 2 Dec 2026).
    # 32-bit Windows game only; empty elsewhere.
    client_fast_cores.cpp
    # The game's sound follows the Windows playback device ("sound_device_follow", 22 Dec 2026).
    client_sound_device.cpp
    # The player's own skins put back after a texture reload (two materialsystem.dll
    # changes, 32-bit Windows game only, an empty SkinRefill::Update() elsewhere).
    skin_refill.cpp
    # The game's AngleQuaternion and AngleMatrix with faster sines and cosines
    # ("fast_sincos", 3 Dec 2026). 32-bit Windows game only; empty elsewhere.
    client_fast_sincos.cpp
    # The player-ID trace (C_CSPlayer::UpdateIDTarget) run at most
    # "playerid_hz" times a second instead of every frame (24 Oct 2026).
    # 32-bit Windows game only; an empty ClientPlayerId::Update() elsewhere.
    client_playerid.cpp
    # The custom operation (3 Nov 2026): client.dll's active-season answer
    # (GameTypesAPI.GetActiveSeasionIndexValue, a constant -1) set to the season
    # inventory.txt's cs_operation block switches on. The state compiles
    # everywhere; the client.dll change is 32-bit Windows game only.
    client_operation.cpp
    # Other players' skins and sticker materials made before anyone sees
    # them, from the looks the server passes on (item_looks.h; 24 Oct 2026).
    # 32-bit Windows game only; empty ClientItemPrewarm functions elsewhere.
    client_item_prewarm.cpp
    # Skin quality (31 Oct 2026, docs/SKIN_QUALITY.md): the player's skin
    # composites stored lossless and mip-mapped with a Kaiser filter.
    # composite_mips.cpp is the filter, pure C++ (also built and timed by
    # tools/composite_mips_test.cpp); skin_quality.cpp the four materialsystem
    # patches, 32-bit Windows game only, an empty SkinQuality::Update() elsewhere.
    composite_mips.cpp
    skin_quality.cpp
    # The freeze watch (5 Dec 2026): a small dump in csgo_gc/freezes/ when the
    # game draws no frame for freeze_dump_seconds. 32-bit Windows game only;
    # empty functions elsewhere.
    client_freeze_watch.cpp
    client_movie_layers.cpp
    client_film_smoothing.cpp
    client_paused_frames.cpp
    # The clean exit (21 Dec 2026, client_clean_exit.h): quitting ends the game
    # before the stock material system tidy-up. Windows game only; empty elsewhere.
    client_clean_exit.cpp
    # The quit timer (29 Dec 2026, client_quit_timer.h): a quit that hangs in
    # the stock shut down is ended once every file is written. Windows game
    # only; empty elsewhere.
    client_quit_timer.cpp
    # This PC's own server stopped at the menu after a refused load (25 Dec
    # 2026, client_leftover_server.h). Windows game only; empty elsewhere.
    client_leftover_server.cpp
    client_held_map.cpp
    # Two stock faults (22 Dec 2026, client_tidy_and_highlights.h): tier0's
    # tidy-up on the main thread only, the recording highlight scan once per
    # playback. Windows game only; empty elsewhere.
    client_tidy_and_highlights.cpp
    # The CS2 ports' item schema entries from csgo/scripts/items/items_game_cs2.txt,
    # merged into the game's schema as client.dll / server.dll load (26 Oct 2026),
    # so items_game.txt is untouched while they are tested. cs2_items.h.
    # 32-bit Windows game only; an empty Cs2Items::Install() elsewhere.
    cs2_items.cpp)

if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
    target_sources(csgo_gc PRIVATE platform_windows.cpp)
else()
    target_sources(csgo_gc PRIVATE platform_unix.cpp)
endif()

# CS2-style weapon refund. It lives on the SERVER side -- it hooks the server
# library's ClientCommand and walks its send tables -- so it has to be in
# whichever binary the server loads: csgc.dll on a Windows listen server
# (offline / with bots), csgo_gc.so on the Linux dedicated server (online).
# Being Windows-only was why refunds worked offline and vanished online.
if (NOT APPLE)
    target_sources(csgo_gc PRIVATE refund.cpp)
    # CS2-style silent reload (11 Dec 2026): the server half rides on the
    # refund's interfaces (hold R, longer reload, who is sent its sounds);
    # the client half, in the Windows game only, makes those sounds quieter.
    # silent_reload.h, docs/SILENT_RELOAD.md.
    target_sources(csgo_gc PRIVATE silent_reload.cpp)
    # A grenade let go is still thrown when swapped away from at once (13 Dec
    # 2026): hooks the grenades' Holster on the server. grenade_swap.h,
    # docs/GRENADE_SWAP.md.
    target_sources(csgo_gc PRIVATE grenade_swap.cpp)
endif()

target_precompile_headers(csgo_gc PRIVATE stdafx.h)

set_target_properties(csgo_gc PROPERTIES PREFIX "")

# The Windows game coordinator is built as csgc.dll (29 Sep 2026; it was
# csgo_gc.dll). The target keeps the name csgo_gc, so build scripts that ask
# for "--target csgo_gc" are unchanged. The Linux server library stays
# csgo_gc.so, because the servers' srcds loads it by that name.
if (WIN32)
    set_target_properties(csgo_gc PROPERTIES OUTPUT_NAME "csgc")
endif()

target_compile_definitions(csgo_gc PRIVATE CS_GC_BUILD_STAMP="${CS_GC_GIT_HASH}")

# Sticker placement TEST build (13 Oct 2026): puts placements from
# csgo_gc/sticker_items.txt on items as they load (inventory.cpp). OFF for
# every build players get; build-game-stickertest.bat turns it on.
option(CSGC_STICKER_TEST_ITEMS "Local test: sticker placements from csgo_gc/sticker_items.txt" OFF)
if (CSGC_STICKER_TEST_ITEMS)
    target_compile_definitions(csgo_gc PRIVATE CSGC_STICKER_TEST_ITEMS=1)
endif()

# CS2 ports TEST build (26 Oct 2026): items listed in csgo_gc/cs2_test_items.txt
# are shown to the game as a CS2 port (def + paint kit) as the inventory loads,
# and written back unchanged (inventory.cpp). OFF for every build players get;
# build-game-cs2test.bat turns it on.
option(CSGC_CS2_TEST_ITEMS "Local test: owned items shown as CS2 ports from csgo_gc/cs2_test_items.txt" OFF)
if (CSGC_CS2_TEST_ITEMS)
    target_compile_definitions(csgo_gc PRIVATE CSGC_CS2_TEST_ITEMS=1)
endif()

# PROFILING build (20 Oct 2026, the hitreg/FPS sweep): Tracy zones in csgc.dll
# (profile.h; zone names in launcher docs/PERF_SWEEP.md). OFF for every build
# players get; build-game-tracy.bat turns it on. On-demand (nothing is
# collected until the Tracy viewer connects), localhost only, no sampling, no
# system tracing and no crash handler of its own (the game's and our SEH
# probes stay as they are). Delayed init: the profiler starts on the first
# zone, from the frame pump, not inside DllMain.
option(CSGC_TRACY "Profiling build: Tracy zones in csgc.dll (never give to players)" OFF)
if (CSGC_TRACY)
    include(FetchContent)
    set(TRACY_ENABLE ON CACHE BOOL "" FORCE)
    set(TRACY_STATIC ON CACHE BOOL "" FORCE)
    set(TRACY_ON_DEMAND ON CACHE BOOL "" FORCE)
    set(TRACY_DELAYED_INIT ON CACHE BOOL "" FORCE)
    set(TRACY_NO_SAMPLING ON CACHE BOOL "" FORCE)
    set(TRACY_NO_SYSTEM_TRACING ON CACHE BOOL "" FORCE)
    set(TRACY_NO_CONTEXT_SWITCH ON CACHE BOOL "" FORCE)
    set(TRACY_NO_CRASH_HANDLER ON CACHE BOOL "" FORCE)
    set(TRACY_NO_FRAME_IMAGE ON CACHE BOOL "" FORCE)
    set(TRACY_NO_VSYNC_CAPTURE ON CACHE BOOL "" FORCE)
    set(TRACY_ONLY_LOCALHOST ON CACHE BOOL "" FORCE)
    set(TRACY_NO_BROADCAST ON CACHE BOOL "" FORCE)
    FetchContent_Declare(tracy
        GIT_REPOSITORY https://github.com/wolfpld/tracy.git
        GIT_TAG v0.11.1
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(tracy)
    if (MSVC AND CMAKE_MSVC_RUNTIME_LIBRARY)
        # the same static C runtime (/MT) the game dll is built with
        set_target_properties(TracyClient PROPERTIES MSVC_RUNTIME_LIBRARY "${CMAKE_MSVC_RUNTIME_LIBRARY}")
    endif()
    set_target_properties(TracyClient PROPERTIES POSITION_INDEPENDENT_CODE ON)
    target_link_libraries(csgo_gc PRIVATE TracyClient)
    target_compile_definitions(csgo_gc PRIVATE CSGC_TRACY=1)
    message(STATUS "csgo_gc: PROFILING BUILD (Tracy) - not for players")
endif()

# Bot hitreg TEST build (20 Oct 2026): hitreg_probe.cpp logs the client's own
# bullet impact markers (sv_showimpacts 1/2) to csgo_gc/hitreg_probe.tsv when
# config.txt says "hitreg_probe" "1". OFF for every build players get;
# build-game-hitreg-probe.bat turns it on.
option(CSGC_HITREG_PROBE "Test build: client impact markers to csgo_gc/hitreg_probe.tsv (bot hitreg test only)" OFF)
if (CSGC_HITREG_PROBE)
    target_sources(csgo_gc PRIVATE hitreg_probe.cpp)
    target_compile_definitions(csgo_gc PRIVATE CSGC_HITREG_PROBE=1)
    message(STATUS "csgo_gc: HITREG PROBE TEST BUILD - not for players")
endif()

# How the game runs on the player's PC (client_fps_measure.h, 22 Dec 2026). This one IS for players,
# but stays OFF until it has been reviewed and game tested, so a build made before then is unchanged.
# TO DO before the release that carries it: change OFF to ON here (a cached build folder keeps the old
# answer: configure with -DCSGC_FPS_MEASURE=ON or a fresh folder).
option(CSGC_FPS_MEASURE "Count how the game runs for the launcher, when the player shares it" OFF)
if (CSGC_FPS_MEASURE)
    target_sources(csgo_gc PRIVATE client_fps_measure.cpp)
    target_compile_definitions(csgo_gc PRIVATE CSGC_FPS_MEASURE=1)
endif()

# FPS settings TEST build (20 Dec 2026): adds client_panorama_fps.cpp, which makes about 30 of
# the game's hidden threading and HUD settings usable in the console so the FPS benchmark can try
# them one at a time. OFF for every build players get: players must not have those settings.
option(CSGC_FPS_TEST "Test build: hidden FPS settings usable in the console (never give to players)" OFF)
if (CSGC_FPS_TEST)
    target_sources(csgo_gc PRIVATE client_panorama_fps.cpp)
    target_compile_definitions(csgo_gc PRIVATE CSGC_FPS_TEST=1)
    message(STATUS "csgo_gc: FPS SETTINGS TEST BUILD - not for players")
endif()

# Two TEST builds (29 Dec 2026, test_build_marks.h): closing held for 90 s, and one log line for
# every skin the game paints. OFF for every build players get. Each needs a build folder of its own
# with TEST-ONLY in its name, so an ordinary build folder can never carry one.
option(CSGC_TEST_QUIT_HOLD "Test build: closing the game is held for 90 s (never give to players)" OFF)
option(CSGC_TEST_SMALL_PICTURE "Test build: logs every skin paint (never give to players)" OFF)
foreach (CSGC_TEST_PART CSGC_TEST_QUIT_HOLD CSGC_TEST_SMALL_PICTURE)
    if (${CSGC_TEST_PART})
        if (NOT CMAKE_BINARY_DIR MATCHES "TEST-ONLY")
            message(FATAL_ERROR "csgo_gc: ${CSGC_TEST_PART} needs a build folder with TEST-ONLY in its name")
        endif()
        target_compile_definitions(csgo_gc PRIVATE ${CSGC_TEST_PART}=1)
        message(STATUS "csgo_gc: ${CSGC_TEST_PART} TEST BUILD - not for players")
    endif()
endforeach()

if (MSVC)
    target_compile_options(csgo_gc PRIVATE /W4 /wd4244)
    target_compile_definitions(csgo_gc PRIVATE _CRT_SECURE_NO_WARNINGS)
    # Whole program optimisation (LTCG, tools/gc_root, 17 Dec 2026) is left
    # OFF for the files whose hooks are hand-written assembly (naked thunks and
    # __asm blocks that call our own functions by name or rely on exact
    # register use). Under LTCG the 32-bit compiler may give a function a
    # private calling convention when it thinks it sees every caller, and it
    # cannot see a call written in assembly. These files are built exactly as
    # before; everything else in csgc.dll gets LTCG.
    if (CSGC_LTCG)
        set_source_files_properties(
            client_cache_limits.cpp
            client_fast_sincos.cpp
            client_inventory_order.cpp
            client_item_prewarm.cpp
            client_playerid.cpp
            client_stats_look.cpp
            client_stickers.cpp
            composite_fix.cpp
            cs2_items.cpp
            skin_quality.cpp
            PROPERTIES COMPILE_OPTIONS "/GL-" SKIP_PRECOMPILE_HEADERS ON)
    endif()
else()
    target_compile_options(csgo_gc PRIVATE -Wall -Wextra)
endif()

# The sniper scope's frame kept as big as the screen (26 Dec 2026). The test option, off, adds a part that
# sets the frame wrong on purpose and writes every change of it to the log. NEVER in a build for players.
target_sources(csgo_gc PRIVATE client_scope_size.cpp)

# The first shot's effects made ready when the map has loaded (30 Dec 2026). Switch first_shot_ready, off.
target_sources(csgo_gc PRIVATE client_first_shot_ready.cpp)
option(CSGC_SCOPE_SIZE_TEST "TEST ONLY: set the scope's frame wrong on purpose" OFF)
if (CSGC_SCOPE_SIZE_TEST)
    target_sources(csgo_gc PRIVATE client_test_scope_size.cpp)
    target_compile_definitions(csgo_gc PRIVATE CSGC_SCOPE_SIZE_TEST=1)
endif()

# The generated protobuf files. In the full repo layout they sit next to this
# folder (../protobufs); in the copy on the desktop they sit inside it
# (./protobufs). Use whichever is there, so both layouts configure.
if (EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../protobufs/base_gcmessages.pb.cc")
    set(CSGC_PROTOBUF_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../protobufs")
else()
    set(CSGC_PROTOBUF_DIR "${CMAKE_CURRENT_SOURCE_DIR}/protobufs")
endif()

file(GLOB PROTOBUFS ${CSGC_PROTOBUF_DIR}/*.cc)
target_include_directories(csgo_gc PRIVATE ${CSGC_PROTOBUF_DIR})
target_sources(csgo_gc PRIVATE ${PROTOBUFS})
source_group("Protobufs" FILES ${PROTOBUFS})

target_link_libraries(csgo_gc PRIVATE
    cryptopp
    funchook-static
    libprotobuf-lite
    steam_api)

# The mint bridge is a loopback socket to the player's launcher, and random.cpp
# seeds ChaCha20 from BCryptGenRandom. Both are system libraries on Windows;
# elsewhere the socket API and getrandom(2) are in libc.
if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
    target_link_libraries(csgo_gc PRIVATE ws2_32 bcrypt)
endif()

# ---------------------------------------------------------------------------
# The HOST's copy of the roll.
#
# csgo_gc_mint is the same translation units, built as a static library the
# community host's launcher (CsgoProjectAdminLauncher) links. It is what
# makes "the host mints" true without a second implementation of the odds --
# case_opening.cpp and item_schema.cpp are compiled once, from this tree, into
# both binaries.
#
# CS_ADMIN_BUILD is what turns on the admin whitelist multiplier
# (HostAdminRarityMultiplier). It is defined HERE and never in csgo_gc itself,
# so the game DLL cannot contain the branch at all.
#
# Built only when this project is configured with -DCSGC_BUILD_MINT_LIB=ON,
# because it needs the same protobuf-lite the DLL does. The launcher's own
# CMakeLists adds this directory when it can find protobuf; see the
# CS_HAVE_GC_MINT block there.
# ---------------------------------------------------------------------------
option(CSGC_BUILD_MINT_LIB "Build the host-side mint library (static, links into the launcher)" OFF)

if (CSGC_BUILD_MINT_LIB)
    add_library(csgo_gc_mint STATIC
        case_opening.cpp
        config.cpp
        item_schema.cpp
        item_schema_attributes.cpp
        item_schema_loot_lists.cpp
        item_schema_create_item.cpp
        item_schema_cs2.cpp
        keyvalue.cpp
        mint_roll.cpp
        random.cpp
        voucher.cpp)

    # NOT platform_windows.cpp: that one logs to the CS:GO console and to
    # csgo_gc/gc_log.txt relative to the working directory, and it makes
    # Platform::Error terminate the process. Neither is right for a host that
    # is serving other players. See mint_platform_host.cpp.
    target_sources(csgo_gc_mint PRIVATE mint_platform_host.cpp)

    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(csgo_gc_mint PRIVATE bcrypt)
    endif()

    target_sources(csgo_gc_mint PRIVATE ${PROTOBUFS})
    target_include_directories(csgo_gc_mint PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CSGC_PROTOBUF_DIR})
    target_precompile_headers(csgo_gc_mint PRIVATE stdafx.h)
    target_compile_definitions(csgo_gc_mint PUBLIC CS_ADMIN_BUILD=1)
    target_compile_definitions(csgo_gc_mint PRIVATE CS_GC_BUILD_STAMP="${CS_GC_GIT_HASH}")
    target_link_libraries(csgo_gc_mint PUBLIC libprotobuf-lite)

    if (MSVC)
        target_compile_definitions(csgo_gc_mint PRIVATE _CRT_SECURE_NO_WARNINGS)
    endif()
endif()

# apple message box
if (APPLE)
    target_link_libraries(csgo_gc PRIVATE "-framework Foundation")
endif()

if (OUTDIR)
    add_custom_command(TARGET csgo_gc POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy
        $<TARGET_FILE:csgo_gc>
        ${OUTDIR}/csgo_gc/${GC_LIB_DIR}/$<TARGET_FILE_NAME:csgo_gc>)
endif()
