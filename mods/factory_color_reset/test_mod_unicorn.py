#!/usr/bin/env python3
"""Comprehensive ARMv7 Cortex-A5 Thumb Unicorn test suite for FactoryColorReset.mod (no camera).

Loads FactoryColorReset.mod identically to Mod Loader v2 (relocatable PIE code + zeroed BSS at
arbitrary load bases) against a virtual Linux syscall layer (/dev/mem mmap2/munmap, open,
write, close) and verifies:
  1. SMOD v2 header ("Reset Stock Color", bss=32, hooks=0, FNV-1a) + PIE execution at 2 bases.
  2. OFF harmless no-op: returns 0, logs "factory_color_reset on=0 rc=a", 0 /dev/mem opens, 0 writes.
  3. Full-dirty ON restore across all 8 CamShadow tables (lm, a0, a1, b2, ycc, l3, awb, ct):
     - Restores every byte of all 8 tables to exact factory stock.
     - Proves LutMode (lm) writes complete BEFORE the first RefAdr[3] (l3) write.
     - Leaves all 19,137 surrounding bytes across all 5 4 KiB pages 100% untouched.
     - 0 fd/mmap leaks and valid BSS state.
  4. Idempotent second ON: returns 0, logs all 'a', zero PROT_WRITE mmaps, zero writes.
  5. Partial-dirty ON (post-cold-boot E0505 H01 state + individual table dirty cases): writes
     ONLY dirty tables; never maps clean pages PROT_WRITE.
  6. All 5 ORIL header word mutation refusals: returns -1, logs rc=x, 0 CamShadow maps, 0 writes.
  7. All 14 CamShadow[1]/CamShadow[0] structural sentinel byte mutation refusals: returns -1,
     logs rc=x, 0 PROT_WRITE maps, 0 writes.
  8. Critical safety interlock: dropped write on LutMode (lm='v') skips RefAdr[3] zeroing (l3='x')
     so Live View / JPEG never samples an all-zero 3D LUT while LutMode still selects bank 3.
  9. Fault injection: /dev/mem EACCES, mmap2 ENOMEM on ORIL/sentinels/table maps, readback
     verify failure ('v') on ycc/l3/awb/ct, all with 0 fd/mmap leaks.
 10. Optional live-firmware verification (--avcam, --bk4-dir): confirms exact parity against
     real ILCE-7RM4 FW 1.20 av-cam.bin ORIL header and all 28/28 BK4 presets.

Usage:
    python3 mods/factory_color_reset/test_mod_unicorn.py \
        --mod /path/to/FactoryColorReset.mod \
        [--avcam /path/to/av-cam.bin] \
        [--bk4-dir /path/to/0110_backup/SYSASTRA-DSLR]
"""
from __future__ import annotations

import argparse
import glob
import struct
import sys
from pathlib import Path

import unicorn as uc
from unicorn import arm_const as A

AVCAM_PA = 0x035C6000
CS1_LO_PAGE_PA = 0x044E6000
CS1_HI_PAGE_PA = 0x044E7000
CS7_L3_PAGE_PA = 0x0454B000
CS0_HI_PAGE_PA = 0x043F7000
CS0_LO_PAGE_PA = 0x043F6000

CS0_BASE_PA = 0x043F676C
CS1_BASE_PA = 0x044E6BDA
CS7_BASE_PA = 0x0454B286

ORIL_WORDS = (
    (0x00, 0xEA00000A),
    (0x04, 0x4C49524F),
    (0x08, 0x00000004),
    (0xB8, 0x6458D180),
    (0xBC, 0x000C7228),
)

CS1_SENTINELS = (
    (0xD30, 0xFF),
    (0xD31, 0xFF),
    (0xD32, 0xFF),
    (0xD33, 0xFF),
    (0xD3C, 0x01),
    (0xFD2, 0x01),
)

CS0_SENTINELS = (
    (0x06C, 0x71),
    (0x06D, 0x7B),
    (0x06E, 0x00),
    (0x071, 0x00),
    (0x072, 0x4A),
    (0x073, 0xFF),
    (0x074, 0xFF),
    (0x075, 0x31),
)

STOCK_LM = bytes([0x02, 0x02, 0x01, 0x01, 0x00, 0x00])
STOCK_A0 = struct.pack("<9h", 1141, -205, 88, -52, 1229, -154, 70, -225, 1179)
STOCK_A1 = struct.pack("<9h", 1078, -154, 100, 15, 1214, -205, -69, -236, 1328)
STOCK_B2 = struct.pack("<9h", 762, 304, -41, -46, 1163, -93, -57, -317, 1399)
STOCK_YCC = struct.pack(
    "<24h",
    -14, -75, -41, -23, -39, 0, -7, -30,
    -25, 42, -57, 47, 4, -16, 28, -1,
    -32, 37, -43, 2, 11, -30, 27, -15,
)
STOCK_L3 = b"\x00" * 1215
AWB6_OFFS = (0x06F, 0x070, 0x07D, 0x07E, 0x09C, 0x09D)
STOCK_AWB6 = bytes([0x80, 0x80, 0x80, 0x80, 0x58, 0xD0])
STOCK_CT = struct.pack("<7H", 0x5000, 0x4000, 0x6900, 0x3800, 0x6400, 0x4000, 0x5000)

