#!/bin/bash
# Build SLog3Ext.mod (SMOD v2, plain ON/OFF) on macOS (llvm@22 + lld@22).
# Usage: build_macos.sh OUTPUT_DIR [--target ilce_6400|ilce_7c_203|ilce_7m3_404] [extra clang -D flags]
set -euo pipefail
cd "$(dirname "$0")/../.."
OUT=$1
shift
TARGET="${MOD_TARGET:-ilce_6400}"
EXTRA=()
while [[ $# -gt 0 ]]; do
  case "$1" in
    --target) TARGET="$2"; shift 2 ;;
    --target=*) TARGET="${1#*=}"; shift ;;
    *) EXTRA+=("$1"); shift ;;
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

target_defs=()
case "$TARGET" in
  ilce_6400) ;;
  ilce_7c_203|a7c_203) target_defs=(-DTARGET_ILCE7C_203=1) ;;
  ilce_7m3|ilce_7m3_404|a7m3_404) target_defs=(-DTARGET_ILCE7M3_404=1) ;;
  *) echo "Unsupported target: $TARGET" >&2; exit 2 ;;
esac

mkdir -p "$OUT"
MD=mods/slog3_ext
common=(
  --target=thumbv7-linux-gnueabi
  -mthumb -mcpu=cortex-a5 -mfpu=vfpv3-d16 -mfloat-abi=softfp -mno-movt
  -Os -ffreestanding -fno-builtin -nostdlib -fno-stack-protector -fomit-frame-pointer
  -fno-tree-vectorize -fno-unwind-tables -fno-asynchronous-unwind-tables -fno-jump-tables
  -Wall -Wextra -Werror -fpie -fvisibility=hidden
)

"$CC" "${common[@]}" ${target_defs[@]+"${target_defs[@]}"} ${EXTRA[@]+"${EXTRA[@]}"} -c "$MD/slog3_ext.c" -o "$OUT/slog3_ext.o"
if "$READELF" -rW "$OUT/slog3_ext.o" | grep -E "R_ARM_(ABS32|GOT|TARGET1|PLT32|JUMP_SLOT|GLOB_DAT)"; then
  echo "slog3_ext.o has absolute or GOT relocations; not position-independent" >&2
  exit 1
fi
"$LD" --build-id=none -T tools/native_camera/mlv2/mod_v2.ld "$OUT/slog3_ext.o" -o "$OUT/slog3_ext.elf"
if "$OBJDUMP" -d "$OUT/slog3_ext.elf" | grep -qE "<(memcpy|memset|__aeabi_[a-z]*)>"; then
  echo "unexpected runtime helper in slog3_ext.elf" >&2
  exit 1
fi
dis=$("$OBJDUMP" -d --no-addresses --no-show-raw-insn "$OUT/slog3_ext.elf")
if grep -E $'\t(vld[1-4]|vst[1-4]|vdup|vmov\\.i|vorr|veor|vadd\\.i)|[[:space:],{]q[0-9]+|[[:space:],{]d(1[6-9]|2[0-9]|3[01])\\b' <<< "$dis"; then
  echo "NEON instruction in $OUT/slog3_ext.elf" >&2
  exit 1
fi

"$OBJDUMP" -d "$OUT/slog3_ext.elf" > "$OUT/slog3_ext.dis"
"$NM" -n "$OUT/slog3_ext.elf" > "$OUT/slog3_ext.sym"

PY=python3
if [[ -x "./venv/bin/python" ]]; then
  PY="./venv/bin/python"
fi
"$PY" -m tools.research.pack_mod_v2 \
  --elf "$OUT/slog3_ext.elf" \
  --name "S-Log3 Ext" \
  --on sl_on --off sl_off \
  --bss 16 \
  --out "$OUT/SLog3Ext.mod" | tee "$OUT/pack_slog3_ext.json"
shasum -a 256 "$OUT/SLog3Ext.mod"
