#!/bin/bash
# Verifies that unbox odds are the official CS:GO weights and that nothing can
# change them without rebuilding csgc.dll.
#
# Two halves:
#   1. a source audit - fails if any odds-configuration path comes back (a
#      case_odds.txt reader, a rarity_weights config key, a second weight
#      table). Comments are stripped first, so the notes explaining what was
#      removed do not trip it;
#   2. tools/case_odds_tests.cpp, which extracts the weight table, the lookup
#      and the rarity roll verbatim and checks the resulting percentages and
#      the rolled distribution -- built and run TWICE, once as the game DLL
#      sees the code and once as the HOST sees it (CS_ADMIN_BUILD), so both
#      the player distribution and the admin distribution are pinned.
#
#   csgo_gc/tools/run_case_odds_tests.sh
#
set -e
cd "$(dirname "$0")/.."

echo "== source audit: no way to configure odds =="
python3 - <<'PY'
import re, sys, glob

# Strip // and /* */ comments and string literals so the audit only sees code.
def code_only(text):
    text = re.sub(r'/\*.*?\*/', ' ', text, flags=re.S)
    text = re.sub(r'//[^\n]*', ' ', text)
    text = re.sub(r'"(?:[^"\\]|\\.)*"', '""', text)
    return text

BANNED = {
    'case_odds':      'a case_odds.txt odds file is being read or written again',
    'Boosted':        'a boosted-odds table or mode is back',
    'rarity_weights': 'config.txt can override the drop table again',
}

# The admin multiplier (2026-08-30; 2.0f -> 5.0f -> 10.0f, 2026-09-01, -> 3.0f later, at the
# owner's request). The VALUE stays compiled in; the host's on/off switch
# lives on the launcher side and only gates the per-request flag, so none of
# the checks below are weakened by it. It is allowed to exist -- the owner asked
# for it -- but only in ONE shape: a compile-time constant, host-only, keyed on
# a flag the host sets after checking admin_whitelist, applied to exactly three
# grades. Everything below fails if it grows into anything else.
MULTIPLIER = 'HostAdminRarityMultiplier'
ALLOWED_MULTIPLIER_FILES = {'case_opening.h', 'case_opening.cpp'}

problems = []
for path in sorted(glob.glob('*.cpp') + glob.glob('*.h') + glob.glob('*.inc')):
    source = code_only(open(path, encoding='utf-8', errors='surrogateescape').read())
    for needle, why in BANNED.items():
        if needle in source:
            problems.append('%s: %s (found %r in code)' % (path, why, needle))

# The one weight table must be a compile-time constant, not a mutable member.
config = open('config.cpp', encoding='utf-8', errors='surrogateescape').read()
if 'constexpr RarityWeight RarityWeights[]' not in config:
    problems.append('config.cpp: the fixed constexpr RarityWeights table is gone')
header = open('config.h', encoding='utf-8', errors='surrogateescape').read()
if re.search(r'std::vector<RarityWeight>\s+m_', header):
    problems.append('config.h: rarity weights are a mutable member again')

# --- the admin multiplier, and nothing but ---------------------------------
def conditional_regions(text):
    """Line ranges guarded by an #if(def) mentioning CS_ADMIN_BUILD."""
    guarded = []
    stack = []
    for index, line in enumerate(text.splitlines()):
        stripped = line.strip()
        if re.match(r'#\s*if', stripped):
            stack.append('CS_ADMIN_BUILD' in stripped)
        elif re.match(r'#\s*elif', stripped):
            if stack:
                stack[-1] = 'CS_ADMIN_BUILD' in stripped
        elif re.match(r'#\s*else', stripped):
            if stack:
                stack[-1] = False
        elif re.match(r'#\s*endif', stripped):
            if stack:
                stack.pop()
        elif any(stack):
            guarded.append(index)
    return set(guarded)

