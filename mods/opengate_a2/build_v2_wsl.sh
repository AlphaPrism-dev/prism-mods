#!/bin/bash
# Build OpenGateA2 as an SMOD v2 (relocatable) mod for Mod Loader v2.
# Usage: build_v2_wsl.sh OUTPUT_DIR
set -euo pipefail
cd "$(dirname "$0")/../.."
OUT=$1
mkdir -p "$OUT"
DIR=mods/opengate_a2
common=(-mthumb -mcpu=cortex-a5 -mfloat-abi=softfp -Os -ffreestanding -fno-builtin
        -nostdlib -nostartfiles -fno-stack-protector -fomit-frame-pointer -Wall -Wextra -Werror
        -fpie -fvisibility=hidden)

arm-linux-gnueabi-gcc "${common[@]}" -c "$DIR/opengate_a2.c" -o "$OUT/oga2.o"
arm-linux-gnueabi-gcc "${common[@]}" -c "$DIR/opengate_a2_trampoline.S" -o "$OUT/oga2_tramp.o"

for o in "$OUT/oga2.o" "$OUT/oga2_tramp.o"; do
  if arm-linux-gnueabi-readelf -rW "$o" | grep -E "R_ARM_(ABS32|GOT|TARGET1|PLT32|JUMP_SLOT|GLOB_DAT)"; then
    echo "$o has absolute or GOT relocations; it would not be position-independent" >&2
    exit 1
  fi
done

arm-linux-gnueabi-ld --build-id=none -T tools/native_camera/mlv2/mod_v2.ld \
  "$OUT/oga2.o" "$OUT/oga2_tramp.o" -o "$OUT/oga2.elf"

if arm-linux-gnueabi-objdump -d "$OUT/oga2.elf" | grep -qE "<(memcpy|memset|__aeabi_[a-z]*)>"; then
  echo "unexpected runtime helper in oga2.elf" >&2
  exit 1
fi

python3 -m tools.research.pack_mod_v2 \
  --elf "$OUT/oga2.elf" \
  --name "OpenGate A2" \
  --on oga2_on \
  --off oga2_off \
  --hook "0x073b5128:2de9f041b6b000af0c461546:xavc_size_tramp" \
  --hook "0x079a4054:2de9f843054600af0c460068:tkhd_emit_tramp" \
  --data-symbol VU_CELL_OFFS \
  --reloc-layout tools/native_camera/mlv2/reference_layout_ilce6400.txt \
  --out "$OUT/OpenGateA2.mod" | tee "$OUT/pack.json"
