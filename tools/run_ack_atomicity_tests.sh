#!/bin/bash
# Pins register item 4.9: inventory_ack.txt and inventory_seq.txt are REPLACED,
# never truncated in place.
#
# Inventory::WriteAckFile and HighItemId are extracted verbatim and run inside a
# shell that declares only the three members the function touches, against the
# real AtomicReplaceFile compiled out of keyvalue.cpp. Nothing is paraphrased.
#
# Then MUTATES the writer back to truncate-in-place and requires the
# "previous ack intact" check to fail. A test that has never been seen to fail
# is not a test (launcher MIGRATION section 35.5).
#
#   csgo_gc/tools/run_ack_atomicity_tests.sh
#
set -e
cd "$(dirname "$0")/.."

extract() { # extract <src> <out> <begin> <end>
    python3 - "$@" <<'PY'
import sys
src, out, begin, end = sys.argv[1:5]
s = open(src, encoding='utf-8', errors='surrogateescape').read()
try:
    a = s.index(begin)
    b = s.index(end, a) + len(end)
except ValueError:
    sys.exit("could not find the block in %s - markers moved?\n"
             "  begin: %s\n  end:   %s" % (src, begin, end))
open(out, 'w', encoding='utf-8', errors='surrogateescape').write(s[a:b] + '\n')
print("  extracted %d lines -> %s" % (s[a:b].count('\n') + 1, out))
PY
}

build() {  # build <scratch> <sed-mutation-or-empty>
    local dir="$1" mutate="$2"
    mkdir -p "$dir"
    cp keyvalue.cpp keyvalue.h platform.h "$dir/"
    cp tools/keyvalue_stub_stdafx.h "$dir/stdafx.h"
    cp tools/keyvalue_platform_stub.cpp tools/ack_atomicity_tests.cpp "$dir/"
    cp tools/gc_high_item_id.inc "$dir/"
    if [ -n "$mutate" ]; then
        sed "$mutate" tools/gc_write_ack_block.inc > "$dir/gc_write_ack_block.inc"
        if cmp -s tools/gc_write_ack_block.inc "$dir/gc_write_ack_block.inc"; then
            echo "  FAIL  the mutation did not apply - the writer moved?"
            exit 1
        fi
    else
        cp tools/gc_write_ack_block.inc "$dir/"
    fi
    g++ -std=c++17 -O1 -w -I"$dir" \
        "$dir/keyvalue.cpp" "$dir/keyvalue_platform_stub.cpp" \
        "$dir/ack_atomicity_tests.cpp" -o "$dir/tests"
}

echo "== extracting the shipping code =="
extract inventory_internal.h tools/gc_high_item_id.inc \
    'inline uint32_t HighItemId(uint64_t itemId)' 'return (itemId >> 32);
}'
extract inventory_file.cpp tools/gc_write_ack_block.inc \
    'void Inventory::WriteAckFile() const' 'm_persistedHighItemId = m_lastHighItemId;
            }
        }
    }
}'

scratch="$(mktemp -d)"
trap 'rm -rf "$scratch"' EXIT

echo
echo "== the shipping code =="
build "$scratch/real" ""
"$scratch/real/tests"

echo
echo "== mutation: truncate the ack in place again, the intact check must fail =="
# Aim the writer straight at the real path, exactly as it used to.
build "$scratch/mutant" 's|const std::string ackTempPath = std::string{ InventoryAckFilePath } + ".tmp";|const std::string ackTempPath = InventoryAckFilePath;|'
if "$scratch/mutant/tests" > "$scratch/mutant.log" 2>&1; then
    echo "  FAIL  the mutant PASSED - this check does not pin the temp+rename"
    exit 1
fi
grep -E 'FAIL' "$scratch/mutant.log" | sed 's/^/    /'
echo "  ok    the mutant fails, so the temp+rename is what the check is pinning"
