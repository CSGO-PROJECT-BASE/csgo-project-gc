#!/bin/sh
# Builds and runs tools/game_stats_tests.cpp against the real game_stats.cpp.
# Run from the GC folder:   sh tools/run_game_stats_tests.sh
#
# It needs the protobuf source the game build already downloaded
# (build32/_deps/protobuf-src). The first run builds the parts of protobuf it
# needs into OUT (a few minutes); later runs reuse them.
set -e
GC="$(cd "$(dirname "$0")/.." && pwd)"
PB="$GC/build32/_deps/protobuf-src/src"
OUT="${OUT:-${TMPDIR:-/tmp}/cs_game_stats_tests}"
mkdir -p "$OUT"
# The GC folder's path can have spaces in it, which the compiler flags below
# cannot carry, so everything is reached through a link without any.
ln -sfn "$GC" "$OUT/gc"
GC="$OUT/gc"
PB="$GC/build32/_deps/protobuf-src/src"
FLAGS="-std=c++17 -w -O0 -pthread -DHAVE_PTHREAD -I$GC -I$GC/protobufs -I$PB -I$GC/steamworks/sdk/public"

LITE="any_lite arena arenastring arenaz_sampler extension_set generated_enum_util generated_message_tctable_lite
generated_message_util implicit_weak_message inlined_string_field io/coded_stream io/strtod io/zero_copy_stream
io/zero_copy_stream_impl io/zero_copy_stream_impl_lite map message_lite parse_context repeated_field
repeated_ptr_field stubs/bytestream stubs/common stubs/int128 stubs/status stubs/statusor stubs/stringpiece
stubs/stringprintf stubs/structurally_valid stubs/strutil stubs/time wire_format_lite"

OBJECTS=""
for name in $LITE; do
    object="$OUT/pb_$(echo "$name" | tr '/' '_').o"
    [ -f "$object" ] || g++ $FLAGS -c "$PB/google/protobuf/$name.cc" -o "$object"
    OBJECTS="$OBJECTS $object"
done
for name in cstrike15_gcmessages engine_gcmessages steammessages; do
    object="$OUT/msg_$name.o"
    [ -f "$object" ] && [ "$object" -nt "$GC/protobufs/$name.pb.cc" ] || g++ $FLAGS -c "$GC/protobufs/$name.pb.cc" -o "$object"
    OBJECTS="$OBJECTS $object"
done
g++ $FLAGS -c "$GC/game_stats.cpp" -o "$OUT/game_stats.o"
g++ $FLAGS -c "$GC/tools/game_stats_tests.cpp" -o "$OUT/game_stats_tests.o"
g++ -pthread "$OUT/game_stats_tests.o" "$OUT/game_stats.o" $OBJECTS -o "$OUT/game_stats_tests"
cd "$GC" && "$OUT/game_stats_tests" tools/game_stats_sample.txt
