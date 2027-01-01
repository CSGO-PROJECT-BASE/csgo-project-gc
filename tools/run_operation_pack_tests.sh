#!/usr/bin/env bash
# The pass page's numbers from the cs_operation block (20 Dec 2026, the new track).
# Usage: tools/run_operation_pack_tests.sh   (g++, no game needed)
set -e
cd "$(dirname "$0")/.."
dir="$(mktemp -d)"
trap 'rm -rf "$dir"' EXIT
cp client_operation.cpp client_operation.h keyvalue.cpp keyvalue.h platform.h "$dir/"
# the keyvalue test's stand-in stdafx.h, plus <atomic> (client_operation.cpp's s_wantedSeason)
{ cat tools/keyvalue_stub_stdafx.h; echo '#include <atomic>'; } > "$dir/stdafx.h"
cp tools/keyvalue_platform_stub.cpp tools/operation_pack_tests.cpp "$dir/"
g++ -std=c++17 -O1 -Wall -Wextra -I"$dir" "$dir/client_operation.cpp" "$dir/keyvalue.cpp" \
    "$dir/keyvalue_platform_stub.cpp" "$dir/operation_pack_tests.cpp" -o "$dir/tests"
"$dir/tests"
