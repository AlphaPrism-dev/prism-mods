#!/bin/bash
# Build LiveViewDesqueeze.mod (SMOD v2 + SMNU submenu, three hooks, ILCE-7M3 FW 4.04) on macOS.
# Usage: bash mods/liveview_desqueeze_7m3/build_macos.sh OUTPUT_DIR
# Hook-site check: every hook's original bytes are re-read from the extracted 4.04 libraries (A7M3_FW_DEV, the
# 0700_part_image/dev directory; default: the sibling bionz-x-research checkout) and must match exactly once in the
# file at the reference-layout offset. Without the firmware the check is skipped with a warning, unless
# LVDSQ_REQUIRE_FW=1, which makes a missing firmware an error.
# Toolchain: Homebrew llvm@22 + lld@22 when installed (as mods/cine422/build_macos.sh), otherwise the LLVM 22
# clang and ld.lld bundled in the ziglang Python wheel (python -m ziglang clang / ld.lld).
set -euo pipefail
cd "$(dirname "$0")/../.."

OUT=$1
PY=python3
[[ -x ./venv/bin/python ]] && PY=./venv/bin/python
[[ -n "${MOD_PY:-}" ]] && PY="$MOD_PY"

if [[ -x /opt/homebrew/opt/llvm@22/bin/clang && -x /opt/homebrew/opt/lld@22/bin/ld.lld ]]; then
  CC=(/opt/homebrew/opt/llvm@22/bin/clang)
  LD=(/opt/homebrew/opt/lld@22/bin/ld.lld)
else
  ZINC=$("$PY" -c 'import ziglang, pathlib; print(pathlib.Path(ziglang.__file__).parent / "lib/include")')
  CC=("$PY" -m ziglang clang -isystem "$ZINC")
  LD=("$PY" -m ziglang ld.lld)
fi

mkdir -p "$OUT"
MD=mods/liveview_desqueeze_7m3
common=(
  --target=thumbv7-linux-gnueabi
  -mthumb -mcpu=cortex-a5 -mno-unaligned-access -mfpu=vfpv3-d16 -mfloat-abi=softfp -mno-movt -Os
  -ffreestanding -fno-builtin -nostdlib
  -fno-stack-protector -fomit-frame-pointer -fno-tree-vectorize -fno-unwind-tables -fno-asynchronous-unwind-tables
  -Wall -Wextra -Werror -fpie -fvisibility=hidden -DTARGET_ILCE7M3=1
)

"${CC[@]}" "${common[@]}" -c "$MD/liveview_desqueeze.c" -o "$OUT/lvdsq.o"
"${CC[@]}" "${common[@]}" -c "$MD/liveview_desqueeze_trampoline.S" -o "$OUT/lvdsq_tramp.o"
"${LD[@]}" --build-id=none -T tools/native_camera/mlv2/mod_v2.ld "$OUT/lvdsq.o" "$OUT/lvdsq_tramp.o" -o "$OUT/lvdsq.elf"
"$PY" -m tools.research.smod_build_checks --obj "$OUT/lvdsq.o" --obj "$OUT/lvdsq_tramp.o" --elf "$OUT/lvdsq.elf" --no-neon

# Hook originals: 14 bytes each (each 12-byte jump ends inside an instruction; the trampolines replay all 14).
HOOKS=(
  "0x055cf464:b0b592b004af05460c46f3f7f0ea:ds_biz_hook"   # libBizFw +0x39464 VdfCh::setYUVLayout entry
  "0x065140fa:3046664907f114022823adf61aef:ds_obj_hook"   # libObj +0x2540FA ExecCommandSetYuvLayout send
  "0x06562da4:2de9f04784b004af054688463c6a:ds_col_hook"   # libObj +0x2A2DA4 live layout dispatcher (column)
)
LAYOUT=tools/native_camera/mlv2/reference_layout_ilce7m3.txt
FW_DEV_DEFAULT="$(cd .. && pwd)/bionz-x-research/firmware/extracted_a7iii_v4.04/firmware.tar_unpacked/0700_part_image/dev"
"$PY" - "$LAYOUT" "${A7M3_FW_DEV:-$FW_DEV_DEFAULT}" "${LVDSQ_REQUIRE_FW:-0}" "${HOOKS[@]}" <<'PYEOF'
import sys
from pathlib import Path
from tools.research.pack_mod_v2 import read_layout
layout = read_layout(Path(sys.argv[1]))
lib_dir = Path(sys.argv[2]) / "nflasha15_unpacked/lib"
require = sys.argv[3] == "1"
specs = sys.argv[4:]
if not lib_dir.is_dir():
    if require:
        sys.exit(f"hook check: firmware libraries not found at {lib_dir}")
    print(f"WARNING: hook check skipped, firmware libraries not found at {lib_dir}")
    sys.exit(0)
for spec in specs:
    target_s, orig_hex, sym = spec.split(":")
    target, orig = int(target_s, 16), bytes.fromhex(orig_hex)
    hits = [(n, lo) for n, (lo, hi) in layout.items() if lo <= target < hi]
    assert len(hits) == 1, f"{sym}: {target:#x} is not inside exactly one library: {hits}"
    name, lo = hits[0]
    data = (lib_dir / name).read_bytes()
    off = target - lo           # first PT_LOAD of each library: vaddr = file offset
    got = data[off:off + len(orig)]
    assert got == orig, f"{sym}: {name}+{off:#x} holds {got.hex()}, expected {orig.hex()}"
    n = data.count(orig)
    assert n == 1, f"{sym}: original bytes occur {n} times in {name}, expected 1"
    print(f"hook site ok: {sym} {name}+{off:#x} {orig.hex()} (unique)")
PYEOF

hook_args=()
for h in "${HOOKS[@]}"; do hook_args+=(--hook "$h"); done
"$PY" -m tools.research.pack_mod_v2 \
  --elf "$OUT/lvdsq.elf" \
  --name "LiveView Desqueeze" \
  --on ds_on --off ds_off \
  --bss 48 \
  --submenu-bss-off 4 \
  --submenu-cfg ds_cfg \
  --submenu-item "Desqueeze:0:Off|1.185x OG 3:2|1.33x anamorph|1.5x anamorph" \
  "${hook_args[@]}" \
  --reloc-layout "$LAYOUT" \
  --out "$OUT/LiveViewDesqueeze.mod" | tee "$OUT/pack_liveview_desqueeze.json"
# Relocations expected: 4 libBizFw/libObj trampoline words (2 libBizFw, 2 libObj resume) + 1 OsalSndMsg literal.
"$PY" - "$OUT/pack_liveview_desqueeze.json" <<'PYEOF'
import json, sys
meta = json.load(open(sys.argv[1]))
words = meta.get("reloc_words", [])
libs = sorted(w.get("lib", "?") if isinstance(w, dict) else str(w) for w in words)
assert len(words) == 5, f"expected 5 relocated words, got {len(words)}: {words}"
want = {0x055C2A50, 0x055CF473, 0x06514109, 0x06562DB3, 0x063C1F3C}
got = {int(w["value"], 16) for w in words}
assert got == want, f"relocated word values {sorted(map(hex, got))} != {sorted(map(hex, want))}"
print("reloc words ok:", libs)
PYEOF
shasum -a 256 "$OUT/LiveViewDesqueeze.mod"
