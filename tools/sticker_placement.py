#!/usr/bin/env python3
"""Sticker placement stored on items (csgo_gc/sticker_placement.h) -- dev tool.

  add-attributes <items_game.txt>
      Adds "sticker slot 0..4 placement" (attributes 280-284) to an
      items_game.txt. Safe to run twice. Every copy needs it: the game's
      (csgo/scripts/items), the dedicated server's, and the host's
      assets/gc/items_game.txt -- the host compares items_game.txt with the
      player's, so change them together.

  encode <across> <up> <rotate> <size>      prints the packed number
  decode <number>                           prints what a packed number means

  set <inventory.txt> <item id> <slot> <across> <up> <rotate> <size>
  clear <inventory.txt> <item id> <slot>
  show <inventory.txt> <item id>
      Puts a placement on (or takes it off) one item in a csgo_gc
      inventory.txt, for testing before the host stores placements. Close the
      launcher first, or its next write of inventory.txt replaces the file.

  sql <gc item id> <slot> <across> <up> <rotate> <size> [owner steam64]
  sql-clear <gc item id> <slot> [owner steam64]
      Prints the SQL that stores a placement in the HOST's database
      (item_stickers.placement) -- the admin/dev way to set one until the
      launcher has an editor. Run it against the host's MariaDB. It also bumps
      the owner's inventory version, so the launcher reloads and rewrites
      inventory.txt; then restart the game. <gc item id> is the item's number
      in inventory.txt. A player's own saves never change a placement.

across = towards the sticker's right, up = towards its top (game units),
rotate = degrees clockwise, size 1 = the game's size. Ranges: across -32..32,
up -16..16, size 0.5..2 (anything outside is clamped, same as the game does).
"""
import math
import re
import shutil
import sys

ATTRIBUTE_SLOT0 = 280
SLOTS = 5
SET_BIT = 0x80000000
ROTATE_STEP = 360.0 / 128.0
SIZE_STEP = 0.0125  # 1 = 0.5 + 40 steps, exact (was 1.5/127 before 14 Oct 2026)
SIZE_STEPS = 120


def lround(x):
    # C's lround: halves away from zero (Python's round() goes to even)
    return int(math.floor(x + 0.5)) if x >= 0 else -int(math.floor(-x + 0.5))


def clamp(v, lo, hi):
    return lo if v < lo else hi if v > hi else v


def encode(across, up, rotate, size):
    a = clamp(lround(across * 8.0), -256, 255) & 0x1FF
    u = clamp(lround(up * 8.0), -128, 127) & 0xFF
    deg = math.fmod(rotate, 360.0)
    if deg < 0:
        deg += 360.0
    r = lround(deg / ROTATE_STEP) & 0x7F
    s = clamp(lround((size - 0.5) / SIZE_STEP), 0, SIZE_STEPS)
    return SET_BIT | a | (u << 9) | (r << 17) | (s << 24)


def decode(v):
    if not v & SET_BIT:
        return None
    a = v & 0x1FF
    if a & 0x100:
        a -= 0x200
    u = (v >> 9) & 0xFF
    if u & 0x80:
        u -= 0x100
    return (a / 8.0, u / 8.0, ((v >> 17) & 0x7F) * ROTATE_STEP, 0.5 + min((v >> 24) & 0x7F, SIZE_STEPS) * SIZE_STEP)


def describe(v):
    d = decode(v)
    if d is None:
        return "no placement"
    return "across %.3f  up %.3f  rotate %.2f  size %.3f" % d


def backup(path, tag):
    dest = path + ".bak_pre_" + tag
    try:
        open(dest, "rb").close()
    except OSError:
        shutil.copyfile(path, dest)
        print("backup:", dest)


def read_text(path):
    raw = open(path, "rb").read()
    newline = "\r\n" if b"\r\n" in raw else "\n"
    return raw.decode("utf-8", errors="surrogateescape"), newline


def write_text(path, text):
    open(path, "wb").write(text.encode("utf-8", errors="surrogateescape"))


def find_block(text, start, name, depth_tabs):
    """Index of the '{' that opens `"name"` at the given indent, searching from start."""
    m = re.compile(r'(^|\n)' + "\t" * depth_tabs + re.escape('"' + name + '"') + r'[ \t]*\r?\n' + "\t" * depth_tabs + r'\{').search(text, start)
    return (m.end() - 1) if m else -1


def block_end(text, brace):
    depth = 0
    i = brace
    in_string = False
    while i < len(text):
        c = text[i]
        if c == '"':
            in_string = not in_string
        elif not in_string:
            if c == '{':
                depth += 1
            elif c == '}':
                depth -= 1
                if depth == 0:
                    return i
        i += 1
    raise SystemExit("unbalanced braces")


