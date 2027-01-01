#!/bin/bash
# What actually kept a freshly unboxed skin out of storage units and trade-ups.
#
# The first version of this file pinned the wrong thing. The theory was that bit
# 30 of an item's `inventory` field -- the unacknowledged ("new") marker -- made
# the client treat the item as unpositioned, and that both pickers enumerate
# backpack pages, so a tagged item could go into neither. It is a tidy story and
# it is wrong: the player showed that StatTrak and souvenir items go into
# storage units and contracts *while wearing the tag*.
#
# The real discriminator is QUALITY. An ordinary skin minted in game came
# straight out of its loot list at quality 0 -- QualityNormal, the vanilla stock
# quality -- and the client will not store or contract a stock-quality item,
# because stock is the default skin on a gun rather than a real econ item.
# StatTrak unboxes arrive Strange (9) and souvenirs Tournament (12), which is
# exactly why those two were never affected. Everything older worked because it
# had round-tripped through inventory.txt, and Inventory::ReadItem had always
# healed quality on the way back in. The tag correlated only because an item
# lost the tag at the same moment it round-tripped.
#
# The fix is Inventory::NormalizePaintedItem: the healing lifted out of ReadItem
# and applied on the item-CREATION path too, so an item minted in game is
# indistinguishable from the same item read back out of the file.
#
# This pins that, in order of what matters:
#   1. NormalizePaintedItem still heals quality 0 and still forces Tournament.
#   2. It runs on BOTH paths -- ReadItem and PlaceNewItem.
#   3. In PlaceNewItem it runs BEFORE the not-tagged early return, so an item
#      that never had the tag is healed too.
#   4. The "new" tag is still stamped on created items (immersion: an unbox has
#      to feel like an unbox). It is no longer treated as a blocker.
#   5. The tag-retirement machinery is still wired and still tells the CLIENT.
#      It is dormant by default now (new_item_acknowledge_seconds "0") but it
#      must not rot, because raising that setting has to keep working.
#   6. The heal covers an item WITHOUT a paint kit too. Cases were the one econ
#      item kind that reached the client at quality 0 -- the launcher wrote
#      every container at 0 and the heal only ran inside `if (hasPaintKit)` --
#      so a case got the stock context menu and could never go into a storage
#      unit. The launcher writes 4 now; this branch is the belt for every other
#      path (the mint bridge, an in-game drop, an older launcher's file).
#
# A source audit, not a run: Inventory is built on generated protobuf types that
# cannot be compiled outside the real build. Comments and string literals are
# stripped first, so the notes explaining all this cannot satisfy the checks.
#
#   csgo_gc/tools/run_new_tag_tests.sh
#
set -e
cd "$(dirname "$0")/.."

# 19 Dec 2026: the inventory and the client GC are one file per feature now, so
# the audit reads all of each one's files joined together.
joined="$(mktemp -d)"
trap 'rm -rf "$joined"' EXIT
cat inventory.cpp inventory_internal.h inventory_*.cpp > "$joined/inventory.cpp"
cat gc_client.cpp gc_client_*.cpp > "$joined/gc_client.cpp"

