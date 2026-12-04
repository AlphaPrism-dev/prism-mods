#!/bin/bash
# Build the Remote Keypad v3 guard (kpguard3) for the ILCE-6400 FW 2.00 public-updater build (8.2.5.7).
# Usage: build_wsl.sh LIBINFRAREMOTE_SO OUTPUT_DIR
#   LIBINFRAREMOTE_SO: your own copy of /usr/lib/libInfraRemote.so (sha256 5e4685fb...662b);
#   its original bytes go into OUTPUT_DIR/kp3_patch.h and the binary, never into the repository.
# Needs arm-linux-gnueabi binutils/gcc and a Python with unicorn (PYTHON, default python3).
set -euo pipefail
M=$(cd "$(dirname "$0")" && pwd)
LIB=$1
OUT=$2
PY=${PYTHON:-python3}
mkdir -p "$OUT"
arm-linux-gnueabi-as -mcpu=cortex-a5 -mthumb "$M/ctrl2key3.S" -o "$OUT/c2k3.o"
# Linked at 0xb520: a 2-byte filler puts the body at its real address 0xb522, so the pc-relative
# references and the PLT calls (osal_valloc_msg_wait 0x9004, osal_snd_msg 0x90c8, memcpy 0x9010)
# resolve exactly as they do at run time.
arm-linux-gnueabi-ld -Ttext=0xb520 --defsym=osal_valloc_msg_wait=0x9004 --defsym=osal_snd_msg=0x90c8 \
  --defsym=memcpy=0x9010 -e ctrl2key "$OUT/c2k3.o" -o "$OUT/c2k3.elf"
arm-linux-gnueabi-objcopy -O binary -j .text "$OUT/c2k3.elf" "$OUT/c2k3.raw"
tail -c +3 "$OUT/c2k3.raw" > "$OUT/c2k3.bin"
ADV=$(arm-linux-gnueabi-nm "$OUT/c2k3.elf" | awk '$3=="adv_hook"{print $1}')
END=$(arm-linux-gnueabi-nm "$OUT/c2k3.elf" | awk '$3=="end"{print $1}')
echo "body $(wc -c < "$OUT/c2k3.bin") bytes, adv_hook 0x$ADV, end 0x$END (limit 0xb634)"
"$PY" "$M/verify_c2k3.py" "$LIB" "$OUT/c2k3.bin" "0x$ADV" | tail -4
"$PY" "$M/gen_patch3.py" "$LIB" "$OUT/c2k3.bin" "0x$ADV" "$OUT/kp3_patch.h"
arm-linux-gnueabi-gcc -nostdlib -static -O2 -ffreestanding -fno-builtin -fno-stack-protector \
  -fno-tree-loop-distribute-patterns -Wall -Wextra -Werror -Wno-unused-parameter \
  -march=armv7-a -mthumb -mfloat-abi=softfp -I"$OUT" \
  -Wl,-e,_start,--build-id=none,-z,max-page-size=4096 \
  "$M/start.S" "$M/kpguard3.c" "$M/libc_min.c" -lgcc -o "$OUT/kpguard3"
arm-linux-gnueabi-strip -s "$OUT/kpguard3"
ls -l "$OUT/kpguard3"
sha256sum "$OUT/kpguard3" "$OUT/c2k3.bin" "$OUT/kp3_patch.h"
