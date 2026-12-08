#!/bin/bash
# Build SilentShutterUnlock as an SMOD v2 (relocatable) mod for Mod Loader v2 on macOS.
# Usage: build_v2_macos.sh OUTPUT_DIR [--target ilce_6400|ilce_6400_8257|ilce_7c_203]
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
DIR=mods/silent_shutter_unlock
common=(
  --target=thumbv7-linux-gnueabi
  -mthumb -mcpu=cortex-a5 -mfloat-abi=soft -mfpu=none -mno-movt -mno-unaligned-access
  -Os -ffreestanding -fno-builtin -nostdlib
  -fno-stack-protector -fomit-frame-pointer -fno-unwind-tables -fno-asynchronous-unwind-tables
  -Wall -Wextra -Werror -fpie -fvisibility=hidden
)

target_defs=()
HOOK_ORIG=2de9f04104464cf2b60000af
LAYOUT=tools/native_camera/mlv2/reference_layout_ilce6400.txt
if [[ "$TARGET" == "ilce_6400" ]]; then
  HOOK_ADDR=0x069888a0
elif [[ "$TARGET" == "ilce_6400_8257" ]]; then
  target_defs=(-DTARGET_ILCE6400_8257=1)
  HOOK_ADDR=0x06988920
elif [[ "$TARGET" == "ilce_7c_203" ]]; then
  target_defs=(-DTARGET_A7C_203=1)
  HOOK_ADDR=0x069a3d80
  HOOK_ORIG=2de9f04104464cf23a0000af
  LAYOUT=tools/native_camera/mlv2/reference_layout_ilce7c_203.txt
else
  echo "Unsupported target: $TARGET" >&2; exit 2
fi

"$CC" "${common[@]}" ${target_defs[@]+"${target_defs[@]}"} -c "$DIR/silent_shutter_unlock.c" -o "$OUT/silent.o"
"$CC" "${common[@]}" ${target_defs[@]+"${target_defs[@]}"} -c "$DIR/silent_shutter_unlock_trampoline.S" -o "$OUT/silent_tramp.o"

for o in "$OUT/silent.o" "$OUT/silent_tramp.o"; do
  if "$READELF" -rW "$o" | grep -E "R_ARM_(ABS32|GOT|TARGET1|PLT32|JUMP_SLOT|GLOB_DAT|THM_MOVW_ABS_NC|THM_MOVT_ABS)"; then
    echo "$o has absolute or GOT relocations; it would not be position-independent" >&2
    exit 1
  fi
done

# Link trampoline before main .o so its $d literal pool stays separate from --data-symbol arrays.
"$LD" --build-id=none -T tools/native_camera/mlv2/mod_v2.ld \
  "$OUT/silent_tramp.o" "$OUT/silent.o" -o "$OUT/silent.elf"

if "$OBJDUMP" -d "$OUT/silent.elf" | grep -qE "<(memcpy|memset|__aeabi_[a-z]*)>"; then
  echo "unexpected runtime helper in silent.elf" >&2
  exit 1
fi

"$OBJDUMP" -d "$OUT/silent.elf" > "$OUT/silent.dis"
if grep -E "^\s+[0-9a-f]+:\s+([0-9a-f]{4} ?){1,2}\s+v[a-z]" "$OUT/silent.dis"; then
  echo "VFP/NEON instruction found in silent.elf" >&2
  exit 1
fi
"$NM" -n "$OUT/silent.elf" > "$OUT/silent.sym"

PY=./venv/bin/python
[[ -x "$PY" ]] || PY=python3
"$PY" -m tools.research.pack_mod_v2 \
  --elf "$OUT/silent.elf" \
  --name "Silent Unlock" \
  --on silent_on \
  --off silent_off \
  --bss 88 \
  --hook "${HOOK_ADDR}:${HOOK_ORIG}:silent_unlock_hook" \
  --data-symbol UNLOCK_FEAT_RANGES \
  --data-symbol SILENT_FACTORS \
  --data-symbol SILENT_MODE_FACTOR_RANGES \
  --reloc-layout "$LAYOUT" \
  --out "$OUT/SilentShutterUnlock.mod" | tee "$OUT/pack.json"
