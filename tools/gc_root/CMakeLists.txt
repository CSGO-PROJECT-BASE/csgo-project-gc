# ---------------------------------------------------------------------------
# The top level of the GC project (added 26 Sep 2026).
#
# The GC folder (csgo-project\GC) is only the INNER source folder of
# the GC project. Its top level -- the file that sets the C++ version, the C
# runtime and fetches protobuf, crypto++ and funchook -- used to live at
# C:\CSGO Project\.dev\csgo_gc and never came across with it. Without it
# the GC folder cannot be built at all, and GC\build32 still points at the old
# A:\ drive.
#
# This file is that top level, kept INSIDE the GC folder so it moves with it.
# It is the same as the original one (the upstream csgo_gc top level of that
# time), with two additions:
#   - CSGC_SOURCE_DIR says where the GC folder is (default: two folders up)
#   - the libraries are taken from GC\build32\_deps when they are there, so
#     nothing is downloaded (build-game.bat passes those paths)
#
# Used by GC\build-game.bat (the game's csgc.dll and CSGO Project.exe,
# 32-bit Windows) and GC\tools\build_so_32.sh (the server's csgo_gc.so).
# ---------------------------------------------------------------------------
cmake_minimum_required(VERSION 3.20)

project(csgo_gc_root C CXX)

set(CMAKE_CXX_STANDARD 17)

set(CSGC_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH
    "The GC folder (the one holding mint_roll.h)")
get_filename_component(CSGC_SOURCE_DIR "${CSGC_SOURCE_DIR}" ABSOLUTE)

if (NOT EXISTS "${CSGC_SOURCE_DIR}/mint_roll.h" OR NOT EXISTS "${CSGC_SOURCE_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "\nThe GC folder was not found at:\n    ${CSGC_SOURCE_DIR}\n"
        "It must contain mint_roll.h and CMakeLists.txt.\n")
endif()

if (CMAKE_SIZEOF_VOID_P EQUAL 4)
    set(IS_32BIT ON)
endif()

if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
    if (IS_32BIT)
        set(GC_LIB_DIR ".")
        set(GC_EXE_SUFFIX "_linux")
    else()
        set(GC_LIB_DIR "linux64")
        set(GC_LIB_SUFFIX "_client")
        set(GC_EXE_SUFFIX "_linux64")
    endif()
elseif (CMAKE_SYSTEM_NAME STREQUAL "Windows")
    if (IS_32BIT)
        set(GC_LIB_DIR ".")
    else()
        set(GC_LIB_DIR "x64")
        set(GC_EXE_SUFFIX "_win64")
    endif()
else()
    message(FATAL_ERROR "Unsupported system ${CMAKE_SYSTEM_NAME}")
endif()

if (MSVC)
    # The game dll uses the STATIC C runtime (/MT), as it always has. The
    # launcher's mint library is the one built with /MD, by its own top level
    # (launcher\tools\gc_mint_root).
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    # Whole program optimisation for Release builds (17 Dec 2026): /GL on the
    # compiler and /LTCG on the linker, so the optimiser sees csgc.dll and
    # CSGO Project.exe as one program and can inline across files. Only
    # the Windows game build gets it; the Linux server's csgo_gc.so is built
    # as before. Configure with -DCSGC_LTCG=ON to try it again (see below).
    # The files with hand-written assembly hooks are left out of it (the GC
    # folder's CMakeLists.txt, by its warning settings), and crypto++ too.
    #
    # OFF since 18 Dec 2026. With LTCG on, the game ran out of its 4 GB while
    # filming a frag movie: its own memory climbed from 0.65 GB to 2.9 GB in
    # three and a half minutes and it crashed (17 Dec, 23:45). The same film
    # with LTCG off stayed flat at about 1.7 GB and finished. Which file LTCG
    # breaks is not known yet, so it stays off until that is found.
    option(CSGC_LTCG "Release builds use whole program optimisation (LTCG)" OFF)
    if (CSGC_LTCG)
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
        message(STATUS "csgo_gc: Release builds use whole program optimisation (LTCG)")
    endif()
else()
    add_compile_options(-fpic -fvisibility=hidden)
    if (NOT APPLE AND NOT MINGW)
        add_link_options(-Wl,--no-undefined -z noexecstack)
    endif()
    if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
        # The C++ runtime linked in, as the shipping csgo_gc.so always had it
        # (24 Oct 2026). Linked against the system's libstdc++.so instead,
        # srcds aborted at start-up (free(): a pointer from another
        # allocator): the engine exports its own operator new/delete.
        add_link_options(-static-libstdc++ -static-libgcc)
    endif()
endif()

add_subdirectory("${CSGC_SOURCE_DIR}" csgo_gc)
if (EXISTS "${CSGC_SOURCE_DIR}/launcher/CMakeLists.txt")
    add_subdirectory("${CSGC_SOURCE_DIR}/launcher" launcher)
endif()
add_subdirectory("${CSGC_SOURCE_DIR}/steamworks" steamworks)

include(FetchContent)
set(FETCHCONTENT_QUIET FALSE)

# --- protobuf-lite 3.21: the version csgo_gc\protobufs was generated with ---
option(protobuf_INSTALL "Install protobuf binaries and files" OFF)
option(protobuf_BUILD_TESTS "Build tests" OFF)
option(protobuf_BUILD_PROTOC_BINARIES "Build libprotoc and protoc compiler" OFF)
option(protobuf_BUILD_SHARED_LIBS "Build Shared Libraries" OFF)
option(protobuf_WITH_ZLIB "Build with zlib support" OFF)

FetchContent_Declare(protobuf
    GIT_REPOSITORY https://github.com/protocolbuffers/protobuf
    GIT_TAG 2798a968c330de223b711e4fe504800280f333fb
    GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(protobuf)

# --- crypto++ ------------------------------------------------------------
# crypto++ and funchook are held at one version (20 Dec 2026), the ones in the
# last server file, so a later build cannot quietly get newer code. Not
# GIT_SHALLOW: that only finds the newest version.
option(CRYPTOPP_BUILD_TESTING "Build library tests" OFF)
option(CRYPTOPP_INSTALL "Generate the install target for this project." OFF)

FetchContent_Declare(cryptopp-cmake
    GIT_REPOSITORY https://github.com/abdes/cryptopp-cmake
    GIT_TAG 0046886cc646e3dd225988054b16051d1f2f2d3e)
FetchContent_MakeAvailable(cryptopp-cmake)

if (MSVC)
    target_compile_definitions(cryptopp PRIVATE _SILENCE_STDEXT_ARR_ITERS_DEPRECATION_WARNING)
    # crypto++ keeps a normal build: it has hand-written x86 assembly of its
    # own, and it only signs and checks vouchers, which is not per-frame work.
    set_property(TARGET cryptopp PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE OFF)
endif()

# --- funchook (and distorm, which it fetches itself) ---------------------
option(FUNCHOOK_BUILD_SHARED "build shared library" OFF)
option(FUNCHOOK_BUILD_TESTS "Build tests" OFF)
option(FUNCHOOK_INSTALL "Install Funchook" OFF)

FetchContent_Declare(funchook
    GIT_REPOSITORY https://github.com/kubo/funchook
    GIT_TAG b4991704add411ecbc492dae020f375124d51f45)
FetchContent_MakeAvailable(funchook)

message(STATUS "GC source folder: ${CSGC_SOURCE_DIR}")
