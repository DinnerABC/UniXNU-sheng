#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Build freestanding Hexagon v73 FastRPC skel (libqcom_htp_skel.so) with NativeANE Method 1.
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "$here/../.." && pwd)
out=${1:-"$root/build/htp-v73"}
workers=${BH_WORKERS:-1}
llvm_bin=${HEXAGON_LLVM_BIN:-/opt/homebrew/opt/llvm/bin}
cc=${HEXAGON_CLANG:-"$llvm_bin/clang"}
ld=${HEXAGON_LD:-/opt/homebrew/bin/ld.lld}
elf=${LLVM_READELF:-"$llvm_bin/llvm-readelf"}

mkdir -p "$out"
CFLAGS="--target=hexagon -mv73 -mhvx -mhvx-length=128b -O3 -ffreestanding -fno-builtin -fPIC -fvisibility=hidden -Wall -DBH_WORKERS=$workers -DNA_METHOD1"

"$cc" $CFLAGS -I "$here" -c "$here/kernels.c" -o "$out/kernels.o"
"$cc" $CFLAGS -I "$here" -I "$root/abi" -c "$here/skel_entry.c" -o "$out/skel_entry.o"
"$cc" $CFLAGS -I "$root/abi" -c "$root/kernel/Validate.c" -o "$out/Validate.o"
"$cc" $CFLAGS -I "$root/abi" -c "$root/dsp/V73.c" -o "$out/V73.o"

name=libqcom_htp_skel.so
"$ld" -shared -z max-page-size=0x1000 --no-rosegment -z norelro \
    -z separate-loadable-segments --hash-style=sysv -soname="$name" \
    "$out/skel_entry.o" "$out/kernels.o" "$out/Validate.o" "$out/V73.o" \
    -o "$out/$name"

"$elf" -lW -d "$out/$name" > "$out/abi.txt"
python3 - "$out/abi.txt" <<'PY'
from pathlib import Path
import sys
s = Path(sys.argv[1]).read_text()
segments = [r.split() for r in s.splitlines() if r.strip().startswith("LOAD ")]
if ("5 program headers" not in s or len(segments) != 2 or "NEEDED" in s or
    any(int(a[1], 16) != int(a[2], 16) or int(a[-1], 16) != 4096 for a in segments)):
    sys.exit("unexpected QuRT ELF layout:\n" + s)
print("QuRT v73 ELF layout passed (5 phdrs, 2 LOAD, 0 NEEDED, 4K aligned)")
PY
shasum -a 256 "$out/$name"
