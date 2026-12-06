#!/bin/bash
# Build RearLcd60fps as a relocatable SMOD v2 mod for Mod Loader v2 on macOS.
# Usage: build_v2_macos.sh OUTPUT_DIR [--target ilce_6400|ilce_6400a|ilce_7m3]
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

LLVM=/opt/homebrew/opt/llvm@22/bin
LLD=/opt/homebrew/opt/lld@22/bin
CC="$LLVM/clang"
LD="$LLD/ld.lld"
READELF="$LLVM/llvm-readelf"
OBJDUMP="$LLVM/llvm-objdump"
NM="$LLVM/llvm-nm"
for tool in "$CC" "$LD" "$READELF" "$OBJDUMP" "$NM"; do
  [[ -x "$tool" ]] || { echo "$tool not found (brew install llvm@22 lld@22)" >&2; exit 1; }
done

mkdir -p "$OUT"
DIR=mods/rear_lcd_60fps
BSS=32
[[ "$TARGET" == "ilce_7m3" || "$TARGET" == "ilce_7c_203" || "$TARGET" == "a7c_203" ]] && BSS=36
common=(
  --target=thumbv7-linux-gnueabi
  -mthumb -mcpu=cortex-a5 -mfpu=vfpv3-d16 -mfloat-abi=softfp -mno-movt
  -Os -ffreestanding -fno-builtin -nostdlib
  -fno-stack-protector -fomit-frame-pointer
  -fno-tree-vectorize -fno-unwind-tables -fno-asynchronous-unwind-tables
  -Wall -Wextra -Werror -fpie -fvisibility=hidden
)

target_defs=()
if [[ "$TARGET" == "ilce_6400a" ]]; then
  target_defs=(-DTARGET_ILCE6400A=1)
  HOOK_TARGET=0x0405c204
  LAYOUT=tools/native_camera/mlv2/reference_layout_ilce6400a.txt
elif [[ "$TARGET" == "ilce_6400" ]]; then
  HOOK_TARGET=0x0401f204
  LAYOUT=tools/native_camera/mlv2/reference_layout_ilce6400.txt
elif [[ "$TARGET" == "ilce_7m3" ]]; then
  # 4.04: Backup_read hook only, no live apply, 36-byte state (E0808)
  target_defs=(-DTARGET_ILCE7M3=1)
  HOOK_TARGET=0x040b5204
  LAYOUT=tools/native_camera/mlv2/reference_layout_ilce7m3.txt
elif [[ "$TARGET" == "ilce_7c_203" || "$TARGET" == "a7c_203" ]]; then
  target_defs=(-DTARGET_A7C_203=1)
  HOOK_TARGET=0x040b5204
  LAYOUT=tools/native_camera/mlv2/reference_layout_ilce7c_203.txt
else
  echo "Unsupported target: $TARGET (supported: ilce_6400, ilce_6400a, ilce_7m3)" >&2
  exit 2
fi

"$CC" "${common[@]}" ${target_defs[@]+"${target_defs[@]}"} -c "$DIR/rear_lcd_60fps.c" -o "$OUT/rear_lcd_60fps.o"
"$CC" "${common[@]}" ${target_defs[@]+"${target_defs[@]}"} -c "$DIR/rear_lcd_60fps_trampoline.S" -o "$OUT/rear_lcd_60fps_tramp.o"

for o in "$OUT/rear_lcd_60fps.o" "$OUT/rear_lcd_60fps_tramp.o"; do
  if "$READELF" -rW "$o" | grep -E "R_ARM_(ABS32|GOT|TARGET1|PLT32|JUMP_SLOT|GLOB_DAT)"; then
    echo "$o has absolute or GOT relocations; it would not be position-independent" >&2
    exit 1
  fi
done

"$LD" --build-id=none -T tools/native_camera/mlv2/mod_v2.ld \
  "$OUT/rear_lcd_60fps.o" "$OUT/rear_lcd_60fps_tramp.o" -o "$OUT/rear_lcd_60fps.elf"

if "$OBJDUMP" -d "$OUT/rear_lcd_60fps.elf" | grep -qE "<(memcpy|memset|__aeabi_[a-z]*)>"; then
  echo "unexpected runtime helper in rear_lcd_60fps.elf" >&2
  exit 1
fi

if [[ "$TARGET" == "ilce_7m3" ]]; then
  dis=$("$OBJDUMP" -d --no-addresses --no-show-raw-insn "$OUT/rear_lcd_60fps.elf")
  if grep -E $'\t(vld[1-4]|vst[1-4]|vdup|vmov\\.i|vorr|veor|vadd\\.i)|[[:space:],{]q[0-9]+|[[:space:],{]d(1[6-9]|2[0-9]|3[01])\\b' <<< "$dis"; then
    echo "NEON instruction in $OUT/rear_lcd_60fps.elf" >&2
    exit 1
  fi
fi

"$OBJDUMP" -d "$OUT/rear_lcd_60fps.elf" > "$OUT/rear_lcd_60fps.dis"
"$NM" -n "$OUT/rear_lcd_60fps.elf" > "$OUT/rear_lcd_60fps.sym"

PY=python3
if [[ -x "./venv/bin/python" ]]; then
  PY="./venv/bin/python"
fi

"$PY" -m tools.research.pack_mod_v2 \
  --elf "$OUT/rear_lcd_60fps.elf" \
  --name "Rear LCD 60fps" \
  --on rlcd_on \
  --off rlcd_off \
  --bss "$BSS" \
  --hook "${HOOK_TARGET}:80b584b002af07f108034ff0ff32:rlcd_hook_backup_read" \
  --reloc-layout "$LAYOUT" \
  --out "$OUT/RearLcd60fps.mod" | tee "$OUT/pack.json"
