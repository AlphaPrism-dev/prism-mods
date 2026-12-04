#!/bin/bash
# Build IsoMinSS as an SMOD v2 (relocatable) mod for Mod Loader v2. Usage: build_v2_wsl.sh OUTPUT_DIR
set -euo pipefail
cd "$(dirname "$0")/../.."
OUT=$1
mkdir -p "$OUT"
arm-linux-gnueabi-gcc -mthumb -mcpu=cortex-a5 -mfloat-abi=softfp -Os -ffreestanding -fno-builtin \
  -nostdlib -nostartfiles -fno-stack-protector -fomit-frame-pointer -Wall -Wextra -Werror \
  -fpie -fvisibility=hidden -c mods/iso_min_ss/iso_min_ss.c -o "$OUT/iso_min_ss.o"
if arm-linux-gnueabi-readelf -rW "$OUT/iso_min_ss.o" | grep -E "R_ARM_(ABS32|GOT|TARGET1|PLT32)"; then
  echo "absolute relocations: not position-independent" >&2; exit 1
fi
arm-linux-gnueabi-ld --build-id=none -T tools/native_camera/mlv2/mod_v2.ld "$OUT/iso_min_ss.o" -o "$OUT/iso_min_ss.elf"
python3 -m tools.research.pack_mod_v2 --elf "$OUT/iso_min_ss.elf" --name "ISO Min SS" \
  --on min_ss_on --off min_ss_off --bss 64 --out "$OUT/IsoMinSS.mod"
