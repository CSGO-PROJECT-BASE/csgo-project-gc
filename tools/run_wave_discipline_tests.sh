#!/bin/bash
# Pins the DISCIPLINE the flicker fix depends on, which no unit test can reach:
# that every shared-object delta the client GC sends still goes through a wave.
#
# The batching itself is executed by run_wave_batch_tests.sh. This is the other
# half: one raw SendMessageToGame(true, k_ESOMsg_Create, ...) added back into a
# handler next year is one more inventory-grid rebuild -- a completely blank
# grid for 2-3 frames -- and nothing would fail. Now something does.
#
# A source audit, not a run: ClientGC is built on generated protobuf types that
# cannot be compiled outside the real build. Comments and string literals are
# stripped first, so the notes explaining all this cannot satisfy the checks.
#
#   csgo_gc/tools/run_wave_discipline_tests.sh
#
set -e
cd "$(dirname "$0")/.."

# 19 Dec 2026: the inventory and the client GC are one file per feature now, so
# the audit reads all of each one's files joined together.
joined="$(mktemp -d)"
trap 'rm -rf "$joined"' EXIT
cat inventory.cpp inventory_internal.h inventory_*.cpp > "$joined/inventory.cpp"
cat gc_client.cpp gc_client_*.cpp > "$joined/gc_client.cpp"

audit() {  # audit <gc_client.cpp> <gc_client.h> <inventory.cpp> <label>
python3 - "$1" "$2" "$3" "$4" <<'PY'
import re, sys

client_path, header_path, inventory_path, label = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4]

def strip(text):
    """Removes comments and string literals in ONE pass.

    Not three regexes: doing it in stages means a `//` inside a string literal
    (`"https://..."`, which this file contains) is eaten as a comment, leaving
    an unterminated string that swallows the next thousand characters of real
    code -- including whole functions this audit is supposed to be reading.
    That failure is silent and it looks exactly like a passing test.
    """
    out = []
    index = 0
    length = len(text)
    while index < length:
        char = text[index]
        if char == '/' and index + 1 < length and text[index + 1] == '/':
            while index < length and text[index] != '\n':
                index += 1
        elif char == '/' and index + 1 < length and text[index + 1] == '*':
            index += 2
            while index + 1 < length and not (text[index] == '*' and text[index + 1] == '/'):
                index += 1
            index += 2
            out.append(' ')
        elif char in '"\'':
            quote = char
            index += 1
            while index < length:
                if text[index] == '\\':
                    index += 2
                    continue
                if text[index] == quote:
                    index += 1
                    break
                index += 1
            out.append('""')
        else:
            out.append(char)
            index += 1
    return ''.join(out)

client = strip(open(client_path, encoding='utf-8', errors='surrogateescape').read())
header = strip(open(header_path, encoding='utf-8', errors='surrogateescape').read())
inventory = strip(open(inventory_path, encoding='utf-8', errors='surrogateescape').read())

failures = []
def check(ok, what):
    print(("  ok    " if ok else "  FAIL  ") + what)
    if not ok:
        failures.append(what)

def body(text, signature):
    """The source of one function, from its signature to the matching brace."""
    start = text.index(signature)
    depth = 0
    for index in range(start, len(text)):
        if text[index] == '{':
            depth += 1
        elif text[index] == '}':
            depth -= 1
            if depth == 0:
                return text[start:index + 1]
    raise AssertionError("unbalanced: " + signature)

print("== %s ==" % label)

# 1. No SO delta reaches the game outside a wave. UpdateMultiple is allowed:
#    it is already one message for one operation, which is the whole point.
raw = re.findall(r'SendMessageToGame\(\s*(?:true|false)\s*,\s*(k_ESOMsg_(?:Create|Destroy|Update))\b', client)
check(not raw,
      "no handler sends a raw Create/Destroy/Update - found: %s" % (sorted(set(raw)) or "none"))

# 2. Every GC event is wrapped, and the wave is closed exactly once.
handle_event = body(client, 'void ClientGC::HandleEvent(')
# DERIVED, not hardcoded. This asserted "== 4" and went stale the day the mint
# bridge added a fifth event kind (GCEvent::MintResponse): the code was correct
# -- the new case opens its wave like every other -- and the check failed anyway,
# which is the least useful way for a test to be wrong. What it is actually
# pinning is "every case opens exactly one wave", so count the cases.
event_cases = len(re.findall(r'\bcase GCEvent::', handle_event))
check(event_cases > 0 and handle_event.count('BeginWave(') == event_cases,
      "HandleEvent opens a wave for all %d event kinds" % event_cases)
