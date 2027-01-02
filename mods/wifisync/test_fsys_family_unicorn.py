#!/usr/bin/env python3
"""Fsys calling contract of WiFiSync, family A against family B, in Unicorn.

OFFLINE PROOF ONLY. This is how the ILCE-7C and ZV-E10 profiles (Fsys family B) were
accepted without a camera; no camera has run WiFiSync on those bodies.

Each libInfraFsys.so found in the given firmware folders (matched to a camera profile by
SHA-256) is loaded into Unicorn as data, its dynamic relocations applied and every import
bound to a small Python stand-in. Sony's own Fsys_Init and Fsys_Mount then mount a FAT32 card
image built here (MBR, one partition at LBA 8192, a camera-like DCIM tree), served sector by
sector through mcmn_drv_read; nothing is written to it. The six calls are then made the way
wifisync_mod.c makes them (fsys_walk, wfs_stat, wfs_open/read/close): same arguments, flag 1
for read-only opens, attribute mask 0x80, a 2,112-byte find buffer, a 32-byte stat buffer.

Checked on every library, against the image's own content:
  * names, sizes, bytes read and return codes;
  * how far each call writes into the caller's buffers (canary bytes around and inside
    them, two runs with two canary values; no Unicorn memory-write hook, see below);
  * every pthread mutex locked during a call is unlocked before it returns;
  * the open-file limit and the codes after a close;
  * the deepest stack each call uses (the mod's worker stack is 64 KiB).
And across families: every result equal, with one documented exception. For an entry whose
long name is not its 8.3 name (a lower-case name written by a computer, a name longer than
8.3, a name outside ASCII), Fsys_FindFirst/FindNext of family A return the 8.3 name and those
of family B the long name. The camera's own DCF names are 8.3 upper case: identical.

Unicorn 2.1.4 note: a UC_HOOK_MEM_WRITE hook that fires on a store inside a Thumb IT block
corrupts the IT state (a later flag-setting instruction then does not set the flags). This
test therefore never installs one; it compares canary bytes instead.

Usage (repository root, Python with unicorn and pyelftools):
    python mods/wifisync/test_fsys_family_unicorn.py --firmware-dir PATH/ilce6400-fw200-8257/usr \\
        --firmware-dir PATH/ilce7c-fw200-8260/usr --firmware-dir PATH/zve10-fw202-8276/usr
Folders may also come from WIFISYNC_FIRMWARE_DIRS. Without a family A and a family B library
the run is skipped, which fails it unless --allow-skip is given.
"""
from __future__ import annotations

import hashlib
import json
import os
import struct
import sys
from pathlib import Path

from elftools.elf.elffile import ELFFile
from unicorn import Uc, UcError, UC_ARCH_ARM, UC_HOOK_CODE, UC_HOOK_MEM_INVALID, UC_MODE_THUMB
from unicorn.arm_const import (UC_ARM_REG_C1_C0_2, UC_ARM_REG_FPEXC, UC_ARM_REG_LR, UC_ARM_REG_PC,
                               UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3, UC_ARM_REG_SP)

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
PROFILE_DIR = ROOT / "mods/wifisync/camera_profiles"

CHECKS: list[dict] = []
SKIPPED: list[dict] = []
ALLOW_SKIP = "--allow-skip" in sys.argv

# The mod's side of the contract (wifisync_mod.c).
FIND_BUF = 2112             # uint8_t fb[2112] in fsys_walk()
STAT_BUF = 32               # uint8_t st[32] in wfs_stat()
WORKER_STACK = 64 * 1024    # WS_STACK_SIZE
OPEN_READ = 1               # wfs_open(): read-only, bit 0
FIND_ATTR = 0x80            # fsys_walk(): every entry

# The identity (length, FNV-1a) of the six entries, per code family (camera profiles).
FAMILIES = {
    "A": {"open": (6, "0x7a7ee8e5"), "read": (6, "0x99be8b36"), "close": (8, "0xc97c947e"),
          "stat": (6, "0x536e3b2c"), "find_first": (6, "0xebef8ecc"), "find_next": (6, "0x3713bc6a")},
    "B": {"open": (6, "0xff2623dd"), "read": (6, "0x99be8b36"), "close": (8, "0xa0fd0e8c"),
          "stat": (6, "0x536e3b2c"), "find_first": (6, "0xebef8ecc"), "find_next": (6, "0x44f97f31")},
}
SITES = {"open": "WiFiSync.FSYS_OPEN", "read": "WiFiSync.FSYS_READ", "close": "WiFiSync.FSYS_CLOSE",
         "stat": "WiFiSync.FSYS_STAT", "find_first": "WiFiSync.FSYS_FINDFIRST", "find_next": "WiFiSync.FSYS_FINDNEXT"}


def options(name: str) -> list[str]:
    out, argv = [], sys.argv[1:]
    for i, arg in enumerate(argv):
        if arg == name and i + 1 < len(argv):
            out.append(argv[i + 1])
        elif arg.startswith(name + "="):
            out.append(arg.split("=", 1)[1])
    return out


def check(name: str, cond: bool, detail: str = "") -> bool:
    CHECKS.append({"name": name, "pass": bool(cond), "detail": detail})
    print(("PASS " if cond else "FAIL ") + name + (("  " + detail) if detail and not cond else ""))
    return bool(cond)


def skip(name: str, detail: str) -> None:
    SKIPPED.append({"name": name, "detail": detail})
    print(f"SKIP {name}  {detail}")