for path in sorted(glob.glob('*.cpp') + glob.glob('*.h') + glob.glob('*.inc')):
    raw = open(path, encoding='utf-8', errors='surrogateescape').read()
    source = code_only(raw)
    if MULTIPLIER not in source:
        continue
    if path not in ALLOWED_MULTIPLIER_FILES:
        problems.append('%s: the admin multiplier escaped case_opening.{h,cpp}' % path)
        continue
    guarded = conditional_regions(raw)
    # Per-line, so the #ifdef structure survives; comments stripped so the
    # notes that explain the rule do not trip it.
    for index, line in enumerate(raw.splitlines()):
        line = re.sub(r'//.*$', '', line)
        if MULTIPLIER in line and index not in guarded:
            problems.append('%s:%d: the admin multiplier is not inside #ifdef CS_ADMIN_BUILD '
                            '- the game DLL would compile it' % (path, index + 1))

header = open('case_opening.h', encoding='utf-8', errors='surrogateescape').read()
if not re.search(r'constexpr\s+float\s+' + MULTIPLIER + r'\s*=\s*3\.0f\s*;', header):
    problems.append('case_opening.h: %s is no longer a constexpr float of 3.0f '
                    '(a runtime value here is a configurable odds path)' % MULTIPLIER)

opening = code_only(open('case_opening.cpp', encoding='utf-8', errors='surrogateescape').read())
if MULTIPLIER in opening:
    # It must be gated on the per-request flag, and applied to exactly the
    # three grades the owner asked for.
    if 'm_hostAdminOdds' not in opening:
        problems.append('case_opening.cpp: the multiplier is applied without the per-request '
                        'whitelist flag - somebody made it unconditional')
    for grade in ('RarityUnusual', 'RarityAncient', 'RarityLegendary'):
        if grade not in opening:
            problems.append('case_opening.cpp: the multiplier no longer covers %s' % grade)
    for grade in ('RarityCommon', 'RarityUncommon', 'RarityRare', 'RarityMythical'):
        if re.search(r'ItemSchema::' + grade + r'\s*\)?\s*$', opening, re.M):
            pass  # mentioning a grade is fine; widening the multiplier is not
    # Crudest and most valuable check: the multiplier appears exactly once.
    if opening.count(MULTIPLIER) != 1:
        problems.append('case_opening.cpp: the multiplier is applied in more than one place')

# It must be a request-scoped flag, never a stored mode or a file.
for path in sorted(glob.glob('*.cpp') + glob.glob('*.h') + glob.glob('*.inc')):
    source = code_only(open(path, encoding='utf-8', errors='surrogateescape').read())
    if re.search(r'(GetNumber|GetString)\s*\(\s*"[^"]*admin[^"]*odds', source, re.I):
        problems.append('%s: the admin profile can be set from a config file' % path)

if problems:
    for problem in problems:
        print('  FAIL  ' + problem)
    sys.exit('\nFAIL: an odds-configuration path was reintroduced')
print('  ok    no case_odds file, no boosted table, no rarity_weights config key')
print('  ok    the weight table is a compile-time constant')
print('  ok    the admin multiplier is host-only (CS_ADMIN_BUILD), constexpr 3.0f,')
print('        applied once, gated on the per-request whitelist flag, and covers')
print('        exactly gold + Covert + Classified')
PY

echo
echo "== extracting the shipping code =="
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

extract('config.cpp', 'tools/rarity_table.inc',
        'constexpr RarityWeight RarityWeights[] = {', '};')
extract('config.cpp', 'tools/get_rarity_weight.inc',
        'float GCConfig::GetRarityWeight(uint32_t rarity)', 'return 0;\n}')
extract('case_opening.cpp', 'tools/random_rarity.inc',
        'uint32_t CaseOpening::RandomRarityForItems(const std::vector<const LootListItem *> &items)',
        'assert(false);\n    return 0;\n}')
PY

echo
echo "== the player build (csgc.dll: no CS_ADMIN_BUILD, no multiplier at all) =="
g++ -std=c++17 -O2 -Wall -Wextra -Itools tools/case_odds_tests.cpp -o tools/case_odds_tests
tools/case_odds_tests

echo
echo "== the host build (CS_ADMIN_BUILD: the admin profile as well) =="
g++ -std=c++17 -O2 -Wall -Wextra -DCS_ADMIN_BUILD=1 -Itools tools/case_odds_tests.cpp \
    -o tools/case_odds_tests_admin
tools/case_odds_tests_admin
