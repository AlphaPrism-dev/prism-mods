#!/bin/bash
# Build PictureProfileUnlock.mod (SMOD v2, plain ON/OFF) for ILCE-6100 FW 1.00.
# Usage: build_wsl.sh OUTPUT_DIR [--target a6100|ilce_6100]
set -euo pipefail
cd "$(dirname "$0")/../.."
OUT=$1
shift
TARGET="${MOD_TARGET:-a6100}"
while [[ $# -gt 0 ]]; do
  case "$1" in
    --target) TARGET="$2"; shift 2 ;;
    --target=*) TARGET="${1#*=}"; shift ;;
    *) echo "Unknown option: $1" >&2; exit 2 ;;
  esac
done

mkdir -p "$OUT"
MD=mods/pp_unlock
common=(-mthumb -mcpu=cortex-a5 -mno-unaligned-access -mfpu=vfpv3-d16 -mfloat-abi=softfp -Os
        -ffreestanding -fno-builtin -nostdlib -nostartfiles -fno-stack-protector -fomit-frame-pointer
        -fno-tree-vectorize -fno-unwind-tables -fno-asynchronous-unwind-tables
        -Wall -Wextra -Werror -fpie -fvisibility=hidden)
if [[ -d /usr/arm-linux-gnueabi/bin ]]; then
  common+=(-B/usr/arm-linux-gnueabi/bin)
fi

if [[ "$TARGET" == "a6100" || "$TARGET" == "ilce_6100" ]]; then
  target_defs=(-DTARGET_A6100=1)
  HOOK_ADDR=0x159f9940
  LAYOUT=tools/native_camera/mlv2/reference_layout_a6100.txt
else
  echo "Unsupported target: $TARGET" >&2; exit 2
fi

arm-linux-gnueabi-gcc "${common[@]}" "${target_defs[@]}" -c "$MD/pp_unlock.c" -o "$OUT/pp_unlock.o"
if arm-linux-gnueabi-readelf -rW "$OUT/pp_unlock.o" | grep -E "R_ARM_(ABS32|GOT|TARGET1|PLT32|JUMP_SLOT|GLOB_DAT)"; then
  echo "pp_unlock.o has absolute or GOT relocations; not position-independent" >&2
  exit 1
fi
arm-linux-gnueabi-ld --build-id=none -T tools/native_camera/mlv2/mod_v2.ld \
  "$OUT/pp_unlock.o" -o "$OUT/pp_unlock.elf"
if arm-linux-gnueabi-objdump -d "$OUT/pp_unlock.elf" | grep -qE "<(memcpy|memset|__aeabi_[a-z]*)>"; then
  echo "unexpected runtime helper in pp_unlock.elf" >&2
  exit 1
fi
arm-linux-gnueabi-objdump -d "$OUT/pp_unlock.elf" > "$OUT/pp_unlock.dis"
arm-linux-gnueabi-nm -n "$OUT/pp_unlock.elf" > "$OUT/pp_unlock.sym"
python3 -m tools.research.pack_mod_v2 \
  --elf "$OUT/pp_unlock.elf" \
  --name "Picture Profile" \
  --on pp_on --off pp_off \
  --bss 32 \
  --hook "${HOOK_ADDR}:034b044a7b4480b500af9b58:pp_hook" \
  --reloc-layout "$LAYOUT" \
  --out "$OUT/PictureProfileUnlock.mod" | tee "$OUT/pack.json"