# ---------------------------------------------------------------- the card image

def _dosdt(y, mo, d, h, mi, s):
    return ((y - 1980) << 9) | (mo << 5) | d, (h << 11) | (mi << 5) | (s // 2)


# (path, size or None for a folder, (date, time), lower-case flags, 8.3 alias when the name is no 8.3 name)
TREE = [
    ("DCIM", None, _dosdt(2026, 11, 1, 10, 0, 0), 0, None),
    ("DCIM/100MSDCF", None, _dosdt(2026, 11, 1, 10, 0, 2), 0, None),
    ("DCIM/100MSDCF/DSC00001.ARW", 5000, _dosdt(2026, 11, 2, 11, 22, 34), 0, None),
    ("DCIM/100MSDCF/DSC00001.JPG", 3000, _dosdt(2026, 11, 2, 11, 22, 36), 0, None),
    ("DCIM/100MSDCF/DSC00002.ARW", 70000, _dosdt(2026, 11, 3, 12, 30, 0), 0, None),
    ("DCIM/100MSDCF/DSC00003.JPG", 1, _dosdt(2026, 11, 3, 12, 31, 58), 0, None),
    ("DCIM/100MSDCF/DSC00004.JPG", 0, _dosdt(2026, 11, 3, 12, 32, 0), 0, None),
    ("DCIM/100MSDCF/dsc00007.jpg", 777, _dosdt(2026, 11, 6, 7, 0, 0), 0x18, None),
    ("DCIM/101MSDCF", None, _dosdt(2026, 11, 4, 9, 0, 0), 0, None),
    ("DCIM/101MSDCF/DSC00005.ARW", 513, _dosdt(2026, 11, 4, 9, 1, 0), 0, None),
    ("DCIM/101MSDCF/_DSC0006.JPG", 4096, _dosdt(2026, 11, 4, 9, 2, 0), 0, None),
    ("MISC", None, _dosdt(2026, 11, 1, 10, 0, 4), 0, None),
    ("MISC/Caf\u00e9.txt", 10, _dosdt(2026, 11, 6, 7, 0, 2), 0, "CAF~1   TXT"),
    ("mods", None, _dosdt(2026, 11, 5, 8, 0, 0), 0x08, None),
    ("mods/wifisync.cfg", 120, _dosdt(2026, 11, 5, 8, 0, 10), 0x18, None),
    ("mods/wifisync_ap.sh", 200, _dosdt(2026, 11, 5, 8, 0, 12), 0, "WIFISY~1SH "),
]


def content(path: str, size: int) -> bytes:
    seed = sum(path.encode()) & 0xFF
    return bytes(((i * 7 + seed) & 0xFF) for i in range(size))


def short_name(base: str) -> bytes:
    n, _, e = base.rpartition(".") if "." in base else (base, "", "")
    return (n.upper().ljust(8) + e.upper().ljust(3)).encode()


def display_83(sn: bytes) -> str:
    n, e = sn[:8].decode().rstrip(), sn[8:].decode().rstrip()
    return n + ("." + e if e else "")


def build_fat32(lfn_everywhere: bool) -> bytes:
    """MBR + FAT32 (512-byte clusters, more than 65,525 of them). With lfn_everywhere every
    entry also gets VFAT long-name entries; otherwise only the names that need them."""
    SECTOR, PART, VOL, RES, NF = 512, 8192, 70 * 2048, 32, 2
    fs = 1
    while True:
        clusters = VOL - RES - NF * fs
        need = ((clusters + 2) * 4 + SECTOR - 1) // SECTOR
        if need <= fs:
            break
        fs = need
    data_lba = RES + NF * fs
    vol = bytearray(VOL * SECTOR)
    fat = [0] * (clusters + 2)
    fat[0], fat[1] = 0x0FFFFFF8, 0x0FFFFFFF
    nxt = [2]

    def chain(nbytes):
        n = max(1, (nbytes + SECTOR - 1) // SECTOR)
        first = nxt[0]
        for i in range(n):
            fat[first + i] = first + i + 1 if i + 1 < n else 0x0FFFFFFF
        nxt[0] += n
        return first, n

    def put(c, data):
        off = (data_lba + c - 2) * SECTOR
        vol[off:off + len(data)] = data

    def lfn(name, sn):
        cs = 0
        for c in sn:
            cs = (((cs & 1) << 7) + (cs >> 1) + c) & 0xFF
        u = name.encode("utf-16-le")
        ch = [u[i:i + 2] for i in range(0, len(u), 2)] + [b"\0\0"]
        while len(ch) % 13:
            ch.append(b"\xff\xff")
        parts = [ch[i:i + 13] for i in range(0, len(ch), 13)]
        ents = [bytes([i | (0x40 if i == len(parts) else 0)]) + b"".join(p[0:5]) + bytes([0x0F, 0, cs]) +
                b"".join(p[5:11]) + b"\0\0" + b"".join(p[11:13]) for i, p in enumerate(parts, 1)]
        return list(reversed(ents))

    dirs, dclu = {"": []}, {"": 2}
    chain(SECTOR * 4)
    for path, size, (dd, dt), nt, alias in TREE:
        parent, _, base = path.rpartition("/")
        sn = alias.encode() if alias else short_name(base)
        if size is None:
            first, _ = chain(SECTOR * 8)
            dclu[path], dirs[path] = first, []
        elif size:
            first, n = chain(size)
            data = content(path, size)
            for i in range(n):
                put(first + i, data[i * SECTOR:(i + 1) * SECTOR])
        else:
            first = 0
        attr = 0x10 if size is None else 0x20
        ent = sn + bytes([attr, nt, 0]) + struct.pack("<HHHHHHHI", dt, dd, dd, first >> 16, dt, dd, first & 0xFFFF, size or 0)
        if lfn_everywhere or alias:
            dirs[parent].extend(lfn(base, sn))
        dirs[parent].append(ent)
    for d, ents in dirs.items():
        c = dclu[d]
        pre = []
        if d:
            pc = dclu[d.rpartition("/")[0]]
            pc = 0 if pc == 2 else pc
            pre = [b".          " + bytes([0x10, 0, 0]) + struct.pack("<HHHHHHHI", 0, 0x5B61, 0x5B61, c >> 16, 0, 0x5B61, c & 0xFFFF, 0),
                   b"..         " + bytes([0x10, 0, 0]) + struct.pack("<HHHHHHHI", 0, 0x5B61, 0x5B61, pc >> 16, 0, 0x5B61, pc & 0xFFFF, 0)]
        n = 4 if not d else 8
        blob = b"".join(pre + ents).ljust(n * SECTOR, b"\0")
        for i in range(n):
            put(c + i, blob[i * SECTOR:(i + 1) * SECTOR])
    bs = bytearray(512)
    bs[0:11] = b"\xEB\x58\x90SYNTHFAT"
    struct.pack_into("<HBHBHHBHHHII", bs, 11, SECTOR, 1, RES, NF, 0, 0, 0xF8, 0, 63, 255, PART, VOL)
    struct.pack_into("<IHHIHH", bs, 36, fs, 0, 0, 2, 1, 6)
    bs[64], bs[66] = 0x80, 0x29
    struct.pack_into("<I", bs, 67, 0x12345678)
    bs[71:90] = b"NO NAME    FAT32   "
    bs[510:512] = b"\x55\xAA"
    vol[0:512] = bs
    vol[6 * 512:7 * 512] = bs
    fsi = bytearray(512)
    struct.pack_into("<I", fsi, 0, 0x41615252)
    struct.pack_into("<III", fsi, 484, 0x61417272, clusters - (nxt[0] - 2), nxt[0])
    fsi[510:512] = b"\x55\xAA"
    vol[512:1024] = fsi
    fb = struct.pack("<%dI" % len(fat), *fat)
    for k in range(NF):
        off = (RES + k * fs) * SECTOR
        vol[off:off + len(fb)] = fb
    mbr = bytearray(512)
    struct.pack_into("<B3sB3sII", mbr, 446, 0, b"\xfe\xff\xff", 0x0C, b"\xfe\xff\xff", PART, VOL)
    mbr[510:512] = b"\x55\xAA"
    return bytes(mbr) + b"\0" * ((PART - 1) * SECTOR) + bytes(vol)


def expected_names() -> dict[str, tuple[str, str]]:
    """path -> (the 8.3 name family A returns, the name as written, which family B returns)."""
    out = {}
    for path, _size, _dt, nt, alias in TREE:
        base = path.rpartition("/")[2]
        out[path] = (display_83(alias.encode() if alias else short_name(base)), base)
    return out


# ---------------------------------------------------------------- Unicorn harness

BASE, STUB, DIMP, HEAP, STACK, USER, MAGIC = 0x40000000, 0x30000000, 0x31000000, 0x50000000, 0x7E000000, 0x68000000, 0x2FFF0000
HEAP_SZ, STACK_SZ, USER_SZ = 0x10000000, 0x400000, 0x4000000
STACK_TOP = STACK + STACK_SZ - 0x1000


class Stop(Exception):
    pass


class Lib:
    """One libInfraFsys.so in Unicorn with a card image behind mcmn_drv_read."""

    def __init__(self, path: Path, disk: bytes, canary: int, track_stack: bool = False):
        self.disk, self.canary = disk, canary
        self.uc = uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
        uc.reg_write(UC_ARM_REG_C1_C0_2, uc.reg_read(UC_ARM_REG_C1_C0_2) | (0xF << 20))
        uc.reg_write(UC_ARM_REG_FPEXC, 0x40000000)
        self.heap, self.user, self.stop = HEAP, USER, None
        self.mutex, self.reads, self.writes, self.unknown = [], 0, [], []
        self.low_sp = STACK_TOP
        data = path.read_bytes()
        elf = ELFFile(open(path, "rb"))
        hi = max(s["p_vaddr"] + s["p_memsz"] for s in elf.iter_segments() if s["p_type"] == "PT_LOAD")
        uc.mem_map(BASE, (hi + 0xFFFF) & ~0xFFFF)
        for s in elf.iter_segments():
            if s["p_type"] == "PT_LOAD":
                uc.mem_write(BASE + s["p_vaddr"], data[s["p_offset"]:s["p_offset"] + s["p_filesz"]])
        self.syms = {s.name: s["st_value"] for s in elf.get_section_by_name(".dynsym").iter_symbols()
                     if s.name and s["st_shndx"] != "SHN_UNDEF"}
        for a, n in ((STUB, 0x10000), (DIMP, 0x10000), (HEAP, HEAP_SZ), (STACK, STACK_SZ), (USER, USER_SZ), (MAGIC, 0x1000)):
            uc.mem_map(a, n)
        uc.mem_write(STUB, b"\x70\x47\x00\xbf" * 0x4000)     # bx lr ; nop
        uc.mem_write(MAGIC, b"\x00\xbf" * 0x800)
        self.stub_name, stub_of, dimp = {}, {}, [DIMP]

        def bind(name, typ):
            base = name.split("@")[0]
            if base in self.syms:
                return BASE + self.syms[base]
            if typ == "STT_OBJECT" or base.startswith(("_ZTV", "_ZTI")) or base in ("__gmon_start__", "_Jv_RegisterClasses"):
                dimp[0] += 0x100
                return dimp[0] - 0x100
            if base not in stub_of:
                stub_of[base] = STUB + 4 * len(stub_of)
                self.stub_name[stub_of[base]] = base
            return stub_of[base] | 1

        for sec in elf.iter_sections():
            if sec["sh_type"] != "SHT_REL":
                continue
            symtab = elf.get_section(sec["sh_link"])
            for r in sec.iter_relocations():
                t, p = r["r_info_type"], BASE + r["r_offset"]
                w = struct.unpack("<I", uc.mem_read(p, 4))[0]
                if t == 23:                                    # R_ARM_RELATIVE
                    v = w + BASE
                elif t in (2, 21, 22):                         # ABS32, GLOB_DAT, JUMP_SLOT
                    sym = symtab.get_symbol(r["r_info_sym"])
                    S = BASE + sym["st_value"] if sym["st_shndx"] != "SHN_UNDEF" else bind(sym.name, sym["st_info"]["type"])
                    v = S + (w if t == 2 else 0)
                else:
                    raise RuntimeError(f"relocation type {t}")
                uc.mem_write(p, struct.pack("<I", v & 0xFFFFFFFF))
        uc.hook_add(UC_HOOK_CODE, self._import, begin=STUB, end=STUB + 0x10000)
        uc.hook_add(UC_HOOK_MEM_INVALID, lambda *a: False)
        if track_stack:
            uc.hook_add(UC_HOOK_CODE, self._sp, begin=BASE, end=BASE + ((hi + 0xFFFF) & ~0xFFFF))

    # memory
    def rd(self, a, n):
        return bytes(self.uc.mem_read(a, n))

    def u32(self, a):
        return struct.unpack("<I", self.rd(a, 4))[0]

    def cstr(self, a, cap=1024):
        b = self.rd(a, cap)
        return b.split(b"\0", 1)[0]

    def args(self, n):
        regs = [self.uc.reg_read(r) for r in (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3)]
        return regs[:n]

    def alloc(self, n, align=16):
        self.heap = (self.heap + align - 1) & ~(align - 1)
        a, self.heap = self.heap, self.heap + max(n, 4)
        self.uc.mem_write(a, b"\0" * max(n, 4))
        return a

    def buf(self, n, guard=256):
        a = (self.user + guard + 15) & ~15
        self.uc.mem_write(a - guard, bytes([self.canary]) * (n + 2 * guard))
        self.user = a + n + guard
        return a

    def string(self, s: str):
        b = s.encode() + b"\0"
        a = self.buf(len(b))
        self.uc.mem_write(a, b)
        return a

    def written(self, a, n, guard=256):
        b = self.rd(a - guard, n + 2 * guard)
        idx = [i for i, x in enumerate(b) if x != self.canary]
        return [idx[0] - guard, idx[-1] + 1 - guard] if idx else None

    def _sp(self, uc, a, s, u):
        sp = uc.reg_read(UC_ARM_REG_SP)
        if sp < self.low_sp:
            self.low_sp = sp

    def call(self, fn, *a):
        uc = self.uc
        uc.reg_write(UC_ARM_REG_SP, STACK_TOP)
        for r, v in zip((UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3), list(a) + [0] * 4):
            uc.reg_write(r, v & 0xFFFFFFFF)
        uc.reg_write(UC_ARM_REG_LR, MAGIC | 1)
        self.stop, self.low_sp = None, STACK_TOP
        m0 = len(self.mutex)
        try:
            uc.emu_start((BASE + self.syms[fn]) | 1, MAGIC, count=200_000_000)
        except UcError as e:
            raise Stop(f"{fn}: {e} at lib+{uc.reg_read(UC_ARM_REG_PC) - BASE:#x}")
        if self.stop:
            raise Stop(f"{fn}: {self.stop}")
        if uc.reg_read(UC_ARM_REG_PC) != MAGIC:
            raise Stop(f"{fn}: did not return")
        r0 = uc.reg_read(UC_ARM_REG_R0)
        ev = self.mutex[m0:]
        self.last_balance = sum(1 if x == "L" else -1 for x in ev)
        self.last_depth = STACK_TOP - self.low_sp
        return r0 - (1 << 32) if r0 & 0x80000000 else r0

    # imports
    def _import(self, uc, address, size, user):
        name = self.stub_name.get(address)
        if name is None:
            return
        h = IMPORTS.get(name)
        if h is None:
            self.unknown.append(name)
            self.stop = f"unhandled import {name}"
            uc.emu_stop()
            return
        try:
            rv = h(self)
        except Stop as e:
            self.stop = str(e)
            uc.emu_stop()
            return
        if isinstance(rv, tuple):
            uc.reg_write(UC_ARM_REG_R0, rv[0] & 0xFFFFFFFF)
            uc.reg_write(UC_ARM_REG_R1, rv[1] & 0xFFFFFFFF)
        elif rv is not None:
            uc.reg_write(UC_ARM_REG_R0, rv & 0xFFFFFFFF)


def _drv_open(e):
    _path, _mode, ph = e.args(3)
    e.uc.mem_write(ph, struct.pack("<I", 0x5A7A))
    return 0


def _drv_getinfo(e):
    """The device description as fsysDepMCmn_Open and dep_get_disk_info read it (offsets in the
    info block): +8 bytes per sector, +0xc and +0x10 total sectors, +0x18/+0x1c multipliers of
    +8, +0x28/+0x2c/+0x30 cylinders/heads/sectors per track; flags and media type 0."""
    _h, info = e.args(2)
    n = len(e.disk) // 512
    b = bytearray(0x50)
    struct.pack_into("<IIIIII", b, 0x08, 512, n, n, 0, 1, 1)
    struct.pack_into("<III", b, 0x28, max(1, n // (255 * 63)), 255, 63)
    e.uc.mem_write(info, bytes(b))
    return 0


def _drv_read(e):
    _h, buf, lba, cnt = e.args(4)        # order read from fsysDepMCmn's caller: buffer, first sector, count
    e.reads += 1
    chunk = e.disk[lba * 512:(lba + cnt) * 512].ljust(cnt * 512, b"\0")
    e.uc.mem_write(buf, chunk)
    return 0


def _no_write(e):
    e.writes.append(tuple(e.args(4)))
    raise Stop("card write")


def _memset(e):
    d, c, n = e.args(3)
    if n:
        e.uc.mem_write(d, bytes([c & 0xFF]) * n)
    return d


def _memcpy(e):
    d, s, n = e.args(3)
    if n:
        e.uc.mem_write(d, e.rd(s, n))
    return d


def _memcmp(e):
    a, b, n = e.args(3)
    x, y = e.rd(a, n), e.rd(b, n)
    return next((x[i] - y[i] for i in range(n) if x[i] != y[i]), 0)


def _cmp(x, y):
    for a, b in zip(x + b"\0", y + b"\0"):
        if a != b:
            return a - b
        if a == 0:
            break
    return 0


def _strncpy(e):
    d, s, n = e.args(3)
    b = e.cstr(s, n)[:n]
    e.uc.mem_write(d, b + b"\0" * (n - len(b)))
    return d


def _strchr(e, last=False):
    s, c = e.args(2)
    b = e.cstr(s, 4096)
    i = (b.rfind if last else b.find)(bytes([c & 0xFF])) if c & 0xFF else len(b)
    return s + i if i >= 0 else 0


def _lock(e):
    e.mutex.append("L")
    return 0


def _unlock(e):
    e.mutex.append("U")
    return 0


def _divmod(e, signed=False):
    a, b = e.args(2)
    if b == 0:
        raise Stop("division by zero")
    return (a // b, a % b)


def _uldivmod(e):
    r = [e.uc.reg_read(x) for x in (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3)]
    a, b = r[0] | r[1] << 32, r[2] | r[3] << 32
    if b == 0:
        raise Stop("division by zero")
    q, m = divmod(a, b)
    e.uc.reg_write(UC_ARM_REG_R2, m & 0xFFFFFFFF)
    e.uc.reg_write(UC_ARM_REG_R3, m >> 32)
    return (q & 0xFFFFFFFF, q >> 32)


def _shift(e, left):
    lo, hi, n = e.args(3)
    v = lo | hi << 32
    v = ((v << (n & 63)) if left else (v >> (n & 63))) & 0xFFFFFFFFFFFFFFFF
    return (v & 0xFFFFFFFF, v >> 32)


def _idiv(e):
    a, b = (x - (1 << 32) if x & 0x80000000 else x for x in e.args(2))
    if b == 0:
        raise Stop("division by zero")
    q = abs(a) // abs(b)
    return q if (a >= 0) == (b >= 0) else -q


def _zero(e):
    return 0


IMPORTS = {
    "memset": _memset, "memcpy": _memcpy, "memcmp": _memcmp,
    "strlen": lambda e: len(e.cstr(e.args(1)[0], 4096)),
    "strnlen": lambda e: len(e.cstr(e.args(1)[0], e.args(2)[1])),
    "strcmp": lambda e: _cmp(e.cstr(e.args(1)[0], 4096), e.cstr(e.args(2)[1], 4096)),
    "strncmp": lambda e: _cmp(e.cstr(e.args(3)[0], 4096)[:e.args(3)[2]], e.cstr(e.args(3)[1], 4096)[:e.args(3)[2]]),
    "strncpy": _strncpy, "strchr": _strchr, "strrchr": lambda e: _strchr(e, True),
    "malloc": lambda e: e.alloc(e.args(1)[0]), "_Znwj": lambda e: e.alloc(e.args(1)[0]),
    "mcmn_mem_malloc": lambda e: e.alloc(e.args(1)[0]),
    "free": _zero, "_ZdlPv": _zero, "mcmn_mem_free": _zero,
    "__aeabi_uidiv": lambda e: _divmod(e)[0], "__aeabi_uidivmod": _divmod, "__aeabi_idiv": _idiv,
    "__aeabi_uldivmod": _uldivmod, "__aeabi_llsr": lambda e: _shift(e, False), "__aeabi_llsl": lambda e: _shift(e, True),
    "pthread_mutex_lock": _lock, "pthread_mutex_trylock": _lock, "pthread_mutex_unlock": _unlock,
    "pthread_mutex_init": _zero, "pthread_mutex_destroy": _zero, "pthread_self": lambda e: 0x1234,
    "pthread_cond_init": _zero, "pthread_cond_destroy": _zero, "pthread_cond_signal": _zero,
    "pthread_cond_broadcast": _zero, "osal_create_waitable_thread": _zero,
    "mcmn_log_record": _zero, "mcmn_log_record_string": _zero, "mcmn_log_getdeviceid": _zero,
    "mcmn_log_setversion": _zero, "mcmn_monlib_open": _zero, "mcmn_monlib_vprintf": _zero,
    "mcmn_monlib_printdump": _zero, "mcmn_monlib_setdefaultoutputmode": _zero,
    "mcmn_msm_record_timestamp": _zero, "printf": _zero, "putchar": _zero,
    # only fsysDepLog_Init's log level reads these: "absent" keeps Sony's default levels
    "Backup_get_datasize": _zero, "Backup_read": lambda e: -1,
    "mcmn_drv_open": _drv_open, "mcmn_drv_setowner": _zero, "mcmn_drv_getinfo": _drv_getinfo,
    "mcmn_drv_close": _zero, "mcmn_drv_checkreject": _zero, "mcmn_drv_read": _drv_read,
    "mcmn_drv_write": _no_write, "mcmn_drv_writeandflush": _no_write,
}


# ---------------------------------------------------------------- the mod's calls

def scenario(lib: Lib) -> dict:
    R = {"init": lib.call("Fsys_Init")}
    letter = lib.buf(4)
    R["mount"] = lib.call("Fsys_Mount", lib.string("/dev/sata"), 0, letter, 0)
    R["letter"] = lib.rd(letter, 1).decode("latin-1")
    if R["mount"] != 0:
        return R
    ops, bal, depth = [], [], {}

    def note(kind):
        bal.append(lib.last_balance)
        depth[kind] = max(depth.get(kind, 0), lib.last_depth)

    def walk(pat, attr=FIND_ATTR, stop_after=None):
        fb = lib.buf(FIND_BUF)
        rc = lib.call("Fsys_FindFirst", lib.string(pat), attr, fb)
        note("find_first")
        rec = {"op": "walk", "pattern": pat, "first": rc, "entries": [], "next": []}
        while rc == 0:
            ptr = lib.u32(fb)
            rec["entries"].append({"name": lib.cstr(ptr).decode("utf-8", "replace") if ptr else None,
                                   "inside_fb": fb <= ptr < fb + FIND_BUF,
                                   "fields_4_0x27": lib.rd(fb + 4, 0x23).hex()})
            if stop_after and len(rec["entries"]) >= stop_after:
                break
            rc = lib.call("Fsys_FindNext", fb)
            note("find_next")
            rec["next"].append(rc)
        rec["written"] = lib.written(fb, FIND_BUF)
        return rec

    def stat(path):
        st = lib.buf(STAT_BUF)
        rc = lib.call("Fsys_Stat", lib.string(path), st)
        note("stat")
        return {"op": "stat", "path": path, "rc": rc, "buf": lib.rd(st, STAT_BUF).hex(), "written": lib.written(st, STAT_BUF)}

    def read_file(path, chunks=(1, 7, 4096, 65536, 262144, 16383)):
        hb = lib.buf(4)
        rc = lib.call("Fsys_Open", lib.string(path), hb, OPEN_READ)
        note("open")
        rec = {"op": "read", "path": path, "open": rc, "handle_word": lib.u32(hb), "open_written": lib.written(hb, 4)}
        if rc != 0:
            return rec
        h = lib.u32(hb)
        rb = lib.buf(262144)
        data, rets, inside, k = b"", [], True, 0
        while k < 200:
            n = chunks[k % len(chunks)]
            k += 1
            lib.uc.mem_write(rb - 256, bytes([lib.canary]) * (262144 + 512))
            r = lib.call("Fsys_Read", h, rb, n)
            note("read")
            rets.append((n, r))
            w = lib.written(rb, 262144)
            if r > 0:
                inside &= w is None or (w[0] >= 0 and w[1] <= r)
                data += lib.rd(rb, r)
            else:
                inside &= w is None
                break
        rec.update(reads=rets, writes_within_count=inside, sha256=hashlib.sha256(data).hexdigest(), size=len(data))
        rec["close"] = lib.call("Fsys_Close", h)
        note("close")
        rec["read_after_close"] = lib.call("Fsys_Read", h, rb, 16)
        rec["close_again"] = lib.call("Fsys_Close", h)
        return rec

    for pat in ("A:/DCIM/*", "A:/DCIM/100MSDCF/*", "A:/DCIM/101MSDCF/*", "A:/mods/*", "A:/MISC/*", "A:/*",
                "A:/NOPE/*", "A:/DCIM/100MSDCF/DSC0000*.ARW"):
        ops.append(walk(pat))
    ops.append(walk("A:/DCIM/100MSDCF/*", stop_after=2))           # a walk the mod abandons
    ops.append(walk("A:/DCIM/100MSDCF/*"))
    for path, size, _dt, _nt, alias in TREE:
        if size is not None and alias is None:        # the 8.3 paths the mod builds
            ops.append(stat("A:/" + path))
            ops.append(read_file("A:/" + path))
    for path in ("A:/DCIM/100MSDCF", "A:/DCIM/100MSDCF/DSC00009.ARW", "A:/NOPE/X.JPG", "A:/mods/WIFISY~1.SH",
                 "A:/mods/wifisync_ap.sh", "A:/dcim/100msdcf/dsc00001.arw", "A:/DCIM/100MSDCF/DSC00007.JPG"):
        ops.append(stat(path))
        ops.append(read_file(path))
    handles, limit = [], None
    for _ in range(80):
        hb = lib.buf(4)
        rc = lib.call("Fsys_Open", lib.string("A:/DCIM/100MSDCF/DSC00001.JPG"), hb, OPEN_READ)
        if rc != 0:
            limit = (len(handles), rc)
            break
        handles.append(lib.u32(hb))
    for h in handles:
        lib.call("Fsys_Close", h)
    ops.append({"op": "open_limit", "opened": limit[0] if limit else None, "error": limit[1] if limit else None})
    ops.append(read_file("A:/DCIM/100MSDCF/DSC00001.ARW"))
    R.update(ops=ops, mutex_balanced=all(b == 0 for b in bal), depth=depth, card_writes=len(lib.writes),
             unknown_imports=sorted(set(lib.unknown)))
    return R


# ---------------------------------------------------------------- discovery and checks

def fnv1a(data: bytes) -> int:
    h = 2166136261
    for b in data:
        h = ((h ^ b) * 16777619) & 0xFFFFFFFF
    return h


def find_libraries() -> dict[str, dict]:
    """sha256 -> {path, family, profiles} for each libInfraFsys.so of a committed profile found."""
    from tools.wifisync_hook_profile import firmware_files
    profiles = [json.loads(f.read_text(encoding="utf-8")) for f in sorted(PROFILE_DIR.glob("*.json"))]
    dirs = [Path(p) for p in options("--firmware-dir")]
    dirs += [Path(p) for p in os.environ.get("WIFISYNC_FIRMWARE_DIRS", "").split(os.pathsep) if p]
    found: dict[str, dict] = {}
    for d in dirs:
        if not d.is_dir():
            check("firmware_dir_given_exists", False, str(d))
            continue
        lib = firmware_files(d).get("libInfraFsys.so")
        if lib is None:
            continue
        sha = hashlib.sha256(lib.read_bytes()).hexdigest()
        for p in profiles:
            if p["files"]["libInfraFsys.so"]["sha256"] != sha:
                continue
            ident = {k: (p["sites"][s]["identity"]["len"], p["sites"][s]["identity"]["fnv1a32"]) for k, s in SITES.items()}
            fam = next((f for f, v in FAMILIES.items() if v == ident), None)
            rec = found.setdefault(sha, {"path": lib, "family": fam, "profiles": []})
            rec["profiles"].append(p["id"])
    return found


def compare(ref: dict, other: dict, names: dict[str, tuple[str, str]], tag: str) -> None:
    """Family A result `ref` against another library's: equal but for the documented names."""
    diffs, name_ok = [], True
    if (ref["init"], ref["mount"], ref["letter"]) != (other["init"], other["mount"], other["letter"]):
        diffs.append("mount")
    for a, b in zip(ref["ops"], other["ops"]):
        if a["op"] == "walk" and b["op"] == "walk":
            base = a["pattern"].rsplit("/", 1)[0][3:]
            ea, eb = a["entries"], b["entries"]
            if (a["first"], a["next"], a["written"], len(ea)) != (b["first"], b["next"], b["written"], len(eb)):
                diffs.append(f"walk {a['pattern']}")
                continue
            for x, y in zip(ea, eb):
                if (x["inside_fb"], x["fields_4_0x27"]) != (y["inside_fb"], y["fields_4_0x27"]):
                    diffs.append(f"walk {a['pattern']} entry fields")
                if x["name"] != y["name"]:
                    # Only an entry whose long name is not its 8.3 name may differ: A the 8.3
                    # name, B the name as written.
                    hit = [p for p, (n83, real) in names.items() if p.rpartition("/")[0] == base and
                           n83 == x["name"] and real == y["name"] and n83 != real]
                    name_ok &= bool(hit)
                    if not hit:
                        diffs.append(f"walk {a['pattern']} name {x['name']!r} {y['name']!r}")
        elif a != b:
            if a.get("op") == "read" and b.get("op") == "read" and \
                    {k: v for k, v in a.items() if k != "handle_word"} == {k: v for k, v in b.items() if k != "handle_word"}:
                continue
            diffs.append(f"{a.get('op')} {a.get('path', '')}")
    check(f"{tag}:same_results_but_documented_names", not diffs, "; ".join(diffs[:6]))
    check(f"{tag}:name_differences_are_only_long_names", name_ok)


def own_checks(res: dict, image: dict[str, bytes], names, family: str, tag: str) -> None:
    check(f"{tag}:init_and_mount", res["init"] == 0 and res.get("mount") == 0 and res.get("letter") == "A",
          f"init {res['init']} mount {res.get('mount')}")
    if res.get("mount") != 0:
        return
    check(f"{tag}:no_card_write_no_unknown_import", res["card_writes"] == 0 and not res["unknown_imports"],
          str(res["unknown_imports"]))
    check(f"{tag}:every_lock_released_by_its_call", res["mutex_balanced"])
    walks = [o for o in res["ops"] if o["op"] == "walk"]
    check(f"{tag}:find_writes_inside_the_mod_buffer",
          all(w["written"] is None or (w["written"][0] >= 0 and w["written"][1] <= FIND_BUF) for w in walks),
          str({w["pattern"]: w["written"] for w in walks}))
    check(f"{tag}:find_names_point_inside_the_buffer", all(e["inside_fb"] for w in walks for e in w["entries"]))
    listed = {w["pattern"]: [e["name"] for e in w["entries"]] for w in walks}
    pick = 0 if family == "A" else 1
    want = {}
    for path, size, *_ in TREE:
        parent = path.rpartition("/")[0]
        want.setdefault(f"A:/{parent}/*" if parent else "A:/*", []).append(names[path][pick])
    ok = all(sorted(n for n in listed[p] if n not in (".", "..")) == sorted(v) for p, v in want.items() if p in listed)
    check(f"{tag}:listing_is_the_card", ok, json.dumps({p: listed.get(p) for p in want}))
    stats = {o["path"]: o for o in res["ops"] if o["op"] == "stat"}
    reads = {o["path"]: o for o in res["ops"] if o["op"] == "read"}
    sizes_ok, bytes_ok = True, True
    for path, size, _dt, _nt, alias in TREE:
        if size is None or alias is not None:
            continue
        s, r = stats["A:/" + path], reads["A:/" + path]
        sizes_ok &= s["rc"] == 0 and int.from_bytes(bytes.fromhex(s["buf"])[0:4], "little") == size
        bytes_ok &= r["open"] == 0 and r["sha256"] == hashlib.sha256(image[path]).hexdigest() and r["writes_within_count"]
    check(f"{tag}:stat_sizes_are_the_card", sizes_ok)
    check(f"{tag}:reads_return_the_card_bytes_and_write_only_what_they_return", bytes_ok)
    check(f"{tag}:stat_writes_32_bytes", all(o["written"] in (None, [0, STAT_BUF]) or
                                             (o["written"][0] >= 0 and o["written"][1] <= STAT_BUF) for o in stats.values()))
    check(f"{tag}:open_writes_the_handle_only", all(o["open_written"] in (None, [0, 4]) for o in reads.values()))
    check(f"{tag}:failed_open_leaves_handle_zero", all(o["handle_word"] == 0 for o in reads.values() if o["open"] != 0))
    ends = {(o["reads"][-1][1], o["close"], o["read_after_close"] < 0, o["close_again"] < 0)
            for o in reads.values() if o["open"] == 0}
    check(f"{tag}:end_of_file_is_0_and_a_closed_handle_is_refused", ends == {(0, 0, True, True)}, str(ends))
    lim = next(o for o in res["ops"] if o["op"] == "open_limit")
    check(f"{tag}:open_limit_reached_cleanly", lim["opened"] is not None and lim["opened"] >= 2, str(lim))


def main() -> int:
    libs = find_libraries()
    fams = {f: [v for v in libs.values() if v["family"] == f] for f in FAMILIES}
    for v in libs.values():
        print(f"NOTE library {v['path']} family {v['family']} profiles {','.join(v['profiles'])}")
    if not fams["A"] and not fams["B"]:
        skip("fsys_family_contract", "needs a family A or family B libInfraFsys.so (--firmware-dir, WIFISYNC_FIRMWARE_DIRS)")
    else:
        names = expected_names()
        images = {"83": build_fat32(False), "lfn": build_fat32(True)}
        content_of = {p: content(p, s) for p, s, *_ in TREE if s is not None}
        depth: dict[str, dict] = {}
        ref = {}
        if not fams["A"] or not fams["B"]:
            skip("fsys_family_cross_compare", "needs both a family A and a family B libInfraFsys.so to compare across families")
        for fam in ("A", "B"):
            for v in fams[fam]:
                tag = f"{fam}:{v['profiles'][0]}"
                for img, disk in images.items():
                    runs = []
                    for canary in (0xA5, 0x5A):
                        try:
                            runs.append(scenario(Lib(v["path"], disk, canary)))
                        except Stop as e:
                            check(f"{tag}:{img}:runs", False, str(e))
                            break
                    if len(runs) < 2:
                        continue
                    for res in runs:
                        own_checks(res, content_of, names, fam, f"{tag}:{img}:{runs.index(res)}")
                    # Canary-independent results (a byte equal to the canary may hide a write).
                    check(f"{tag}:{img}:same_results_with_both_canaries",
                          [o.get("entries", o.get("rc")) for o in runs[0]["ops"]] ==
                          [o.get("entries", o.get("rc")) for o in runs[1]["ops"]])
                    if fam == "A":
                        ref.setdefault(img, runs[0])
                    if img in ref:
                        compare(ref[img], runs[0], names, f"{tag}:{img}:against_{fams['A'][0]['profiles'][0]}")
                try:
                    stack = Lib(v["path"], images["83"], 0xA5, track_stack=True)
                    depth[tag] = scenario(stack)["depth"]
                except Stop as e:
                    check(f"{tag}:stack_run", False, str(e))
        for tag, d in depth.items():
            print(f"NOTE {tag} deepest stack per call (bytes): {d}")
            check(f"{tag}:stack_fits_the_worker_with_room", max(d.values()) < WORKER_STACK // 4, str(d))
        a = [d for t, d in depth.items() if t.startswith("A:")]
        b = [d for t, d in depth.items() if t.startswith("B:")]
        if a and b:
            delta = max(max(x[k] for x in b) - max(x[k] for x in a) for k in a[0])
            print(f"NOTE family B needs at most {delta} more bytes of stack per call than family A")
            check("B_stack_growth_is_small", delta <= 2048, str(delta))
    failures = [c for c in CHECKS if not c["pass"]]
    print(f"checks={len(CHECKS)} failures={len(failures)} skipped={len(SKIPPED)}")
    if SKIPPED and not ALLOW_SKIP:
        print("skipped checks fail the run; pass --allow-skip to accept them")
    return 1 if failures or (SKIPPED and not ALLOW_SKIP) else 0


if __name__ == "__main__":
    raise SystemExit(main())
