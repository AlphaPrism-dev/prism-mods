#!/bin/bash
# Build BitrateBoost.mod (SMOD v2 + SMNU submenu) on macOS (llvm@22 + lld@22).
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
MD=mods/bitrate_boost
common=(
  --target=thumbv7-linux-gnueabi
  -mthumb -mcpu=cortex-a5 -mfpu=vfpv3-d16 -mfloat-abi=softfp -mno-movt
  -Os -ffreestanding -fno-builtin -nostdlib -fno-stack-protector -fomit-frame-pointer
  -fno-tree-vectorize -fno-unwind-tables -fno-asynchronous-unwind-tables -fno-jump-tables
  -Wall -Wextra -Werror -fpie -fvisibility=hidden
)

"$CC" "${common[@]}" ${target_defs[@]+"${target_defs[@]}"} ${EXTRA[@]+"${EXTRA[@]}"} -c "$MD/bitrate_boost.c" -o "$OUT/bitrate_boost.o"
if "$READELF" -rW "$OUT/bitrate_boost.o" | grep -E "R_ARM_(ABS32|GOT|TARGET1|PLT32|JUMP_SLOT|GLOB_DAT)"; then
  echo "bitrate_boost.o has absolute or GOT relocations; not position-independent" >&2
  exit 1
fi
"$LD" --build-id=none -T tools/native_camera/mlv2/mod_v2.ld "$OUT/bitrate_boost.o" -o "$OUT/bitrate_boost.elf"
if "$OBJDUMP" -d "$OUT/bitrate_boost.elf" | grep -qE "<(memcpy|memset|__aeabi_[a-z]*)>"; then
  echo "unexpected runtime helper in bitrate_boost.elf" >&2
  exit 1
fi
dis=$("$OBJDUMP" -d --no-addresses --no-show-raw-insn "$OUT/bitrate_boost.elf")
if grep -E $'\t(vld[1-4]|vst[1-4]|vdup|vmov\\.i|vorr|veor|vadd\\.i)|[[:space:],{]q[0-9]+|[[:space:],{]d(1[6-9]|2[0-9]|3[01])\\b' <<< "$dis"; then
  echo "NEON instruction in $OUT/bitrate_boost.elf" >&2
  exit 1
fi

"$OBJDUMP" -d "$OUT/bitrate_boost.elf" > "$OUT/bitrate_boost.dis"
"$NM" -n "$OUT/bitrate_boost.elf" > "$OUT/bitrate_boost.sym"

PY=python3
if [[ -x "./venv/bin/python" ]]; then
  PY="./venv/bin/python"
fi
"$PY" -m tools.research.pack_mod_v2 \
  --elf "$OUT/bitrate_boost.elf" \
  --name "Bitrate Boost" \
  --on bb_on --off bb_off \
  --bss 64 \
  --submenu-bss-off 4 \
  --submenu-cfg bb_cfg \
  --submenu-item "HD 24-60p:0:100 Mbps|Stock 50 Mbps" \
  --submenu-item "4K 24-30p:0:Stock 100 Mbps|150 Mbps|200 Mbps|240 Mbps" \
  --submenu-item "HD Slices:0:Stock (4)|8 (as 120p)" \
  --submenu-item "GOP:0:Stock|Short|Short no-B" \
  --out "$OUT/BitrateBoost.mod" | tee "$OUT/pack_bitrate_boost.json"
shasum -a 256 "$OUT/BitrateBoost.mod"
