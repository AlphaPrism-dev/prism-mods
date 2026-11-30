#!/bin/bash
# Build DcvSoft.mod (SMOD v2, plain ON/OFF) for the ILCE-6400 FW 2.00 public-updater build (8.2.5.7).
# Usage: build_wsl.sh OUTPUT_DIR [extra gcc -D flags, e.g. -DGAIN_NUM=3 -DGAIN_DEN=5 for a mutant whose tables do not match the expected hashes]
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
shift
EXTRA=("$@")
mkdir -p "$OUT"
MD=mods/dcv_soft
common=(-mthumb -mcpu=cortex-a5 -mno-unaligned-access -mfpu=vfpv3-d16 -mfloat-abi=softfp -Os
        -ffreestanding -fno-builtin -nostdlib -nostartfiles -fno-stack-protector -fomit-frame-pointer
        -fno-tree-vectorize -fno-unwind-tables -fno-asynchronous-unwind-tables
        -Wall -Wextra -Werror -fpie -fvisibility=hidden)
if [[ -d /usr/arm-linux-gnueabi/bin ]]; then
  common+=(-B/usr/arm-linux-gnueabi/bin)
fi
arm-linux-gnueabi-gcc "${common[@]}" "${EXTRA[@]}" -c "$MD/dcv_soft.c" -o "$OUT/dcv_soft.o"
if arm-linux-gnueabi-readelf -rW "$OUT/dcv_soft.o" | grep -E "R_ARM_(ABS32|GOT|TARGET1|PLT32|JUMP_SLOT|GLOB_DAT)"; then
  echo "dcv_soft.o has absolute or GOT relocations; not position-independent" >&2
  exit 1
fi
arm-linux-gnueabi-ld --build-id=none -T tools/native_camera/mlv2/mod_v2.ld \
  "$OUT/dcv_soft.o" -o "$OUT/dcv_soft.elf"
if arm-linux-gnueabi-objdump -d "$OUT/dcv_soft.elf" | grep -qE "<(memcpy|memset|__aeabi_[a-z]*)>"; then
  echo "unexpected runtime helper in dcv_soft.elf" >&2
  exit 1
fi
arm-linux-gnueabi-objdump -d "$OUT/dcv_soft.elf" > "$OUT/dcv_soft.dis"
arm-linux-gnueabi-nm -n "$OUT/dcv_soft.elf" > "$OUT/dcv_soft.sym"
python3 -m tools.research.pack_mod_v2 \
  --elf "$OUT/dcv_soft.elf" \
  --name "DCV Soft 50%" \
  --on dcv_on --off dcv_off \
  --bss 16 \
  --out "$OUT/DcvSoft.mod" | tee "$OUT/pack_dcv_soft.json"
sha256sum "$OUT/DcvSoft.mod"
