#!/usr/bin/env bash
# ---------------------------------------------------------------------------
# Builds the 32-bit Linux server GC (csgo_gc.so) in WSL Ubuntu 24.04.
#
# Run it inside Linux or WSL:
#     bash tools/build_so_32.sh
#
# What it does, and why each step is there:
#
#   1. Copies the source tree into WSL's own filesystem (~/cs-gc-src32) with
#      rsync, leaving every build*/ folder behind. Compiling straight off
#      /mnt/c is 5-10x slower and is where most "WSL fell over mid-build"
#      reports come from: the 9P file bridge under heavy parallel I/O.
#   2. Configures a FRESH build tree (~/cs-gc-build32) with -m32, from the
#      parent folder when its CMakeLists pulls csgo_gc in, otherwise from
#      tools/gc_root, the GC's own top level (26 Sep 2026: the GC folder on
#      the desktop has no parent CMakeLists, and the GC folder's own
#      CMakeLists cannot be built on its own).
#   3. Builds ONLY the csgo_gc target, with bounded parallelism. -j$(nproc)
#      on a WSL VM with the default memory cap is what runs the VM out of
#      memory and kills it (protobuf and cryptopp are heavy TUs). Default is
#      2 jobs; override with JOBS=4.
#   4. Checks the result is a 32-bit ELF, contains the current code
#      (voucher_mode), needs no glibc newer than the server's, and copies it
#      back to csgo_gc/csgo_gc.so on the Windows side.
#
# Environment overrides:
#   SRC=...    the csgo_gc folder (default: the folder this script sits in, ..)
#   JOBS=N     parallel compile jobs (default 2)
#   CLEAN=1    wipe the build tree first
# ---------------------------------------------------------------------------
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SRC="${SRC:-$(cd "$here/.." && pwd)}"
JOBS="${JOBS:-2}"
work="$HOME/cs-gc-src32"
build="$HOME/cs-gc-build32"

say() { printf '\n== %s\n' "$*"; }
die() { printf '\n!! %s\n' "$*" >&2; exit 1; }

[ -f "$SRC/CMakeLists.txt" ] || die "no CMakeLists.txt in $SRC -- is SRC the csgo_gc folder?"
grep -q "add_library(csgo_gc" "$SRC/CMakeLists.txt" || die "$SRC does not look like the csgo_gc tree"

# 20 Dec 2026: a source package (tools/make_linux_package.sh) has a list with the
# fingerprint of every file. The code must be exactly that, and the fingerprint
# of the list itself is built into csgo_gc.so. Without a list the file says
# "unversioned", and the checking .bat refuses it.
package=""
if [ -f "$SRC/package list.txt" ]; then
    command -v sha256sum >/dev/null || die "sha256sum is not installed"
    say "checking the source package"
    (cd "$SRC" && sha256sum --quiet --strict -c "package list.txt") || die "a file is not as it was packed. Unpack the package again into an empty folder."
    package="$(sha256sum < "$SRC/package list.txt" | cut -d' ' -f1)"
    echo "   complete, package $package"
fi

# The parent folder's CMakeLists (if any) is what the shipping build tree was
# configured from; it adds csgo_gc as a subdirectory alongside the game/srcds
# projects. Mirror that layout in WSL so the same configure works.
parent="$(cd "$SRC/.." && pwd)"
if [ -f "$parent/CMakeLists.txt" ] && grep -q "csgo_gc" "$parent/CMakeLists.txt"; then
    layout=parent
else
    layout=self
fi

for tool in rsync cmake g++ file readelf; do
    command -v "$tool" >/dev/null || die "$tool is not installed: sudo apt install -y rsync build-essential cmake gcc-multilib g++-multilib binutils file"
done
echo 'int main(){}' > /tmp/m32check.c
gcc -m32 /tmp/m32check.c -o /tmp/m32check 2>/dev/null || die "32-bit compile does not work: sudo apt install -y gcc-multilib g++-multilib"

