#!/bin/bash
# Build ModsUI as a relocatable SMOD v2 (--auto-on) mod for Mod Loader v2.
# Usage: build_v2_wsl.sh NEW_OUTPUT_DIR [--target ilce_6400|ilce_6400_8257|ilce_7c_203]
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
common=(-mthumb -mcpu=cortex-a5 -mfloat-abi=softfp -Os -ffreestanding -fno-builtin -nostdlib
        -nostartfiles -fno-stack-protector -fomit-frame-pointer -Wall -Wextra -Werror
        -fpie -fvisibility=hidden -mgeneral-regs-only)

target_defs=()
if [[ "$TARGET" == "ilce_6400" ]]; then
  HOOK_ADDR=0x06578444
  LAYOUT=tools/native_camera/mlv2/reference_layout_ilce6400.txt
elif [[ "$TARGET" == "ilce_6400_8257" ]]; then
  target_defs=(-DTARGET_ILCE6400_8257=1)
  HOOK_ADDR=0x065784b4
  LAYOUT=tools/native_camera/mlv2/reference_layout_ilce6400.txt
elif [[ "$TARGET" == "ilce_7c_203" || "$TARGET" == "a7c_203" ]]; then
  target_defs=(-DTARGET_A7C_203=1)
  HOOK_ADDR=0x065da490
  LAYOUT=tools/native_camera/mlv2/reference_layout_ilce7c_203.txt
else
  echo "Unsupported target: $TARGET" >&2; exit 2
fi

arm-linux-gnueabi-gcc "${common[@]}" ${target_defs[@]+"${target_defs[@]}"} -c mods/mods_ui/mods_ui.c -o "$OUT/mui.o"
arm-linux-gnueabi-gcc "${common[@]}" ${target_defs[@]+"${target_defs[@]}"} -c mods/mods_ui/mods_ui_trampoline.S -o "$OUT/mui_tramp.o"

for o in "$OUT/mui.o" "$OUT/mui_tramp.o"; do
  if arm-linux-gnueabi-readelf -rW "$o" | grep -E "R_ARM_(ABS32|GOT|TARGET1|PLT32|JUMP_SLOT|GLOB_DAT)"; then
    echo "$o has absolute or GOT relocations; it would not be position-independent" >&2
    exit 1
  fi
done

arm-linux-gnueabi-ld --build-id=none -T tools/native_camera/mlv2/mod_v2.ld \
  "$OUT/mui_tramp.o" "$OUT/mui.o" -o "$OUT/mui.elf"

if arm-linux-gnueabi-objdump -d "$OUT/mui.elf" | grep -qE "<(memcpy|memset|__aeabi_[a-z]*)>"; then
  echo "Unexpected runtime helper in mui.elf" >&2
  exit 1
fi

arm-linux-gnueabi-objdump -d "$OUT/mui.elf" > "$OUT/mui.dis"
if grep -E "^\s+[0-9a-f]+:\s+([0-9a-f]{4} ?){1,2}\s+v[a-z]" "$OUT/mui.dis"; then
  echo "VFP/NEON instruction found in mui.elf" >&2
  exit 1
fi
arm-linux-gnueabi-nm -n "$OUT/mui.elf" > "$OUT/mui.sym"

# Hook: InfraInput::SendAttachEvent prologue (libObj.so + 0x860444 at reference base 0x05d18000).
python3 -m tools.research.pack_mod_v2 --elf "$OUT/mui.elf" --name "Mods UI" \
  --on mui_life --off mui_life --bss 2048 --auto-on \
  --hook 0x06578444:b0b584b00d4604af1446096a:mui_send_hook \
  --no-reloc 0x06000001 --no-reloc 0x06000081 \
  --data-symbol mf24_meta --data-symbol mf24_data \
  --data-symbol mf19_meta --data-symbol mf19_data \
  --reloc-layout tools/native_camera/mlv2/reference_layout_ilce6400.txt \
  --out "$OUT/ModsUI.mod" | tee "$OUT/pack.json"
