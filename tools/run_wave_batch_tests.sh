#!/bin/bash
# Pins the case-opening flicker fix: one operation, one wave -- and removals
# before additions.
#
# SOWave (gc_client.h) and BuildWaveBatches (gc_client_waves.cpp) are extracted
# VERBATIM and compiled against stub protobuf types, so this runs the shipping
# code rather than a description of it. The rest of the GC's inventory code
# cannot be tested this way (it needs seven generated protobuf headers); the
# batching can, because it is pure data movement over four accessors.
#
# Then MUTATES the builder so a removal is folded into the batch like a
# modification, and requires the checks to fail. A test that has never been seen
# to fail is not a test.
#
# The stub next door mirrors CMsgSOMultipleObjects EXACTLY -- objects_modified,
# version, owner_soid, nothing else -- so code that assumes an objects_added or
# objects_removed field (as the first version of this fix did) fails here in a
# second instead of twenty minutes into an MSVC build.
#
#   csgo_gc/tools/run_wave_batch_tests.sh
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

extract gc_client.h tools/so_wave_class.inc \
    'class SOWave
{' \
    '    std::vector<Entry> m_entries;
};'

extract gc_client_waves.cpp tools/so_wave_batch.inc \
    '// Folds one modification into the batch.' \
    '        default:
            break; // removals and additions cannot share a message
        }
    }
}'

# Scratch lives in the system temp dir, not in the repo: these are build
# artifacts, and a test that leaves artifacts in a source tree is a test people
# stop running.
build() {  # build <scratch> <sed-mutation-or-empty>
    local dir="$1" mutate="$2"
    mkdir -p "$dir"
    cp tools/so_wave_stub_protobuf.h tools/wave_batch_tests.cpp "$dir/"
    cp tools/so_wave_class.inc tools/so_wave_batch.inc "$dir/"
    if [ -n "$mutate" ]; then
        sed -i "$mutate" "$dir/so_wave_batch.inc"
    fi
    g++ -std=c++17 -Wall -Wextra -I"$dir" "$dir/wave_batch_tests.cpp" -o "$dir/wave_batch_tests"
}

scratch="$(mktemp -d)"
trap 'rm -rf "$scratch"' EXIT

echo
echo "== the shipping batcher =="
build "$scratch/real" ""
"$scratch/real/wave_batch_tests"
status=$?

echo
echo "== mutation: the batch folds removals instead of modifications =="
build "$scratch/mutant" 's/case SOWave::Kind::Modified:/case SOWave::Kind::Removed:/'
if "$scratch/mutant/wave_batch_tests" > /dev/null 2>&1; then
    echo "  FAIL  the mutant passed - the batching checks are not pinning anything"
    status=1
else
    echo "  ok    the mutant fails, so the batching rule is what the checks are pinning"
fi

exit $status
