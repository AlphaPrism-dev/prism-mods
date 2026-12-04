#!/usr/bin/env python3
"""Prove the v3 CtrlCode2InputKey body against stock (Unicorn, ARM Thumb). Offline, no camera.

usage: verify_c2k3.py libInfraRemote.so c2k3.bin ADV_HOOK_ADDR

1. Every 16-bit code outside 0xD2F1-0xD2FD, values -128, -1, 0, 1, 2, 127: the v3 body returns exactly
   what the stock body returns, calls nothing, and keeps r4-r11 and sp (65,523 codes x 6 values).
2. Keypad codes, values -128..127: the only calls are osal_valloc_msg_wait / osal_snd_msg (PLT 0x9004 /
   0x90c8, stubbed here); every message is {phys, 0, state, 0} with id 0x016A8471 on queue 0x7A0020;
   keys post (1, 0) for value 1 and nothing otherwise; wheels post |v| pairs (+-24, 0); r4-r11 and sp
   are preserved; the return value is 0.
3. adv_hook appends 0xD2F1..0xD2FD after the copied list.
"""
import struct
import sys

from unicorn import UC_ARCH_ARM, UC_HOOK_CODE, UC_MODE_THUMB, Uc
from unicorn.arm_const import (UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2,
                               UC_ARM_REG_R3, UC_ARM_REG_R4, UC_ARM_REG_R5, UC_ARM_REG_R6, UC_ARM_REG_R7,
                               UC_ARM_REG_R8, UC_ARM_REG_R9, UC_ARM_REG_R10, UC_ARM_REG_R11,
                               UC_ARM_REG_R12, UC_ARM_REG_SP)

FN, SIZE = 0xb522, 274
VALLOC, SND, MEMCPY = 0x9004, 0x90c8, 0x9010
QUEUE, MSG_ID = 0x7A0020, 0x016A8471
VALUES = (-128, -1, 0, 1, 2, 127)
# code -> body input it posts; the last two are the wheels (0x10000000 | input, signed detents)
KP = {0xD2F1: 0x1AB, 0xD2F2: 0x7095, 0xD2F3: 0x66, 0xD2F4: 0x1F8, 0xD2F5: 0x1AC, 0xD2F6: 0x1F7,
      0xD2F7: 0x3, 0xD2F8: 0x30, 0xD2F9: 0x15, 0xD2FA: 0x1AF, 0xD2FB: 0x1F9,
      0xD2FC: 0x10000016, 0xD2FD: 0x10000017}
DETENT = 24                                   # value of one physical wheel notch (traced, E0825)
RET, STACK, HEAP = 0x1f000, 0x100000, 0x200000
SAVED = (UC_ARM_REG_R4, UC_ARM_REG_R5, UC_ARM_REG_R6, UC_ARM_REG_R7, UC_ARM_REG_R8, UC_ARM_REG_R9,
         UC_ARM_REG_R10, UC_ARM_REG_R11)


def _machine(image):
    uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
    uc.mem_map(0, 0x20000)
    uc.mem_write(0, bytes(image[:0x20000]))
    uc.mem_map(STACK, 0x10000)
    uc.mem_map(HEAP, 0x10000)
    return uc


def _stubbed(image, calls):
    """A machine whose PLT entries for valloc / snd / memcpy are stubs that log into calls."""
    uc = _machine(image)

    def stub(uc, addr, size, _):
        if addr not in (VALLOC, SND, MEMCPY):
            return
        r = [uc.reg_read(x) for x in (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3)]
        if addr == VALLOC:
            if not (r[0] == QUEUE and r[2] == 0x10 and r[3] == 1):
                calls.append(('bad-valloc', *r))
            msg = HEAP + 0x100 + 0x20 * (len(calls) % 64)
            uc.mem_write(msg - 4, b'\xee' * 20)            # garbage: the body must write every word
            uc.mem_write(r[1], struct.pack('<I', msg))
            calls.append(('valloc',))
            uc.reg_write(UC_ARM_REG_R0, 0)
        elif addr == SND:
            mid, w0, w1, w2, w3 = struct.unpack('<5I', uc.mem_read(r[1] - 4, 20))
            if r[0] != QUEUE or mid != MSG_ID:
                calls.append(('bad-snd', r[0], mid))
            calls.append(('snd', w0, w1, w2 if w2 < 0x80000000 else w2 - (1 << 32), w3))
            uc.reg_write(UC_ARM_REG_R0, 0)
        else:
            uc.mem_write(r[0], bytes(uc.mem_read(r[1], r[2])))
        # clobber caller-saved registers like a real callee, then return (PLT stubs are ARM; lr has bit 0)
        for x in (UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3, UC_ARM_REG_R12):
            uc.reg_write(x, 0xdeadbeef)
        uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))

    uc.hook_add(UC_HOOK_CODE, stub, begin=0x9000, end=0x9100)
    return uc


