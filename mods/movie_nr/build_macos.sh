#!/bin/bash
# Build MovieNR.mod (SMOD v2, ON/OFF + Movie NR / 2nd NR block options) on macOS.
# Usage: build_macos.sh OUTPUT_DIR [extra clang -D flags, e.g. -DTARGET_ILCE7C_203=1]
set -euo pipefail
cd "$(dirname "$0")/../.."
OUT=$1
shift
EXTRA=("$@")
mkdir -p "$OUT"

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

MD=mods/movie_nr
common=(
  --target=thumbv7-linux-gnueabi
  -mthumb -mcpu=cortex-a5 -mfloat-abi=soft -mfpu=none -mno-movt -mno-unaligned-access
  -Os -ffreestanding -fno-builtin -nostdlib
  -fno-stack-protector -fomit-frame-pointer -fno-unwind-tables -fno-asynchronous-unwind-tables
  -Wall -Wextra -Werror -fpie -fvisibility=hidden
)

"$CC" "${common[@]}" ${EXTRA[@]+"${EXTRA[@]}"} -c "$MD/movie_nr.c" -o "$OUT/movie_nr.o"
if "$READELF" -rW "$OUT/movie_nr.o" | grep -E "R_ARM_(ABS32|GOT|TARGET1|PLT32|JUMP_SLOT|GLOB_DAT|THM_MOVW_ABS_NC|THM_MOVT_ABS)"; then
  echo "movie_nr.o has absolute or GOT relocations; not position-independent" >&2
  exit 1
fi

"$LD" --build-id=none -T tools/native_camera/mlv2/mod_v2.ld \
  "$OUT/movie_nr.o" -o "$OUT/movie_nr.elf"

if "$OBJDUMP" -d "$OUT/movie_nr.elf" | grep -qE "<(memcpy|memset|__aeabi_[a-z]*)>"; then
  echo "unexpected runtime helper in movie_nr.elf" >&2
  exit 1
fi

"$OBJDUMP" -d "$OUT/movie_nr.elf" > "$OUT/movie_nr.dis"
if grep -E "^\s+[0-9a-f]+:\s+([0-9a-f]{4} ?){1,2}\s+v[a-z]" "$OUT/movie_nr.dis"; then
  echo "VFP/NEON instruction found in movie_nr.elf" >&2
  exit 1
fi
"$NM" -n "$OUT/movie_nr.elf" > "$OUT/movie_nr.sym"

PY=./venv/bin/python
[[ -x "$PY" ]] || PY=python3
"$PY" -m tools.research.pack_mod_v2 \
  --elf "$OUT/movie_nr.elf" \
  --name "Movie NR" \
  --on nr_on --off nr_off \
  --bss 144 \
  --submenu-bss-off 140 \
  --submenu-cfg nr_cfg \
  --submenu-item "Movie NR:0:Off|Stock" \
  --submenu-item "2nd NR block:0:Stock|Off" \
  --out "$OUT/MovieNR.mod" | tee "$OUT/pack_movie_nr.json"
shasum -a 256 "$OUT/MovieNR.mod"