audit() {  # audit <inventory.cpp-source> <gc_client.cpp-source> <label>
python3 - "$1" "$2" "$3" <<'PY'
import re, sys

inventory_path, client_path, label = sys.argv[1], sys.argv[2], sys.argv[3]

# Strings FIRST, deliberately: gc_client.cpp contains a "https://..." literal,
# and stripping line comments before strings turns the // inside it into a
# comment, unterminates the string, and swallows the next 200 lines of code --
# including one of the functions this audit is looking for.
def code_only(text):
    text = re.sub(r'"(?:[^"\\]|\\.)*"', '""', text)
    text = re.sub(r'/\*.*?\*/', ' ', text, flags=re.S)
    text = re.sub(r'//[^\n]*', ' ', text)
    return text

def read(path):
    return code_only(open(path, encoding='utf-8', errors='surrogateescape').read())

def body_of(text, signature):
    """The braced body of a definition, by brace matching -- not by guessing
    where the next function starts."""
    at = text.find(signature)
    if at == -1:
        return None
    open_brace = text.find('{', at)
    if open_brace == -1:
        return None
    depth = 0
    for i in range(open_brace, len(text)):
        if text[i] == '{':
            depth += 1
        elif text[i] == '}':
            depth -= 1
            if depth == 0:
                return text[open_brace + 1:i]
    return None

schema = read('item_schema_create_item.cpp')
inventory = read(inventory_path)
client = read(client_path)
config_raw = open('config.cpp', encoding='utf-8', errors='surrogateescape').read()

problems = []

# ---- 1. the healing itself -------------------------------------------------
#
# Two halves, checked separately: the painted block (`if (hasPaintKit) {...}`)
# and whatever follows it. The stock-quality test has to be present in BOTH,
# because each half was missing once -- the painted one is what kept fresh
# unboxes out of the pickers, and the paintless one is what kept cases out.
STOCK_TEST = r'quality\(\)\s*==\s*ItemSchema::QualityNormal'
normalize = body_of(inventory, 'void Inventory::NormalizePaintedItem(')
inside = outside = None
if normalize is not None:
    at = re.search(r'if\s*\(\s*hasPaintKit\s*\)', normalize)
    if at:
        open_brace = normalize.find('{', at.end())
        depth = 0
        for i in range(open_brace, len(normalize)):
            if normalize[i] == '{':
                depth += 1
            elif normalize[i] == '}':
                depth -= 1
                if depth == 0:
                    inside = normalize[open_brace + 1:i]
                    outside = normalize[i + 1:]
                    break
if normalize is None:
    problems.append('Inventory::NormalizePaintedItem is gone -- nothing heals item quality')
elif inside is None:
    problems.append('NormalizePaintedItem has lost its `if (hasPaintKit)` block')
else:
    missing = [name for name in
               ('GetPaintedRarity', 'QualityTournament', 'QualityNormal',
                'QualityStrange', 'QualityUnique')
               if name not in inside]
    if missing:
        problems.append('NormalizePaintedItem no longer references: %s' % ', '.join(missing))
    elif not re.search(STOCK_TEST, inside):
        problems.append('NormalizePaintedItem no longer tests for the stock quality 0 case on a '
                        'painted item')
    else:
        print('  ok    NormalizePaintedItem heals stock quality and forces Tournament')

    # ---- 6. and it heals an item with NO paint kit -------------------------
    if not re.search(STOCK_TEST, outside) or 'QualityUnique' not in outside:
        problems.append('NormalizePaintedItem heals quality 0 only INSIDE `if (hasPaintKit)` -- a '
                        'case, key or capsule at quality 0 reaches the client as a stock item and '
                        'cannot be put in a storage unit')
    else:
        print('  ok    the heal covers an item with no paint kit')

# ---- 2. both paths call it -------------------------------------------------
read_item = body_of(inventory, 'void Inventory::ReadItem(')
if read_item is None:
    problems.append('Inventory::ReadItem is gone')
elif 'NormalizePaintedItem' not in read_item:
    problems.append('ReadItem no longer normalizes -- items read from inventory.txt keep quality 0')
else:
    print('  ok    the file-read path normalizes')

place_new = body_of(inventory, 'void Inventory::PlaceNewItem(')
if place_new is None:
    problems.append('Inventory::PlaceNewItem is gone')
elif 'NormalizePaintedItem' not in place_new:
    # This is THE regression this file exists to catch: without it, an item
    # minted in game keeps quality 0 and the client refuses to store or
    # contract it, exactly as reported.
    problems.append('PlaceNewItem no longer normalizes -- items minted in game keep quality 0 '
                    'and are refused by the storage-unit and trade-up pickers')
else:
    print('  ok    the item-creation path normalizes')

    # ---- 3. and it runs before the early return ----------------------------
    call_at = place_new.index('NormalizePaintedItem')
    early_return = re.search(r'\breturn\s*;', place_new)
    if early_return and early_return.start() < call_at:
        problems.append('PlaceNewItem normalizes only AFTER its early return, so an item that '
                        'is not tagged is never healed')
    else:
        print('  ok    it runs before the not-tagged early return')

# ---- 4. the tag is still stamped -------------------------------------------
if 'set_inventory(InventoryUnacknowledged(unacknowledgedType))' not in schema:
    problems.append('item_schema_create_item.cpp no longer stamps the "new" tag on created items')
else:
    print('  ok    a created item still gets the "new" tag')

# ---- 5. the retirement machinery has not rotted ----------------------------
if 'bool Inventory::AcknowledgeNewItems(' not in inventory:
    problems.append('Inventory::AcknowledgeNewItems is gone')
elif 'GetConfig().NewItemAcknowledgeSeconds()' not in inventory:
    problems.append('the grace period is no longer read from config.txt')
elif 'new_item_acknowledge_seconds' not in config_raw:
    problems.append('config.cpp no longer reads new_item_acknowledge_seconds')
else:
    print('  ok    one retirement path, with the grace read from config.txt')

triggers = {
    'ClientGC::SetItemPositions':            ('false', 'the inventory panel positioning items'),
    'ClientGC::EconPreviewDataBlockRequest': ('false', 'inspecting an item'),
    'ClientGC::AdjustItemEquippedState':     ('false', 'equipping something'),
    'ClientGC::CasketItemLoadContents':      ('false', 'opening a storage unit'),
    'ClientGC::HandleInventoryRefresh':      ('true',  'the grace period expiring'),
}
for function, (urgency, why) in sorted(triggers.items()):
    body = body_of(client, 'void %s(' % function)
    if body is None:
        problems.append('%s is gone' % function)
        continue
    if 'AcknowledgeNewItems' not in body:
        problems.append('%s no longer retires the "new" tag (%s)' % (function, why))
    elif urgency not in body.split('AcknowledgeNewItems')[1][:60]:
        problems.append('%s retires the tag with the wrong urgency (expected agedOnly=%s)'
                        % (function, urgency))
    elif 'SendAcknowledgements' not in body:
        # Clearing the bit on the GC's side does nothing on its own: the client
        # drops an item from its own pending list only when the GC acknowledges
        # it. This half was missing before and is worth keeping pinned.
        problems.append('%s clears the tag but never tells the CLIENT (%s)' % (function, why))
    else:
        print('  ok    retired on %s, and the client is told' % why)

if problems:
    for problem in problems:
        print('  FAIL  ' + problem)
    sys.exit('\nFAIL(%s)' % label)
print('\nPASS(%s)' % label)
PY
}

