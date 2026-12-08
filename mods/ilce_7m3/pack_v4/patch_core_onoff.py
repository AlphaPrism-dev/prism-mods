#!/usr/bin/env python3
"""Patch the ILCE-7M3 pack core.bin (10684 B, sha 3795031f...) so action items read like switches.

state_text() in this build returns "" for an idle action item and "Active"/"Active*" for a running one.
Three PC-relative literal-pool words are retargeted at strings already in the binary:
  pool 0x914 (ldr at 0x88e, add pc at 0x890): ""        -> "OFF"  (0x26ff)
  pool 0x91c (ldr at 0x8cc, add pc at 0x8ce): "Active*" -> "ON*"  (0x2707)
  pool 0x93c (ldr at 0x902, add pc at 0x904): "Active"  -> "ON"   (0x26fc)
Code offsets are relative to the code start (file offset 20). The MLCR header FNV-1a is recomputed.
Nothing else changes; the original words are checked first, so a different core is refused.
Usage: patch_core_onoff.py IN_core.bin OUT_core.bin
"""
import hashlib, struct, sys

IN_SHA = "3795031f320e1ac1e6e52dcfb5fe68f42925108f3a6582763557be8708ed6e43"
# (pool offset, add-pc address, old target, new target)
PATCHES = [(0x914, 0x890, 0x270a, 0x26ff), (0x91c, 0x8ce, 0x26f4, 0x2707), (0x93c, 0x904, 0x270b, 0x26fc)]
STRINGS = {0x26ff: b"OFF\0", 0x2707: b"ON*\0", 0x26fc: b"ON\0"}

def fnv1a_32(b):
    h = 0x811C9DC5
    for x in b:
        h = ((h ^ x) * 0x01000193) & 0xFFFFFFFF
    return h

def main(src, dst):
    data = open(src, "rb").read()
    if hashlib.sha256(data).hexdigest() != IN_SHA:
        sys.exit("refused: not the camera-proven 7M3 pack core.bin")
    magic, ver, size, fnv, init = struct.unpack_from("<5I", data)
    code = bytearray(data[20:])
    assert magic == 0x52434C4D and size == len(code) and fnv1a_32(code) == fnv
    for addr, s in STRINGS.items():
        assert bytes(code[addr:addr + len(s)]) == s, hex(addr)
    for pool, pc_add, old, new in PATCHES:
        cur = struct.unpack_from("<I", code, pool)[0]
        assert (cur + pc_add + 4) & 0xFFFFFFFF == old, (hex(pool), hex(cur))
        struct.pack_into("<I", code, pool, (new - (pc_add + 4)) & 0xFFFFFFFF)
    out = struct.pack("<5I", magic, ver, size, fnv1a_32(code), init) + bytes(code)
    open(dst, "wb").write(out)
    print(dst, len(out), hashlib.sha256(out).hexdigest())

if __name__ == "__main__":
    main(*sys.argv[1:3])
