#!/usr/bin/env python3
"""Finds the three places in the 2023 bin\\materialsystem.dll that the skin
quality work changes, and prints them with enough context to confirm by eye
before any pattern goes into C++:

  1. CCompositeTexture's procedural texture creation (2019 source
     composite_texture.cpp:632): CreateProceduralTexture(name, group, size,
     size, FORMAT, FLAGS) where FLAGS = PROCEDURAL|SINGLECOPY|ANISOTROPIC|
     SKIP_INITIAL_DOWNLOAD (0x01040810) or that | SRGB (0x01040850) and
     FORMAT = (Format()==DXT1) ? IMAGE_FORMAT_DXT1 (13) : IMAGE_FORMAT_DXT5 (15).
     -> the format choice becomes a call into csgc.dll (lossless skins).
  2. The result VTF's Init (composite_texture.cpp:230) with
     IMAGE_FORMAT_DXT1_RUNTIME / IMAGE_FORMAT_DXT5_RUNTIME (two consecutive
     enum values; pass them with --runtime if known, else the script looks
     for a pair of consecutive immediates chosen by the same Format() test).
     -> same call (lossless skins).
  3. The virtual call to the scratch VTF's GenerateMipmaps just before the
     "compress and copy" loop (composite_texture.cpp:314/335), in the same
     function as (2).
     -> redirected to CompositeMips::Generate (sharper mips).

Usage: find_composite_sites.py <materialsystem.dll> [--runtime DXT1_RUNTIME_VALUE]
Needs: pip install capstone
Everything printed is a CANDIDATE. Confirm against the 2019 source before use.
"""
import argparse
import re
import struct

from capstone import CS_ARCH_X86, CS_MODE_32, Cs

ap = argparse.ArgumentParser()
ap.add_argument("dll")
ap.add_argument("--runtime", type=int, default=None, help="IMAGE_FORMAT_DXT1_RUNTIME's value (DXT5_RUNTIME = +1)")
args = ap.parse_args()

data = open(args.dll, "rb").read()
e_lfanew = struct.unpack_from("<I", data, 0x3C)[0]
fh = e_lfanew + 4
nsec = struct.unpack_from("<H", data, fh + 2)[0]
opt_size = struct.unpack_from("<H", data, fh + 16)[0]
oh = fh + 20
IMAGE_BASE = struct.unpack_from("<I", data, oh + 28)[0]
SEC = []
st = oh + opt_size
for i in range(nsec):
    o = st + i * 40
    name = data[o:o + 8].rstrip(b"\0").decode(errors="replace")
    vsize, va, rsize, raw = struct.unpack_from("<IIII", data, o + 8)
    SEC.append((name, va, vsize, raw, rsize))


def va_to_off(v):
    rva = v - IMAGE_BASE
    for name, va, vsize, raw, rsize in SEC:
        if va <= rva < va + max(vsize, rsize):
            return raw + (rva - va)
    return None


def sec(n):
    return next(s for s in SEC if s[0] == n)


md = Cs(CS_ARCH_X86, CS_MODE_32)
tname, tva, tvsize, traw, trsize = sec(".text")
text = data[traw:traw + trsize]
TEXT_BASE = IMAGE_BASE + tva


def dis(va, nbytes):
    off = va_to_off(va)
    return list(md.disasm(data[off:off + nbytes], va))


def show(va, before=48, after=48):
    # resync: start a little earlier and find an instruction boundary that hits va
    for start in range(va - before, va - before + 16):
        ins = dis(start, before + after + 16)
        if any(i.address == va for i in ins):
            for i in ins:
                if va - before <= i.address <= va + after:
                    mark = ">>" if i.address == va else "  "
                    print("  %s %08X  %-20s %s %s" % (mark, i.address, i.bytes.hex(), i.mnemonic, i.op_str))
            return
    for i in dis(va, after):
        print("     %08X  %-20s %s %s" % (i.address, i.bytes.hex(), i.mnemonic, i.op_str))


def func_start(va):
    off = va_to_off(va)
    for back in range(0, 0x3000):
        o = off - back
        if data[o - 1] in (0xCC, 0xC3) and data[o:o + 2] in (b"\x55\x8b", b"\x53\x8b", b"\x56\x8b", b"\x51\x53", b"\x51\x56", b"\x83\xec", b"\x6a\xff", b"\x81\xec"):
            return va - back
    return None


