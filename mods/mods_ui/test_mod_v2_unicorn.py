"""Offline Unicorn test of SMOD v2 ModsUI builds (no camera).

Usage:
  python mods/mods_ui/test_mod_v2_unicorn.py [MOD_OR_BUILD_DIR ...]

With no arguments, verifies the three tracked builds:
  - mods/mods_ui/ModsUI.mod          (ILCE-6400 8.2.6.0)
  - mods/ilce_6400_8257/ModsUI.mod   (ILCE-6400 8.2.5.7)
  - mods/ilce_7c_203/ModsUI.mod      (ILCE-7C 2.03)
"""
from __future__ import annotations

import struct
import sys
from pathlib import Path

import unicorn as uc
from unicorn import arm_const as A

ROOT = Path(__file__).resolve().parents[2]
SMOD_MAGIC = 0x444F4D53
RLC1_MAGIC = b"RLC1"
ORIG_BYTES = bytes.fromhex("b0b584b00d4604af1446096a")

KEY_DOWN = 0x15010070
KEY_LEFT = 0x15010090
KEY_MENU = 0x15010100
TP_CODE_MAIN = 0x11013001

# mui_state_t field offsets in __smod_bss (2048 B)
OFF_ON = 0
OFF_UI_ACTIVE = 4
OFF_IN_SUBVIEW = 8
OFF_ESCAPE = 12
OFF_EVT_HEAD = 24
OFF_EVT_TAIL = 28
OFF_EVT_BASE = 56

STACK = 0x50000000
STOP = 0x5F000000
SCRATCH = 0x52000000
SELF_PTR = SCRATCH + 0x000
NODE_PTR = SCRATCH + 0x100
EVT_PTR = SCRATCH + 0x200
NODE_MAGIC = 0xCAFEBABE


def check(cond: bool, msg: str) -> None:
    if not cond:
        raise AssertionError(msg)
    print(f"  ok: {msg}")


def resolve_mod_path(arg: str) -> Path:
    p = Path(arg)
    if p.is_dir():
        return p / "ModsUI.mod"
    return p


def parse_smod_v2(raw: bytes):
    magic, ver, flags, name, code_size, fnv, bss, on_off, off_off, hook_count = struct.unpack_from("<III32s6I", raw)
    check(magic == SMOD_MAGIC and ver == 2, "SMOD v2 header")
    check(name.rstrip(b"\0") == b"Mods UI", f"mod name {name.rstrip(b'\0')!r}")
    check((flags & 4) != 0 and (flags & 8) != 0, f"flags={flags:#x} has RELOC and AUTO_ON")
    check(bss == 2048, f"bss={bss} B")
    check(on_off != 0 and on_off == off_off, f"on_off=off_off={on_off:#x}")
    check(hook_count == 1, f"hook_count={hook_count}")

    target, size, fix = struct.unpack_from("<IBB", raw, 68)
    orig = raw[68 + 8 : 68 + 8 + size]
    tmpl = raw[68 + 24 : 68 + 24 + size]
    check(orig == ORIG_BYTES, f"hook target={target:#x} orig prologue matches InfraInput::SendAttachEvent")

    code_off = 68 + 40 * hook_count
    code = bytearray(raw[code_off : code_off + code_size])
    tail = raw[code_off + code_size :]
    check(tail[:4] == RLC1_MAGIC, "RLC1 relocation trailer present")

    _, nlib, nrel = struct.unpack_from("<4sHH", tail, 0)
    check(nlib == 1, f"RLC1 nlib={nlib} (libObj.so only)")
    ref_lo, ref_hi, lib_name_raw = struct.unpack_from("<II24s", tail, 8)
    lib_name = lib_name_raw.split(b"\0", 1)[0].decode("ascii")
    check(lib_name == "libObj.so", f"RLC1 library={lib_name!r} [{ref_lo:#x}, {ref_hi:#x})")

    rels = []
    rel_off = 8 + 32 * nlib
    for i in range(nrel):
        word = struct.unpack_from("<I", tail, rel_off + 4 * i)[0]
        rels.append((word >> 24, word & 0xFFFFFF))
    check(len(rels) == 1, f"exactly 1 RLC1 word relocation ({[hex(o) for _, o in rels]})")

    # Verify touch event constants 0x06000001 / 0x06000081 were not relocated.
    rel_vals = {struct.unpack_from("<I", code, off)[0] for _, off in rels}
    check(0x06000001 not in rel_vals and 0x06000081 not in rel_vals, "touch codes 0x06000001/0x06000081 excluded from RLC1")

    return {
        "code": bytes(code),
        "code_size": code_size,
        "bss": bss,
        "hook_target": target,
        "tmpl": tmpl,
        "fix": fix,
        "ref_lo": ref_lo,
        "rels": rels,
    }


