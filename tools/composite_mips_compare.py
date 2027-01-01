#!/usr/bin/env python3
"""Lays out the game's box-filter mips against ours from composite_mips_test's
output folder, as one PNG: for mips 1 and 2, three crops (stripes, line work,
lettering) side by side at 3x nearest-neighbour so the texels are visible.
Usage: composite_mips_compare.py <outdir> <compare.png>
"""
import sys

from PIL import Image, ImageDraw

outdir, dest = sys.argv[1], sys.argv[2]
SCALE = 3
CROP = 160  # texels per crop, at mip 1 size; halved for mip 2 so it shows the same area

# crop centres as fractions of the image (same spots in every mip)
spots = [("stripes 2-4 px", 0.12, 0.08), ("line work", 0.75, 0.12), ("lettering", 0.70, 0.78)]

rows = []
for mip in (1, 2):
    box = Image.open(f"{outdir}/box_mip{mip}.ppm")
    ours = Image.open(f"{outdir}/ours_mip{mip}.ppm")
    w, h = box.size
    size = CROP >> (mip - 1)
    tiles = []
    for name, fx, fy in spots:
        cx, cy = int(fx * w), int(fy * h)
        bx = (max(0, cx - size // 2), max(0, cy - size // 2))
        region = (bx[0], bx[1], bx[0] + size, bx[1] + size)
        up = CROP * SCALE // size
        b = box.crop(region).resize((size * up, size * up), Image.NEAREST)
        o = ours.crop(region).resize((size * up, size * up), Image.NEAREST)
        tiles.append((name, b, o))
    rows.append((mip, tiles))

tile = CROP * SCALE
pad, label = 12, 28
cols = len(spots) * 2
width = cols * tile + (cols + 1) * pad
height = len(rows) * (tile + label + pad) + pad + label
sheet = Image.new("RGB", (width, height), (24, 24, 28))
d = ImageDraw.Draw(sheet)
d.text((pad, pad // 2), "left of each pair: the game's box filter (sRGB space)   right: Kaiser in linear light + 0.3 unsharp   (3x nearest)", fill=(230, 230, 230))
y = pad + label
for mip, tiles in rows:
    x = pad
    for name, b, o in tiles:
        d.text((x, y), f"mip {mip}  {name}  game", fill=(200, 200, 200))
        sheet.paste(b, (x, y + label))
        x += tile + pad
        d.text((x, y), f"mip {mip}  {name}  ours", fill=(140, 220, 140))
        sheet.paste(o, (x, y + label))
        x += tile + pad
    y += tile + label + pad
sheet.save(dest)
print("wrote", dest, sheet.size)