check(handle_event.count('EndWave()') == 1,
      "and closes it once, after the switch")

# 3. The refresh path splits, whatever the config mode says: its re-keys
#    destroy and re-create the same physical item.
refresh = body(client, 'void ClientGC::HandleInventoryRefresh(')
check(refresh.index('wave.Remove(') < refresh.index('wave.Create('),
      "HandleInventoryRefresh adds removals to the wave before additions")

# 4. The game server's copy is never batched.
send_wave = body(client, 'void ClientGC::SendWave(')
split_at = send_wave.index('const bool batchUpdates')
server_branch, client_branch = send_wave[:split_at], send_wave[split_at:]
for expected in ('PostToGameServer(k_ESOMsg_Destroy', 'PostToGameServer(k_ESOMsg_Create',
                 'PostToGameServer(k_ESOMsg_Update'):
    check(expected in server_branch,
          "the server still gets its own %s" % expected.split('k_ESOMsg_')[1].rstrip('('))

# The protocol has no objects_added/objects_removed (gcsdk_gcmessages.proto),
# so a create or a destroy can never be folded into a batch. Pinned here
# because assuming otherwise is what broke the build the first time.
check('PostToClient(k_ESOMsg_Destroy' in client_branch
      and 'PostToClient(k_ESOMsg_Create' in client_branch,
      "the client gets creates and destroys as their own messages")
check(client_branch.index('PostToClient(k_ESOMsg_Destroy')
      < client_branch.index('PostToClient(k_ESOMsg_Create'),
      "and every removal is emitted before every addition")
check('objects_added' not in client and 'objects_removed' not in client,
      "nothing anywhere references a field this protocol does not have")
check('PostToClient(k_ESOMsg_Update,' in client_branch,
      "so_wave_batch 0 still sends one update per item")

# 6. An empty wave is silent. This is what makes "the grid flashed while I was
#    idle" answerable: no line means no traffic, not a missing log.
end_wave = body(client, 'void ClientGC::EndWave(')
check(re.search(r'if\s*\(\s*!\s*m_waveClientMessages\s*&&\s*!\s*m_waveServerMessages\s*\)', end_wave)
      is not None,
      "EndWave prints nothing when the wave sent nothing")

# 7. Every operation that removes AND adds does so in that order.
for name in ('UnlockCrate', 'Craft', 'NameItem', 'NameBaseItem'):
    source = body(client, 'void ClientGC::%s(' % name)
    if 'wave.Remove(' in source and 'wave.Create(' in source:
        check(source.index('wave.Remove(') < source.index('wave.Create('),
              "%s removes before it adds" % name)

# 8. SOWave itself still drops empty pieces, which is what lets the handlers
#    hand over optional halves without an if at every site.
push = body(header, 'void Push(Kind kind, const CMsgSOSingleObject &single)')
check('has_type_id()' in push and 'has_object_data()' in push,
      "SOWave::Push still ignores empty messages")

# 9b. Stale ids from a panel the client drew before a launcher rewrite resolve
#     through the re-key map instead of failing. Getting this wrong is a reveal
#     screen stuck on "item_description" with no way back (2026-08-26).
rekey = body(inventory, 'uint64_t Inventory::ResolveItemId(')
check('m_rekeyedItemIds' in rekey, "ResolveItemId follows the re-key map")
check('hop <' in rekey or 'hop<' in rekey, "and cannot loop forever on a cycle")
refresh_file = body(inventory, 'bool Inventory::RefreshFromFile(')
check('m_rekeyedItemIds[previousItemId] = itemId;' in refresh_file.replace('  ', ' ').replace('  ', ' ')
      or 'm_rekeyedItemIds[previousItemId] = itemId;' in refresh_file,
      "and RefreshFromFile records every re-key it performs")

# 9c. Neither unbox failure path may be silent: the client has already opened
#     its reveal panel by the time the message arrives.
# Inventory::UnlockCrate is GONE -- the roll moved to the host and the local one
# was deleted rather than disabled, because a local roll left in the binary is a
# hook target. What survives here is the VALIDATION half, PrepareUnlockCrate,
# which is what these two checks were really pinning: a rejection the player
# never hears about is a reveal panel that hangs.
unlock_inv = body(inventory, 'bool Inventory::PrepareUnlockCrate(')
check(unlock_inv.count('Platform::Print') >= 3,
      "every PrepareUnlockCrate rejection says so in the log")