class ModsUiHarness:
    def __init__(self, parsed: dict, base: int, libobj_delta: int):
        self.base = base
        self.bss_base = base + parsed["code_size"]
        self.resume_hits = 0

        code = bytearray(parsed["code"])
        for _, off in parsed["rels"]:
            val = struct.unpack_from("<I", code, off)[0]
            struct.pack_into("<I", code, off, (val + libobj_delta) & 0xFFFFFFFF)

        tmpl = bytearray(parsed["tmpl"])
        fix = parsed["fix"]
        if fix < len(tmpl) - 3:
            off_in_mod = struct.unpack_from("<I", tmpl, fix)[0]
            struct.pack_into("<I", tmpl, fix, (base + off_in_mod) & 0xFFFFFFFF)

        hook_addr = parsed["hook_target"] + libobj_delta
        self.hook_addr = hook_addr
        self.resume_addr = hook_addr + 12

        m = self.m = uc.Uc(uc.UC_ARCH_ARM, uc.UC_MODE_THUMB)
        map_len = (parsed["code_size"] + parsed["bss"] + 0x1FFF) & ~0xFFF
        m.mem_map(base, map_len)
        m.mem_write(base, bytes(code))

        # Map the hooked libObj.so page + continuation stub at hook_addr + 12:
        #   add sp, #16; movs r0, #0x5a; pop {r4, r5, r7, pc}
        page = hook_addr & ~0xFFF
        m.mem_map(page, 0x2000)
        m.mem_write(hook_addr, bytes(tmpl))
        # Thumb bytes: add sp, #16 (0xB004), movs r0, #0x5a (0x205A), pop {r4,r5,r7,pc} (0xBDB0)
        stub = struct.pack("<HHH", 0xB004, 0x205A, 0xBDB0)
        m.mem_write(self.resume_addr, stub)

        m.mem_map(STACK - 0x4000, 0x8000)
        m.mem_map(STOP & ~0xFFF, 0x1000)
        m.mem_map(SCRATCH, 0x1000)
        m.mem_write(NODE_PTR + 32, struct.pack("<I", NODE_MAGIC))

        def on_intr(uc_inst, intno, _):
            if intno != 2:
                uc_inst.emu_stop()
                return
            nr = uc_inst.reg_read(A.UC_ARM_REG_R7)
            if nr == 5:  # open
                uc_inst.reg_write(A.UC_ARM_REG_R0, 0xFFFFFFFF)
            elif nr == 263:  # clock_gettime
                tp = uc_inst.reg_read(A.UC_ARM_REG_R1)
                uc_inst.mem_write(tp, b"\x00" * 8)
                uc_inst.reg_write(A.UC_ARM_REG_R0, 0)
            elif nr == 4:  # write
                uc_inst.reg_write(A.UC_ARM_REG_R0, uc_inst.reg_read(A.UC_ARM_REG_R2))
            else:
                uc_inst.reg_write(A.UC_ARM_REG_R0, 0)

        def on_resume(uc_inst, addr, size, _):
            self.resume_hits += 1
            check(uc_inst.reg_read(A.UC_ARM_REG_R5) == NODE_PTR, "prologue replayed r5=node")
            check(uc_inst.reg_read(A.UC_ARM_REG_R4) == EVT_PTR, "prologue replayed r4=ev")
            check(uc_inst.reg_read(A.UC_ARM_REG_R1) == NODE_MAGIC, "prologue replayed ldr r1,[r1,#32]")

        m.hook_add(uc.UC_HOOK_INTR, on_intr)
        m.hook_add(uc.UC_HOOK_CODE, on_resume, begin=self.resume_addr, end=self.resume_addr)

    def set_state(self, on: int, ui_active: int, in_subview: int = 0) -> None:
        self.m.mem_write(
            self.bss_base + OFF_ON,
            struct.pack("<8I", on, ui_active, in_subview, 0, 0, 0, 0, 0),
        )

    def call_hook(self, code: int, xy: int = 0, status: int = 1, repeat: int = 0) -> int:
        self.m.mem_write(EVT_PTR, struct.pack("<6I", code, xy, status, 0, 0, repeat))
        self.m.reg_write(A.UC_ARM_REG_R0, SELF_PTR)
        self.m.reg_write(A.UC_ARM_REG_R1, NODE_PTR)
        self.m.reg_write(A.UC_ARM_REG_R2, EVT_PTR)
        self.m.reg_write(A.UC_ARM_REG_SP, STACK)
        self.m.reg_write(A.UC_ARM_REG_LR, STOP | 1)
        self.m.emu_start(self.hook_addr | 1, STOP, count=200_000)
        return self.m.reg_read(A.UC_ARM_REG_R0)

    def read_u32(self, off: int) -> int:
        return struct.unpack_from("<I", self.m.mem_read(self.bss_base + off, 4))[0]


