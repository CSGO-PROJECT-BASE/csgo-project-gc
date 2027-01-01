#!/usr/bin/env python3
"""Shows the two skin-quality changes on a real skin image (an inspect
screenshot or a texture), without the game:

  panel 1 -- what LOSSLESS fixes: the image at 1:1 through a fast range-fit
             DXT5 block compressor (the class of compressor the game runs at
             composite time) next to the untouched image, zoomed 3x.
  panel 2 -- what the MIP CHAIN fixes: the image reduced 2x and 3x (the gun
             in hand is drawn 2-3x smaller than on the inspect screen) with
             the game's 2x2 box filter in sRGB space, and with the Kaiser
             filter in linear light plus the 0.3 unsharp mask that
             composite_mips.cpp uses -- the same kernel formula, in numpy.

Usage: skin_demo.py <skin.png> <out.png> [crop x,y,w,h for panel 1]
"""
import math
import sys

import numpy as np
from PIL import Image, ImageDraw

# ---------------------------------------------------------------- helpers --

def srgb_to_linear(c):
    c = c / 255.0
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)


def linear_to_srgb(l):
    l = np.clip(l, 0.0, 1.0)
    s = np.where(l <= 0.0031308, l * 12.92, 1.055 * np.power(l, 1 / 2.4) - 0.055)
    return np.clip(np.round(s * 255.0), 0, 255).astype(np.uint8)


def i0(x):
    s, t, q = 1.0, 1.0, x * x / 4.0
    for k in range(1, 40):
        t *= q / (k * k)
        s += t
    return s


def kaiser_kernel(factor, lobes=3, alpha=4.0):
    """Taps for shrinking one axis by an integer factor: offsets from j*factor
    and weights, as composite_mips.cpp builds them."""
    centre = (factor - 1) / 2.0
    radius = lobes * factor
    first = int(math.ceil(centre - radius + 1e-4))
    last = int(math.floor(centre + radius - 1e-4))
    ks = np.arange(first, last + 1)
    d = ks - centre
    t = d / radius
    win = np.array([i0(alpha * math.sqrt(max(0.0, 1 - tt * tt))) / i0(alpha) for tt in t])
    w = np.sinc(d / factor) * win
    return ks, w / w.sum()


def shrink_axis(img, factor, ks, w, axis):
    """img float (H,W,C); shrink `axis` by factor with taps (ks, w), clamped edges."""
    n = img.shape[axis]
    out_n = n // factor
    out = np.zeros(img.shape[:axis] + (out_n,) + img.shape[axis + 1:], dtype=np.float64)
    base = np.arange(out_n) * factor
    for k, wt in zip(ks, w):
        idx = np.clip(base + k, 0, n - 1)
        out += wt * np.take(img, idx, axis=axis)
    return out


def kaiser_downsample(rgb_u8, factor, gamma_correct=True):
    src = srgb_to_linear(rgb_u8.astype(np.float64)) if gamma_correct else rgb_u8.astype(np.float64) / 255.0
    ks, w = kaiser_kernel(factor)
    h = src.shape[0] // factor * factor
    wdt = src.shape[1] // factor * factor
    src = src[:h, :wdt]
    out = shrink_axis(shrink_axis(src, factor, ks, w, 1), factor, ks, w, 0)
    return linear_to_srgb(out) if gamma_correct else np.clip(np.round(out * 255), 0, 255).astype(np.uint8)


