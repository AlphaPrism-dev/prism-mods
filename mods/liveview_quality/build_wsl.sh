#!/bin/bash
# Build the LVQ+ live-view quality guard (lvqguard) for the ILCE-6400 FW 2.00 public-updater build (8.2.5.7).
# Usage: build_wsl.sh OUTPUT_DIR
# Needs arm-linux-gnueabi gcc/binutils. The binary holds no Sony bytes; it is not committed (no ELF files in the repository).
set -euo pipefail
M=$(cd "$(dirname "$0")" && pwd)
OUT=$1
mkdir -p "$OUT"
arm-linux-gnueabi-gcc -nostdlib -static -O2 -ffreestanding -fno-builtin -fno-stack-protector \
  -fno-tree-loop-distribute-patterns -Wall -Wextra -Werror -Wno-unused-parameter \
  -march=armv7-a -mthumb -mfloat-abi=softfp \
  -Wl,-e,_start,--build-id=none,-z,max-page-size=4096 \
  "$M/start.S" "$M/lvqguard.c" "$M/libc_min.c" -lgcc -o "$OUT/lvqguard"
arm-linux-gnueabi-strip -s "$OUT/lvqguard"
ls -l "$OUT/lvqguard"
sha256sum "$OUT/lvqguard"