# Realistic dirty values (e.g., custom film-simulation look + AWB + custom YCC/CT)
DIRTY_LM = bytes([0x03, 0x03, 0x03, 0x03, 0x03, 0x03])
DIRTY_A0 = struct.pack("<9h", 1140, -97, -19, -157, 1510, -330, 73, 116, 835)
DIRTY_A1 = struct.pack("<9h", 1050, -100, 74, -12, 1250, -214, -40, -200, 1264)
DIRTY_B2 = struct.pack("<9h", 800, 250, -26, -30, 1150, -96, -30, -280, 1334)
DIRTY_YCC = struct.pack("<24h", *((-100 + i * 9) for i in range(24)))
DIRTY_L3 = bytes(((i * 37 + 13) & 0xFF) or 1 for i in range(1215))
DIRTY_AWB6 = bytes([0xB0, 0xB0, 0xB0, 0xB0, 0x28, 0xA0])
DIRTY_CT = struct.pack("<7H", 0x4800, 0x3C00, 0x6200, 0x3400, 0x5E00, 0x3E00, 0x4C00)

LOG_PATH = "/tmp_bt/mods/factory_color_reset.log"
STOP_ADDR = 0x3F000000
STACK_ADDR = 0x20000000
MMAP_BASE = 0x50000000


def fnv1a32(buf: bytes) -> int:
    h = 0x811C9DC5
    for b in buf:
        h ^= b
        h = (h * 0x01000193) & 0xFFFFFFFF
    return h


def parse_smod_v2(blob: bytes) -> dict:
    magic, ver, flags, raw_name, code_sz, hdr_fnv, bss, on_off, off_off, hooks = struct.unpack_from(
        "<III32s6I", blob, 0
    )
    assert magic == 0x444F4D53, f"bad SMOD magic {magic:#010x}"
    assert ver == 2, f"expected SMOD v2, got {ver}"
    assert hooks == 0, f"expected 0 hooks, got {hooks}"
    assert bss == 32, f"expected bss=32, got {bss}"
    assert (on_off & 1) and (off_off & 1), "expected Thumb entry bits set"
    code = blob[68 : 68 + code_sz]
    assert len(code) == code_sz, f"short code {len(code)} != {code_sz}"
    assert len(blob) == 68 + code_sz, f"unexpected trailing bytes ({len(blob)} != {68 + code_sz})"
    assert fnv1a32(code) == hdr_fnv, "SMOD code FNV-1a mismatch"
    name = raw_name.split(b"\0", 1)[0].decode("ascii")
    return {
        "name": name,
        "flags": flags,
        "code": code,
        "bss": bss,
        "on_off": on_off,
        "off_off": off_off,
        "hooks": hooks,
    }


def make_oril_page(avcam_bytes: bytes | None = None) -> bytearray:
    if avcam_bytes is not None:
        return bytearray(avcam_bytes[:4096])
    page = bytearray(4096)
    for off, val in ORIL_WORDS:
        struct.pack_into("<I", page, off, val)
    return page


def make_stock_pages(canary_seed: int = 0xA5) -> dict[int, bytearray]:
    """Build 5 synthetic CamShadow pages filled with distinct non-zero canary bytes + exact stock tables."""
    pages: dict[int, bytearray] = {}
    for idx, pa in enumerate((CS1_LO_PAGE_PA, CS1_HI_PAGE_PA, CS7_L3_PAGE_PA, CS0_HI_PAGE_PA, CS0_LO_PAGE_PA)):
        pages[pa] = bytearray(((canary_seed + idx * 29 + (i * 17)) & 0xFF) for i in range(4096))

    # Sentinels
    for off, val in CS1_SENTINELS:
        pages[CS1_LO_PAGE_PA][off] = val
    for off, val in CS0_SENTINELS:
        pages[CS0_HI_PAGE_PA][off] = val

    # Exact 8 stock tables
    pages[CS1_LO_PAGE_PA][0xD2A : 0xD2A + 6] = STOCK_LM
    pages[CS1_LO_PAGE_PA][0xDDA : 0xDDA + 18] = STOCK_A0
    pages[CS1_LO_PAGE_PA][0xDEC : 0xDEC + 18] = STOCK_A1
    pages[CS1_HI_PAGE_PA][0xCFE : 0xCFE + 18] = STOCK_B2
    pages[CS1_HI_PAGE_PA][0x4DA : 0x4DA + 48] = STOCK_YCC
    pages[CS7_L3_PAGE_PA][0x286 : 0x286 + 1215] = STOCK_L3
    for off, val in zip(AWB6_OFFS, STOCK_AWB6):
        pages[CS0_HI_PAGE_PA][off] = val
    pages[CS0_LO_PAGE_PA][0xB6C : 0xB6C + 14] = STOCK_CT
    return pages


