#!/bin/bash
# Pins register item 4.10: KeyValue::Parse must treat end-of-input inside a
# block as a truncated file, not a finished one.
#
# Compiles the SHIPPING keyvalue.cpp - not a copy of it - against a stub
# stdafx.h (tools/keyvalue_stub_stdafx.h) and a stub Platform, in a scratch
# directory so the quoted #include "stdafx.h" resolves to the stub rather than
# the real one. Nothing here is extracted or paraphrased, so nothing can drift.
#
# Then MUTATES the guard and requires the truncation checks to fail. A test that
# has never been seen to fail is not a test (MIGRATION section 35.5).
#
#   csgo_gc/tools/run_keyvalue_truncation_tests.sh
#
set -e
cd "$(dirname "$0")/.."

build() {  # build <scratch-dir> <extra-sed-script-or-empty>
    local dir="$1" mutate="$2"
    mkdir -p "$dir"
    cp keyvalue.cpp keyvalue.h platform.h "$dir/"
    cp tools/keyvalue_stub_stdafx.h "$dir/stdafx.h"
    cp tools/keyvalue_platform_stub.cpp tools/keyvalue_truncation_tests.cpp "$dir/"
    if [ -n "$mutate" ]; then
        sed -i "$mutate" "$dir/keyvalue.cpp"
        if ! grep -q 'if (false) *$' "$dir/keyvalue.cpp"; then
            echo "  FAIL  the mutation did not apply - the depth guard moved?"
            exit 1
        fi
    fi
    g++ -std=c++17 -O1 -Wall -Wextra -I"$dir" \
        "$dir/keyvalue.cpp" "$dir/keyvalue_platform_stub.cpp" \
        "$dir/keyvalue_truncation_tests.cpp" -o "$dir/tests"
}

scratch="$(mktemp -d)"
trap 'rm -rf "$scratch"' EXIT

echo "== the shipping code =="
build "$scratch/real" ""
"$scratch/real/tests"

echo
echo "== mutation: neutralise the depth guard, the truncation checks must fail =="
build "$scratch/mutant" 's/if (depth > 0)/if (false)/'
if "$scratch/mutant/tests" > "$scratch/mutant.log" 2>&1; then
    sed 's/^/    /' "$scratch/mutant.log"
    echo "  FAIL  the mutant PASSED - these checks do not actually pin the guard"
    exit 1
fi
grep -E 'FAIL|cut inside' "$scratch/mutant.log" | sed 's/^/    /'
echo "  ok    the mutant fails, so the guard is what the checks are pinning"