say "copying sources to $work (build*/ folders excluded)"
mkdir -p "$work"
if [ "$layout" = parent ]; then
    rsync -a --delete \
        --exclude 'build*/' --exclude '_to_delete/' --exclude '_bak_*/' \
        --exclude '*.dll' --exclude '/*.so' --exclude '*.exe' --exclude '*.pdb' \
        --exclude '.git/' \
        "$parent/" "$work/"
    source_dir="$work"
    root_args=()
    # cmake refuses a cache generated from another source path: start clean
    # if the previous tree was configured from somewhere else
else
    rsync -a --delete \
        --exclude 'build*/' --exclude '_to_delete/' --exclude '_bak_*/' \
        --exclude '*.dll' --exclude '/*.so' --exclude '*.exe' --exclude '*.pdb' \
        --exclude '.git/' \
        "$SRC/" "$work/csgo_gc/"
    [ -d "$parent/protobufs" ] && rsync -a --delete "$parent/protobufs/" "$work/protobufs/"
    # The GC folder is only the inner source folder; tools/gc_root is its top
    # level (protobuf, crypto++, funchook, steamworks).
    source_dir="$work/csgo_gc/tools/gc_root"
    root_args=(-DCSGC_SOURCE_DIR="$work/csgo_gc")
fi

if [ "${CLEAN:-0}" = 1 ]; then
    say "CLEAN=1: removing $build"
    rm -rf "$build"
elif [ -f "$build/CMakeCache.txt" ] && ! grep -q "CMAKE_HOME_DIRECTORY:INTERNAL=$source_dir\$" "$build/CMakeCache.txt"; then
    say "build tree was configured from a different source path; starting it fresh"
    rm -rf "$build"
fi

say "configuring (32-bit, Release) in $build from $source_dir"
cmake -S "$source_dir" -B "$build" "${root_args[@]}" \
    -DCS_GC_PACKAGE="$package" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_C_FLAGS=-m32 -DCMAKE_CXX_FLAGS=-m32 -DCMAKE_ASM_FLAGS=-m32 \
    -DCMAKE_EXE_LINKER_FLAGS=-m32 -DCMAKE_SHARED_LINKER_FLAGS=-m32

say "building csgo_gc with $JOBS job(s) (JOBS=N to change)"
cmake --build "$build" --target csgo_gc -j"$JOBS"

so="$(find "$build" -name csgo_gc.so -type f | head -1)"
[ -n "$so" ] || die "build finished but no csgo_gc.so was produced under $build"

say "checking $so"
file "$so" | tee /tmp/so_file.txt
grep -q "ELF 32-bit" /tmp/so_file.txt || die "not a 32-bit build"
if strings "$so" | grep voucher_mode >/dev/null; then
    echo "   contains the current code (voucher_mode present)"
else
    echo "   WARNING: voucher_mode not found in the binary -- is this the right source tree?"
fi
if [ -n "$package" ]; then
    strings -a "$so" | grep -F "package-$package" >/dev/null || die "the package's fingerprint is not in the file. Run it again with CLEAN=1."
    echo "   made from package $package"
fi
maxglibc="$(readelf -V "$so" 2>/dev/null | grep -o 'GLIBC_[0-9.]*' | sort -t. -k2,2n -u | tail -1)"
echo "   newest glibc symbol version required: ${maxglibc:-none} (the server is Ubuntu 24.04 = glibc 2.39; up to GLIBC_2.39 is fine)"

say "copying to $SRC/csgo_gc.so"
note="$SRC/csgo_gc.so.fingerprint.txt"
rm -f "$note"
cp "$so" "$SRC/csgo_gc.so"
cmp "$so" "$SRC/csgo_gc.so" || die "the copy is not whole. Is the disk full?"
ls -la "$SRC/csgo_gc.so"

# 20 Dec 2026: the finished file's own fingerprint and size travel beside it. The
# checking .bat compares them, so a file damaged or cut off on the way is refused.
sum="$(sha256sum < "$so" | cut -d' ' -f1)"
size="$(wc -c < "$so" | tr -d ' ')"
printf '%s %s\n' "$sum" "$size" > "$note"
echo "   fingerprint $sum"
echo "   size $size bytes"
echo "   both are in $note. Give that file back together with csgo_gc.so."

say "done. Deploy $SRC/csgo_gc.so to the server's csgo_gc folder and restart srcds."
