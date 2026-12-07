"""Unicorn tests for PictureProfileUnlock.mod (ILCE-6100 FW 1.00)."""

from __future__ import annotations

import struct
import unittest
from pathlib import Path

from unicorn import UC_ARCH_ARM, UC_HOOK_INTR, UC_MODE_THUMB, Uc, arm_const

REPO_ROOT = Path(__file__).resolve().parents[2]
MOD_PATH = REPO_ROOT / "artifacts" / "tests" / "pp-unlock" / "PictureProfileUnlock.mod"

CODE_BASE = 0x10000000
BSS_BASE = 0x10100000
STACK_TOP = 0x10200000
LIVE_VIEW_BASE = 0x16000000
REF_VIEW_BASE = 0x155E6000
FN_OFF = 0x00413940
GOT_BASE_OFF = FN_OFF + 8 + 0x00531D60
GOT_ENTRY_OFF = GOT_BASE_OFF + 0x00003E30
FLAG_OFF = 0x00B315F9  # inside viewUnified2.so .bss


def parse_smod_v2(blob: bytes) -> dict:
    magic, ver, flags, _name, code_sz, _fnv, bss_sz, on_off, off_off, n_hooks = struct.unpack_from(
        "<III32s6I", blob, 0
    )
    assert magic == 0x444F4D53 and ver == 2
    pos = 68
    hooks = []
    for _ in range(n_hooks):
        target, orig_len, fix_off, orig, tmpl = struct.unpack_from("<IBB2x16s16s", blob, pos)
        pos += 40
        hook_addr = struct.unpack_from("<I", tmpl, fix_off)[0] & ~1
        hooks.append((target, orig[:orig_len], hook_addr))
    code = bytearray(blob[pos : pos + code_sz])
    pos += code_sz
    relocs = []
    rlc_idx = blob.find(b"RLC1", pos)
    if rlc_idx != -1:
        _rmag, n_libs, n_words = struct.unpack_from("<4sHH", blob, rlc_idx)
        wpos = rlc_idx + 8 + n_libs * 32
        for i in range(n_words):
            entry = struct.unpack_from("<I", blob, wpos + i * 4)[0]
            relocs.append(entry & 0xFFFFFF)
    return dict(
        ver=ver,
        flags=flags,
        bss_sz=bss_sz,
        on_off=on_off & ~1,
        off_off=off_off & ~1,
        hooks=hooks,
        code=code,
        relocs=relocs,
    )


class TestPictureProfileUnlockUnicorn(unittest.TestCase):
    def _setup_uc(self, bad_literal: bool = False):
        mod = parse_smod_v2(MOD_PATH.read_bytes())
        code = bytearray(mod["code"])
        delta = LIVE_VIEW_BASE - REF_VIEW_BASE
        for rel_off in mod["relocs"]:
            val = struct.unpack_from("<I", code, rel_off)[0]
            struct.pack_into("<I", code, rel_off, (val + delta) & 0xFFFFFFFF)

        uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
        uc.mem_map(CODE_BASE, 0x10000)
        uc.mem_map(BSS_BASE, 0x10000)
        uc.mem_map(STACK_TOP - 0x10000, 0x10000)
        uc.mem_map(LIVE_VIEW_BASE, 0x00C00000)

        uc.mem_write(CODE_BASE, bytes(code))
        # Patch GOT pointer into live viewUnified2.so
        fn_addr = LIVE_VIEW_BASE + FN_OFF
        w50 = 0x12345678 if bad_literal else 0x00531D60
        uc.mem_write(fn_addr + 0x10, struct.pack("<II", w50, 0x00003E30))
        uc.mem_write(LIVE_VIEW_BASE + GOT_ENTRY_OFF, struct.pack("<I", LIVE_VIEW_BASE + FLAG_OFF))
        uc.mem_write(LIVE_VIEW_BASE + FLAG_OFF, b"\x00")

        def _on_intr(emu, intno, _data):
            if intno == 2:  # SVC
                nr = emu.reg_read(arm_const.UC_ARM_REG_R7)
                if nr == 5:  # open
                    emu.reg_write(arm_const.UC_ARM_REG_R0, 3)
                elif nr == 4:  # write
                    cnt = emu.reg_read(arm_const.UC_ARM_REG_R2)
                    emu.reg_write(arm_const.UC_ARM_REG_R0, cnt)
                elif nr == 6:  # close
                    emu.reg_write(arm_const.UC_ARM_REG_R0, 0)
                else:
                    emu.reg_write(arm_const.UC_ARM_REG_R0, 0xFFFFFFDA)

        uc.hook_add(UC_HOOK_INTR, _on_intr)
        return uc, mod

    def _call(self, uc: Uc, addr: int, r0: int = 0) -> int:
        uc.reg_write(arm_const.UC_ARM_REG_R0, r0)
        uc.reg_write(arm_const.UC_ARM_REG_R9, BSS_BASE)
        uc.reg_write(arm_const.UC_ARM_REG_SP, STACK_TOP - 0x100)
        uc.reg_write(arm_const.UC_ARM_REG_LR, CODE_BASE + 0xF000)
        uc.emu_start(addr | 1, CODE_BASE + 0xF000, count=50000)
        r0_out = uc.reg_read(arm_const.UC_ARM_REG_R0)
        return r0_out - 0x100000000 if r0_out >= 0x80000000 else r0_out

    def test_on_hook_off_cycle(self):
        uc, mod = self._setup_uc()
        flag_addr = LIVE_VIEW_BASE + FLAG_OFF
        self.assertEqual(uc.mem_read(flag_addr, 1), b"\x00")

        # pp_on -> sets flag to 1
        rc = self._call(uc, CODE_BASE + mod["on_off"])
        self.assertEqual(rc, 0)
        self.assertEqual(uc.mem_read(flag_addr, 1), b"\x01")

        # pp_hook(0) while ON -> keeps flag 1
        hook_addr = CODE_BASE + mod["hooks"][0][2]
        self._call(uc, hook_addr, r0=0)
        self.assertEqual(uc.mem_read(flag_addr, 1), b"\x01")

        # pp_off -> restores flag 0
        rc = self._call(uc, CODE_BASE + mod["off_off"])
        self.assertEqual(rc, 0)
        self.assertEqual(uc.mem_read(flag_addr, 1), b"\x00")

        # pp_hook(1) while OFF -> passes through 1
        self._call(uc, hook_addr, r0=1)
        self.assertEqual(uc.mem_read(flag_addr, 1), b"\x01")

    def test_fail_closed_on_wrong_literal(self):
        uc, mod = self._setup_uc(bad_literal=True)
        flag_addr = LIVE_VIEW_BASE + FLAG_OFF
        rc = self._call(uc, CODE_BASE + mod["on_off"])
        self.assertEqual(rc, -1)
        self.assertEqual(uc.mem_read(flag_addr, 1), b"\x00")


if __name__ == "__main__":
    unittest.main()
