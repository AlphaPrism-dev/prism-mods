#!/bin/bash
# Build ModsTabLook (E0522 Mods tab artwork) as a relocatable or TGT1 universal SMOD v2 mod.
# Usage: build_mtl_v2_wsl.sh NEW_OUTPUT_DIR [--target universal|ilce_6400|ilce_6400_8257|ilce_6400a|ilce_7m3|ilce_7c_203|ilce_7rm4|ilce_7rm4a|ilce_6100]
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
mkdir -p "$OUT"
NC=tools/native_camera
common=(-mthumb -mcpu=cortex-a5 -mfpu=vfpv3-d16 -mfloat-abi=softfp -Os -ffreestanding -fno-builtin -nostdlib
        -nostartfiles -fno-stack-protector -fomit-frame-pointer -Wall -Wextra -Werror
        -fpie -fvisibility=hidden)
target_defs=()
if [[ "$TARGET" == "universal" ]]; then
  target_defs=(-DMTL_UNIVERSAL=1)
elif [[ "$TARGET" == "ilce_6400a" ]]; then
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
  target_defs=(-DTARGET_ILCE7M3=1)
  HOOK_ADDR=0x06ad59fe
  LAYOUT=tools/native_camera/mlv2/reference_layout_ilce7m3.txt
elif [[ "$TARGET" == "ilce_7c_203" || "$TARGET" == "a7c_203" ]]; then
  target_defs=(-DTARGET_A7C_203=1)
  HOOK_ADDR=0x0656b21e
  LAYOUT=tools/native_camera/mlv2/reference_layout_ilce7c_203.txt
elif [[ "$TARGET" == "ilce_7rm4" ]]; then
  target_defs=(-DTARGET_ILCE7RM4=1)
  HOOK_ADDR=0x06940d86
  LAYOUT=tools/native_camera/mlv2/reference_layout_ilce7rm4.txt
elif [[ "$TARGET" == "ilce_7rm4a" ]]; then
  target_defs=(-DTARGET_ILCE7RM4A=1)
  HOOK_ADDR=0x069adbde
  LAYOUT=tools/native_camera/mlv2/reference_layout_ilce7rm4a.txt
elif [[ "$TARGET" == "ilce_6100" || "$TARGET" == "a6100" ]]; then
  HOOK_ADDR=0x064b54b6
  LAYOUT=tools/native_camera/mlv2/reference_layout_a6100.txt
else
  echo "Unsupported target: $TARGET" >&2; exit 2
fi
arm-linux-gnueabi-gcc "${common[@]}" "${target_defs[@]}" -c "$NC/mods_tab_look.c" -o "$OUT/mtl.o"
arm-linux-gnueabi-gcc "${common[@]}" "${target_defs[@]}" -c "$NC/mods_tab_look_trampoline.S" -o "$OUT/mtl_tramp.o"
for o in "$OUT/mtl.o" "$OUT/mtl_tramp.o"; do
  if arm-linux-gnueabi-readelf -rW "$o" | grep -E "R_ARM_(ABS32|GOT|TARGET1|PLT32|JUMP_SLOT|GLOB_DAT)"; then
    echo "$o has absolute or GOT relocations; it would not be position-independent" >&2; exit 1
  fi
done
arm-linux-gnueabi-ld --build-id=none -T tools/native_camera/mlv2/mod_v2.ld "$OUT/mtl.o" "$OUT/mtl_tramp.o" -o "$OUT/mtl.elf"
if arm-linux-gnueabi-objdump -d "$OUT/mtl.elf" | grep -qE "<(memcpy|memset|__aeabi_[a-z]*)>"; then
  echo "unexpected runtime helper in mtl.elf" >&2; exit 1
fi
arm-linux-gnueabi-objdump -d "$OUT/mtl.elf" > "$OUT/mtl.dis"
arm-linux-gnueabi-nm -n "$OUT/mtl.elf" > "$OUT/mtl.sym"

if [[ "$TARGET" == "universal" ]]; then
  python3 - "$OUT/targets.json" <<'PYEOF'
import json, sys
from pathlib import Path

def libobj_base(fname):
    for line in Path("tools/native_camera/mlv2", fname).read_text().splitlines():
        parts = line.split()
        if len(parts) >= 6 and parts[5].endswith("/libObj.so"):
            return int(parts[0].split("-")[0], 16)
    raise RuntimeError(f"libObj.so missing in {fname}")

ORIG = "f8b500af0d460446fff7e2ff"
# (layout, oril_b8, oril_bc, hook_va, call_word_va, resume_word_va)
SPECS = [
    ("reference_layout_ilce6400.txt",   0x644F1000, 0x000D0798, 0x064b54b6, 0x064b5487, 0x064b54c3), # 8.2.6.0 & ilce_6100
    ("reference_layout_ilce6400.txt",   0x644D3380, 0x000CEE64, 0x064b5526, 0x064b54f7, 0x064b5533), # 8.2.5.7
    ("reference_layout_ilce6400a.txt",  0x644F5B80, 0x000D079C, 0x067a862e, 0x067a85ff, 0x067a863b),
    ("reference_layout_ilce7c_203.txt", 0x64588400, 0x000CA5C4, 0x0656b21e, 0x0656b1ef, 0x0656b22b),
    ("reference_layout_ilce7m3.txt",    0x64696C80, 0x000BCC34, 0x06ad59fe, 0x06ad59cf, 0x06ad5a0b),
    ("reference_layout_ilce7rm4a.txt",  0x645B1A00, 0x000C8B1C, 0x069adbde, 0x069adbaf, 0x069adbeb),
    ("reference_layout_ilce7rm4.txt",   0x6458D180, 0x000C7228, 0x06940d86, 0x06940d57, 0x06940d93),
]

targets = []
for lfile, ob8, obc, h_va, call_va, res_va in SPECS:
    lo = libobj_base(lfile)
    targets.append({
        "oril_b8": ob8,
        "oril_bc": obc,
        "hooks": [{"lib": "libObj.so", "offset": h_va - lo, "orig_hex": ORIG, "handler_sym": "mtl_hook"}],
        "word_patches": [
            {"symbol": "mtl_orig_call_word", "lib": "libObj.so", "value": call_va - lo},
            {"symbol": "mtl_resume_word", "lib": "libObj.so", "value": res_va - lo},
        ],
    })
Path(sys.argv[1]).write_text(json.dumps({"targets": targets}, indent=2) + "\n")
PYEOF
  python3 -m tools.research.pack_mod_v2 --elf "$OUT/mtl.elf" --name "Mods Tab Look" --auto-on --data-symbol mtl_icon_rle \
    --targets-json "$OUT/targets.json" \
    --out "$OUT/ModsTabLook.mod" | tee "$OUT/pack.json"
  exit 0
fi

python3 -m tools.research.pack_mod_v2 --elf "$OUT/mtl.elf" --name "Mods Tab Look" --auto-on --data-symbol mtl_icon_rle \
  --hook "${HOOK_ADDR}:f8b500af0d460446fff7e2ff:mtl_hook" \
  --reloc-layout "$LAYOUT" \
  --out "$OUT/ModsTabLook.mod" | tee "$OUT/pack.json"
