#!/bin/bash
# Build the position-independent Film Simulation SMOD v2 template on macOS (Homebrew llvm@22).
set -euo pipefail
cd "$(dirname "$0")/../../.."
OUT=${1:-/tmp/film-sim-template-macos}
ASSETS=${2:-apps/isp-studio/crates/bionz-preset/assets}
LLVM=/opt/homebrew/opt/llvm@22/bin
LLD=/opt/homebrew/opt/lld@22/bin
CC="$LLVM/clang"
LD="$LLD/ld.lld"
READELF="$LLVM/llvm-readelf"
OBJCOPY="$LLVM/llvm-objcopy"
OBJDUMP="$LLVM/llvm-objdump"
TPL=mods/film_sims/template

for tool in "$CC" "$LD" "$READELF" "$OBJCOPY" "$OBJDUMP"; do
  [ -x "$tool" ] || { echo "$tool not found (brew install llvm@22 lld@22)" >&2; exit 1; }
done
command -v python3 >/dev/null || { echo "python3 not found" >&2; exit 1; }

rm -rf "$OUT"
mkdir -p "$OUT" "$ASSETS"

FLAGS=(--target=thumbv7-linux-gnueabi -mthumb -mcpu=cortex-a5 -mfloat-abi=softfp -mfpu=vfpv4-d16
       -mno-movt -Os -ffreestanding -fno-builtin -nostdlib -fno-stack-protector
       -fomit-frame-pointer -Wall -Wextra -Werror -fpie -fvisibility=hidden "-I$TPL")

"$CC" "${FLAGS[@]}" -c "$TPL/film_sim_template.c" -o "$OUT/film_sim_template.o"
if "$READELF" -rW "$OUT/film_sim_template.o" | grep -E "R_ARM_(ABS32|GOT|TARGET1|PLT32|JUMP_SLOT|GLOB_DAT)"; then
  echo "absolute relocations: not position-independent" >&2
  exit 1
fi
"$LD" --build-id=none -T tools/native_camera/mlv2/mod_v2.ld "$OUT/film_sim_template.o" -o "$OUT/film_sim_template.elf"
if "$OBJDUMP" -d "$OUT/film_sim_template.elf" | grep -E "bl[[:space:]].*<(memcpy|memset|memmove|__aeabi_|__atomic_)" >&2; then
  echo "forbidden runtime helper call in film_sim_template.elf" >&2
  exit 1
fi
"$READELF" -sW "$OUT/film_sim_template.elf" > "$OUT/film_sim_template.sym"
grep -q " sim_life$" "$OUT/film_sim_template.sym" || { echo "sim_life is not in .text" >&2; exit 1; }

cat > "$OUT/payload_offsets.c" <<'EOF'
#include <stddef.h>
#include "film_sim_payload.h"
__attribute__((section(".probe"), used))
const unsigned sim_payload_offsets[] = {
    sizeof(struct sim_payload),
    offsetof(struct sim_payload, magic),
    offsetof(struct sim_payload, ec_gamma_pa),
    offsetof(struct sim_payload, fc_gamma_pa),
    offsetof(struct sim_payload, color_a0_pa),
    offsetof(struct sim_payload, color_a1_pa),
    offsetof(struct sim_payload, color_b2_pa),
    offsetof(struct sim_payload, cc_tuning_pa),
    offsetof(struct sim_payload, refadr0_pa),
    offsetof(struct sim_payload, mod_tag),
    offsetof(struct sim_payload, mod_log_path),
    offsetof(struct sim_payload, ec_stock),
    offsetof(struct sim_payload, ec_sim),
    offsetof(struct sim_payload, fc_stock),
    offsetof(struct sim_payload, fc_sim),
    offsetof(struct sim_payload, a0_stock),
    offsetof(struct sim_payload, a0_sim),
    offsetof(struct sim_payload, a1_stock),
    offsetof(struct sim_payload, a1_sim),
    offsetof(struct sim_payload, b2_stock),
    offsetof(struct sim_payload, b2_sim),
    offsetof(struct sim_payload, refadr_sim),
    offsetof(struct sim_payload, _pad),
    offsetof(struct sim_payload, oril_b8),
    offsetof(struct sim_payload, oril_bc),
};
EOF
"$CC" "${FLAGS[@]}" -c "$OUT/payload_offsets.c" -o "$OUT/payload_offsets.o"
"$OBJCOPY" -O binary --only-section=.probe "$OUT/payload_offsets.o" "$OUT/payload_offsets.bin"

COMPILER="$("$CC" --version | head -n1)"
python3 "$TPL/emit_template_assets.py" \
  --elf "$OUT/film_sim_template.elf" --offsets "$OUT/payload_offsets.bin" \
  --source "$TPL/film_sim_template.c" --out-dir "$ASSETS" \
  --compiler "$COMPILER" --flags "${FLAGS[*]}"
