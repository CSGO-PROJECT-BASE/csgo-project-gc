#!/bin/bash
# Builds and runs the voucher matcher comparison (tools/voucher_matcher_tests.cpp):
# the matcher that ships against the one it replaced on 7 Oct 2026, on
# thousands of made-up vouchers. They must agree on every single answer.
#
# Same shape as run_voucher_tests.sh: voucher.cpp and voucher.h are copied into
# a scratch directory with the stub stdafx.h and compiled as they are, so what
# is tested is the shipping code, not a copy of it.
#
# Then MUTATES the shipping matcher (it stops preferring an exact seed over a
# wildcard) and requires the comparison to fail. A test that has never been
# seen to fail is not a test.
#
#   csgo_gc/tools/run_voucher_matcher_tests.sh
#
set -e
cd "$(dirname "$0")/.."

scratch="$(mktemp -d)"
trap 'rm -rf "$scratch"' EXIT

build() {  # build <dir> <sed-script-or-empty>
    local dir="$1" mutate="$2"
    mkdir -p "$dir"
    cp voucher.cpp voucher.h "$dir/"
    cp tools/voucher_stub_stdafx.h "$dir/stdafx.h"
    cp tools/voucher_matcher_tests.cpp "$dir/"
    if [ -n "$mutate" ]; then
        sed -i "$mutate" "$dir/voucher.cpp"
        if ! grep -q 'seeds\[i\] == VoucherEntry::AnySeed || seeds\[i\] == item.seed' "$dir/voucher.cpp"; then
            echo "  FAIL  the mutation did not apply - Matcher::Take moved?"
            exit 1
        fi
    fi
    g++ -std=c++17 -O1 -Wall -Wextra -I"$dir" -o "$dir/tests" "$dir/voucher_matcher_tests.cpp"
}

echo "== the shipping code =="
build "$scratch/real" ""
"$scratch/real/tests"

echo
echo "== mutation: take a wildcard as readily as an exact seed, the comparison must fail =="
build "$scratch/mutant" '0,/if (seeds\[i\] == item.seed)/s//if (seeds[i] == VoucherEntry::AnySeed || seeds[i] == item.seed)/'
if "$scratch/mutant/tests" > "$scratch/mutant.log" 2>&1; then
    sed 's/^/    /' "$scratch/mutant.log"
    echo "  FAIL  the mutant PASSED - the comparison does not pin the matching rules"
    exit 1
fi
tail -n 1 "$scratch/mutant.log" | sed 's/^/    /'
echo "  ok    the mutant fails, so the comparison is what pins the rules"