def _call(uc, code, val, entry=FN):
    """Run entry(code, val); return (r0, callee-saved registers and sp preserved)."""
    for i, x in enumerate(SAVED):
        uc.reg_write(x, 0x11110000 + i)
    uc.reg_write(UC_ARM_REG_R0, code)
    uc.reg_write(UC_ARM_REG_R1, val & 0xffffffff)
    uc.reg_write(UC_ARM_REG_SP, STACK + 0x8000)
    uc.reg_write(UC_ARM_REG_LR, RET | 1)
    uc.emu_start(entry | 1, RET, count=20000)
    ok = all(uc.reg_read(x) == 0x11110000 + i for i, x in enumerate(SAVED)) and \
        uc.reg_read(UC_ARM_REG_SP) == STACK + 0x8000
    return uc.reg_read(UC_ARM_REG_R0), ok


def _patched(lib, new):
    assert len(new) <= SIZE, len(new)
    patched = bytearray(lib)
    patched[FN:FN + len(new)] = new
    return patched


def compare_stock(lib, new):
    """Part 1. Return (stock non-zero results, [(code, value, stock, new, calls, regs_ok)] differences)."""
    calls = []
    a, b = _machine(lib), _stubbed(_patched(lib, new), calls)
    diffs, nonzero = [], 0
    for code in range(0x10000):
        if code in KP:
            continue
        for v in VALUES:
            calls.clear()
            x, _ = _call(a, code, v)
            y, ok = _call(b, code, v)
            nonzero += x != 0
            if x != y or calls or not ok:
                diffs.append((code, v, x, y, len(calls), ok))
    return nonzero, diffs


def expected_posts(code, v):
    """The (phys, 0, state, 0) messages a keypad code must post for value v."""
    phys = KP[code]
    if phys >> 28 == 1:
        return [(phys, 0, DETENT if v > 0 else -DETENT, 0), (phys, 0, 0, 0)] * abs(v)
    return [(phys, 0, 1, 0), (phys, 0, 0, 0)] if v == 1 else []


def check_keypad(lib, new):
    """Part 2. Return the bad cases over the 13 keypad codes x 256 values (empty list = pass)."""
    calls = []
    b = _stubbed(_patched(lib, new), calls)
    bad = []
    for code in KP:
        for v in range(-128, 128):
            calls.clear()
            y, ok = _call(b, code, v)
            snds = [c[1:] for c in calls if c[0] == 'snd']
            if snds != expected_posts(code, v) or y != 0 or not ok or len(calls) != 2 * len(snds):
                bad.append((hex(code), v, y, ok, calls[:4]))
    return bad


def check_adv(lib, new, adv):
    """Part 3. Run adv_hook(dst, src, 10) on five stock codes; return (output halfwords, ok)."""
    b = _stubbed(_patched(lib, new), [])
    src = struct.pack('<5H', 0xD2C1, 0xD2C2, 0xD2C3, 0xD2C5, 0xD2C7)
    b.mem_write(HEAP + 0x4000, src)
    b.mem_write(HEAP + 0x5000, b'\0' * 64)
    for i, x in enumerate(SAVED):
        b.reg_write(x, 0x11110000 + i)
    b.reg_write(UC_ARM_REG_R0, HEAP + 0x5000)
    b.reg_write(UC_ARM_REG_R1, HEAP + 0x4000)
    b.reg_write(UC_ARM_REG_R2, len(src))
    b.reg_write(UC_ARM_REG_SP, STACK + 0x8000)
    b.reg_write(UC_ARM_REG_LR, RET | 1)
    b.emu_start(adv | 1, RET, count=2000)
    out = struct.unpack('<20H', b.mem_read(HEAP + 0x5000, 40))
    want = (0xD2C1, 0xD2C2, 0xD2C3, 0xD2C5, 0xD2C7) + tuple(range(0xD2F1, 0xD2FE)) + (0, 0)
    ok = out == want and all(b.reg_read(x) == 0x11110000 + i for i, x in enumerate(SAVED))
    return out, ok


def main(argv):
    lib = open(argv[1], 'rb').read()
    new = open(argv[2], 'rb').read()
    adv = int(argv[3], 16)
    nonzero, diffs = compare_stock(lib, new)
    print(f'part 1: stock non-zero results {nonzero}; differences {len(diffs)}', diffs[:5])
    bad = check_keypad(lib, new)
    print(f'part 2: keypad codes x 256 values, bad cases {len(bad)}', bad[:5])
    out, ok3 = check_adv(lib, new, adv)
    print('part 3: adv_hook at', hex(adv), 'list', ' '.join(f'{x:04x}' for x in out), 'OK' if ok3 else 'FAIL')
    ok = not diffs and not bad and ok3
    print('VERDICT', 'PASS' if ok else 'FAIL')
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv))
