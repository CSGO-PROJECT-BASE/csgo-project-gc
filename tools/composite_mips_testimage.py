#!/usr/bin/env python3
"""Makes a 2048x2048 RGBA test image with the things weapon skins are made
of -- fine stripes at several pitches, diagonal lines, hard-edged shapes over
gradients, small lettering-like marks, and grain -- as raw RGBA8888 for
composite_mips_test. Usage: composite_mips_testimage.py out.rgba [size]
"""
import math
import sys

from PIL import Image, ImageDraw

size = int(sys.argv[2]) if len(sys.argv) > 2 else 2048
img = Image.new("RGBA", (size, size), (0, 0, 0, 255))
d = ImageDraw.Draw(img)

# background: diagonal gradient, saturated (the sRGB-vs-linear difference shows on colour)
for y in range(0, size, 4):
    t = y / size
    d.rectangle([0, y, size, y + 4], fill=(int(40 + 140 * t), int(30 + 60 * (1 - t)), int(120 + 100 * t), 255))

# bands of stripes at pitches 2, 3, 4, 6, 8, 12 texels (vertical, then horizontal)
band = size // 8
pitches = [2, 3, 4, 6, 8, 12]
for i, p in enumerate(pitches):
    y0 = i * band // 2
    for x in range(0, size // 2, p):
        d.rectangle([x, y0, x + p // 2 - 1, y0 + band // 2 - 1], fill=(250, 250, 240, 255))
    x0 = size // 2 + i * (size // 2) // len(pitches)
    for y in range(size // 2, size, p):
        d.rectangle([x0, y, x0 + (size // 2) // len(pitches) - 1, y + p // 2 - 1], fill=(20, 20, 30, 255))

# diagonal lines of width 1..4
for k, width in enumerate((1, 2, 3, 4)):
    for s in range(-size, size, 24):
        d.line([(s, size // 2 + k * band // 4), (s + band // 4, size // 2 + (k + 1) * band // 4)],
               fill=(255, 220, 0, 255), width=width)

# hard-edged shapes with thin outlines (decal-like), and "lettering"
cx, cy = size * 3 // 4, size // 4
for r in range(40, 400, 40):
    d.ellipse([cx - r, cy - r, cx + r, cy + r], outline=(255, 255, 255, 255), width=2)
    d.ellipse([cx - r + 10, cy - r + 10, cx + r - 10, cy + r - 10], outline=(200, 0, 40, 255), width=1)
for i in range(60):
    x = size // 2 + 20 + (i % 15) * 60
    y = size * 3 // 4 + (i // 15) * 50
    d.rectangle([x, y, x + 24, y + 36], outline=(255, 255, 255, 255), width=2)
    d.line([(x + 4, y + 30), (x + 20, y + 6)], fill=(255, 255, 255, 255), width=2)

# grain: a fine checker in one quadrant corner (worst case for aliasing)
for y in range(size - band, size, 2):
    for x in range(0, band, 2):
        d.point((x, y), fill=(255, 255, 255, 255))

# alpha: a soft mask gradient on the right edge, like a wear mask
px = img.load()
for y in range(size):
    for x in range(size - 128, size):
        r, g, b, _ = px[x, y]
        px[x, y] = (r, g, b, int(255 * (size - x) / 128))

with open(sys.argv[1], "wb") as f:
    f.write(img.tobytes())
img.save(sys.argv[1] + ".png")
print("wrote", sys.argv[1], size, "x", size)