# Finds an item's attributes in inventory.txt and adds the sticker place.
def add_attributes(path):
    text, nl = read_text(path)
    root = find_block(text, 0, "items_game", 0)
    attrs = find_block(text, root, "attributes", 1)
    if root < 0 or attrs < 0:
        raise SystemExit("no items_game/attributes block in " + path)
    end = block_end(text, attrs)
    body = text[attrs:end]
    added = []
    insert = ""
    for slot in range(SLOTS):
        index = ATTRIBUTE_SLOT0 + slot
        if re.search(r'\n\t\t"%d"\s*\r?\n\t\t\{' % index, body):
            continue
        added.append(index)
        insert += nl.join([
            '\t\t"%d"' % index,
            '\t\t{',
            '\t\t\t"name"\t\t"sticker slot %d placement"' % slot,
            '\t\t\t"attribute_class"\t\t"sticker_slot_placement"',
            '\t\t\t"description_format"\t\t"value_is_additive"',
            '\t\t\t"hidden"\t\t"1"',
            '\t\t\t"effect_type"\t\t"neutral"',
            '\t\t\t"stored_as_integer"\t\t"1"',
            '\t\t}',
        ]) + nl
    if not added:
        print("already there:", path)
        return
    backup(path, "sticker_placement")
    # before the attributes block's closing "\t}"
    line_start = text.rfind("\n", 0, end) + 1
    text = text[:line_start] + insert + text[line_start:]
    write_text(path, text)
    print("added attributes", added, "to", path)


def item_attributes(text, item_id):
    item = find_block(text, 0, str(item_id), 1)
    if item < 0:
        raise SystemExit("item %s not found" % item_id)
    item_end = block_end(text, item)
    attrs = find_block(text, item, "attributes", 2)
    if attrs < 0 or attrs > item_end:
        raise SystemExit("item %s has no attributes block" % item_id)
    return attrs, block_end(text, attrs)


def set_placement(path, item_id, slot, value):
    text, nl = read_text(path)
    attrs, end = item_attributes(text, item_id)
    key = '"%d"' % (ATTRIBUTE_SLOT0 + slot)
    body = text[attrs:end]
    pattern = re.compile(r'\r?\n\t\t\t' + re.escape(key) + r'\t\t"[^"]*"')
    backup(path, "sticker_placement")
    if value is None:
        body = pattern.sub("", body)
    elif pattern.search(body):
        body = pattern.sub(nl + "\t\t\t" + key + '\t\t"%d"' % value, body)
    else:
        cut = body.rfind("\n")  # the line holding the block's closing "\t\t}"
        if cut > 0 and body[cut - 1] == "\r":
            cut -= 1
        body = body[:cut] + nl + "\t\t\t" + key + '\t\t"%d"' % value + body[cut:]
    write_text(path, text[:attrs] + body + text[end:])


def show(path, item_id):
    text, _ = read_text(path)
    attrs, end = item_attributes(text, item_id)
    body = text[attrs:end]
    for slot in range(SLOTS):
        m = re.search(r'\t\t\t"%d"\t\t"(\d+)"' % (ATTRIBUTE_SLOT0 + slot), body)
        print("slot %d: %s" % (slot, describe(int(m.group(1))) if m else "no placement"))


def sql(item_id, slot, value, owner):
    where = "i.gc_item_id = %d AND i.deleted = 0" % item_id
    if owner:
        where += " AND i.owner_steam_id = %d" % owner
    print("-- %s" % (describe(value) if value else "no placement"))
    print("-- check first (one row per sticker; more than one item_id = add the owner steam64):")
    print("SELECT i.item_id, i.owner_steam_id, s.slot, s.sticker_def, s.placement FROM item_stickers s"
          " JOIN item_instances i ON i.item_id = s.item_id WHERE %s;" % where)
    print("UPDATE item_stickers s JOIN item_instances i ON i.item_id = s.item_id"
          " SET s.placement = %d WHERE %s AND s.slot = %d;" % (value, where, slot))
    print("UPDATE players p JOIN item_instances i ON i.owner_steam_id = p.steam_id"
          " SET p.inventory_version = p.inventory_version + 1 WHERE %s;" % where)


# Command line: sets, shows or clears the exact place of a sticker on one item.
def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 1
    cmd = argv[1]
    if cmd == "add-attributes" and len(argv) == 3:
        add_attributes(argv[2])
    elif cmd == "encode" and len(argv) == 6:
        v = encode(*map(float, argv[2:6]))
        print(v, "(%s)" % describe(v))
    elif cmd == "decode" and len(argv) == 3:
        print(describe(int(argv[2], 0)))
    elif cmd == "set" and len(argv) == 9:
        slot = int(argv[4])
        v = encode(*map(float, argv[5:9]))
        set_placement(argv[2], argv[3], slot, v)
        print("item %s slot %d = %d (%s)" % (argv[3], slot, v, describe(v)))
    elif cmd == "clear" and len(argv) == 5:
        set_placement(argv[2], argv[3], int(argv[4]), None)
        print("item %s slot %s cleared" % (argv[3], argv[4]))
    elif cmd == "sql" and len(argv) in (8, 9):
        sql(int(argv[2]), int(argv[3]), encode(*map(float, argv[4:8])), int(argv[8]) if len(argv) == 9 else 0)
    elif cmd == "sql-clear" and len(argv) in (4, 5):
        sql(int(argv[2]), int(argv[3]), 0, int(argv[4]) if len(argv) == 5 else 0)
    elif cmd == "show" and len(argv) == 4:
        show(argv[2], argv[3])
    else:
        print(__doc__)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
