#!/bin/bash
# Build MenuTouchFull as an SMOD v2 (relocatable) mod on macOS (Homebrew llvm@22 clang + lld@22).
# Usage: bash mods/menu_touch_full/build_mtf_v2_macos.sh OUT_DIR [--target ilce_6400|ilce_6400_8257|ilce_6400a]
set -euo pipefail
cd "$(dirname "$0")/../.."
OUT=$1
shift
TARGET="${MOD_TARGET:-ilce_6400}"
while [[ $# -gt 0 ]]; do
  case "$1" in
    --target) TARGET="${2:?missing value for --target}"; shift 2 ;;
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
for tool in "$CC" "$LD" "$READELF" "$OBJDUMP"; do
  [[ -x "$tool" ]] || { echo "$tool not found (brew install llvm@22 lld@22)" >&2; exit 1; }
done

rm -rf "$OUT"
mkdir -p "$OUT"
NC=mods/menu_touch_full
common=(
  --target=thumbv7-linux-gnueabi
  -mthumb -mcpu=cortex-a5 -mfloat-abi=softfp -mfpu=vfpv4-d16 -mno-movt
  -Os -ffreestanding -fno-builtin -nostdlib
  -fno-stack-protector -fomit-frame-pointer -Wall -Wextra -Werror
  -fpie -fvisibility=hidden
)
target_defs=()
if [[ "$TARGET" == "ilce_6400a" ]]; then
  target_defs=(-DTARGET_ILCE6400A=1)
  HOOK_REL=0x0659ae98
  HOOK_PRS=0x0659afa4
  LAYOUT=tools/native_camera/mlv2/reference_layout_ilce6400a.txt
elif [[ "$TARGET" == "ilce_6400_8257" ]]; then
  target_defs=(-DTARGET_ILCE6400_8257=1)
  HOOK_REL=0x06309dc0
  HOOK_PRS=0x06309ecc
  LAYOUT=tools/native_camera/mlv2/reference_layout_ilce6400.txt
elif [[ "$TARGET" == "ilce_7c_203" || "$TARGET" == "a7c_203" ]]; then
  target_defs=(-DTARGET_A7C_203=1)
  HOOK_REL=0x06330040
  HOOK_PRS=0x0633014c
  LAYOUT=tools/native_camera/mlv2/reference_layout_ilce7c_203.txt
elif [[ "$TARGET" == "ilce_7m3" ]]; then
  target_defs=(-DTARGET_ILCE7M3=1 -mfpu=vfpv3-d16)
  HOOK_REL=0x068a6dd8
  HOOK_PRS=0x068a6ee4
  LAYOUT=tools/native_camera/mlv2/reference_layout_ilce7m3.txt
elif [[ "$TARGET" == "ilce_6400" ]]; then
  HOOK_REL=0x06309d48
  HOOK_PRS=0x06309e54
  LAYOUT=tools/native_camera/mlv2/reference_layout_ilce6400.txt
else
  echo "Unsupported target: $TARGET" >&2; exit 2
fi

"$CC" "${common[@]}" ${target_defs[@]+"${target_defs[@]}"} -DMT_SMOD_V2 -DMT_MAX_TABS=7u -c "$NC/menu_touch_full.c" -o "$OUT/mtf.o"
"$CC" "${common[@]}" ${target_defs[@]+"${target_defs[@]}"} -c "$NC/menu_touch_full_trampoline.S" -o "$OUT/mtf_tramp.o"
for o in "$OUT/mtf.o" "$OUT/mtf_tramp.o"; do
  if "$READELF" -rW "$o" | grep -E "R_ARM_(ABS32|GOT|TARGET1|PLT32|JUMP_SLOT|GLOB_DAT)"; then
    echo "$o has absolute or GOT relocations" >&2; exit 1
  fi
done
"$LD" --build-id=none -T tools/native_camera/mlv2/mod_v2.ld "$OUT/mtf.o" "$OUT/mtf_tramp.o" -o "$OUT/mtf.elf"
if "$OBJDUMP" -d "$OUT/mtf.elf" | grep -qE "<(memcpy|memset|__aeabi_.*)>"; then
  echo "unexpected runtime helper in mtf.elf" >&2; exit 1
fi
"$OBJDUMP" -d "$OUT/mtf.elf" > "$OUT/mtf.dis"
if [[ "$TARGET" == "ilce_7m3" ]]; then
  dis=$("$OBJDUMP" -d --no-addresses --no-show-raw-insn "$OUT/mtf.elf")
  if grep -E $'\t(vld[1-4]|vst[1-4]|vdup|vmov\\.i|vorr|veor|vadd\\.i)|[[:space:],{]q[0-9]+|[[:space:],{]d(1[6-9]|2[0-9]|3[01])\\b' <<< "$dis"; then
    echo "NEON instruction in $OUT/mtf.elf" >&2; exit 1
  fi
fi
"$READELF" -sW "$OUT/mtf.elf" | awk '/[0-9a-f]{8}/ {print $2, $4, $8}' > "$OUT/mtf.sym"
PY=python3
if [[ -x "./venv/bin/python" ]]; then
  PY="./venv/bin/python"
fi
"$PY" -m tools.research.pack_mod_v2 --elf "$OUT/mtf.elf" --name "Menu Touch Full" \
  --on mt_life --off mt_life --bss 632 \
  --hook "${HOOK_REL}:2de9f04788b04ff014080122:mt_full_release" \
  --hook "${HOOK_PRS}:2de9f04788b04ff014090122:mt_full_press" \
  --reloc-layout "$LAYOUT" \
  --out "$OUT/MenuTouchFull.mod" | tee "$OUT/pack.json"
