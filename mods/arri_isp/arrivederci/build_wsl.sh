#!/bin/bash
# Build Arrivederci.mod. Usage: build_wsl.sh NEW_OUTPUT_DIR
#
# Target split (BM-1.4): the default build is the captured 8.2.6.0 image. Pass
# EXTRA_DEFS=-DTARGET_A6400_8257 for Sony's retail updater 8.2.5.7 and
# EXTRA_DEFS=-DTARGET_ILCE6400A for the ILCE-6400A 1.01 reference.
set -euo pipefail
cd "$(dirname "$0")/../../.."
OUT=$1
EXTRA_DEFS=${EXTRA_DEFS:-}
mkdir "$OUT"
python3 mods/arri_isp/arrivederci/make_data.py "$OUT/arrivederci_data.h"
arm-linux-gnueabi-gcc -mthumb -mcpu=cortex-a5 -mfloat-abi=softfp -Os -ffreestanding -fno-builtin \
  -nostdlib -nostartfiles -fno-pic -fno-stack-protector -fomit-frame-pointer -Wall -Wextra -Werror \
  $EXTRA_DEFS -I"$OUT" -Wl,--build-id=none -T mods/arri_isp/arrivederci/arrivederci.ld \
  mods/arri_isp/arrivederci/arrivederci.c -o "$OUT/arrivederci.elf"
if arm-linux-gnueabi-objdump -d "$OUT/arrivederci.elf" | grep -q "__aeabi\|<memcpy\|<memset"; then
  echo "Unexpected runtime helper" >&2
  exit 1
fi
python3 mods/arri_isp/arrivederci/pack.py "$OUT/arrivederci.elf" "$OUT"
