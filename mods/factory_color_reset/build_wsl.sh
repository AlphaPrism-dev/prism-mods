#!/bin/bash
# Build FactoryColorReset.mod (SMOD v2, plain ON/OFF, display name "Reset Stock Color")
# for Sony ILCE-7RM4 FW 1.20 (39110_04.2020071501).
# Usage: build_wsl.sh OUTPUT_DIR [extra gcc flags]
set -euo pipefail
cd "$(dirname "$0")/../.."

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
MD=mods/factory_color_reset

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

arm-linux-gnueabi-gcc "${common[@]}" "${EXTRA[@]}" -c "$MD/factory_color_reset.c" -o "$OUT/factory_color_reset.o"
if arm-linux-gnueabi-readelf -rW "$OUT/factory_color_reset.o" | grep -E "R_ARM_(ABS32|GOT|TARGET1|PLT32|JUMP_SLOT|GLOB_DAT|THM_MOVW_ABS_NC|THM_MOVT_ABS)"; then
  echo "factory_color_reset.o has forbidden absolute or GOT relocations; not position-independent" >&2
  exit 1
fi

arm-linux-gnueabi-ld --build-id=none -T "$MOD_LD" "$OUT/factory_color_reset.o" -o "$OUT/factory_color_reset.elf"
dis=$(arm-linux-gnueabi-objdump -d "$OUT/factory_color_reset.elf")
if grep -qE "<(memcpy|memset|memcmp|__aeabi_[a-z]*)>" <<< "$dis"; then
  echo "unexpected runtime helper in factory_color_reset.elf" >&2
  exit 1
fi
if grep -qE $'^\s+[0-9a-f]+:\s+([0-9a-f]{4} ?){1,2}\s+v[a-z]' <<< "$dis"; then
  echo "unexpected VFP/NEON instruction in factory_color_reset.elf" >&2
  exit 1
fi

echo "$dis" > "$OUT/factory_color_reset.dis"
arm-linux-gnueabi-nm -n "$OUT/factory_color_reset.elf" > "$OUT/factory_color_reset.sym"

PYTHONPATH="$HELPER_ROOT${PYTHONPATH:+:$PYTHONPATH}" python3 -m tools.research.pack_mod_v2 \
  --elf "$OUT/factory_color_reset.elf" \
  --name "Reset Stock Color" \
  --on fcr_on --off fcr_off \
  --bss 32 \
  --out "$OUT/FactoryColorReset.mod" | tee "$OUT/pack_factory_color_reset.json"

sha256sum "$OUT/FactoryColorReset.mod"
