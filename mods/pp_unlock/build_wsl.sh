#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/../.."
export PATH="$PWD/artifacts/toolchain/arm-linux-gnueabi/bin:$PATH"
OUT=${1:-artifacts/tests/pp-unlock-build}
rm -rf "$OUT"
mkdir -p "$OUT"
PP=mods/pp_unlock
common=(-mthumb -mcpu=cortex-a5 -mfloat-abi=softfp -Os -ffreestanding -fno-builtin -nostdlib
        -nostartfiles -fno-stack-protector -fomit-frame-pointer -Wall -Wextra -Werror
        -fpie -fvisibility=hidden)
arm-linux-gnueabi-gcc "${common[@]}" -c "$PP/pp_unlock.c" -o "$OUT/pp_unlock.o"
if arm-linux-gnueabi-readelf -rW "$OUT/pp_unlock.o" | grep -E "R_ARM_(ABS32|GOT|TARGET1|PLT32|JUMP_SLOT|GLOB_DAT)"; then
  echo "pp_unlock.o has absolute or GOT relocations" >&2; exit 1
fi
arm-linux-gnueabi-ld --build-id=none -T tools/native_camera/mlv2/mod_v2.ld "$OUT/pp_unlock.o" -o "$OUT/pp_unlock.elf"
python3 -m tools.research.pack_mod_v2 --elf "$OUT/pp_unlock.elf" --name "Picture Profile" \
  --on pp_unlock_life --off pp_unlock_life \
  --reloc-layout tools/native_camera/mlv2/reference_layout_ilce6400.txt \
  --out "$OUT/PPUnlock.mod" | tee "$OUT/pack.json"