echo "== the shipping code =="
audit "$joined/inventory.cpp" "$joined/gc_client.cpp" shipping

mutant="$(mktemp -d)"
trap 'rm -rf "$mutant" "$joined"' EXIT

mutate() {  # mutate <label> <python-that-writes-$mutant/inventory.cpp-or-gc_client.cpp>
    echo
    echo "== mutation: $1, the audit must fail =="
    cp "$joined/inventory.cpp" "$joined/gc_client.cpp" "$mutant/"
    python3 - "$mutant" <<PY
$2
PY
    if audit "$mutant/inventory.cpp" "$mutant/gc_client.cpp" mutant > "$mutant/log" 2>&1; then
        sed 's/^/    /' "$mutant/log"
        echo "  FAIL  the mutant PASSED - this is not actually pinned"
        exit 1
    fi
    grep -E 'FAIL' "$mutant/log" | sed 's/^/    /'
    echo "  ok    the mutant fails"
}

mutate "the creation path stops normalizing" '
import os, sys, re
d = sys.argv[1]
p = os.path.join(d, "inventory.cpp")
s = open(p, encoding="utf-8", errors="surrogateescape").read()
start = s.index("void Inventory::PlaceNewItem(")
end = s.index("\nuint32_t Inventory::TakeTopSlot", start)
body = s[start:end]
new = body.replace("NormalizePaintedItem(item);", "", 1)
if new == body:
    sys.exit("  FAIL  the mutation did not apply - PlaceNewItem moved?")