def find_all(pattern_bytes):
    return [TEXT_BASE + m.start() for m in re.finditer(re.escape(pattern_bytes), text)]


print("image base %08X, .text %08X..%08X" % (IMAGE_BASE, TEXT_BASE, TEXT_BASE + trsize))

# --- strings that place us in composite_texture.cpp ------------------------
print("\n== composite strings (orientation only)")
for m in re.finditer(rb"[ -~]{6,}", data):
    s = m.group()
    if b"omposite" in s or b"Destroying a texture that is in the queue" in s:
        print("  %08X  %s" % (IMAGE_BASE + next(va for (n, va, vs, raw, rs) in SEC if raw <= m.start() < raw + rs) + m.start() - next(raw for (n, va, vs, raw, rs) in SEC if raw <= m.start() < raw + rs), s[:90]))

# --- 1. CreateProceduralTexture call: the flags immediate ------------------
print("\n== 1. procedural texture creation: push of the texture flags")
for flags in (0x01040810, 0x01040850):
    hits = find_all(b"\x68" + struct.pack("<I", flags))
    print("  push %08X: %d hit(s)" % (flags, len(hits)))
    for h in hits:
        print("  -- %08X (function %s)" % (h, "%08X" % func_start(h) if func_start(h) else "?"))
        show(h, before=40, after=24)
print("  Expect: nearby a 'cmp [this+Format], 0'/'push 0Fh'/'push 0Dh' or a cmov between 0Dh and 0Fh,")
print("  the size pushed twice (1 << Size), the group name string and the call to CreateProceduralTexture.")

# --- 2. result VTF Init with the RUNTIME formats ---------------------------
print("\n== 2. result VTF Init: DXT1_RUNTIME / DXT5_RUNTIME selection")
cands = []
if args.runtime:
    a, b = args.runtime, args.runtime + 1
    for v in (a, b):
        for enc in (b"\x6a" + bytes([v]) if v < 128 else b"", b"\xb8" + struct.pack("<I", v), b"\xb9" + struct.pack("<I", v), b"\xba" + struct.pack("<I", v)):
            if enc:
                cands += find_all(enc)
    print("  immediates %d/%d: %d hit(s)" % (a, b, len(cands)))
else:
    # no value given: look for two 'mov reg, imm32' of consecutive values within 16 bytes of a cmp against 0 (Format()==DXT1 is enum 0)
    for m in re.finditer(rb"[\xb8-\xbf](....)[\x00-\xff]{0,10}[\xb8-\xbf](....)", text, re.S):
        v1, v2 = struct.unpack("<I", m.group(1))[0], struct.unpack("<I", m.group(2))[0]
        if 40 <= v1 <= 120 and abs(v1 - v2) == 1:
            cands.append(TEXT_BASE + m.start())
    print("  consecutive-immediate candidates (40..120): %d" % len(cands))
for h in cands[:12]:
    print("  -- %08X (function %s)" % (h, "%08X" % func_start(h) if func_start(h) else "?"))
    show(h, before=32, after=40)
print("  Expect, in the same function: the scratch VTF's Width/Height/Depth/MipCount virtual calls feeding Init,")
print("  TEXTUREFLAGS_ALL_MIPS (0x400) pushed, and before it the GenerateMipmaps virtual call (site 3).")

# --- 3. GenerateMipmaps: virtual calls in the function from (2) ------------
print("\n== 3. GenerateMipmaps: virtual calls on the scratch VTF in that function")
seen = set()
for h in cands[:12]:
    f = func_start(h)
    if not f or f in seen:
        continue
    seen.add(f)
    print("  function %08X: virtual calls (mov eax,[ecx] / call [eax+NN]) --" % f)
    ins = dis(f, 0x900)
    prev = None
    for i in ins:
        if i.mnemonic == "call" and "[" in i.op_str and "eax" in i.op_str:
            print("     %08X  %-16s %s %s   <- prev: %s %s" % (i.address, i.bytes.hex(), i.mnemonic, i.op_str, prev.mnemonic if prev else "", prev.op_str if prev else ""))
        if i.mnemonic == "ret":
            break
        prev = i
print("  GenerateMipmaps takes no arguments and returns nothing; it sits between the read-back and the loop that")
print("  calls ConvertImageFormat once per mip. Confirm its vtable slot against public/vtf/vtf.h (2019) and the")
print("  slot the engine itself uses for it elsewhere (e.g. the texture manager's mip generation).")