check('ResolveItemId(crateId)' in unlock_inv,
      "and the crate id is resolved through the re-key map before lookup")
# The player still has to be told, and the reason it is no longer a literal
# GC2ClientTextMsg here is that every mint refusal now goes through one helper.
# Pinned in two halves so neither can rot on its own: the unbox path calls it,
# and the helper is still what puts text on the player's screen.
unlock_client = body(client, 'void ClientGC::UnlockCrate(')
check('TellPlayer(' in unlock_client,
      "a failed unbox tells the CLIENT, not just the log")
tell_player = body(client, 'void ClientGC::TellPlayer(')
check('GC2ClientTextMsg' in tell_player,
      "and TellPlayer is what actually reaches the client")

# 9. The unbox consumes THIS case's launcher-injected key, not whichever one
#    the client named. Measured cost of getting this wrong: a second full
#    inventory rebuild ~0.3s after every single unbox, because the launcher
#    re-adds the key we destroyed and drops the one we did not.
# The key-churn fix moved verbatim out of UnlockCrate into its own function
# when minting went host-side. Same rule, same reason, new home.
unlock = body(inventory, 'uint64_t Inventory::ResolveOwnCaseKey(')
check('LauncherInjectedKeyBase' in unlock and 'HighItemId(crateId)' in unlock,
      "ResolveOwnCaseKey derives this case's own injected key")
check('m_fileSourcedItemIds' in unlock,
      "and only overrides the client for keys the LAUNCHER owns")

if failures:
    print("  FAIL: %d check(s) failed" % len(failures))
    sys.exit(1)
print("  PASS")
PY
}

audit "$joined/gc_client.cpp" gc_client.h "$joined/inventory.cpp" "the shipping client GC"

echo
echo "== mutation: one handler goes back to sending a raw Create =="
scratch="$(mktemp -d)"
trap 'rm -rf "$scratch" "$joined"' EXIT
# The mutation has to hit a line that EXISTS. It used to name
# `wave.Create(newItem)` from the local unbox, which the host-mint work deleted
# -- so the sed silently matched nothing, the "mutant" was the real file, and it
# passed. A mutation test that cannot mutate reports the audit as broken when it
# is the mutation that is. `wave.Create(create)` is the surviving spelling.
sed '0,/        wave.Create(create);/s//        SendMessageToGame(true, k_ESOMsg_Create, create);/' \
    "$joined/gc_client.cpp" > "$scratch/gc_client.cpp"
cp gc_client.h "$joined/inventory.cpp" "$scratch/"
if audit "$scratch/gc_client.cpp" "$scratch/gc_client.h" "$scratch/inventory.cpp" "the mutant" > /dev/null 2>&1; then
    echo "  FAIL  the mutant passed - the audit is not pinning anything"
    exit 1
fi
echo "  ok    the mutant fails, so the wave discipline is what the audit pins"

echo
echo "== mutation: the unbox goes back to consuming whichever key the client named =="
# Same staleness: the key rule moved into ResolveOwnCaseKey and now RETURNS the
# derived key rather than assigning `key = ownKey;`, so the old sed matched
# nothing. Removing the derivation is the mutation that actually breaks it.
sed 's/        static_cast<uint64_t>(LauncherInjectedKeyBase) + HighItemId(crateId);/        0;/' \
    "$joined/inventory.cpp" > "$scratch/inventory_mutant.cpp"
cp "$joined/gc_client.cpp" gc_client.h "$scratch/"
if audit "$scratch/gc_client.cpp" "$scratch/gc_client.h" "$scratch/inventory_mutant.cpp" "the mutant" > /dev/null 2>&1; then
    echo "  FAIL  the mutant passed - the key rule is not pinned"
    exit 1
fi
echo "  ok    the mutant fails, so the key rule is pinned too"

echo
echo "== mutation: a stale crate id fails silently again =="
sed 's/    const uint64_t resolvedCrateId = ResolveItemId(crateId);/    const uint64_t resolvedCrateId = crateId;/' \
    "$joined/inventory.cpp" > "$scratch/inventory_stale.cpp"
if audit "$scratch/gc_client.cpp" "$scratch/gc_client.h" "$scratch/inventory_stale.cpp" "the mutant" > /dev/null 2>&1; then
    echo "  FAIL  the mutant passed - stale-id resolution is not pinned"
    exit 1
fi
echo "  ok    the mutant fails, so stale-id resolution is pinned too"
