#!/bin/bash
# Builds and runs the inventory voucher tests (tools/voucher_tests.cpp).
#
# voucher.cpp and voucher.h are copied into a scratch directory with a stub
# stdafx.h standing in for the generated protobuf headers
# (tools/voucher_stub_stdafx.h), then compiled as-is -- so what is tested is
# the shipping code, not a copy of it. Same shape as
# run_keyvalue_truncation_tests.sh.
#
#   csgo_gc/tools/run_voucher_tests.sh
#
set -e
cd "$(dirname "$0")/.."

scratch="$(mktemp -d)"
trap 'rm -rf "$scratch"' EXIT

cp voucher.cpp voucher.h "$scratch/"
cp tools/voucher_stub_stdafx.h "$scratch/stdafx.h"
cp tools/voucher_tests.cpp "$scratch/"

echo "== building =="
g++ -std=c++17 -O1 -Wall -Wextra -I"$scratch" -o "$scratch/tests" "$scratch/voucher_tests.cpp"

echo "== running =="
"$scratch/tests"
