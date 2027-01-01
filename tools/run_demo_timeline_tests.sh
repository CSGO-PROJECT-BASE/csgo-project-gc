#!/bin/sh
# Tests for the replay bar's kills, deaths and rounds (GC/demo_timeline.cpp).
#   sh tools/run_demo_timeline_tests.sh [recording.dem ...]
# A Case Watch case recording shows "whose 1" (the Suspect).
set -e
cd "$(dirname "$0")/.."
out="${TMPDIR:-/tmp}/demo_timeline_tests"
g++ -std=c++17 -O2 -Wall -Wextra -I. demo_timeline.cpp tools/demo_timeline_tests.cpp -o "$out"
"$out" "$@"