def box_downsample(rgb_u8, factor):
    """The game's chain: repeated 2x2 box in sRGB space (factor 3 here is a
    single 3x3 box, the equivalent for an odd factor)."""
    img = rgb_u8.astype(np.float64)
    if factor == 2 or factor == 4:
        while factor > 1:
            h, wdt = img.shape[0] // 2 * 2, img.shape[1] // 2 * 2
            img = img[:h, :wdt]
            img = (img[0::2, 0::2] + img[1::2, 0::2] + img[0::2, 1::2] + img[1::2, 1::2]) / 4.0
            factor //= 2
    else:
        h, wdt = img.shape[0] // factor * factor, img.shape[1] // factor * factor
        img = img[:h, :wdt].reshape(h // factor, factor, wdt // factor, factor, -1).mean(axis=(1, 3))
    return np.clip(np.round(img), 0, 255).astype(np.uint8)


def unsharp(rgb_u8, amount=0.3):
    img = rgb_u8.astype(np.float64)
    pad = np.pad(img, ((1, 1), (1, 1), (0, 0)), mode="edge")
    mean = sum(pad[dy:dy + img.shape[0], dx:dx + img.shape[1]] for dy in range(3) for dx in range(3)) / 9.0
    return np.clip(np.round(img + amount * (img - mean)), 0, 255).astype(np.uint8)


def dxt5_rangefit(rgb_u8):
    """Fast range-fit DXT5 colour compression: per 4x4 block, endpoints are the
    per-channel min and max quantised to RGB565, four-colour palette, nearest
    colour per texel. The same class of compressor as the game's runtime path
    (fast, no endpoint search)."""
    h, wdt = rgb_u8.shape[0] // 4 * 4, rgb_u8.shape[1] // 4 * 4
    img = rgb_u8[:h, :wdt].astype(np.float64)
    blocks = img.reshape(h // 4, 4, wdt // 4, 4, 3).transpose(0, 2, 1, 3, 4).reshape(-1, 16, 3)
    lo = blocks.min(axis=1)
    hi = blocks.max(axis=1)

    def q565(c):
        r = np.round(c[:, 0] / 255 * 31) * 255 / 31
        g = np.round(c[:, 1] / 255 * 63) * 255 / 63
        b = np.round(c[:, 2] / 255 * 31) * 255 / 31
        return np.stack([r, g, b], axis=1)

    lo, hi = q565(lo), q565(hi)
    pal = np.stack([hi, lo, (2 * hi + lo) / 3, (hi + 2 * lo) / 3], axis=1)  # (N,4,3)
    d = ((blocks[:, :, None, :] - pal[:, None, :, :]) ** 2).sum(axis=3)       # (N,16,4)
    pick = d.argmin(axis=2)
    out = np.take_along_axis(pal, pick[:, :, None].repeat(3, axis=2), axis=1)  # (N,16,3)
    out = out.reshape(h // 4, wdt // 4, 4, 4, 3).transpose(0, 2, 1, 3, 4).reshape(h, wdt, 3)
    return np.clip(np.round(out), 0, 255).astype(np.uint8)


def up(img_u8, scale):
    return Image.fromarray(img_u8).resize((img_u8.shape[1] * scale, img_u8.shape[0] * scale), Image.NEAREST)


# ------------------------------------------------------------------- main --

# Draws a picture that compares the ways of packing a skin.
def main():

    src_path, out_path = sys.argv[1], sys.argv[2]
    rgb = np.asarray(Image.open(src_path).convert("RGB"))
    H, W = rgb.shape[:2]

    if len(sys.argv) > 3:
        x, y, cw, ch = (int(v) for v in sys.argv[3].split(","))
    else:
        cw, ch = min(128, W // 2), min(128, H // 2)
        x, y = (W - cw) // 2, (H - ch) // 2
    crop = rgb[y:y + ch, x:x + cw]

    # panel 1: lossless vs fast DXT5, 3x
    dxt = dxt5_rangefit(crop)
    p1 = [("stored lossless (new)", up(crop, 3)), ("stored as runtime DXT5 (game)", up(dxt, 3))]

    # panel 2: reductions 2x and 3x, box-in-sRGB vs Kaiser-in-linear + unsharp;
    # the same crop as panel 1, zoomed so the texels of the reduced image show
    p2 = []
    for f in (2, 3):
        game = box_downsample(rgb, f)
        ours = unsharp(kaiser_downsample(rgb, f), 0.3)
        cx, cy, ccw, cch = x // f, y // f, cw // f, ch // f
        z = 3 * f  # bring every reduction back to the same on-sheet size as panel 1
        p2.append((f, up(game[cy:cy + cch, cx:cx + ccw], z), up(ours[cy:cy + cch, cx:cx + ccw], z)))

    pad, label = 14, 26
    w1 = sum(t.size[0] for _, t in p1) + pad * 3
    h1 = max(t.size[1] for _, t in p1) + label + pad
    w2 = max(g.size[0] * 2 + pad * 3 for _, g, _ in p2)
    h2 = sum(g.size[1] + label + pad for _, g, _ in p2)
    sheet = Image.new("RGB", (max(w1, w2), h1 + h2 + label * 2 + pad * 2), (22, 22, 26))
    d = ImageDraw.Draw(sheet)
    yy = pad
    d.text((pad, yy), "1. What LOSSLESS COMPOSITES fix -- a %dx%d crop at 3x, as the inspect view shows it" % (cw, ch), fill=(235, 235, 235))
    yy += label
    xx = pad
    for name, tile in p1:
        d.text((xx, yy), name, fill=(140, 220, 140) if "new" in name else (200, 200, 200))
        sheet.paste(tile, (xx, yy + label))
        xx += tile.size[0] + pad
    yy += h1 + pad
    d.text((pad, yy), "2. What the MIP CHAIN fixes -- the same crop after the image is reduced as the gun is in hand (2x, 3x), texels zoomed", fill=(235, 235, 235))
    yy += label
    for f, game, ours in p2:
        d.text((pad, yy), "reduced %dx  game's box filter (sRGB space)" % f, fill=(200, 200, 200))
        d.text((pad * 2 + game.size[0], yy), "reduced %dx  Kaiser in linear light + 0.3 unsharp (new)" % f, fill=(140, 220, 140))
        sheet.paste(game, (pad, yy + label))
        sheet.paste(ours, (pad * 2 + game.size[0], yy + label))
        yy += game.size[1] + label + pad
    sheet.save(out_path)
    print("wrote", out_path, sheet.size)


if __name__ == "__main__":
    main()
