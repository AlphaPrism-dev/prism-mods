#!/bin/bash
# Build the hookless SMNU MovieFilmSims SMOD v2 template on macOS (Homebrew llvm@22 + lld@22)
# and commit the skeleton + JSON layout into apps/isp-studio/crates/bionz-preset/assets/.
set -euo pipefail
cd "$(dirname "$0")/../../.."
LLVM=/opt/homebrew/opt/llvm@22/bin
LLD=/opt/homebrew/opt/lld@22/bin
CC="$LLVM/clang"
LD="$LLD/ld.lld"
READELF="$LLVM/llvm-readelf"
NM="$LLVM/llvm-nm"
DIR=mods/film_sims/movie_smnu
ASSETS=apps/isp-studio/crates/bionz-preset/assets
OUT=/tmp/movie-smnu-template

for tool in "$CC" "$LD" "$READELF" "$NM"; do
  [ -x "$tool" ] || { echo "$tool not found" >&2; exit 1; }
done

rm -rf "$OUT"
mkdir -p "$OUT" "$ASSETS"

FLAGS=(--target=thumbv7-linux-gnueabi -mthumb -mcpu=cortex-a5 -mfloat-abi=softfp -mfpu=vfpv4-d16
       -mno-movt -Os -ffreestanding -fno-builtin -nostdlib -fno-stack-protector
       -fomit-frame-pointer -Wall -Wextra -Werror -fpie -fvisibility=hidden "-I$DIR")

"$CC" "${FLAGS[@]}" -c "$DIR/movie_smnu_template.c" -o "$OUT/movie_smnu.o"
if "$READELF" -rW "$OUT/movie_smnu.o" | grep -E "R_ARM_(ABS32|GOT|TARGET1|PLT32|JUMP_SLOT|GLOB_DAT)"; then
  echo "movie_smnu.o has absolute or GOT relocations" >&2
  exit 1
fi
"$LD" --build-id=none -T tools/native_camera/mlv2/mod_v2.ld "$OUT/movie_smnu.o" -o "$OUT/movie_smnu.elf"
"$NM" -n "$OUT/movie_smnu.elf" > "$OUT/movie_smnu.sym"

# Emit field offsets from ARM clang via a small probe.
cat > "$OUT/offsets.c" <<'EOF'
#include <stddef.h>
#include "movie_smnu_payload.h"
#define E(f) const size_t off_##f = offsetof(struct movie_smnu_payload, f)
E(magic); E(oril_b8); E(oril_bc);
E(std_ec_pa); E(std_fc_pa); E(color_a0_pa); E(color_a1_pa); E(color_b2_pa);
E(record31_ec_pa); E(color_b8_pa); E(movie_cc_pa); E(refadr0_pa);
E(n_looks); E(log_path); E(std_lut_enabled); E(slog3_lut_enabled); E(group_map);
E(std_ec_stock); E(std_fc_stock); E(a0_stock); E(a1_stock); E(b2_stock);
E(slog3_ec_stock); E(b8_stock);
E(std_ec); E(std_fc); E(a0); E(a1); E(b2); E(std_refadr);
E(slog3_ec); E(b8); E(slog3_refadr);
const size_t sizeof_payload = sizeof(struct movie_smnu_payload);
EOF
"$CC" "${FLAGS[@]}" -c "$OUT/offsets.c" -o "$OUT/offsets.o"

./venv/bin/python - "$OUT/movie_smnu.elf" "$OUT/offsets.o" "$ASSETS/movie_smnu_template.mod" "$ASSETS/movie_smnu_template.json" <<'PY'
import hashlib, json, struct, sys
from pathlib import Path
from elftools.elf.elffile import ELFFile
from tools.research.pack_mod import extract_elf_text, fnv1a_32

elf_path, off_obj, out_mod, out_json = [Path(p) for p in sys.argv[1:5]]
_, code, syms = extract_elf_text(elf_path.read_bytes())
if len(code) % 4:
    code += b"\x00" * (4 - len(code) % 4)
on_off = syms["movie_smnu_life"] | 1

magic_bytes = struct.pack("<I", 0x4D565332)
payload_off = syms["movie_payload"]
if code[payload_off:payload_off + 4] != magic_bytes:
    raise SystemExit(f"movie_payload at {payload_off:#x} does not start with MVS2")

fields = {}
payload_size = 0
with off_obj.open("rb") as fh:
    ef = ELFFile(fh)
    symtab = ef.get_section_by_name(".symtab")
    rodata = ef.get_section_by_name(".rodata").data()
    for s in symtab.iter_symbols():
        if s.name.startswith("off_"):
            val = struct.unpack_from("<I", rodata, s["st_value"])[0]
            fields[s.name[4:]] = val
        elif s.name == "sizeof_payload":
            payload_size = struct.unpack_from("<I", rodata, s["st_value"])[0]

# Pack hookless SMOD v2 header (flags=0 here; Rust emitter sets FLAG_SUBMENU and appends SMNU trailer).
name_b = b"MovieFilmSims".ljust(32, b"\x00")
fnv = fnv1a_32(code)
hdr = struct.pack("<III32s6I", 0x444F4D53, 2, 0, name_b, len(code), fnv, 32, on_off, on_off, 0)
mod_bytes = hdr + code
out_mod.write_bytes(mod_bytes)

meta = {
    "schema": "bionz-movie-smnu-template/1",
    "mod_bytes": len(mod_bytes),
    "mod_sha256": hashlib.sha256(mod_bytes).hexdigest(),
    "name": "MovieFilmSims",
    "bss_size": 32,
    "on_off": f"0x{on_off:x}",
    "off_off": f"0x{on_off:x}",
    "code_offset": 68,
    "code_len": len(code),
    "code_fnv1a_32": f"0x{fnv:08x}",
    "payload": {
        "magic": "0x4d565332",
        "offset": payload_off,
        "size": payload_size,
        "fields": fields,
    },
}
out_json.write_text(json.dumps(meta, indent=2) + "\n")
print(json.dumps({"mod_bytes": len(mod_bytes), "code_len": len(code), "payload_offset": payload_off, "payload_size": payload_size, "on_off": hex(on_off)}))
PY
