#!/bin/bash
# Build the LVQ+ live-view quality guard (lvqguard).
# Usage: build_wsl.sh OUTPUT_DIR [extra gcc -D flags, e.g. -DTARGET_ILCE7C_203]
# Needs arm-linux-gnueabi gcc/binutils. The binary holds no Sony bytes; it is not committed (no ELF files in the repository).
set -euo pipefail
M=$(cd "$(dirname "$0")" && pwd)
if ! command -v arm-linux-gnueabi-gcc >/dev/null 2>&1; then
  for cand in "$HOME/a6400-rea-tools/arm-gcc-15.2.0-prepush/bin" "$HOME/.local/bin"; do
    if [[ -x "$cand/arm-linux-gnueabi-gcc" ]]; then
      export PATH="$cand:$PATH"
      break
    fi
  done
fi
OUT=$1
shift
EXTRA=("$@")
mkdir -p "$OUT"
arm-linux-gnueabi-gcc -nostdlib -static -O2 -ffreestanding -fno-builtin -fno-stack-protector \
  -fno-tree-loop-distribute-patterns -Wall -Wextra -Werror -Wno-unused-parameter \
  -mcpu=cortex-a5 -mno-unaligned-access -mthumb -mfpu=vfpv3-d16 -mfloat-abi=softfp \
  -Wl,-e,_start,--build-id=none,-z,max-page-size=4096 \
  "${EXTRA[@]}" "$M/start.S" "$M/lvqguard.c" "$M/libc_min.c" -lgcc -o "$OUT/lvqguard"
arm-linux-gnueabi-strip -s "$OUT/lvqguard"
ls -l "$OUT/lvqguard"
sha256sum "$OUT/lvqguard"
