#!/bin/bash
# Build the Remote Keypad guard (kpguard) for the ILCE-6400 FW 2.00 public-updater build (8.2.5.7).
# Usage: build_wsl.sh LIBINFRAREMOTE_SO OUTPUT_DIR
#   LIBINFRAREMOTE_SO: your own copy of /usr/lib/libInfraRemote.so (sha256 5e4685fb...662b);
#   its original bytes go into OUTPUT_DIR/kp_patch.h and the binary, never into the repository.
# Needs arm-linux-gnueabi binutils/gcc and a Python with unicorn (PYTHON, default python3).
set -euo pipefail
M=$(cd "$(dirname "$0")" && pwd)
LIB=$1
OUT=$2
PY=${PYTHON:-python3}
mkdir -p "$OUT"
arm-linux-gnueabi-as -mcpu=cortex-a5 -mthumb "$M/ctrl2key.S" -o "$OUT/c2k.o"
arm-linux-gnueabi-objcopy -O binary -j .text "$OUT/c2k.o" "$OUT/c2k.bin"
"$PY" "$M/verify_c2k.py" "$LIB" "$OUT/c2k.bin" | tail -2
"$PY" "$M/gen_patch.py" "$LIB" "$OUT/c2k.bin" "$OUT/kp_patch.h"
arm-linux-gnueabi-gcc -nostdlib -static -O2 -ffreestanding -fno-builtin -fno-stack-protector \
  -fno-tree-loop-distribute-patterns -Wall -Wextra -Werror -Wno-unused-parameter \
  -march=armv7-a -mthumb -mfloat-abi=softfp -I"$OUT" \
  -Wl,-e,_start,--build-id=none,-z,max-page-size=4096 \
  "$M/start.S" "$M/kpguard.c" "$M/libc_min.c" -lgcc -o "$OUT/kpguard"
arm-linux-gnueabi-strip -s "$OUT/kpguard"
ls -l "$OUT/kpguard"
sha256sum "$OUT/kpguard"
