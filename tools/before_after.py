#!/usr/bin/env python3
"""One clean before/after of the whole skin-quality package on a skin-like
pattern made at composite resolution (2048), seen the way the gun in hand
shows it (mip 2, i.e. a quarter of the size), zoomed 2x so the texels show.

  before = the game: 2x2 box filter in sRGB space, stored as runtime DXT5
  after  = ours: Kaiser filter in linear light + 0.3 unsharp, stored lossless

Usage: before_after.py <out.png> [pattern.png to save the 2048 source]
"""
import math
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFont

from skin_demo import box_downsample, dxt5_rangefit, kaiser_downsample, unsharp

SIZE = 2048


def make_pattern(size=SIZE):
    """A pattern in the style of a modern finish: thin light swooshes over a
    dark gradient, a fine hex mesh, small lettering, a dotted panel, and a
    few hard colour fields with 1-2 texel outlines."""
    img = Image.new("RGB", (size, size), (14, 18, 40))
    d = ImageDraw.Draw(img)
    # background gradient, navy to deep blue, with a diagonal band of violet
    px = np.zeros((size, size, 3), dtype=np.float64)
    yy, xx = np.mgrid[0:size, 0:size] / size
    px[..., 0] = 16 + 40 * yy + 70 * np.clip(1 - np.abs(xx + yy - 1.1) * 3, 0, 1)
    px[..., 1] = 20 + 30 * yy
    px[..., 2] = 60 + 110 * (1 - yy)
    img = Image.fromarray(np.clip(px, 0, 255).astype(np.uint8))
    d = ImageDraw.Draw(img)

    # hex mesh of 1-texel lines, 48 texel cells, faint
    r = 48
    for row in range(-2, size // int(r * 1.5) + 3):
        for col in range(-2, size // int(r * math.sqrt(3)) + 3):
            cx = col * r * math.sqrt(3) + (r * math.sqrt(3) / 2 if row % 2 else 0)
            cy = row * r * 1.5
            pts = [(cx + r * math.cos(math.radians(60 * i + 30)), cy + r * math.sin(math.radians(60 * i + 30))) for i in range(6)]
            d.polygon(pts, outline=(70, 90, 150))

    # swooshes: thick white strokes with a 2-texel cyan edge, like a tribal finish
    def swoosh(p0, p1, p2, width, colour, edge):
        pts = []
        for t in np.linspace(0, 1, 400):
            x = (1 - t) ** 2 * p0[0] + 2 * (1 - t) * t * p1[0] + t * t * p2[0]
            y = (1 - t) ** 2 * p0[1] + 2 * (1 - t) * t * p1[1] + t * t * p2[1]
            pts.append((x, y))
        d.line(pts, fill=edge, width=width + 6, joint="curve")
        d.line(pts, fill=colour, width=width, joint="curve")

    swoosh((100, 1700), (900, 300), (1950, 900), 14, (235, 238, 245), (90, 200, 255))
    swoosh((60, 1300), (1000, 1300), (1900, 300), 8, (235, 238, 245), (90, 200, 255))
    swoosh((300, 1950), (1200, 1500), (1980, 1700), 4, (255, 255, 255), (60, 160, 255))
    for k in range(6):
        swoosh((150 + k * 60, 1900), (700 + k * 90, 1100 - k * 60), (1500 + k * 70, 150 + k * 40), 2, (200, 220, 255), (40, 90, 200))

    # hard colour fields with thin outlines
    for i, (x, y) in enumerate([(1500, 1500), (1620, 1620), (1740, 1740)]):
        d.rectangle([x, y, x + 180, y + 90], fill=(240, 120, 30) if i != 1 else (255, 255, 255), outline=(255, 255, 255), width=2)
        d.rectangle([x + 6, y + 6, x + 174, y + 84], outline=(20, 20, 30), width=1)

    # lettering at three sizes
    for size_pt, (x, y), text in ((64, (160, 160), "CS:GO PROJECT"), (28, (160, 250), "CUSTOM PAINT  //  LOT 2026-10-31  //  SERIAL 0031"), (16, (160, 300), "fine print: the smallest lettering a 2048 composite can carry  0123456789")):
        f = ImageFont.load_default(size=size_pt)
        d.text((x + 2, y + 2), text, font=f, fill=(0, 0, 10))
        d.text((x, y), text, font=f, fill=(250, 250, 255))

    # dotted panel: 2-texel dots on a 6-texel grid
    for y in range(1200, 1500, 6):
        for x in range(200, 700, 6):
            d.rectangle([x, y, x + 1, y + 1], fill=(190, 210, 255))

    # a few diagonal 1-texel scratches (wear-like)
    for s in range(0, size, 97):
        d.line([(s, 0), (s + 600, 900)], fill=(120, 130, 170), width=1)
    return np.asarray(img)


def up(a, scale):
    return Image.fromarray(a).resize((a.shape[1] * scale, a.shape[0] * scale), Image.NEAREST)


# Draws a before and after picture of a skin, side by side.
def main():
    out = sys.argv[1]
    src = make_pattern()
    if len(sys.argv) > 2:
        Image.fromarray(src).save(sys.argv[2])

    f = 4  # mip 2
    before = dxt5_rangefit(box_downsample(src, f))
    after = unsharp(kaiser_downsample(src, f), 0.3)

    # show a 400x400 region of the 512 mip at 2x, chosen where lettering, swooshes and mesh meet
    cx, cy, cw = 30, 30, 440
    b = up(before[cy:cy + cw, cx:cx + cw], 2)
    a = up(after[cy:cy + cw, cx:cx + cw], 2)

    pad, label = 20, 44
    sheet = Image.new("RGB", (b.size[0] * 2 + pad * 3, b.size[1] + label * 2 + pad * 2), (18, 18, 22))
    d = ImageDraw.Draw(sheet)
    big = ImageFont.load_default(size=26)
    small = ImageFont.load_default(size=17)
    d.text((pad, pad - 4), "BEFORE  --  the game today", font=big, fill=(225, 225, 225))
    d.text((pad, pad + 26), "2x2 box filter in sRGB space, stored as runtime DXT5", font=small, fill=(160, 160, 160))
    d.text((pad * 2 + b.size[0], pad - 4), "AFTER  --  skin quality package", font=big, fill=(150, 230, 150))
    d.text((pad * 2 + b.size[0], pad + 26), "Kaiser filter in linear light + 0.3 unsharp, stored lossless", font=small, fill=(140, 190, 140))
    sheet.paste(b, (pad, label + pad + 10))
    sheet.paste(a, (pad * 2 + b.size[0], label + pad + 10))
    d.text((pad, sheet.size[1] - label + 6), "A 2048 composite as the gun in hand samples it (mip 2 = 512), region zoomed 2x nearest-neighbour. Same source, same pixels on screen.", font=small, fill=(150, 150, 150))
    sheet.save(out)
    print("wrote", out, sheet.size)


if __name__ == "__main__":
    main()
