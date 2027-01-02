#!/bin/bash
# Build the native host unit-test library of the Open Gate writer (simulated /dev/mem; never packaged).
# Usage: bash mods/opengate_7m3/hosttest/build_host_sim.sh OUTPUT_DYLIB [extra -D flags, e.g. -DOG_DEVMEM_OSYNC=1]
set -euo pipefail
cd "$(dirname "$0")/../../.."
OUT=$1
shift
CC=${HOST_CC:-cc}
mkdir -p "$(dirname "$OUT")"
"$CC" -shared -fPIC -O1 -g -Wall -Wextra -Werror -Wno-unused-function -DOG_HOST_SIM=1 "$@" \
  -I mods/opengate_7m3 mods/opengate_7m3/opengate_7m3.c mods/opengate_7m3/hosttest/og_host_sim.c -o "$OUT"
echo "built $OUT"
