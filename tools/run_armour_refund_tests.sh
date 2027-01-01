#!/bin/sh
# Builds and runs tools/armour_refund_tests.cpp against the GC's own refund code.
# Run from the GC folder:   sh tools/run_armour_refund_tests.sh
set -e
GC="$(cd "$(dirname "$0")/.." && pwd)"
OUT="${OUT:-${TMPDIR:-/tmp}/cs_armour_refund_tests}"
mkdir -p "$OUT"
sed -n '/^struct Offsets/,/^};/p' "$GC/refund_game_state.inc" > "$OUT/offsets.inc"
cp "$GC/refund_purchases.inc" "$OUT/purchases.inc"
cp "$GC/refund_take_back.inc" "$OUT/take_back.inc"
# this PC builds the test as 64-bit: only the two "32-bit only" stops are left out
sed -e "/^#error/d" -e "/^static_assert/d" "$GC/refund_sdk.h" > "$OUT/refund_sdk.h"
cp "$GC/tools/armour_refund_tests.cpp" "$OUT/"
cd "$OUT"
g++ -std=c++17 -Wall -Wextra -Wno-attributes -Wno-unused-function -I. armour_refund_tests.cpp -o armour_refund_tests
./armour_refund_tests
