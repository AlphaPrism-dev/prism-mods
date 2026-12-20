#!/bin/bash
# Build SLog3Ext.mod (SMOD v2 + EXC1 + optional TGT1 universal).
# Usage: build_wsl.sh OUTPUT_DIR [--target universal|...] [extra gcc -D flags]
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
TARGET=""
if [[ "${1:-}" == "--target" ]]; then
  TARGET="$2"
  shift 2
fi
EXTRA=("$@")
mkdir -p "$OUT"
MD=mods/slog3_ext
common=(-mthumb -mcpu=cortex-a5 -mno-unaligned-access -mfpu=vfpv3-d16 -mfloat-abi=softfp -Os
        -ffreestanding -fno-builtin -nostdlib -nostartfiles -fno-stack-protector -fomit-frame-pointer
        -fno-tree-vectorize -fno-unwind-tables -fno-asynchronous-unwind-tables
        -Wall -Wextra -Werror -fpie -fvisibility=hidden)
if [[ -d /usr/arm-linux-gnueabi/bin ]]; then
  common+=(-B/usr/arm-linux-gnueabi/bin)
fi

BSS=16
TGT_ARGS=()
if [[ "$TARGET" == "universal" ]]; then
  EXTRA=(-DSL_UNIVERSAL=1 ${EXTRA[@]+"${EXTRA[@]}"})
  BSS=20
  python3 - "$OUT/targets.json" <<'PYEOF'
import json, sys
from pathlib import Path
orils = [
    (0x644D3380, 0x000CEE64),
    (0x64560700, 0x000D7A20),
    (0x64588400, 0x000CA5C4),
    (0x64696C80, 0x000BCC34),
    (0x645B1A00, 0x000C8B1C),
    (0x644F1000, 0x000D0798),
    (0x6458D180, 0x000C7228),
]
targets = [{"oril_b8": b8, "oril_bc": bc, "hooks": [], "word_patches": []} for b8, bc in orils]
Path(sys.argv[1]).write_text(json.dumps({"bss_idx_off": 16, "targets": targets}, indent=2) + "\n")
PYEOF
  TGT_ARGS=(--targets-json "$OUT/targets.json")
fi

arm-linux-gnueabi-gcc "${common[@]}" "${EXTRA[@]}" -c "$MD/slog3_ext.c" -o "$OUT/slog3_ext.o"
if arm-linux-gnueabi-readelf -rW "$OUT/slog3_ext.o" | grep -E "R_ARM_(ABS32|GOT|TARGET1|PLT32|JUMP_SLOT|GLOB_DAT)"; then
  echo "slog3_ext.o has absolute or GOT relocations; not position-independent" >&2
  exit 1
fi
arm-linux-gnueabi-ld --build-id=none -T tools/native_camera/mlv2/mod_v2.ld \
  "$OUT/slog3_ext.o" -o "$OUT/slog3_ext.elf"
if arm-linux-gnueabi-objdump -d "$OUT/slog3_ext.elf" | grep -qE "<(memcpy|memset|__aeabi_[a-z]*)>"; then
  echo "unexpected runtime helper in slog3_ext.elf" >&2
  exit 1
fi
arm-linux-gnueabi-objdump -d "$OUT/slog3_ext.elf" > "$OUT/slog3_ext.dis"
arm-linux-gnueabi-nm -n "$OUT/slog3_ext.elf" > "$OUT/slog3_ext.sym"
python3 -m tools.research.pack_mod_v2 \
  --elf "$OUT/slog3_ext.elf" \
  --name "S-Log3 Ext" \
  --on sl_on --off sl_off \
  --bss "$BSS" \
  --excl-group 1 \
  "${TGT_ARGS[@]}" \
  --out "$OUT/SLog3Ext.mod" | tee "$OUT/pack_slog3_ext.json"
sha256sum "$OUT/SLog3Ext.mod"
