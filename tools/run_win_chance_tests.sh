#!/bin/sh
# Builds and runs tools/win_chance_tests.cpp against the real
# client_winchance.cpp (the half of it with no Windows in it).
# Run from the GC folder:   sh tools/run_win_chance_tests.sh
set -e
GC="$(cd "$(dirname "$0")/.." && pwd)"
OUT="${OUT:-${TMPDIR:-/tmp}/cs_win_chance_tests}"
mkdir -p "$OUT/stub"
# The test needs none of the GC's own headers, only these two names.
printf '#pragma once\n#include <cstdint>\n#include <string>\n#include <vector>\n' > "$OUT/stub/stdafx.h"
printf '#pragma once\nnamespace Platform { void Print(const char *format, ...); }\n' > "$OUT/stub/platform.h"
# client_winchance.cpp pulls its parts in from client_winchance_*.inc (19 Dec 2026).
cp "$GC/client_winchance.cpp" "$GC"/client_winchance_*.inc "$GC/client_winchance.h" "$GC/composite_fix.h" "$GC/tools/win_chance_tests.cpp" "$OUT/"
cd "$OUT"
g++ -std=c++17 -Wall -Wextra -Istub -I. win_chance_tests.cpp client_winchance.cpp -o win_chance_tests
./win_chance_tests
