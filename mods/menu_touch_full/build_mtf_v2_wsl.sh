#!/bin/bash
# Build MenuTouchFull as an SMOD v2 (relocatable or TGT1 universal) mod for Mod Loader v2.
# Usage: build_mtf_v2_wsl.sh NEW_OUTPUT_DIR [--target universal|ilce_6400|ilce_6400a|ilce_6400_8257|ilce_7c_203|ilce_7m3|ilce_7rm4|ilce_7rm4a|ilce_6100]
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
NC=mods/menu_touch_full
common=(-mthumb -mcpu=cortex-a5 -mfpu=vfpv3-d16 -mfloat-abi=softfp -Os -ffreestanding -fno-builtin -nostdlib
        -nostartfiles -fno-stack-protector -fomit-frame-pointer -Wall -Wextra -Werror
        -fpie -fvisibility=hidden)
target_defs=()
if [[ "$TARGET" == "universal" ]]; then
  target_defs=(-DMT_UNIVERSAL=1)
elif [[ "$TARGET" == "ilce_6400a" ]]; then
  target_defs=(-DTARGET_ILCE6400A=1)
  HOOK_REL=0x0659ae98
  HOOK_PRS=0x0659afa4
  LAYOUT=tools/native_camera/mlv2/reference_layout_ilce6400a.txt
elif [[ "$TARGET" == "ilce_6400_8257" ]]; then
  target_defs=(-DTARGET_ILCE6400_8257=1)
  HOOK_REL=0x06309dc0
  HOOK_PRS=0x06309ecc
  LAYOUT=tools/native_camera/mlv2/reference_layout_ilce6400.txt
elif [[ "$TARGET" == "ilce_7m3" ]]; then
  target_defs=(-DTARGET_ILCE7M3=1)
  HOOK_REL=0x068a6dd8
  HOOK_PRS=0x068a6ee4
  LAYOUT=tools/native_camera/mlv2/reference_layout_ilce7m3.txt
elif [[ "$TARGET" == "ilce_7c_203" || "$TARGET" == "a7c_203" ]]; then
  target_defs=(-DTARGET_A7C_203=1)
  HOOK_REL=0x06330040
  HOOK_PRS=0x0633014c
  LAYOUT=tools/native_camera/mlv2/reference_layout_ilce7c_203.txt
elif [[ "$TARGET" == "ilce_7rm4" ]]; then
  # ILCE-7RM4 1.20: the 8.2.5.7 release/press handlers at libObj.so + 0x6250e8 / + 0x6251f4 (E2600001)
  target_defs=(-DTARGET_ILCE7RM4=1)
  HOOK_REL=0x067730e8
  HOOK_PRS=0x067731f4
  LAYOUT=tools/native_camera/mlv2/reference_layout_ilce7rm4.txt
elif [[ "$TARGET" == "ilce_7rm4a" ]]; then
  # ILCE-7RM4A 1.13: the 8.2.5.7 release/press handlers at libObj.so + 0x625ee8 / + 0x625ff4 (E0829)
  target_defs=(-DTARGET_ILCE7RM4A=1)
  HOOK_REL=0x06773ee8
  HOOK_PRS=0x06773ff4
  LAYOUT=tools/native_camera/mlv2/reference_layout_ilce7rm4a.txt
elif [[ "$TARGET" == "ilce_6400" ]]; then
  HOOK_REL=0x06309d48
  HOOK_PRS=0x06309e54
  LAYOUT=tools/native_camera/mlv2/reference_layout_ilce6400.txt
elif [[ "$TARGET" == "ilce_6100" || "$TARGET" == "a6100" ]]; then
  target_defs=(-DTARGET_A6100=1)
  HOOK_REL=0x06309d48
  HOOK_PRS=0x06309e54
  LAYOUT=tools/native_camera/mlv2/reference_layout_a6100.txt
else
  echo "Unsupported target: $TARGET" >&2; exit 2
fi
arm-linux-gnueabi-gcc "${common[@]}" "${target_defs[@]}" -DMT_SMOD_V2 -DMT_MAX_TABS=7u -c "$NC/menu_touch_full.c" -o "$OUT/mtf.o"
arm-linux-gnueabi-gcc "${common[@]}" "${target_defs[@]}" -c "$NC/menu_touch_full_trampoline.S" -o "$OUT/mtf_tramp.o"
for o in "$OUT/mtf.o" "$OUT/mtf_tramp.o"; do
  if arm-linux-gnueabi-readelf -rW "$o" | grep -E "R_ARM_(ABS32|GOT|TARGET1|PLT32|JUMP_SLOT|GLOB_DAT)"; then
    echo "$o has absolute or GOT relocations; it would not be position-independent" >&2; exit 1
  fi
done
arm-linux-gnueabi-ld --build-id=none -T tools/native_camera/mlv2/mod_v2.ld "$OUT/mtf.o" "$OUT/mtf_tramp.o" -o "$OUT/mtf.elf"
if arm-linux-gnueabi-objdump -d "$OUT/mtf.elf" | grep -qE "<(memcpy|memset|__aeabi_[a-z]*)>"; then
  echo "unexpected runtime helper in mtf.elf" >&2; exit 1
fi
arm-linux-gnueabi-objdump -d "$OUT/mtf.elf" > "$OUT/mtf.dis"
arm-linux-gnueabi-nm -n "$OUT/mtf.elf" > "$OUT/mtf.sym"

