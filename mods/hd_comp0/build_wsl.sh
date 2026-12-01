#!/bin/bash
# Build HdComp0.mod (SMOD v2) for ILCE-6400 FW 2.00 camera build (dd8f8d0c...).
# Usage: build_wsl.sh OUTPUT_DIR
set -euo pipefail
cd "$(dirname "$0")/../.."

if ! command -v arm-linux-gnueabi-gcc >/dev/null 2>&1; then
  for cand in "$HOME/a6400-rea-tools/arm-gcc-15.2.0-prepush/bin" "$HOME/.local/bin"; do
    if [[ -x "$cand/arm-linux-gnueabi-gcc" ]]; then
      export PATH="$cand:$PATH"
      break
    fi
  done
fi

OUT=$1
mkdir -p "$OUT"
MD=mods/hd_comp0
common=(-mthumb -mcpu=cortex-a5 -mno-unaligned-access -mfpu=vfpv3-d16 -mfloat-abi=softfp -Os
        -ffreestanding -fno-builtin -nostdlib -nostartfiles -fno-stack-protector -fomit-frame-pointer
        -fno-tree-vectorize -fno-unwind-tables -fno-asynchronous-unwind-tables
        -Wall -Wextra -Werror -fpie -fvisibility=hidden)
if [[ -d /usr/arm-linux-gnueabi/bin ]]; then
  common+=(-B/usr/arm-linux-gnueabi/bin)
fi

arm-linux-gnueabi-gcc "${common[@]}" -c "$MD/hd_comp0.c" -o "$OUT/hd_comp0.o"
if arm-linux-gnueabi-readelf -rW "$OUT/hd_comp0.o" | grep -E "R_ARM_(ABS32|GOT|TARGET1|PLT32|JUMP_SLOT|GLOB_DAT)"; then
  echo "hd_comp0.o has absolute or GOT relocations; not position-independent" >&2
  exit 1
fi

arm-linux-gnueabi-ld --build-id=none -T tools/native_camera/mlv2/mod_v2.ld \
  "$OUT/hd_comp0.o" -o "$OUT/hd_comp0.elf"
if arm-linux-gnueabi-objdump -d "$OUT/hd_comp0.elf" | grep -qE "<(memcpy|memset|memcmp|__aeabi_[a-z]*)>"; then
  echo "unexpected runtime helper in hd_comp0.elf" >&2
  exit 1
fi

arm-linux-gnueabi-objdump -d "$OUT/hd_comp0.elf" > "$OUT/hd_comp0.dis"
arm-linux-gnueabi-nm -n "$OUT/hd_comp0.elf" > "$OUT/hd_comp0.sym"

python3 -m tools.research.pack_mod_v2 \
  --elf "$OUT/hd_comp0.elf" \
  --name "HD 10-bit 4:2:2" \
  --on hc_on --off hc_off \
  --bss 64 \
  --out "$OUT/HdComp0.mod" | tee "$OUT/pack_hd_comp0.json"

sha256sum "$OUT/HdComp0.mod"
