#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/../.."
export PATH="$PWD/artifacts/toolchain/arm-linux-gnueabi/bin:$PATH"
OUT=${1:-/tmp/mod-tagger}
rm -rf "$OUT"
mkdir -p "$OUT"
MT=mods/mod_tagger
common=(-mthumb -mcpu=cortex-a5 -mfloat-abi=softfp -Os -ffreestanding -fno-builtin -nostdlib
        -nostartfiles -fno-stack-protector -fomit-frame-pointer -Wall -Wextra -Werror
        -fpie -fvisibility=hidden)
arm-linux-gnueabi-gcc "${common[@]}" -c "$MT/mod_tagger.c" -o "$OUT/mod_tagger.o"
arm-linux-gnueabi-gcc "${common[@]}" -c "$MT/mod_tagger_trampoline.S" -o "$OUT/mod_tagger_tramp.o"
for o in "$OUT/mod_tagger.o" "$OUT/mod_tagger_tramp.o"; do
  if arm-linux-gnueabi-readelf -rW "$o" | grep -E "R_ARM_(ABS32|GOT|TARGET1|PLT32|JUMP_SLOT|GLOB_DAT)"; then
    echo "$o has absolute or GOT relocations" >&2; exit 1
  fi
done
arm-linux-gnueabi-ld --build-id=none -T tools/native_camera/mlv2/mod_v2.ld "$OUT/mod_tagger.o" "$OUT/mod_tagger_tramp.o" -o "$OUT/mod_tagger.elf"
python3 -m tools.research.pack_mod_v2 --elf "$OUT/mod_tagger.elf" --name "Mod Tagger" \
  --on tagger_on --off tagger_off --bss 128 \
  --hook "0x066b9454:2de9f04184b00d4618490446:tagger_hook" \
  --reloc-layout tools/native_camera/mlv2/reference_layout_ilce6400.txt \
  --out "$OUT/ModTagger.mod" | tee "$OUT/pack.json"
