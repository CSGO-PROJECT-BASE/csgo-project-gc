#!/bin/bash
# Demonstrates the case-RNG prediction attack against the OLD generator and
# shows that the new one defeats it.
#
# The ChaCha20 block function is EXTRACTED VERBATIM from the shipping
# random.cpp, so this cannot pass against a weakened generator that was only
# weakened in the file nobody extracted from.
#
#   csgo_gc/tools/run_seed_prediction_tests.sh
#
set -e
cd "$(dirname "$0")/.."

echo "== extracting the shipping generator core =="
python3 - <<'PY'
import sys

def extract(src, out, begin, end):
    s = open(src, encoding='utf-8', errors='surrogateescape').read()
    try:
        a = s.index(begin)
        b = s.index(end, a) + len(end)
    except ValueError:
        sys.exit("could not find a block in %s - markers moved?\n"
                 "  begin: %s\n  end:   %s" % (src, begin, end))
    open(out, 'w', encoding='utf-8', errors='surrogateescape').write(s[a:b] + '\n')
    print("  extracted %d lines -> %s" % (s[a:b].count('\n') + 1, out))

extract('random.cpp', 'tools/chacha_block.inc',
        'inline uint32_t RotateLeft(uint32_t value, int bits)',
        '#undef CHACHA_QUARTERROUND')
PY

echo
echo "== the source no longer seeds a Twister from one random_device draw =="
python3 - <<'PY'
import re, sys
header = open('random.h', encoding='utf-8', errors='surrogateescape').read()
source = open('random.cpp', encoding='utf-8', errors='surrogateescape').read()

def code_only(text):
    text = re.sub(r'/\*.*?\*/', ' ', text, flags=re.S)
    text = re.sub(r'//[^\n]*', ' ', text)
    return text

problems = []
if re.search(r'mt19937[^;]*random_device', code_only(header) + code_only(source)):
    problems.append('random.{h,cpp}: a Mersenne Twister is seeded from random_device again')
if 'SystemBytes' not in code_only(header):
    problems.append('random.h: the OS entropy entry point is gone')
if not re.search(r'BCryptGenRandom', source):
    problems.append('random.cpp: the Windows OS CSPRNG call is gone')
if not re.search(r'getrandom|urandom', source):
    problems.append('random.cpp: the POSIX OS CSPRNG path is gone')

if problems:
    for problem in problems:
        print('  FAIL  ' + problem)
    sys.exit('\nFAIL: the generator regressed')
print('  ok    no mt19937/random_device seeding; OS CSPRNG on both platforms')
PY

echo
g++ -std=c++17 -O2 -Wall -Wextra -Itools tools/seed_prediction_tests.cpp -o tools/seed_prediction_tests
tools/seed_prediction_tests
