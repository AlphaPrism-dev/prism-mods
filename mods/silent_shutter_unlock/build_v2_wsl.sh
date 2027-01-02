#!/bin/bash
# Build SilentShutterUnlock as an SMOD v2 (relocatable) mod for Mod Loader v2.
# Usage: build_v2_wsl.sh NEW_OUTPUT_DIR [--target ilce_6400|ilce_6400_8257|ilce_7c_203|ilce_6100|ilce_7rm4|ilce_7rm4a]
set -euo pipefail
cd "$(dirname "$0")/../.."
OUT=$1
shift
TARGET="${MOD_TARGET:-ilce_6400}"
while [[ $# -gt 0 ]]; do
  case "$1" in
    --target) TARGET="$2"; shift 2 ;;
    --target=*) TARGET="${1#*=}"; shift ;;
    *) echo "Unknown option: $1" >&2; exit 2 ;;
  esac
done

mkdir -p "$OUT"
DIR=mods/silent_shutter_unlock
common=(-mthumb -mcpu=cortex-a5 -mfloat-abi=softfp -Os -ffreestanding -fno-builtin -nostdlib
        -nostartfiles -fno-stack-protector -fomit-frame-pointer -Wall -Wextra -Werror
        -fpie -fvisibility=hidden)

target_defs=()
data_syms=(--data-symbol UNLOCK_FEAT_RANGES --data-symbol SILENT_FACTORS --data-symbol SILENT_MODE_FACTOR_RANGES)
HOOK_ORIG=2de9f04104464cf2b60000af
LAYOUT=tools/native_camera/mlv2/reference_layout_ilce6400.txt
if [[ "$TARGET" == "ilce_6400" ]]; then
  HOOK_ADDR=0x069888a0
  LAYOUT=tools/native_camera/mlv2/reference_layout_ilce6400.txt
elif [[ "$TARGET" == "ilce_6400_8257" ]]; then
  target_defs=(-DTARGET_ILCE6400_8257=1)
  HOOK_ADDR=0x06988920
  LAYOUT=tools/native_camera/mlv2/reference_layout_ilce6400.txt
elif [[ "$TARGET" == "ilce_7c_203" ]]; then
  target_defs=(-DTARGET_A7C_203=1)
  HOOK_ADDR=0x069a3d80
  HOOK_ORIG=2de9f04104464cf23a0000af
  LAYOUT=tools/native_camera/mlv2/reference_layout_ilce7c_203.txt
elif [[ "$TARGET" == "ilce_7rm4" || "$TARGET" == "ilce_7rm4_120" ]]; then
  # ExcMgr bypass + strobe gate only (no DefInh; see silent_shutter_unlock.c)
  target_defs=(-DTARGET_ILCE7RM4_120=1)
  HOOK_ADDR=0x06da410c
  HOOK_ORIG=2de9f04104464cf2410000af
  LAYOUT=tools/native_camera/mlv2/reference_layout_ilce7rm4.txt
  data_syms=()
elif [[ "$TARGET" == "ilce_7rm4a" || "$TARGET" == "ilce_7rm4a_113" ]]; then
  # ExcMgr bypass + strobe gate only (no DefInh; see silent_shutter_unlock.c)
  target_defs=(-DTARGET_ILCE7RM4A_113=1)
  HOOK_ADDR=0x06db70c0
  HOOK_ORIG=2de9f04104464cf2410000af
  LAYOUT=tools/native_camera/mlv2/reference_layout_ilce7rm4a.txt
  data_syms=()
elif [[ "$TARGET" == "ilce_6100" || "$TARGET" == "a6100" ]]; then
  target_defs=(-DTARGET_A6100=1)
  HOOK_ADDR=0x06988c30
  LAYOUT=tools/native_camera/mlv2/reference_layout_a6100.txt
else
  echo "Unsupported target: $TARGET" >&2; exit 2
fi

arm-linux-gnueabi-gcc "${common[@]}" ${target_defs[@]+"${target_defs[@]}"} -c "$DIR/silent_shutter_unlock.c" -o "$OUT/silent.o"
arm-linux-gnueabi-gcc "${common[@]}" ${target_defs[@]+"${target_defs[@]}"} -c "$DIR/silent_shutter_unlock_trampoline.S" -o "$OUT/silent_tramp.o"

for o in "$OUT/silent.o" "$OUT/silent_tramp.o"; do
  if arm-linux-gnueabi-readelf -rW "$o" | grep -E "R_ARM_(ABS32|GOT|TARGET1|PLT32|JUMP_SLOT|GLOB_DAT)"; then
    echo "$o has absolute or GOT relocations; it would not be position-independent" >&2
    exit 1
  fi
done

arm-linux-gnueabi-ld --build-id=none -T tools/native_camera/mlv2/mod_v2.ld \
  "$OUT/silent_tramp.o" "$OUT/silent.o" -o "$OUT/silent.elf"

if arm-linux-gnueabi-objdump -d "$OUT/silent.elf" | grep -qE "<(memcpy|memset|__aeabi_[a-z]*)>"; then
  echo "unexpected runtime helper in silent.elf" >&2
  exit 1
fi

arm-linux-gnueabi-objdump -d "$OUT/silent.elf" > "$OUT/silent.dis"
arm-linux-gnueabi-nm -n "$OUT/silent.elf" > "$OUT/silent.sym"

python3 -m tools.research.pack_mod_v2 \
  --elf "$OUT/silent.elf" \
  --name "Silent Unlock" \
  --on silent_on \
  --off silent_off \
  --bss 88 \
  --hook "${HOOK_ADDR}:${HOOK_ORIG}:silent_unlock_hook" \
  ${data_syms[@]+"${data_syms[@]}"} \
  --reloc-layout "$LAYOUT" \
  --out "$OUT/SilentShutterUnlock.mod" | tee "$OUT/pack.json"
