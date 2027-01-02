#!/bin/bash
# Build StillDetail.mod (SMOD v2, plain ON/OFF, zero embedded firmware bytes).
# Usage: build_wsl.sh OUTPUT_DIR [extra gcc -D flags, e.g. -DCORR_FNV_STILL=0x12345678u for mutant check]
set -euo pipefail
cd "$(dirname "$0")/../../.."

if ! command -v arm-linux-gnueabi-gcc >/dev/null 2>&1; then
  for cand in "$HOME/a6400-rea-tools/arm-gcc-15.2.0-prepush/bin" "$HOME/.local/bin"; do
    if [[ -x "$cand/arm-linux-gnueabi-gcc" ]]; then
      export PATH="$cand:$PATH"
      break
    fi
  done
fi

OUT=$1
shift
EXTRA=("$@")
mkdir -p "$OUT"
MD=mods/arri_isp/still_detail

# Resolve linker script & pack_mod_v2 (available inside prism-research, or via PRISM_RESEARCH_ROOT)
HELPER_ROOT="${PRISM_RESEARCH_ROOT:-.}"
if [[ ! -f "$HELPER_ROOT/tools/native_camera/mlv2/mod_v2.ld" && -f "../prism-research/tools/native_camera/mlv2/mod_v2.ld" ]]; then
  HELPER_ROOT="../prism-research"
fi
MOD_LD="$HELPER_ROOT/tools/native_camera/mlv2/mod_v2.ld"
[[ -f "$MOD_LD" ]] || { echo "mod_v2.ld not found (set PRISM_RESEARCH_ROOT)" >&2; exit 1; }

common=(-mthumb -mcpu=cortex-a5 -mno-unaligned-access -mfpu=vfpv3-d16 -mfloat-abi=softfp -Os
        -ffreestanding -fno-builtin -fno-tree-loop-distribute-patterns -nostdlib -nostartfiles
        -fno-stack-protector -fomit-frame-pointer -fno-tree-vectorize
        -fno-unwind-tables -fno-asynchronous-unwind-tables
        -Wall -Wextra -Werror -fpie -fvisibility=hidden)
if [[ -d /usr/arm-linux-gnueabi/bin ]]; then
  common+=(-B/usr/arm-linux-gnueabi/bin)
fi

arm-linux-gnueabi-gcc "${common[@]}" "${EXTRA[@]}" -c "$MD/still_detail.c" -o "$OUT/still_detail.o"
if arm-linux-gnueabi-readelf -rW "$OUT/still_detail.o" | grep -E "R_ARM_(ABS32|GOT|TARGET1|PLT32|JUMP_SLOT|GLOB_DAT|THM_MOVW_ABS_NC|THM_MOVT_ABS)"; then
  echo "still_detail.o has forbidden absolute or GOT relocations; not position-independent" >&2
  exit 1
fi

arm-linux-gnueabi-ld --build-id=none -T "$MOD_LD" "$OUT/still_detail.o" -o "$OUT/still_detail.elf"
dis=$(arm-linux-gnueabi-objdump -d "$OUT/still_detail.elf")
if grep -qE "<(memcpy|memset|__aeabi_[a-z]*)>" <<< "$dis"; then
  echo "unexpected runtime helper in still_detail.elf" >&2
  exit 1
fi
if grep -qE $'^\s+[0-9a-f]+:\s+([0-9a-f]{4} ?){1,2}\s+v[a-z]' <<< "$dis"; then
  echo "unexpected VFP/NEON instruction in still_detail.elf" >&2
  exit 1
fi

echo "$dis" > "$OUT/still_detail.dis"
arm-linux-gnueabi-nm -n "$OUT/still_detail.elf" > "$OUT/still_detail.sym"
PYTHONPATH="$HELPER_ROOT${PYTHONPATH:+:$PYTHONPATH}" python3 -m tools.research.pack_mod_v2 \
  --elf "$OUT/still_detail.elf" \
  --name "Still Detail" \
  --on still_detail_on --off still_detail_off \
  --bss 16 \
  --out "$OUT/StillDetail.mod" | tee "$OUT/pack_still_detail.json"
sha256sum "$OUT/StillDetail.mod"
