#!/bin/bash
# Build OpenGate7M3.mod (SMOD v2 + SMNU submenu, ILCE-7M3 FW 4.04) on macOS.
# Usage: bash mods/opengate_7m3/build_macos.sh OUTPUT_DIR [extra clang -D flags]
#   The release build takes no -D flags: av-cam writes through a cacheable /dev/mem mapping (no O_SYNC).
#   -DOG_DEVMEM_OSYNC=1 builds the Cine422-style O_SYNC fallback (refuses unless mmap.debug is 0).
#   The host unit-test build is native, not ARM: mods/opengate_7m3/hosttest/build_host_sim.sh.
# Toolchain: Homebrew llvm@22 + lld@22 when installed (as mods/cine422/build_macos.sh), otherwise the LLVM 22
# clang and ld.lld bundled in the ziglang Python wheel (python -m ziglang clang / ld.lld).
set -euo pipefail
cd "$(dirname "$0")/../.."

OUT=$1
shift
EXTRA=("$@")
PY="${MOD_PY:-python3}"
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
MD=mods/opengate_7m3
common=(
  --target=thumbv7-linux-gnueabi
  -mthumb -mcpu=cortex-a5 -mno-unaligned-access -mfpu=vfpv3-d16 -mfloat-abi=softfp -mno-movt -Os
  -ffreestanding -fno-builtin -nostdlib
  -fno-stack-protector -fomit-frame-pointer -fno-tree-vectorize -fno-unwind-tables -fno-asynchronous-unwind-tables
  -Wall -Wextra -Werror -fpie -fvisibility=hidden -DTARGET_ILCE7M3=1
)

"${CC[@]}" "${common[@]}" ${EXTRA[@]+"${EXTRA[@]}"} -c "$MD/opengate_7m3.c" -o "$OUT/opengate_7m3.o"
"${LD[@]}" --build-id=none -T tools/native_camera/mlv2/mod_v2.ld "$OUT/opengate_7m3.o" -o "$OUT/opengate_7m3.elf"
"$PY" -m tools.research.smod_build_checks --obj "$OUT/opengate_7m3.o" --elf "$OUT/opengate_7m3.elf" --no-neon

"$PY" -m tools.research.pack_mod_v2 \
  --elf "$OUT/opengate_7m3.elf" \
  --name "Open Gate 7M3" \
  --on og_on --off og_off \
  --bss 256 \
  --submenu-bss-off 4 \
  --submenu-cfg og_cfg \
  --submenu-item "Mode:0:OpenGate R726 3:2|R731 3:2|R739 3:2|A3rL17 17:10|Probe read-only" \
  --submenu-item "Guard 0x40:0:On|Off" \
  --submenu-item "DFE log:0:Off|Every start|Mode change" \
  --submenu-item "PAL B:0:Refuse|Allow exp." \
  --submenu-item "RC fit:0:Auto|Stock 16:9" \
  --out "$OUT/OpenGate7M3.mod" | tee "$OUT/pack_opengate_7m3.json"
shasum -a 256 "$OUT/OpenGate7M3.mod"