def dirty_tables(pages: dict[int, bytearray], names: tuple[str, ...]) -> None:
    if "lm" in names:
        pages[CS1_LO_PAGE_PA][0xD2A : 0xD2A + 6] = DIRTY_LM
    if "a0" in names:
        pages[CS1_LO_PAGE_PA][0xDDA : 0xDDA + 18] = DIRTY_A0
    if "a1" in names:
        pages[CS1_LO_PAGE_PA][0xDEC : 0xDEC + 18] = DIRTY_A1
    if "b2" in names:
        pages[CS1_HI_PAGE_PA][0xCFE : 0xCFE + 18] = DIRTY_B2
    if "ycc" in names:
        pages[CS1_HI_PAGE_PA][0x4DA : 0x4DA + 48] = DIRTY_YCC
    if "l3" in names:
        pages[CS7_L3_PAGE_PA][0x286 : 0x286 + 1215] = DIRTY_L3
    if "awb" in names:
        for off, val in zip(AWB6_OFFS, DIRTY_AWB6):
            pages[CS0_HI_PAGE_PA][off] = val
    if "ct" in names:
        pages[CS0_LO_PAGE_PA][0xB6C : 0xB6C + 14] = DIRTY_CT


class ModMachine:
    """Unicorn ARMv7 Thumb runner for FactoryColorReset.mod with virtual /dev/mem and log VFS."""

    def __init__(self, mod_blob: bytes, phys_pages: dict[int, bytearray], load_base: int = 0x40AB3000):
        self.info = parse_smod_v2(mod_blob)
        self.load_base = load_base
        self.code_len = len(self.info["code"])
        self.bss_va = load_base + self.code_len
        self.bss_len = self.info["bss"]
        self.phys_pages = phys_pages

        self.open_fds: dict[int, str] = {}
        self.next_fd = 3
        self.active_mmaps: dict[int, tuple[int, int]] = {}  # va -> (pa, prot)
        self.next_mmap_va = MMAP_BASE
        self.logs: list[str] = []
        self.devmem_opens = 0
        self.rw_map_count = 0
        self.ro_map_count = 0
        self.mapped_pas: list[tuple[int, int]] = []
        self.write_events: list[tuple[int, int]] = []  # (pa, offset_in_page)

        # Fault-injection knobs
        self.fail_open_devmem = False
        self.fail_mmap_call_idx: int | None = None
        self.mmap_call_count = 0
        self.drop_writes_on_pas: set[int] = set()

        self._cur_rw_va = 0
        self._cur_rw_pa = 0
        self._cur_rw_orig = b""
        self._cur_rw_dirty = False

        mu = self.mu = uc.Uc(uc.UC_ARCH_ARM, uc.UC_MODE_THUMB)
        map_sz = (self.code_len + self.bss_len + 0x1FFF) & ~0xFFF
        mu.mem_map(load_base, map_sz)
        mu.mem_write(load_base, self.info["code"])
        mu.mem_write(self.bss_va, b"\x00" * self.bss_len)
        mu.mem_map(STOP_ADDR, 0x1000)
        mu.mem_map(STACK_ADDR, 0x10000)
        mu.hook_add(uc.UC_HOOK_INTR, self._on_svc)

    def reset_counters(self) -> None:
        self.devmem_opens = 0
        self.rw_map_count = 0
        self.ro_map_count = 0
        self.mapped_pas.clear()
        self.write_events.clear()
        self.mmap_call_count = 0

    def _read_cstr(self, va: int) -> str:
        raw = bytes(self.mu.mem_read(va, 128))
        return raw.split(b"\0", 1)[0].decode("ascii")

    def _on_svc(self, mu, _intno, _ud):
        nr = mu.reg_read(A.UC_ARM_REG_R7)
        r0 = mu.reg_read(A.UC_ARM_REG_R0)
        r1 = mu.reg_read(A.UC_ARM_REG_R1)
        r2 = mu.reg_read(A.UC_ARM_REG_R2)
        r3 = mu.reg_read(A.UC_ARM_REG_R3)
        r4 = mu.reg_read(A.UC_ARM_REG_R4)
        r5 = mu.reg_read(A.UC_ARM_REG_R5)

        if nr == 5:  # SYS_open
            path = self._read_cstr(r0)
            if path == "/dev/mem":
                self.devmem_opens += 1
                if self.fail_open_devmem:
                    mu.reg_write(A.UC_ARM_REG_R0, (-13) & 0xFFFFFFFF)  # -EACCES
                    return
                fd = self.next_fd
                self.next_fd += 1
                self.open_fds[fd] = path
                mu.reg_write(A.UC_ARM_REG_R0, fd)
                return
            if path == LOG_PATH:
                fd = self.next_fd
                self.next_fd += 1
                self.open_fds[fd] = path
                mu.reg_write(A.UC_ARM_REG_R0, fd)
                return
            raise AssertionError(f"unexpected SYS_open path: {path!r}")

        if nr == 4:  # SYS_write
            assert r0 in self.open_fds and self.open_fds[r0] == LOG_PATH, f"unexpected write fd={r0}"
            data = bytes(mu.mem_read(r1, r2)).decode("ascii")
            self.logs.append(data)
            mu.reg_write(A.UC_ARM_REG_R0, r2)
            return

        if nr == 6:  # SYS_close
            assert r0 in self.open_fds, f"closing unknown fd={r0}"
            del self.open_fds[r0]
            mu.reg_write(A.UC_ARM_REG_R0, 0)
            return

        if nr == 192:  # SYS_mmap2
            _addr, length, prot, _flags, fd, pgoff = r0, r1, r2, r3, r4, r5
            assert fd in self.open_fds and self.open_fds[fd] == "/dev/mem", "mmap2 on non-/dev/mem fd"
            assert length == 4096, f"unexpected mmap length {length}"
            self.mmap_call_count += 1
            if self.fail_mmap_call_idx is not None and self.mmap_call_count == self.fail_mmap_call_idx:
                mu.reg_write(A.UC_ARM_REG_R0, (-12) & 0xFFFFFFFF)  # -ENOMEM
                return
            pa = pgoff << 12
            assert pa in self.phys_pages, f"unexpected /dev/mem page PA {pa:#010x}"
            va = self.next_mmap_va
            self.next_mmap_va += 0x2000
            uc_prot = uc.UC_PROT_READ | (uc.UC_PROT_WRITE if (prot & 2) else 0)
            mu.mem_map(va, 4096, uc_prot)
            mu.mem_write(va, bytes(self.phys_pages[pa]))
            self.active_mmaps[va] = (pa, prot)
            self.mapped_pas.append((pa, prot))
            if prot & 2:
                self.rw_map_count += 1
                self._cur_rw_va = va
                self._cur_rw_pa = pa
                self._cur_rw_orig = bytes(self.phys_pages[pa])
                self._cur_rw_dirty = False
            else:
                self.ro_map_count += 1
            mu.reg_write(A.UC_ARM_REG_R0, va)
            return

        if nr == 91:  # SYS_munmap
            va, length = r0, r1
            assert va in self.active_mmaps and length == 4096, f"bad munmap va={va:#x} len={length}"
            pa, prot = self.active_mmaps.pop(va)
            if (prot & 2) and pa not in self.drop_writes_on_pas:
                self.phys_pages[pa][:] = mu.mem_read(va, 4096)
            if va == self._cur_rw_va:
                self._cur_rw_va = 0
                self._cur_rw_pa = 0
                self._cur_rw_orig = b""
                self._cur_rw_dirty = False
            mu.mem_unmap(va, 4096)
            mu.reg_write(A.UC_ARM_REG_R0, 0)
            return

        raise AssertionError(f"unexpected syscall nr={nr}")

    def _on_mem_write(self, _mu, _access, address, _size, _value, _ud):
        va = self._cur_rw_va
        if va and va <= address < va + 4096:
            self.write_events.append((self._cur_rw_pa, address - va))
            self._cur_rw_dirty = True

    def _on_mem_read(self, mu, _access, address, _size, _value, _ud):
        va = self._cur_rw_va
        if (
            va
            and va <= address < va + 4096
            and self._cur_rw_dirty
            and self._cur_rw_pa in self.drop_writes_on_pas
        ):
            self._cur_rw_dirty = False
            mu.mem_write(va, self._cur_rw_orig)

    def read_bss(self) -> dict[str, int]:
        raw = bytes(self.mu.mem_read(self.bss_va, self.bss_len))
        vals = struct.unpack("<8I", raw)
        return {
            "magic": vals[0],
            "run_count": vals[1],
            "restore_count": vals[2],
            "last_rc": vals[3],
            "last_err": vals[4],
            "codes_lo": vals[5],
            "codes_hi": vals[6],
            "reserved": vals[7],
        }

    def call(self, which: str) -> int:
        assert which in ("on", "off")
        self._cur_rw_va = 0
        self._cur_rw_pa = 0
        self._cur_rw_orig = b""
        self._cur_rw_dirty = False
        hooks = [
            self.mu.hook_add(uc.UC_HOOK_MEM_WRITE, self._on_mem_write, begin=MMAP_BASE, end=MMAP_BASE + 0x400000),
            self.mu.hook_add(uc.UC_HOOK_MEM_READ, self._on_mem_read, begin=MMAP_BASE, end=MMAP_BASE + 0x400000),
        ]
        entry = self.load_base + (self.info["on_off"] if which == "on" else self.info["off_off"])
        self.mu.reg_write(A.UC_ARM_REG_SP, STACK_ADDR + 0xF000)
        self.mu.reg_write(A.UC_ARM_REG_LR, STOP_ADDR | 1)
        try:
            self.mu.emu_start(entry, STOP_ADDR, count=500000)
        finally:
            for h in hooks:
                self.mu.hook_del(h)
        ret = self.mu.reg_read(A.UC_ARM_REG_R0)
        if ret >= 0x80000000:
            ret -= 0x100000000
        assert len(self.open_fds) == 0, f"fd leak after {which}: {self.open_fds}"
        assert len(self.active_mmaps) == 0, f"mmap leak after {which}: {self.active_mmaps}"
        return ret