def verify_mod(mod_path: Path) -> None:
    print(f"=== Verifying {mod_path} ===")
    parsed = parse_smod_v2(mod_path.read_bytes())

    for load_base, delta in ((0x40000000, 0), (0x41200000, 0x00408000)):
        h = ModsUiHarness(parsed, base=load_base, libobj_delta=delta)

        # 1. ui_active == 0 -> replays prologue & resumes firmware
        h.set_state(on=1, ui_active=0)
        rc = h.call_hook(KEY_DOWN, status=1)
        check(rc == 0x5A and h.resume_hits == 1, f"delta={delta:#x} ui_active=0 forwards cleanly")

        # 2. ui_active == 1, KEY_DOWN -> swallowed & queued
        h.set_state(on=1, ui_active=1)
        rc = h.call_hook(KEY_DOWN, status=1)
        evt0 = h.m.mem_read(h.bss_base + OFF_EVT_BASE, 16)
        e_code, e_st, e_x, e_y, _, _ = struct.unpack("<IihhHH", evt0)
        check(rc == 0 and h.resume_hits == 1 and h.read_u32(OFF_EVT_HEAD) == 1, f"delta={delta:#x} KEY_DOWN swallowed & queued")
        check(e_code == KEY_DOWN and e_st == 1 and e_x == 0 and e_y == 0, "queued KEY_DOWN payload matches")

        # 3. ui_active == 1, touch in content area (y=200 >= 66) -> swallowed & queued
        h.set_state(on=1, ui_active=1)
        rc = h.call_hook(TP_CODE_MAIN, xy=(320 << 16) | 200, status=1)
        evt0 = h.m.mem_read(h.bss_base + OFF_EVT_BASE, 16)
        e_code, _, e_x, e_y, _, _ = struct.unpack("<IihhHH", evt0)
        check(rc == 0 and h.resume_hits == 1 and h.read_u32(OFF_EVT_HEAD) == 1, f"delta={delta:#x} content touch swallowed")
        check(e_code == TP_CODE_MAIN and e_x == 320 and e_y == 200, "queued touch (320, 200) matches")

        # 4. ui_active == 1, touch in top tab bar (y=30 < 66) -> passes through
        h.set_state(on=1, ui_active=1)
        rc = h.call_hook(TP_CODE_MAIN, xy=(320 << 16) | 30, status=1)
        check(rc == 0x5A and h.resume_hits == 2 and h.read_u32(OFF_EVT_HEAD) == 0, f"delta={delta:#x} top-bar touch passes through")

        # 5. KEY_LEFT passes through at top level, swallowed inside subview
        h.set_state(on=1, ui_active=1, in_subview=0)
        rc = h.call_hook(KEY_LEFT, status=1)
        check(rc == 0x5A and h.resume_hits == 3, f"delta={delta:#x} top-level KEY_LEFT passes through")

        h.set_state(on=1, ui_active=1, in_subview=1)
        rc = h.call_hook(KEY_LEFT, status=1)
        check(rc == 0 and h.resume_hits == 3 and h.read_u32(OFF_EVT_HEAD) == 1, f"delta={delta:#x} subview KEY_LEFT swallowed")

        # 6. KEY_MENU clears ui_active and passes through
        h.set_state(on=1, ui_active=1, in_subview=1)
        rc = h.call_hook(KEY_MENU, status=1)
        check(rc == 0x5A and h.resume_hits == 4 and h.read_u32(OFF_UI_ACTIVE) == 0, f"delta={delta:#x} KEY_MENU yields and passes through")


def main() -> None:
    args = sys.argv[1:]
    paths = [resolve_mod_path(a) for a in args] if args else [
        ROOT / "mods/mods_ui/ModsUI.mod",
        ROOT / "mods/ilce_6400_8257/ModsUI.mod",
        ROOT / "mods/ilce_7c_203/ModsUI.mod",
    ]
    for p in paths:
        verify_mod(p)
    print(f"ALL MODS_UI UNICORN CHECKS PASSED ({len(paths)} targets)")


if __name__ == "__main__":
    main()