open(p, "w", encoding="utf-8", errors="surrogateescape").write(s[:start] + new + s[end:])
'

mutate "the creation path normalizes too late" '
import os, sys
d = sys.argv[1]
p = os.path.join(d, "inventory.cpp")
s = open(p, encoding="utf-8", errors="surrogateescape").read()
start = s.index("void Inventory::PlaceNewItem(")
end = s.index("\nuint32_t Inventory::TakeTopSlot", start)
body = s[start:end]
new = body.replace("NormalizePaintedItem(item);", "", 1)
if new == body:
    sys.exit("  FAIL  the mutation did not apply - PlaceNewItem moved?")
marker = "return; // not a new item; nothing more to do"
if marker not in new:
    sys.exit("  FAIL  the mutation did not apply - the early return moved?")
new = new.replace(marker, marker + "\n    }\n    NormalizePaintedItem(item);\n    {", 1)
open(p, "w", encoding="utf-8", errors="surrogateescape").write(s[:start] + new + s[end:])
'

mutate "the stock-quality heal is dropped" '
import os, sys
d = sys.argv[1]
p = os.path.join(d, "inventory.cpp")
s = open(p, encoding="utf-8", errors="surrogateescape").read()
old = "else if (item.quality() == ItemSchema::QualityNormal)"
if old not in s:
    sys.exit("  FAIL  the mutation did not apply - the heal moved?")
open(p, "w", encoding="utf-8", errors="surrogateescape").write(s.replace(old, "else if (false)", 1))
'

mutate "the paintless heal is dropped" '
import os, sys, re
d = sys.argv[1]
p = os.path.join(d, "inventory.cpp")
s = open(p, encoding="utf-8", errors="surrogateescape").read()
start = s.index("void Inventory::NormalizePaintedItem(")
end = s.index("\nvoid Inventory::ReadItem(", start)
body = s[start:end]
# The SECOND stock-quality test is the paintless one: the first sits inside
# the painted block. Turn only the second one off.
# The paintless one also carries the base-item exception (origin 22 keeps its
# stock quality), so it is matched as a whole condition and switched off whole.
hits = [(m.start(), m.end()) for m in re.finditer(r"else if \(item\.quality\(\) == ItemSchema::QualityNormal[^\n]*\)", body)]
if len(hits) < 2:
    sys.exit("  FAIL  the mutation did not apply - the paintless heal moved?")
at, condEnd = hits[1]
new = body[:at] + "else if (false)" + body[condEnd:]
open(p, "w", encoding="utf-8", errors="surrogateescape").write(s[:start] + new + s[end:])
'

mutate "the storage-unit trigger is dropped" '
import os, sys
d = sys.argv[1]
p = os.path.join(d, "gc_client.cpp")
s = open(p, encoding="utf-8", errors="surrogateescape").read()
start = s.index("void ClientGC::CasketItemLoadContents")
end = s.find("\nvoid ClientGC::", start + 1)
if end == -1:
    end = len(s)
body = s[start:end].replace(
    "m_inventory.AcknowledgeNewItems(/*agedOnly=*/false, acknowledged, acknowledgements)", "false")
if body == s[start:end]:
    sys.exit("  FAIL  the mutation did not apply - the trigger moved?")
open(p, "w", encoding="utf-8", errors="surrogateescape").write(s[:start] + body + s[end:])
'

echo
echo "ALL PASS"