def load_bk4_unit(bk4_path: Path, prop_id: int) -> bytes:
    """Read a BK4 property payload using prism-research's BK4PresetState parser."""
    from src.a6400.execution.backup_service import BK4PresetState

    state = BK4PresetState(bk4_path.read_bytes())
    data = state.read_unit(prop_id)
    assert data is not None, f"{bk4_path}: BK4 property {prop_id:#010x} not found"
    return bytes(data)


def pages_from_bk4(bk4_path: Path, avcam_bytes: bytes | None = None) -> dict[int, bytearray]:
    """Overlay real BK4 0x00030000/0x00030001/0x00030007 payloads onto the 5 CamShadow pages."""
    cs0 = load_bk4_unit(bk4_path, 0x00030000)
    cs1 = load_bk4_unit(bk4_path, 0x00030001)
    cs7 = load_bk4_unit(bk4_path, 0x00030007)
    pages: dict[int, bytearray] = {
        AVCAM_PA: make_oril_page(avcam_bytes),
        CS1_LO_PAGE_PA: bytearray(4096),
        CS1_HI_PAGE_PA: bytearray(4096),
        CS7_L3_PAGE_PA: bytearray(4096),
        CS0_HI_PAGE_PA: bytearray(4096),
        CS0_LO_PAGE_PA: bytearray(4096),
    }

    def overlay(base_pa: int, data: bytes) -> None:
        for i, b in enumerate(data):
            pa = base_pa + i
            pg = pa & ~0xFFF
            if pg in pages:
                pages[pg][pa & 0xFFF] = b

    overlay(CS0_BASE_PA, cs0)
    overlay(CS1_BASE_PA, cs1)
    overlay(CS7_BASE_PA, cs7)
    return pages


