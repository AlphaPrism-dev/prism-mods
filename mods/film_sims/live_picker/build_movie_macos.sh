#!/bin/bash
# Build the MovieFilmSims SMOD v2 container on macOS (Homebrew llvm@22 clang + lld@22).
#
# Pipeline (BM-3.5):
#   1. `bionz-cli pack --target a6400_8257 --mode movie` writes movie_payload_generated.h: the
#      multi-look movie header (EC / B8 / CC addresses, the dispatcher hook record, names and
#      tables). Pass a pre-generated header as $2 to skip cargo (offline rebuilds and tests).
#   2. Decode the stock `bl` at MOVIE_CC_HOOK_ORIG + 6 into its absolute target and check the
#      resume is dispatch + 12. Anything else is refused.
#   3. Compile film_sim_live_template.c with -DLIVE_MOVIE and the movie trampoline, pack with
#      tools.research.pack_mod_v2 (auto-on, 8-byte bss, one dispatcher hook).
#   4. Write build.json with the sizes, SHA-256s, decoded addresses and symbol offsets.
#
# Usage: bash mods/film_sims/live_picker/build_movie_macos.sh [OUT_DIR] [HEADER]
set -euo pipefail
cd "$(dirname "$0")/../../.."
OUT=${1:-/tmp/film-sim-movie-macos}
case "$OUT" in /*) ;; *) OUT="$PWD/$OUT" ;; esac
HEADER=${2:-}
LLVM=/opt/homebrew/opt/llvm@22/bin
LLD=/opt/homebrew/opt/lld@22/bin
CC="$LLVM/clang"
LD="$LLD/ld.lld"
READELF="$LLVM/llvm-readelf"
NM="$LLVM/llvm-nm"
LP=mods/film_sims/live_picker

for tool in "$CC" "$LD" "$READELF" "$NM"; do
  [ -x "$tool" ] || { echo "$tool not found (brew install llvm@22 lld@22)" >&2; exit 1; }
done
command -v python3 >/dev/null || { echo "python3 not found" >&2; exit 1; }

rm -rf "$OUT"
mkdir -p "$OUT"

if [ -z "$HEADER" ]; then
  export PATH="$HOME/.cargo/bin:$PATH"
  ( cd apps/isp-studio && cargo run --quiet -p bionz-cli -- pack \
      --target a6400_8257 --mode movie \
      --output "$OUT/movie_payload_generated.h" \
      "$PWD/../../mods/film_sims/presets/classic-chrome.bzlook" \
      "$PWD/../../mods/film_sims/presets/velvia.bzlook" )
  HEADER="$OUT/movie_payload_generated.h"
else
  cp "$HEADER" "$OUT/movie_payload_generated.h"
fi

# Decode the hook record and refuse a malformed BL/resume before compiling anything.
python3 - "$OUT/movie_payload_generated.h" "$OUT/derived.json" <<'PY'
import hashlib, json, re, sys
from pathlib import Path
header, out = Path(sys.argv[1]), Path(sys.argv[2])
text = header.read_text()
def macro(name, width=8):
    m = re.search(rf"#define {name} 0x([0-9a-fA-F]{{{width}}})u", text)
    if not m:
        raise SystemExit(f"{name} missing from {header}")
    return int(m.group(1), 16)
dispatch = macro("MOVIE_CC_DISPATCH_VA")
ctx_off = macro("MOVIE_CC_CTX_OFF")
caps = int(re.search(r"#define MOVIE_LOOK_CAP (\d+)u", text).group(1))
n_looks = int(re.search(r"#define MOVIE_N_LOOKS (\d+)u", text).group(1))
n_slots = int(re.search(r"#define MOVIE_N_SLOTS (\d+)u", text).group(1))
if macro("MOVIE_CC_HOOK_RESUME") != dispatch + 12:
    raise SystemExit("MOVIE_CC_HOOK_RESUME is not dispatch + 12")
if not 1 <= n_looks <= caps or n_slots != n_looks + 1:
    raise SystemExit(f"bad look counts: n_looks={n_looks} n_slots={n_slots} cap={caps}")
m = re.search(r"MOVIE_CC_HOOK_ORIG\[MOVIE_CC_HOOK_PATCH\] = \{([^}]*)\}", text)
if not m:
    raise SystemExit("MOVIE_CC_HOOK_ORIG missing")
orig = bytes(int(b.strip(), 16) for b in m.group(1).split(","))
if len(orig) != 12:
    raise SystemExit(f"hook window is {len(orig)} bytes, expected 12")
hw1, hw2 = orig[6] | (orig[7] << 8), orig[8] | (orig[9] << 8)
if (hw1 & 0xF800) != 0xF000 or (hw2 & 0xD000) != 0xD000:
    raise SystemExit(f"+6 is not a Thumb-2 BL: {hw1:04x} {hw2:04x}")
s = (hw1 >> 10) & 1
j1, j2 = (hw2 >> 13) & 1, (hw2 >> 11) & 1
i1, i2 = 1 - (j1 ^ s), 1 - (j2 ^ s)
imm = (s << 24) | (i1 << 23) | (i2 << 22) | ((hw1 & 0x3FF) << 12) | ((hw2 & 0x7FF) << 1)
if s:
    imm -= 1 << 25
callee = (dispatch + 6 + 4 + imm) & 0xFFFFFFFF
if not 0x635C6000 <= callee < 0x645B0000:
    raise SystemExit(f"decoded callee 0x{callee:08x} is outside the av-cam image")
rec = {"dispatch_va": f"0x{dispatch:08x}", "ctx_off": f"0x{ctx_off:08x}",
       "resume_va": f"0x{dispatch + 12:08x}", "callee_va": f"0x{callee:08x}",
       "hook_orig_hex": orig.hex(), "n_looks": n_looks, "n_slots": n_slots,
       "look_cap": caps, "header_sha256": hashlib.sha256(header.read_bytes()).hexdigest(),
       "header_bytes": len(header.read_bytes()),
       "callee_lo": callee & 0xFFFF, "callee_hi": callee >> 16}
out.write_text(json.dumps(rec, indent=2) + "\n")
print(json.dumps(rec))
PY

CALLEE_LO=$(python3 -c "import json;print(hex(json.load(open('$OUT/derived.json'))['callee_lo']))")
CALLEE_HI=$(python3 -c "import json;print(hex(json.load(open('$OUT/derived.json'))['callee_hi']))")
# The replay tail uses `ldr pc`, an interworking branch: it needs the Thumb bit set.
RESUME=$(python3 -c "import json;print(hex(int(json.load(open('$OUT/derived.json'))['resume_va'],16)|1))")
DISPATCH=$(python3 -c "import json;print(json.load(open('$OUT/derived.json'))['dispatch_va'])")
ORIGHEX=$(python3 -c "import json;print(json.load(open('$OUT/derived.json'))['hook_orig_hex'])")

FLAGS=(--target=thumbv7-linux-gnueabi -mthumb -mcpu=cortex-a5 -mfloat-abi=softfp -mfpu=vfpv4-d16
       -mno-movt -Os -ffreestanding -fno-builtin -nostdlib -fno-stack-protector
       -fomit-frame-pointer -Wall -Wextra -Werror -fpie -fvisibility=hidden "-I$LP" "-I$OUT"
       -DLIVE_MOVIE "-DMOVIE_CC_CALLEE_LO=$CALLEE_LO" "-DMOVIE_CC_CALLEE_HI=$CALLEE_HI"
       "-DMOVIE_CC_RESUME_VA=$RESUME")

"$CC" "${FLAGS[@]}" -c "$LP/film_sim_live_template.c" -o "$OUT/movie.o"
"$CC" "${FLAGS[@]}" -c "$LP/film_sim_movie_trampoline.S" -o "$OUT/movie_tramp.o"
for o in "$OUT/movie.o" "$OUT/movie_tramp.o"; do
  if "$READELF" -rW "$o" | grep -E "R_ARM_(ABS32|GOT|TARGET1|PLT32|JUMP_SLOT|GLOB_DAT)"; then
    echo "$o has absolute or GOT relocations" >&2
    exit 1
  fi
done
"$LD" --build-id=none -T tools/native_camera/mlv2/mod_v2.ld "$OUT/movie.o" "$OUT/movie_tramp.o" -o "$OUT/movie.elf"
"$NM" -n "$OUT/movie.elf" > "$OUT/movie.sym"
for sym in movie_life movie_cc_hook movie_original_cc; do
  grep -q " $sym\$" "$OUT/movie.sym" || { echo "$sym is not in .text" >&2; exit 1; }
done

# MOVIE_NO_HOOK=1 builds the payload-only control used to separate "the loader cannot install the
# kernel-space hook" from "the container itself breaks the boot".
HOOK_ARG="--hook ${DISPATCH}:${ORIGHEX}:movie_cc_hook"
OUTMOD="$OUT/MovieFilmSims.mod"
if [ "${MOVIE_NO_HOOK:-0}" = "1" ]; then
  HOOK_ARG=""
  OUTMOD="$OUT/MovieFilmSims_payload_only.mod"
fi
python3 -m tools.research.pack_mod_v2 --elf "$OUT/movie.elf" --name "Movie Film Sims" \
  --on movie_life --bss 8 --auto-on $HOOK_ARG \
  --out "$OUTMOD" > "$OUT/pack.json"

COMPILER="$("$CC" --version | head -n1)"
python3 - "$OUT" "$COMPILER" "${FLAGS[*]}" "$OUTMOD" <<'PY'
import hashlib, json, re, sys
from pathlib import Path
out, compiler, flags, built = Path(sys.argv[1]), sys.argv[2], sys.argv[3], Path(sys.argv[4])
mod = built.read_bytes()
derived = json.loads((out / "derived.json").read_text())
syms = {}
for line in (out / "movie.sym").read_text().splitlines():
    parts = line.split()
    if len(parts) == 3 and parts[1].lower() in ("t", "w"):
        syms[parts[2]] = int(parts[0], 16)
pack = json.loads((out / "pack.json").read_text())
rec = {"mod": str(built), "bytes": len(mod),
       "sha256": hashlib.sha256(mod).hexdigest(), "compiler": compiler, "flags": flags,
       "pack": pack, "derived": derived, "symbols": syms,
       "provenance": "agent=implementer model=opencode-go/deepseek-v4.1-flash#default"}
(out / "build.json").write_text(json.dumps(rec, indent=2) + "\n")
print(json.dumps({"mod_bytes": len(mod), "sha256": rec["sha256"],
                  "callee": derived["callee_va"], "resume": derived["resume_va"],
                  "dispatch": derived["dispatch_va"]}, indent=2))
PY