if [[ "$TARGET" == "universal" ]]; then
  python3 - "$OUT/targets.json" <<'PYEOF'
import json, sys
from pathlib import Path

out_json = Path(sys.argv[1])

def bases(fname):
    libs = {}
    for line in Path("tools/native_camera/mlv2", fname).read_text().splitlines():
        parts = line.split()
        if len(parts) >= 6 and parts[5].startswith("/"):
            n = parts[5].rsplit("/", 1)[-1]
            lo = int(parts[0].split("-")[0], 16)
            libs[n] = min(libs.get(n, lo), lo)
    return libs

ORIG_REL = "2de9f04788b04ff014080122"
ORIG_PRS = "2de9f04788b04ff014090122"
ORIG_TP = "2de9f04190b004af06460d46"

SPECS = [
    ("reference_layout_ilce6400.txt",   0x644F1000, 0x000D0798, 0x06309D48, 0x06309E54, 0),
    ("reference_layout_ilce6400.txt",   0x644D3380, 0x000CEE64, 0x06309DC0, 0x06309ECC, 0),
    ("reference_layout_ilce6400a.txt",  0x644F5B80, 0x000D079C, 0x0659AE98, 0x0659AFA4, 0),
    ("reference_layout_ilce7c_203.txt", 0x64588400, 0x000CA5C4, 0x06330040, 0x0633014C, 0x06481544),
    ("reference_layout_ilce7m3.txt",    0x64696C80, 0x000BCC34, 0x068A6DD8, 0x068A6EE4, 0x069F0A44),
    ("reference_layout_ilce7rm4a.txt",  0x645B1A00, 0x000C8B1C, 0x06773EE8, 0x06773FF4, 0),
    ("reference_layout_ilce7rm4.txt",   0x6458D180, 0x000C7228, 0x067730E8, 0x067731F4, 0),
]

targets = []
for lfile, ob8, obc, h_rel, h_prs, h_tp in SPECS:
    b = bases(lfile)
    lo_b = b["libObj.so"]
    hooks = [
        {"lib": "libObj.so", "offset": h_rel - lo_b, "orig_hex": ORIG_REL, "handler_sym": "mt_full_release"},
        {"lib": "libObj.so", "offset": h_prs - lo_b, "orig_hex": ORIG_PRS, "handler_sym": "mt_full_press"},
    ]
    word_patches = [
        {"symbol": "mt_base_libobj", "lib": "libObj.so", "value": 0},
        {"symbol": "mt_base_viewu2", "lib": "viewUnified2.so", "value": 0},
        {"symbol": "mt_base_caution", "lib": "CautionConfig.so", "value": 0},
        {"symbol": "mt_resume_rel_word", "lib": "libObj.so", "value": (h_rel - lo_b) + 12 + 1},
        {"symbol": "mt_resume_prs_word", "lib": "libObj.so", "value": (h_prs - lo_b) + 12 + 1},
    ]
    if h_tp:
        hooks.append({"lib": "libObj.so", "offset": h_tp - lo_b, "orig_hex": ORIG_TP, "handler_sym": "mt_tp_set_hook"})
        word_patches.append({"symbol": "mt_resume_tp_set_word", "lib": "libObj.so", "value": (h_tp - lo_b) + 12 + 1})
    targets.append({"oril_b8": ob8, "oril_bc": obc, "hooks": hooks, "word_patches": word_patches})

# ILCE-6400 8.2.6.0 ORIL +0x48 aux word (E9106): ILCE-6100 1.00 shares the B8/BC words
# above but differs at +0x48 and in per-target menu constants, so entry 0 must not
# match it on aux-aware loaders (single-target build serves ILCE-6100). Mirrors
# mods/menu_touch_full/targets.json used by tools.build_mod.
targets[0]["oril_aux"] = 0xFA005A12

out_json.write_text(json.dumps({"bss_idx_off": 644, "targets": targets}, indent=2) + "\n")
PYEOF
  python3 -m tools.research.pack_mod_v2 --elf "$OUT/mtf.elf" --name "Menu Touch Full" \
    --on mt_life --off mt_life --bss 648 \
    --targets-json "$OUT/targets.json" \
    --out "$OUT/MenuTouchFull.mod" | tee "$OUT/pack.json"
  exit 0
fi

BSS_SIZE=636
extra_hooks=()
if [[ "$TARGET" == "ilce_7m3" ]]; then
  BSS_SIZE=644
  extra_hooks=(--hook "0x069f0a44:2de9f04190b004af06460d46:mt_tp_set_hook")
elif [[ "$TARGET" == "ilce_7c_203" || "$TARGET" == "a7c_203" ]]; then
  BSS_SIZE=644
  extra_hooks=(--hook "0x06481544:2de9f04190b004af06460d46:mt_tp_set_hook")
fi
python3 -m tools.research.pack_mod_v2 --elf "$OUT/mtf.elf" --name "Menu Touch Full" \
  --on mt_life --off mt_life --bss "$BSS_SIZE" \
  --hook "${HOOK_REL}:2de9f04788b04ff014080122:mt_full_release" \
  --hook "${HOOK_PRS}:2de9f04788b04ff014090122:mt_full_press" \
  "${extra_hooks[@]}" \
  --reloc-layout "$LAYOUT" \
  --out "$OUT/MenuTouchFull.mod" | tee "$OUT/pack.json"
