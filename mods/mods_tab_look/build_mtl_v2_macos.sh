#!/bin/bash
# Build ModsTabLook (E0522 Mods tab artwork) as a relocatable SMOD v2 mod for Mod Loader v2 on macOS.
# Usage: build_mtl_v2_macos.sh OUTPUT_DIR [--target ilce_6400|ilce_6400_8257|ilce_6400a|ilce_7m3]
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
NC=tools/native_camera
common=(
  --target=thumbv7-linux-gnueabi
  -mthumb -mcpu=cortex-a5 -mfloat-abi=softfp -mno-movt
  -Os -ffreestanding -fno-builtin -nostdlib
  -fno-stack-protector -fomit-frame-pointer -fno-unwind-tables -fno-asynchronous-unwind-tables
  -Wall -Wextra -Werror -fpie -fvisibility=hidden
)
target_defs=()
if [[ "$TARGET" == "ilce_6400a" ]]; then
  target_defs=(-DTARGET_ILCE6400A=1)
  HOOK_ADDR=0x067a862e
  LAYOUT=tools/native_camera/mlv2/reference_layout_ilce6400a.txt
elif [[ "$TARGET" == "ilce_6400" ]]; then
  HOOK_ADDR=0x064b54b6
  LAYOUT=tools/native_camera/mlv2/reference_layout_ilce6400.txt
elif [[ "$TARGET" == "ilce_6400_8257" ]]; then
  target_defs=(-DTARGET_ILCE6400_8257=1)
  HOOK_ADDR=0x064b5526
  LAYOUT=tools/native_camera/mlv2/reference_layout_ilce6400.txt
elif [[ "$TARGET" == "ilce_7m3" ]]; then
  target_defs=(-DTARGET_ILCE7M3=1 -mfpu=vfpv3-d16)
  HOOK_ADDR=0x06ad59fe
  LAYOUT=tools/native_camera/mlv2/reference_layout_ilce7m3.txt
elif [[ "$TARGET" == "ilce_7c_203" || "$TARGET" == "a7c_203" ]]; then
  target_defs=(-DTARGET_A7C_203=1)
  HOOK_ADDR=0x0656b21e
  LAYOUT=tools/native_camera/mlv2/reference_layout_ilce7c_203.txt
else
  echo "Unsupported target: $TARGET" >&2; exit 2
fi

"$CC" "${common[@]}" ${target_defs[@]+"${target_defs[@]}"} -c "$NC/mods_tab_look.c" -o "$OUT/mtl.o"
"$CC" "${common[@]}" ${target_defs[@]+"${target_defs[@]}"} -c "$NC/mods_tab_look_trampoline.S" -o "$OUT/mtl_tramp.o"
for o in "$OUT/mtl.o" "$OUT/mtl_tramp.o"; do
  if "$READELF" -rW "$o" | grep -E "R_ARM_(ABS32|GOT|TARGET1|PLT32|JUMP_SLOT|GLOB_DAT)"; then
    echo "$o has absolute or GOT relocations; it would not be position-independent" >&2; exit 1
  fi
done

"$LD" --build-id=none -T tools/native_camera/mlv2/mod_v2.ld "$OUT/mtl.o" "$OUT/mtl_tramp.o" -o "$OUT/mtl.elf"
if "$OBJDUMP" -d "$OUT/mtl.elf" | grep -qE "<(memcpy|memset|__aeabi_[a-z]*)>"; then
  echo "unexpected runtime helper in mtl.elf" >&2; exit 1
fi
if [[ "$TARGET" == "ilce_7m3" ]]; then
  dis=$("$OBJDUMP" -d --no-addresses --no-show-raw-insn "$OUT/mtl.elf")
  if grep -E $'\t(vld[1-4]|vst[1-4]|vdup|vmov\\.i|vorr|veor|vadd\\.i)|[[:space:],{]q[0-9]+|[[:space:],{]d(1[6-9]|2[0-9]|3[01])\\b' <<< "$dis"; then
    echo "NEON instruction in $OUT/mtl.elf" >&2; exit 1
  fi
fi

"$OBJDUMP" -d "$OUT/mtl.elf" > "$OUT/mtl.dis"
"$NM" -n "$OUT/mtl.elf" > "$OUT/mtl.sym"

PY=python3
if [[ -x "./venv/bin/python" ]]; then
  PY="./venv/bin/python"
fi

"$PY" -m tools.research.pack_mod_v2 --elf "$OUT/mtl.elf" --name "Mods Tab Look" --auto-on --data-symbol mtl_icon_rle \
  --hook "${HOOK_ADDR}:f8b500af0d460446fff7e2ff:mtl_hook" \
  --reloc-layout "$LAYOUT" \
  --out "$OUT/ModsTabLook.mod" | tee "$OUT/pack.json"
