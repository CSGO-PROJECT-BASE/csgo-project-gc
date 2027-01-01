#!/usr/bin/env python3
"""Puts a GC file that is kept in parts back together as one file.

    python tools/join_parts.py <name> [<name> ...] <output folder>
    python tools/join_parts.py client_stickers <folder>"""
import os
import re
import sys

GC = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MARK = b'// ---- part starts ----'


def joined(name, folder=GC):
    """The whole of <name>.cpp, its parts in place, as bytes."""
    out = []
    with open(os.path.join(folder, name + '.cpp'), 'rb') as source:
        for line in source.read().splitlines(keepends=True):
            part = re.match(rb'#include "(' + name.encode() + rb'_\w+\.inc)"', line)
            if not part:
                out.append(line)
                continue
            with open(os.path.join(folder, part.group(1).decode()), 'rb') as piece:
                text = piece.read()
            at = text.index(MARK)
            out.append(text[text.index(b'\n', at) + 1:])
    return b''.join(out)


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    folder = sys.argv[-1]
    if os.path.abspath(folder) == GC:
        sys.exit('the output folder must not be the GC folder itself')
    os.makedirs(folder, exist_ok=True)
    for name in sys.argv[1:-1]:
        with open(os.path.join(folder, name + '.cpp'), 'wb') as out:
            out.write(joined(name))
        print('%s.cpp put together in %s' % (name, folder))


if __name__ == '__main__':
    main()