def run_tests(args: argparse.Namespace) -> None:
    mod_blob = Path(args.mod).read_bytes()
    passed = 0

    def ok(msg: str) -> None:
        nonlocal passed
        passed += 1
        print(f"  [PASS {passed:02d}] {msg}")

    # 1. SMOD v2 header validation
    info = parse_smod_v2(mod_blob)
    assert info["name"] == "Reset Stock Color", f"unexpected name {info['name']!r}"
    ok(f"SMOD v2 header valid: name={info['name']!r}, code={len(info['code'])}B, bss={info['bss']}B, hooks=0")

    # 2. OFF harmless no-op on both clean and dirty RAM
    clean_pages = make_stock_pages()
    clean_pages[AVCAM_PA] = make_oril_page()
    dirty_pages = {pa: bytearray(buf) for pa, buf in clean_pages.items()}
    dirty_tables(dirty_pages, ("lm", "a0", "a1", "b2", "ycc", "l3", "awb", "ct"))
    before_dirty = {pa: bytes(buf) for pa, buf in dirty_pages.items()}

    m_off = ModMachine(mod_blob, dirty_pages)
    assert m_off.call("off") == 0
    assert m_off.logs[-1] == "factory_color_reset on=0 rc=a\n"
    assert m_off.devmem_opens == 0 and m_off.rw_map_count == 0 and m_off.ro_map_count == 0
    assert len(m_off.write_events) == 0
    for pa, snap in before_dirty.items():
        assert bytes(dirty_pages[pa]) == snap, f"OFF mutated page {pa:#010x}"
    ok("OFF is a harmless no-op (rc=a, 0 /dev/mem opens, 0 writes, RAM untouched)")

    # 3. Full-dirty ON restore + PIE verification at 2 distinct load bases + LutMode-before-L3 ordering
    for idx, base in enumerate((0x40AB3000, 0x41234000)):
        ref_stock = make_stock_pages(canary_seed=0x51 + idx * 7)
        ref_stock[AVCAM_PA] = make_oril_page()
        work = {pa: bytearray(buf) for pa, buf in ref_stock.items()}
        dirty_tables(work, ("lm", "a0", "a1", "b2", "ycc", "l3", "awb", "ct"))

        m = ModMachine(mod_blob, work, load_base=base)
        assert m.call("on") == 0
        assert m.logs[-1] == "factory_color_reset on=1 lm=w a0=w a1=w b2=w ycc=w l3=w awb=w ct=w\n", m.logs[-1]
        for pa in (CS1_LO_PAGE_PA, CS1_HI_PAGE_PA, CS7_L3_PAGE_PA, CS0_HI_PAGE_PA, CS0_LO_PAGE_PA):
            assert bytes(work[pa]) == bytes(ref_stock[pa]), f"page {pa:#010x} mismatch after restore"

        # Prove EVERY lm write finished strictly before the FIRST l3 write
        lm_indices = [
            i for i, (pa, off) in enumerate(m.write_events)
            if pa == CS1_LO_PAGE_PA and 0xD2A <= off < 0xD2A + 6
        ]
        l3_indices = [
            i for i, (pa, off) in enumerate(m.write_events)
            if pa == CS7_L3_PAGE_PA and 0x286 <= off < 0x286 + 1215
        ]
        assert lm_indices and l3_indices, "missing lm or l3 write events"
        assert max(lm_indices) < min(l3_indices), f"ordering violated: max(lm)={max(lm_indices)} >= min(l3)={min(l3_indices)}"

        bss = m.read_bss()
        assert bss["magic"] == 0x52434653 and bss["run_count"] == 1 and bss["restore_count"] == 1
        assert bss["last_rc"] == ord("w") and bss["last_err"] == 0
        assert bss["codes_lo"] == int.from_bytes(b"wwww", "little")
        assert bss["codes_hi"] == int.from_bytes(b"wwww", "little")

        # 4. Idempotent second ON: 0 PROT_WRITE mmaps, 0 writes
        m.reset_counters()
        assert m.call("on") == 0
        assert m.logs[-1] == "factory_color_reset on=1 lm=a a0=a a1=a b2=a ycc=a l3=a awb=a ct=a\n"
        assert m.rw_map_count == 0 and len(m.write_events) == 0
        bss2 = m.read_bss()
        assert bss2["run_count"] == 2 and bss2["restore_count"] == 1 and bss2["last_rc"] == ord("a")

    ok("Full-dirty ON restores all 8 tables byte-exact at 2 PIE bases, preserves all 19,137 surrounding bytes, proves lm-before-l3 write order, and 2nd ON is idempotent (0 RW maps)")

    # 5. Partial-dirty ON: E0505 H01 post-cold-boot state (lm,a0,a1,b2,l3 dirty; ycc,awb,ct stock)
    ref_stock = make_stock_pages(canary_seed=0x33)
    ref_stock[AVCAM_PA] = make_oril_page()
    h01_work = {pa: bytearray(buf) for pa, buf in ref_stock.items()}
    dirty_tables(h01_work, ("lm", "a0", "a1", "b2", "l3"))
    m_h01 = ModMachine(mod_blob, h01_work)
    assert m_h01.call("on") == 0
    assert m_h01.logs[-1] == "factory_color_reset on=1 lm=w a0=w a1=w b2=w ycc=a l3=w awb=a ct=a\n"
    rw_pas = {pa for pa, prot in m_h01.mapped_pas if prot & 2}
    assert CS0_HI_PAGE_PA not in rw_pas and CS0_LO_PAGE_PA not in rw_pas, f"clean CS0 mapped RW: {rw_pas}"
    for pa in (CS1_LO_PAGE_PA, CS1_HI_PAGE_PA, CS7_L3_PAGE_PA, CS0_HI_PAGE_PA, CS0_LO_PAGE_PA):
        assert bytes(h01_work[pa]) == bytes(ref_stock[pa])
    ok("Partial-dirty E0505 H01 restore writes ONLY dirty tables (lm/a0/a1/b2/l3=w, ycc/awb/ct=a, clean CS0 never mapped RW)")

    # Single-table dirty sweeps across all 8 tables
    all_names = ("lm", "a0", "a1", "b2", "ycc", "l3", "awb", "ct")
    for target in all_names:
        ref = make_stock_pages(canary_seed=0x77)
        ref[AVCAM_PA] = make_oril_page()
        work = {pa: bytearray(buf) for pa, buf in ref.items()}
        dirty_tables(work, (target,))
        ms = ModMachine(mod_blob, work)
        assert ms.call("on") == 0
        expected_pairs = " ".join(f"{n}={'w' if n == target else 'a'}" for n in all_names)
        assert ms.logs[-1] == f"factory_color_reset on=1 {expected_pairs}\n", ms.logs[-1]
        assert ms.rw_map_count == 1, f"expected 1 RW map for {target}, got {ms.rw_map_count}"
        for pa in (CS1_LO_PAGE_PA, CS1_HI_PAGE_PA, CS7_L3_PAGE_PA, CS0_HI_PAGE_PA, CS0_LO_PAGE_PA):
            assert bytes(work[pa]) == bytes(ref[pa])
    ok("Single-table dirty sweep (8/8): each dirty table restores with exactly 1 RW map, 7 others 'a'")

    # 6. All 5 ORIL header word mutation refusals
    for off, orig_val in ORIL_WORDS:
        pages = make_stock_pages()
        pages[AVCAM_PA] = make_oril_page()
        dirty_tables(pages, all_names)
        struct.pack_into("<I", pages[AVCAM_PA], off, orig_val ^ 1)
        m_oril = ModMachine(mod_blob, pages)
        assert m_oril.call("on") == -1
        assert m_oril.logs[-1] == "factory_color_reset on=1 rc=x\n"
        assert m_oril.read_bss()["last_err"] == 3
        assert m_oril.rw_map_count == 0 and len(m_oril.write_events) == 0
        assert all(pa == AVCAM_PA for pa, _ in m_oril.mapped_pas), "mapped CamShadow after ORIL mismatch"
    ok("All 5/5 ORIL header word mutations refused (rc=x, last_err=3, 0 CamShadow maps, 0 writes)")

    # 7. All 14 CamShadow[1] + CamShadow[0] structural sentinel byte mutation refusals
    sent_cases = [(CS1_LO_PAGE_PA, off) for off, _ in CS1_SENTINELS] + [
        (CS0_HI_PAGE_PA, off) for off, _ in CS0_SENTINELS
    ]
    for spa, soff in sent_cases:
        pages = make_stock_pages()
        pages[AVCAM_PA] = make_oril_page()
        dirty_tables(pages, all_names)
        pages[spa][soff] ^= 0xFF
        m_sent = ModMachine(mod_blob, pages)
        assert m_sent.call("on") == -1
        assert m_sent.logs[-1] == "factory_color_reset on=1 rc=x\n"
        assert m_sent.read_bss()["last_err"] == 4
        assert m_sent.rw_map_count == 0 and len(m_sent.write_events) == 0
    ok(f"All {len(sent_cases)}/{len(sent_cases)} CS1/CS0 structural sentinel mutations refused (rc=x, last_err=4, 0 RW maps, 0 writes)")

    # 8. Critical safety interlock: LutMode verify failure skips RefAdr[3] zeroing!
    pages = make_stock_pages()
    pages[AVCAM_PA] = make_oril_page()
    dirty_tables(pages, ("lm", "l3"))
    m_ilock = ModMachine(mod_blob, pages)
    m_ilock.drop_writes_on_pas.add(CS1_LO_PAGE_PA)
    assert m_ilock.call("on") == -1
    assert m_ilock.logs[-1] == "factory_color_reset on=1 lm=v a0=a a1=a b2=a ycc=a l3=x awb=a ct=a\n", m_ilock.logs[-1]
    assert bytes(pages[CS7_L3_PAGE_PA][0x286 : 0x286 + 1215]) == DIRTY_L3, "RefAdr[3] was touched despite lm=v!"
    assert not any(pa == CS7_L3_PAGE_PA for pa, _ in m_ilock.mapped_pas), "RefAdr[3] page mapped despite lm=v!"
    ok("Safety interlock verified: lm readback failure (lm=v) skips l3 zeroing (l3=x, RefAdr[3] untouched)")

    # 9. Fault injection: /dev/mem EACCES, mmap2 ENOMEM, and readback verify failure on ycc/l3/awb/ct
    pages_e = make_stock_pages()
    pages_e[AVCAM_PA] = make_oril_page()
    m_e = ModMachine(mod_blob, pages_e)
    m_e.fail_open_devmem = True
    assert m_e.call("on") == -1
    assert m_e.logs[-1] == "factory_color_reset on=1 rc=e\n"
    assert m_e.read_bss()["last_err"] == 1
    ok("/dev/mem open EACCES handled cleanly (rc=e, last_err=1, 0 leaks)")

    for mm_idx in (1, 2, 3):
        pages_m = make_stock_pages()
        pages_m[AVCAM_PA] = make_oril_page()
        m_m = ModMachine(mod_blob, pages_m)
        m_m.fail_mmap_call_idx = mm_idx
        assert m_m.call("on") == -1
        assert m_m.logs[-1] == "factory_color_reset on=1 rc=e\n"
        assert m_m.read_bss()["last_err"] == 2
    ok("mmap2 ENOMEM on ORIL, CS1 sentinel, and CS0 sentinel handled cleanly (rc=e, last_err=2, 0 leaks)")

    # Table RW mmap2 ENOMEM (lm is clean -> 4th mmap is lm RO, 5th is a0 RO, 6th is a0 RW)
    pages_rw_e = make_stock_pages()
    pages_rw_e[AVCAM_PA] = make_oril_page()
    dirty_tables(pages_rw_e, ("a0",))
    m_rw_e = ModMachine(mod_blob, pages_rw_e)
    m_rw_e.fail_mmap_call_idx = 6
    assert m_rw_e.call("on") == -1
    assert m_rw_e.logs[-1] == "factory_color_reset on=1 lm=a a0=e a1=a b2=a ycc=a l3=a awb=a ct=a\n", m_rw_e.logs[-1]
    assert m_rw_e.read_bss()["last_err"] == 5
    ok("mmap2 ENOMEM during table RW map reports per-table 'e' and returns -1 (0 leaks)")

    # Readback verify failure ('v') on each of ycc, l3, awb, ct
    for target, bad_pa in (
        ("ycc", CS1_HI_PAGE_PA),
        ("l3", CS7_L3_PAGE_PA),
        ("awb", CS0_HI_PAGE_PA),
        ("ct", CS0_LO_PAGE_PA),
    ):
        pages_v = make_stock_pages()
        pages_v[AVCAM_PA] = make_oril_page()
        dirty_tables(pages_v, (target,))
        m_v = ModMachine(mod_blob, pages_v)
        m_v.drop_writes_on_pas.add(bad_pa)
        assert m_v.call("on") == -1
        expected_pairs = " ".join(f"{n}={'v' if n == target else 'a'}" for n in all_names)
        assert m_v.logs[-1] == f"factory_color_reset on=1 {expected_pairs}\n", m_v.logs[-1]
        assert m_v.read_bss()["last_err"] == 5
    ok("Readback verify failure ('v') caught on ycc, l3, awb, and ct (returns -1, last_err=5, 0 leaks)")

    # 10. Optional live-firmware verification against real ILCE-7RM4 FW 1.20 av-cam.bin & 28 BK4 presets
    if args.avcam or args.bk4_dir:
        avcam_bytes = Path(args.avcam).read_bytes() if args.avcam else None
        if args.bk4_dir:
            if args.prism_research:
                sys.path.insert(0, str(Path(args.prism_research).resolve()))
            bk4_files = sorted(glob.glob(str(Path(args.bk4_dir) / "*" / "*.bin")))
            assert len(bk4_files) == 28, f"expected 28 BK4 presets under {args.bk4_dir}, found {len(bk4_files)}"
            for p_str in bk4_files:
                bk4_pages = pages_from_bk4(Path(p_str), avcam_bytes)
                snap_stock = {pa: bytes(buf) for pa, buf in bk4_pages.items()}
                # Already stock -> idempotent 0 RW maps
                m_real = ModMachine(mod_blob, bk4_pages)
                assert m_real.call("on") == 0
                assert m_real.logs[-1] == "factory_color_reset on=1 lm=a a0=a a1=a b2=a ycc=a l3=a awb=a ct=a\n"
                assert m_real.rw_map_count == 0
                # Dirty all 8 -> restore exact byte-for-byte match to real BK4
                dirty_tables(bk4_pages, all_names)
                m_real.reset_counters()
                assert m_real.call("on") == 0
                assert m_real.logs[-1] == "factory_color_reset on=1 lm=w a0=w a1=w b2=w ycc=w l3=w awb=w ct=w\n"
                for pa, orig in snap_stock.items():
                    assert bytes(bk4_pages[pa]) == orig, f"{p_str}: page {pa:#010x} mismatch after restore"
            ok(f"All 28/28 real ILCE-7RM4 FW 1.20 BK4 presets verified: 0-write idempotence + full-dirty byte-exact restore")
        elif avcam_bytes is not None:
            pages = make_stock_pages()
            pages[AVCAM_PA] = make_oril_page(avcam_bytes)
            m_av = ModMachine(mod_blob, pages)
            assert m_av.call("on") == 0
            assert m_av.logs[-1] == "factory_color_reset on=1 lm=a a0=a a1=a b2=a ycc=a l3=a awb=a ct=a\n"
            ok("Real ILCE-7RM4 FW 1.20 av-cam.bin ORIL header verified")
    else:
        print("  [INFO] --avcam/--bk4-dir not passed; ran firmware-free SMOD + guard + ordering + fault tests.")

    print(f"ALL {passed} FACTORYCOLORRESET UNICORN CHECKS PASSED")


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--mod", required=True, help="Path to FactoryColorReset.mod")
    ap.add_argument("--avcam", help="Optional path to ILCE-7RM4 FW 1.20 av-cam.bin")
    ap.add_argument("--bk4-dir", help="Optional path to 0110_backup/SYSASTRA-DSLR (28 BK4 presets)")
    ap.add_argument(
        "--prism-research",
        default=str(Path(__file__).resolve().parents[3] / "prism-research"),
        help="Path to prism-research repo (for BK4PresetState when --bk4-dir is used)",
    )
    run_tests(ap.parse_args())


if __name__ == "__main__":
    main()
