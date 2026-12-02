#!/usr/bin/env python3
"""Prove the in-place CtrlCode2InputKey replacement keeps every stock mapping (Unicorn, ARM Thumb).

usage: verify_c2k.py libInfraRemote.so c2k.bin

Runs the original body (file 0xb522) and the patched copy for every 16-bit code with values
-128, -1, 0, 1, 2, 127 and reports every difference. Expected differences: only the new
keypad codes 0xD2F1-0xD2FA (stock returns 0 for them).
"""
import sys

from unicorn import UC_ARCH_ARM, UC_MODE_THUMB, Uc
from unicorn.arm_const import UC_ARM_REG_LR, UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_SP

FN, SIZE = 0xb522, 274
VALUES = (-128, -1, 0, 1, 2, 127)
RET = 0x1f000                               # a 'bx lr' landing address (we stop there)


def _machine(image):
    uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
    uc.mem_map(0, 0x20000)
    uc.mem_write(0, bytes(image[:0x20000]))
    uc.mem_map(0x100000, 0x10000)          # stack
    return uc


def _call(uc, code, val):
    uc.reg_write(UC_ARM_REG_R0, code)
    uc.reg_write(UC_ARM_REG_R1, val & 0xffffffff)
    uc.reg_write(UC_ARM_REG_SP, 0x108000)
    uc.reg_write(UC_ARM_REG_LR, RET | 1)
    uc.emu_start(FN | 1, RET, count=400)
    return uc.reg_read(UC_ARM_REG_R0)


def compare(lib, new):
    """Return (stock non-zero results, [(code, value, stock, new)] for every difference)."""
    assert len(new) <= SIZE, len(new)
    patched = bytearray(lib)
    patched[FN:FN + len(new)] = new
    a, b = _machine(lib), _machine(patched)
    diffs, nonzero = [], 0
    for code in range(0x10000):
        for v in VALUES:
            x, y = _call(a, code, v), _call(b, code, v)
            nonzero += x != 0
            if x != y:
                diffs.append((code, v, x, y))
    return nonzero, diffs


def passes(diffs):
    """Only the new codes differ, and stock returned 0 (no key) for each of them."""
    return all(0xD2F1 <= d[0] <= 0xD2FA for d in diffs) and all(d[2] == 0 for d in diffs)


def main(argv):
    lib = open(argv[1], 'rb').read()
    new = open(argv[2], 'rb').read()
    nonzero, diffs = compare(lib, new)
    print(f'stock non-zero results: {nonzero}')
    print(f'differences: {len(diffs)}')
    codes = sorted({d[0] for d in diffs})
    print('codes that differ:', ' '.join(f'{c:#06x}' for c in codes))
    for d in diffs[:80]:
        if d[1] in (0, 1):
            print(f'  code {d[0]:#06x} value {d[1]:4d}: stock {d[2]:#x} -> new {d[3]:#x}')
    ok = passes(diffs)
    print('VERDICT', 'PASS' if ok else 'FAIL')
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv))
