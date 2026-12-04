#!/usr/bin/env python3
"""Unicorn checks of the Wi-Fi power pin read from the camera (wifisync_pin.[ch]).

Three receipts per firmware set, each on Sony's own files mapped as data:

A. **Sony's derivation.** `initializePort_bcm4339` of the set's `libWlanResource.so`
   runs with `open`, `Backup_read_4Byte`, `ioctl`, `close` and the trace call
   replaced by stubs, for a table of (group word, bit word) pairs. Its GPIO request
   (word 0, group byte at +4, bit byte at +8, mode word at +12, ioctl 0xC0104702 on
   /dev/gpio) is compared with the mod's, and with `ws_pin_derive` run on the same
   pairs (wifisync_pin.c built with the mod's flags): every pin we accept is the pin
   Sony drives, every pair Sony refuses we refuse too. Only the two IDs are asked.

B. **Backup_read_4Byte itself.** The set's `libbackup.so` runs `Backup_read_4Byte`
   and `backup_sync_msg` for real; the three OSAL calls are stubs standing in for
   Sony's backup service, which knows only 0x00F905ED and 0x00F905EE. Checked: the
   prototype (r0 = ID in, r0 = value out), the message (queue 0x3E014D, command 4, one
   argument, the ID), 0xFFFFFFFF when the message cannot be allocated or sent, the
   message freed, and the two functions' size and FNV-1a equal to wifisync_pin.h's.

C. **The mod's path, end to end.** wifisync_pin.c, wifisync_pin_rs.c, the resolver and
   test_pin_arm.c, built with the mod's flags, run on Cortex-A5 Thumb with that
   libbackup.so mapped at a camera-like address (its .dynamic as in the file, and
   relocated as glibc leaves it): the resolver finds Backup_read_4Byte by name, the
   pin unit checks both functions and calls it through its address, twice, for the two
   IDs only. Then: the service gives another pin, none, 0xFF; the function or its
   helper is one byte off (nothing is called); SHADOW and CAMERA decisions and the log.
   A 64-bit libbackup.so (ILCE-6700) is refused by the resolver, nothing is called.

Firmware files are other people's: parsed and emulated only, never executed natively,
nothing of them is printed but sizes, addresses, hashes and the facts above. Sets:

    --fw-root DIR        every subfolder of DIR is a set (usr/lib/, lib/ or flat), repeatable
    --firmware-dir DIR   DIR itself is one set, repeatable
    WIFISYNC_PIN_FW_ROOTS  default for --fw-root (os.pathsep-separated)

Part C needs arm-linux-gnueabi-gcc and the resolver (mods/wifisync/wifisync_resolver.c,
else --resolver-dir DIR or WIFISYNC_RESOLVER_DIR). Missing files or tools are SKIP
lines; the run then still passes unless --require is given.

Receipt: artifacts/tests/wifisync-pin-unicorn/receipt.json.
    python mods/wifisync/test_wifisync_pin_unicorn.py --fw-root PATH/universal-study-extra \\
        --fw-root PATH/fw-cache --firmware-dir PATH/fw-ilce6400a-1.01-extract
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
MOD = ROOT / "mods" / "wifisync"
OUT = Path(os.environ.get("WIFISYNC_PIN_OUT") or ROOT / "artifacts" / "tests" / "wifisync-pin-unicorn")

ID_GROUP, ID_BIT = 0x00F905ED, 0x00F905EE
GPIO_CMD, MODE_LOW = 0xC0104702, 17          # wifisync_mod.c SONY_GPIO_CMD_SET_MODE, GPIO_MODE_OUT_LOW
BACKUP_QUEUE, CMD_READ_4BYTE = 0x003E014D, 4
ARM_BX_LR = struct.pack("<I", 0xE12FFF1E)

DRIVER = 0x40000000
STACK_TOP = 0x408FF000
STOP = 0x40F00000
LIB = 0x41000000
SCRATCH = 0x42000000

CHECKS: list[dict] = []
SKIPS: list[dict] = []
FACTS: dict[str, dict] = {}

FLAGS = ["-mthumb", "-mcpu=cortex-a5", "-mno-unaligned-access", "-mfpu=vfpv3-d16", "-mfloat-abi=softfp", "-O2",
         "-ffreestanding", "-fno-builtin", "-nostdlib", "-fno-stack-protector", "-fno-tree-vectorize",
         "-fno-unwind-tables", "-fno-asynchronous-unwind-tables", "-Wall", "-Wextra", "-Werror", "-fpie",
         "-fvisibility=hidden"]


def check(name: str, cond: bool, detail: str = "") -> bool:
    CHECKS.append({"name": name, "pass": bool(cond), "detail": detail})
    print(("PASS " if cond else "FAIL ") + name + (("  " + detail) if detail else ""))
    return bool(cond)


def skip(name: str, detail: str) -> None:
    SKIPS.append({"name": name, "detail": detail})
    print(f"SKIP {name}  {detail}")


# ------------------------------------------------------------------ ELF, read as data

class Elf:
    def __init__(self, path: Path):
        self.path = path
        self.data = path.read_bytes()
        d = self.data
        if d[:4] != b"\x7fELF":
            raise ValueError("not an ELF")
        self.cls = d[4]
        self.sha = hashlib.sha256(d).hexdigest()
        if self.cls != 1:
            return
        self.type, self.machine = struct.unpack_from("<HH", d, 0x10)
        phoff, shoff = struct.unpack_from("<II", d, 0x1C)
        phentsize, phnum, shentsize, shnum, shstrndx = struct.unpack_from("<HHHHH", d, 0x2A)
        self.loads = []
        self.dynamic = None
        for i in range(phnum):
            p = struct.unpack_from("<8I", d, phoff + i * phentsize)
            if p[0] == 1:
                self.loads.append({"off": p[1], "vaddr": p[2], "filesz": p[4], "memsz": p[5], "flags": p[6]})
            elif p[0] == 2:
                self.dynamic = (p[2], p[4])
        secs = [struct.unpack_from("<10I", d, shoff + i * shentsize) for i in range(shnum)]
        names = secs[shstrndx]
        self.sections = {}
        for s in secs:
            nm = d[names[4] + s[0]:d.index(b"\0", names[4] + s[0])].decode()
            self.sections[nm] = {"addr": s[3], "off": s[4], "size": s[5]}
        self.syms: dict[str, tuple[int, int, int]] = {}
        self.dynsyms: list[tuple[str, int, int, int, int]] = []
        ds, dstr = self.sections.get(".dynsym"), self.sections.get(".dynstr")
        if ds and dstr:
            for j in range(ds["size"] // 16):
                st_name, st_value, st_size, st_info, _, st_shndx = struct.unpack_from("<IIIBBH", d, ds["off"] + j * 16)
                nm = d[dstr["off"] + st_name:d.index(b"\0", dstr["off"] + st_name)].decode()
                self.dynsyms.append((nm, st_value, st_size, st_info, st_shndx))
                if st_shndx != 0 and st_value:
                    self.syms[nm] = (st_value, st_size, st_info)
        self.plt = self._plt()

    def _plt(self) -> dict[int, str]:
        """ARM PLT entries (add ip, pc, #a; add ip, ip, #b; ldr pc, [ip, #c]!) -> imported name."""
        plt, rel = self.sections.get(".plt"), self.sections.get(".rel.plt")
        if not plt or not rel:
            return {}
        got2name = {}
        for j in range(rel["size"] // 8):
            r_offset, r_info = struct.unpack_from("<II", self.data, rel["off"] + j * 8)
            got2name[r_offset] = self.dynsyms[r_info >> 8][0]

        def imm(w: int) -> int:
            v, rot = w & 0xFF, ((w >> 8) & 0xF) * 2
            return ((v >> rot) | (v << (32 - rot))) & 0xFFFFFFFF if rot else v

        out = {}
        self.got = {}
        words = [struct.unpack_from("<I", self.data, plt["off"] + k)[0] for k in range(0, plt["size"] - 3, 4)]
        for k in range(len(words) - 2):
            w0, w1, w2 = words[k:k + 3]
            if (w0 & 0xFFFFF000) == 0xE28FC000 and (w1 & 0xFFFFF000) == 0xE28CC000 and (w2 & 0xFFFFF000) == 0xE5BCF000:
                at = plt["addr"] + 4 * k
                got = (at + 8 + imm(w0) + imm(w1) + (w2 & 0xFFF)) & 0xFFFFFFFF
                if got in got2name:
                    out[at] = got2name[got]
                    self.got[got2name[got]] = got
        return out

    def func_bytes(self, name: str) -> bytes:
        value, size, _ = self.syms[name]
        va = value & ~1
        for ld in self.loads:
            if ld["vaddr"] <= va and va + size <= ld["vaddr"] + ld["filesz"]:
                o = ld["off"] + va - ld["vaddr"]
                return self.data[o:o + size]
        raise ValueError(f"{name} not in a loaded segment")

    def maps(self, base: int) -> list[dict]:
        """The file-backed mappings the dynamic linker makes, as /proc/self/maps shows them."""
        out = []
        for ld in self.loads:
            lo = ld["vaddr"] & ~0xFFF
            hi = (ld["vaddr"] + ld["filesz"] + 0xFFF) & ~0xFFF
            fl = (1 if ld["flags"] & 4 else 0) | (2 if ld["flags"] & 2 else 0) | (4 if ld["flags"] & 1 else 0)
            out.append({"addr": base + lo, "len": hi - lo, "flags": fl, "off": ld["off"] & ~0xFFF})
        return out


def fnv1a(b: bytes) -> int:
    h = 0x811C9DC5
    for x in b:
        h = ((h ^ x) * 16777619) & 0xFFFFFFFF
    return h


def header_constants() -> dict[str, int]:
    text = (MOD / "wifisync_pin.h").read_text(encoding="utf-8")
    out = {}
    for key in ("WS_PIN_FN_SIZE", "WS_PIN_FN_FNV", "WS_PIN_HELPER_SIZE", "WS_PIN_HELPER_FNV"):
        m = re.search(rf"#define {key}\s+(0x[0-9a-fA-F]+|\d+)u", text)
        out[key] = int(m.group(1), 0)
    return out


# ------------------------------------------------------------------ Unicorn helpers

def new_uc():
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB
    uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
    uc.mem_map(0x40800000, 0x100000)
    uc.mem_map(STOP, 0x1000)
    uc.mem_map(SCRATCH, 0x10000)
    return uc


def map_lib(uc, elf: Elf, base: int, relocate_dynamic: bool = False) -> None:
    """Map the PT_LOAD segments at base as mmap does (whole file pages), bss zeroed."""
    pages: set[int] = set()
    for ld in elf.loads:
        lo = (base + ld["vaddr"]) & ~0xFFF
        hi = (base + ld["vaddr"] + ld["memsz"] + 0xFFF) & ~0xFFF
        pages.update(range(lo, hi, 0x1000))
    for p in sorted(pages):
        uc.mem_map(p, 0x1000)
    for ld in elf.loads:
        lo = ld["vaddr"] & ~0xFFF
        file_lo = ld["off"] & ~0xFFF
        n = ld["vaddr"] + ld["filesz"] - lo
        uc.mem_write(base + lo, elf.data[file_lo:file_lo + n])
    if relocate_dynamic and elf.dynamic:
        # glibc's elf_get_dynamic_info adds the load bias to these d_ptr values in place.
        adjust = {3, 4, 5, 6, 7, 17, 23, 0x6FFFFFF0, 0x6FFFFEF5}
        va, size = elf.dynamic
        for k in range(0, size, 8):
            tag, val = struct.unpack("<II", uc.mem_read(base + va + k, 8))
            if tag == 0:
                break
            if tag in adjust:
                uc.mem_write(base + va + k + 4, struct.pack("<I", (val + base) & 0xFFFFFFFF))


def run(uc, entry: int, regs: dict[int, int], limit: int = 2_000_000) -> dict:
    from unicorn import UC_HOOK_CODE, UC_HOOK_MEM_UNMAPPED, UcError
    from unicorn.arm_const import UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_R0, UC_ARM_REG_SP
    state = {"stopped": False, "fault": None}

    def at_stop(uc_, addr, size, _):
        state["stopped"] = True
        uc_.emu_stop()

    def unmapped(uc_, access, addr, size, value, _):
        state["fault"] = f"unmapped access {access} at {addr:#x} pc={uc_.reg_read(UC_ARM_REG_PC):#x}"
        return False

    h1 = uc.hook_add(UC_HOOK_CODE, at_stop, begin=STOP, end=STOP)
    h2 = uc.hook_add(UC_HOOK_MEM_UNMAPPED, unmapped)
    uc.reg_write(UC_ARM_REG_SP, STACK_TOP)
    uc.reg_write(UC_ARM_REG_LR, STOP)
    for r, v in regs.items():
        uc.reg_write(r, v & 0xFFFFFFFF)
    try:
        uc.emu_start(entry | 1, STOP, 0, limit)
    except UcError as exc:
        state["fault"] = state["fault"] or f"{exc} pc={uc.reg_read(UC_ARM_REG_PC):#x}"
    finally:
        uc.hook_del(h1)
        uc.hook_del(h2)
    state["r0"] = uc.reg_read(UC_ARM_REG_R0)
    state["returned"] = state["stopped"] or uc.reg_read(UC_ARM_REG_PC) == STOP
    return state


def stub_plt(uc, elf: Elf, base: int, effects: dict, calls: list) -> None:
    """A PLT entry of a function this library defines and that has no effect given
    (backup_sync_msg in libbackup.so) is bound as the dynamic linker binds it when no
    other library defines the name: its GOT slot gets the library's own address, and the
    PLT code runs as it is. Every other entry becomes `bx lr`; a hook does the import's
    effect (r0 = result). An import without an effect is recorded as unexpected."""
    from unicorn import UC_HOOK_CODE
    from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3

    for at, name in elf.plt.items():
        if name in elf.syms and name not in effects:
            uc.mem_write(base + elf.got[name], struct.pack("<I", (base + elf.syms[name][0]) & 0xFFFFFFFF))
            continue
        uc.mem_write(base + at, ARM_BX_LR)

        def hook(uc_, addr, size, _, name=name):
            args = [uc_.reg_read(r) for r in (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3)]
            calls.append(name)
            fn = effects.get(name)
            uc_.reg_write(UC_ARM_REG_R0, (fn(uc_, args) if fn else 0) & 0xFFFFFFFF)
            if not fn:
                calls.append("unexpected:" + name)

        uc.hook_add(UC_HOOK_CODE, hook, begin=base + at, end=base + at)


# ------------------------------------------------------------------ the fake backup service

class BackupService:
    """Knows only the two pin IDs. Any other ID asked is recorded as a violation."""

    MSG = SCRATCH + 0x100

    def __init__(self, group: int = 9, bit: int = 18, send_fails: bool = False, alloc_fails: bool = False):
        self.values = {ID_GROUP: group, ID_BIT: bit}
        self.send_fails, self.alloc_fails = send_fails, alloc_fails
        self.asked: list[int] = []
        self.other_ids: list[int] = []
        self.bad_msgs: list[str] = []
        self.allocs = self.sends = self.frees = 0

    def effects(self) -> dict:
        return {"osal_valloc_msg_wait": self.alloc, "osal_snd_sync_msg": self.send, "osal_free_msg": self.free}

    def alloc(self, uc, a):
        self.allocs += 1
        if a[0] != BACKUP_QUEUE or a[2] != 0x40 or a[3] != 1:
            self.bad_msgs.append(f"alloc({a[0]:#x}, size {a[2]}, wait {a[3]})")
        if self.alloc_fails:
            return 0xFFFFFC01
        uc.mem_write(self.MSG, b"\xAA" * 0x40)
        uc.mem_write(a[1], struct.pack("<I", self.MSG))
        return 0

    def send(self, uc, a):
        self.sends += 1
        msg = bytes(uc.mem_read(a[1], 0x40))
        cmd, _, nargs, queue = struct.unpack_from("<IIII", msg, 0)
        ident = struct.unpack_from("<I", msg, 0x18)[0]
        if a[0] != BACKUP_QUEUE or queue != BACKUP_QUEUE or cmd != CMD_READ_4BYTE or nargs != 1 or a[1] != self.MSG:
            self.bad_msgs.append(f"send(queue {a[0]:#x}/{queue:#x}, cmd {cmd}, nargs {nargs})")
        self.asked.append(ident)
        if ident not in self.values:
            self.other_ids.append(ident)
        if self.send_fails:
            return 0xFFFFFC04
        uc.mem_write(a[1] + 4, struct.pack("<I", self.values.get(ident, 0xFFFFFFFF) & 0xFFFFFFFF))
        return 0

    def free(self, uc, a):
        self.frees += 1
        if a[0] != BACKUP_QUEUE or a[1] != self.MSG:
            self.bad_msgs.append(f"free({a[0]:#x}, {a[1]:#x})")
        return 0


# ------------------------------------------------------------------ firmware sets

LIB_NAMES = ("libbackup.so", "libWlanResource.so")


def find_in(d: Path, name: str) -> Path | None:
    for rel in (Path("usr/lib") / name, Path("lib") / name, Path(name)):
        p = d / rel
        if p.is_file():
            return p
    return None


def discover(roots: list[str], dirs: list[str]) -> dict[str, dict[str, Path]]:
    sets: dict[str, dict[str, Path]] = {}
    for root in roots:
        r = Path(root)
        if not r.is_dir():
            skip(f"fw_root:{r.name}", "not a folder")
            continue
        for sub in sorted(p for p in r.iterdir() if p.is_dir()):
            for name in LIB_NAMES:
                f = find_in(sub, name)
                if f:
                    sets.setdefault(sub.name, {}).setdefault(name, f)
    for d in dirs:
        p = Path(d)
        if not p.is_dir():
            skip(f"firmware_dir:{p.name}", "not a folder")
            continue
        label = p.parent.name if p.name == "usr" else p.name
        for name in LIB_NAMES:
            f = find_in(p, name)
            if f:
                sets.setdefault(label, {}).setdefault(name, f)
    return sets


# ------------------------------------------------------------------ the ARM builds

def build_arm(resolver_dir: Path | None) -> tuple[Path | None, Path | None]:
    """pin_only.elf (wifisync_pin.c alone) and pin_arm.elf (+ adapter, resolver, driver)."""
    OUT.mkdir(parents=True, exist_ok=True)
    cc = shutil.which("arm-linux-gnueabi-gcc")
    ld = shutil.which("arm-linux-gnueabi-ld")
    if not cc or not ld:
        pre = (OUT / "pin_only.elf", OUT / "pin_arm.elf")
        if "--no-build" in sys.argv:
            return tuple(p if p.is_file() else None for p in pre)
        skip("arm_build", "no arm-linux-gnueabi-gcc on PATH (parts A-agreement and C need it)")
        return None, None
    objs = {}
    for src, extra in (("wifisync_pin.c", []), ("wifisync_pin_rs.c", ["rs"]), ("test_pin_arm.c", ["rs"])):
        if extra and not resolver_dir:
            continue
        inc = ["-I", str(MOD)] + (["-I", str(resolver_dir)] if extra else [])
        obj = OUT / src.replace(".c", ".o")
        subprocess.run([cc, *FLAGS, *inc, "-c", str(MOD / src), "-o", str(obj)], check=True)
        objs[src] = obj
    readelf = shutil.which("arm-linux-gnueabi-readelf")
    for src in ("wifisync_pin.c", "wifisync_pin_rs.c"):
        if src in objs and readelf:
            rel = subprocess.run([readelf, "-rW", str(objs[src])], capture_output=True, text=True, check=True).stdout
            bad = re.findall(r"R_ARM_(ABS32|GOT\w*|TARGET1|PLT32|JUMP_SLOT|GLOB_DAT|MOV32\w*|PREL31)", rel)
            check(f"build:{src}:position_independent", not bad, ",".join(sorted(set(bad))))
    pin_only = OUT / "pin_only.elf"
    subprocess.run([ld, "--build-id=none", f"-Ttext={DRIVER:#x}", "-e", "ws_pin_derive",
                    str(objs["wifisync_pin.c"]), "-o", str(pin_only)], check=True)
    pin_arm = None
    if resolver_dir:
        robj = OUT / "wifisync_resolver.o"
        subprocess.run([cc, *FLAGS, "-I", str(resolver_dir), "-c", str(resolver_dir / "wifisync_resolver.c"),
                        "-o", str(robj)], check=True)
        pin_arm = OUT / "pin_arm.elf"
        subprocess.run([ld, "--build-id=none", f"-Ttext={DRIVER:#x}", "-e", "ws_pin_arm_main",
                        str(objs["test_pin_arm.c"]), str(objs["wifisync_pin.c"]), str(objs["wifisync_pin_rs.c"]),
                        str(robj), "-o", str(pin_arm)], check=True)
    else:
        skip("part_C_build", "no resolver (mods/wifisync/wifisync_resolver.c, --resolver-dir or WIFISYNC_RESOLVER_DIR)")
    objdump = shutil.which("arm-linux-gnueabi-objdump")
    for elf in (pin_only, pin_arm):
        if elf and objdump:
            dis = subprocess.run([objdump, "-d", str(elf)], capture_output=True, text=True, check=True).stdout
            helpers = sorted(set(re.findall(r"<(__aeabi_\w+|memcpy|memset|memcmp|strlen|strcmp)>", dis)))
            check(f"build:{elf.name}:no_runtime_helpers", not helpers, ",".join(helpers))
            check(f"build:{elf.name}:no_tbb_tbh", not re.search(r"\stb[bh]\s", dis))
    return pin_only, pin_arm


class Driver:
    """A linked ARM image (pin_only.elf or pin_arm.elf) loaded into a Unicorn instance."""

    def __init__(self, path: Path):
        self.elf = Elf(path)
        self.syms = {}
        st = self.elf.sections.get(".symtab")
        strt = self.elf.sections.get(".strtab")
        d = self.elf.data
        for j in range(st["size"] // 16):
            st_name, st_value, st_size, _, _, st_shndx = struct.unpack_from("<IIIBBH", d, st["off"] + j * 16)
            if st_name and st_shndx:
                self.syms[d[strt["off"] + st_name:d.index(b"\0", strt["off"] + st_name)].decode()] = st_value

    def load(self, uc) -> None:
        pages: set[int] = set()
        for ld in self.elf.loads:
            pages.update(range(ld["vaddr"] & ~0xFFF, (ld["vaddr"] + ld["memsz"] + 0xFFF) & ~0xFFF, 0x1000))
        for p in sorted(pages):
            uc.mem_map(p, 0x1000)
        for ld in self.elf.loads:
            uc.mem_write(ld["vaddr"], d_slice(self.elf.data, ld["off"], ld["filesz"]))


def d_slice(data: bytes, off: int, n: int) -> bytes:
    return data[off:off + n]


# ------------------------------------------------------------------ part A

VECTORS = [(9, 18), (3, 26), (0, 18), (254, 31), (0xFF, 18), (9, 0xFF), (0xFFFFFFFF, 0xFFFFFFFF),
           (0xFFFFFFFF, 18), (0x109, 18), (9, 0x112), (0xFFFFFF09, 18), (9, 32), (0, 0)]


def ours_derive(pin_only: Driver | None, g: int, b: int) -> tuple[int, int, int] | None:
    if not pin_only:
        return None
    from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2
    uc = new_uc()
    pin_only.load(uc)
    out = SCRATCH + 0x800
    st = run(uc, pin_only.syms["ws_pin_derive"], {UC_ARM_REG_R0: g, UC_ARM_REG_R1: b, UC_ARM_REG_R2: out})
    if not st["returned"]:
        raise AssertionError(f"ws_pin_derive did not return: {st['fault']}")
    group, bit, why = struct.unpack("<III", uc.mem_read(out, 12))
    return group, bit, why


def sony_initialize_port(elf: Elf, g: int, b: int) -> dict:
    uc = new_uc()
    map_lib(uc, elf, LIB)
    calls: list[str] = []
    seen = {"ioctl": [], "ids": [], "open": []}

    def b4(uc_, a):
        seen["ids"].append(a[0])
        return {ID_GROUP: g, ID_BIT: b}.get(a[0], 0xFFFFFFFF)

    def op(uc_, a):
        seen["open"].append((bytes(uc_.mem_read(a[0], 16)).split(b"\0")[0].decode("latin-1"), a[1]))
        return 7

    def io(uc_, a):
        seen["ioctl"].append((a[0], a[1], bytes(uc_.mem_read(a[2], 16))))
        return 0

    # GetWifiCh (called through the PLT) answers 0: no settle delays after the ioctl.
    stub_plt(uc, elf, LIB, {"Backup_read_4Byte": b4, "open": op, "ioctl": io, "close": lambda u, a: 0,
                            "GetWifiCh": lambda u, a: 0,
                            "_Z35NetworkTraceRecordErrorWlanResourcehhtm": lambda u, a: 0}, calls)
    st = run(uc, LIB + elf.syms["_Z22initializePort_bcm4339v"][0], {})
    st.update(seen)
    st["calls"] = calls
    return st


def part_a(label: str, elf: Elf, pin_only: Driver | None) -> None:
    fn = "_Z22initializePort_bcm4339v"
    if fn not in elf.syms:
        check(f"A:{label}:initializePort_by_name", False, "absent")
        return
    facts = FACTS.setdefault(label, {})
    facts["libWlanResource.so"] = {"sha256": elf.sha[:16], "initializePort": hex(elf.syms[fn][0]),
                                   "size": elf.syms[fn][1]}
    # Start and stop read the same two IDs (their literal pools hold both words).
    for other in (fn, "_Z26setPortToStartWlan_bcm4339v", "_Z25setPortToStopWlan_bcm4339v"):
        body = elf.func_bytes(other)
        check(f"A:{label}:{other}:reads_the_two_ids",
              struct.pack("<I", ID_GROUP) in body and struct.pack("<I", ID_BIT) in body)
    stricter, agree = [], True
    for g, b in VECTORS:
        st = sony_initialize_port(elf, g, b)
        name = f"A:{label}:sony({g:#x},{b:#x})"
        ok = st["returned"] and not st["fault"] and not [c for c in st["calls"] if c.startswith("unexpected:")]
        ok = ok and st["ids"] == [ID_GROUP, ID_BIT] and st["open"] == [("/dev/gpio", 2)]
        sony_refuses = (g & 0xFF) == 0xFF or (b & 0xFF) == 0xFF
        if sony_refuses:
            ok = ok and st["ioctl"] == []
            sony = None
        else:
            ok = ok and len(st["ioctl"]) == 1
            fd, cmd, req = st["ioctl"][0] if st["ioctl"] else (0, 0, bytes(16))
            w0, = struct.unpack_from("<I", req, 0)
            mode, = struct.unpack_from("<I", req, 12)
            ok = ok and fd == 7 and cmd == GPIO_CMD and w0 == 0 and mode == MODE_LOW
            ok = ok and req[4] == (g & 0xFF) and req[8] == (b & 0xFF)
            sony = (req[4], req[8])
        check(name, ok, "" if ok else f"{st.get('fault')} ids={st['ids']} ioctl={len(st['ioctl'])} calls={st['calls']}")
        mine = ours_derive(pin_only, g, b)
        if mine is None:
            continue
        mg, mb, why = mine
        if why == 0:
            agree &= sony == (mg, mb)
        else:
            agree &= mg == 0 and mb == 0
            if sony is not None:
                stricter.append(f"({g:#x},{b:#x})->{why}")
        if sony is None:
            agree &= why != 0
    if pin_only:
        check(f"A:{label}:ws_pin_derive_agrees_with_sony", agree)
        facts["stricter_than_sony"] = stricter
    else:
        skip(f"A:{label}:ws_pin_derive_agrees_with_sony", "no ARM build of wifisync_pin.c")


# ------------------------------------------------------------------ part B

def call_backup_read(elf: Elf, svc: BackupService, ident: int, relocate: bool = False) -> tuple[dict, list]:
    from unicorn.arm_const import UC_ARM_REG_R0
    uc = new_uc()
    map_lib(uc, elf, LIB, relocate)
    calls: list[str] = []
    stub_plt(uc, elf, LIB, svc.effects(), calls)
    st = run(uc, LIB + elf.syms["Backup_read_4Byte"][0], {UC_ARM_REG_R0: ident})
    return st, calls


def part_b(label: str, elf: Elf, consts: dict[str, int]) -> None:
    facts = FACTS.setdefault(label, {})
    fn, helper = elf.syms.get("Backup_read_4Byte"), elf.syms.get("backup_sync_msg")
    if not check(f"B:{label}:both_functions_by_name", bool(fn and helper)):
        return
    count = sum(1 for s in elf.dynsyms if s[0] == "Backup_read_4Byte" and s[4] != 0)
    a, h = elf.func_bytes("Backup_read_4Byte"), elf.func_bytes("backup_sync_msg")
    facts["libbackup.so"] = {"sha256": elf.sha[:16], "Backup_read_4Byte": hex(fn[0]), "size": fn[1],
                             "fnv1a": hex(fnv1a(a)), "backup_sync_msg": hex(helper[0]),
                             "helper_size": helper[1], "helper_fnv1a": hex(fnv1a(h))}
    check(f"B:{label}:one_definition_global_func_thumb",
          count == 1 and fn[2] == 0x12 and helper[2] == 0x12 and fn[0] & 1 and helper[0] & 1)
    check(f"B:{label}:fn_size_and_hash_as_header",
          fn[1] == consts["WS_PIN_FN_SIZE"] and fnv1a(a) == consts["WS_PIN_FN_FNV"], hex(fnv1a(a)))
    check(f"B:{label}:helper_size_and_hash_as_header",
          helper[1] == consts["WS_PIN_HELPER_SIZE"] and fnv1a(h) == consts["WS_PIN_HELPER_FNV"], hex(fnv1a(h)))
    for ident, want in ((ID_GROUP, 9), (ID_BIT, 18)):
        svc = BackupService()
        st, calls = call_backup_read(elf, svc, ident)
        check(f"B:{label}:read({ident:#x})=={want}",
              st["returned"] and not st["fault"] and st["r0"] == want and svc.asked == [ident]
              and svc.allocs == svc.sends == svc.frees == 1 and not svc.bad_msgs
              and calls == ["osal_valloc_msg_wait", "osal_snd_sync_msg", "osal_free_msg"],
              f"r0={st['r0']:#x} {st['fault']} {svc.bad_msgs} {calls}")
    svc = BackupService(send_fails=True)
    st, _ = call_backup_read(elf, svc, ID_GROUP)
    check(f"B:{label}:no_answer_is_0xffffffff",
          st["returned"] and st["r0"] == 0xFFFFFFFF and svc.sends == 1 and svc.frees == 1)
    svc = BackupService(alloc_fails=True)
    st, _ = call_backup_read(elf, svc, ID_BIT)
    check(f"B:{label}:no_message_is_0xffffffff",
          st["returned"] and st["r0"] == 0xFFFFFFFF and svc.sends == 0 and svc.frees == 0)
    svc = BackupService(group=0x12345678)
    st, _ = call_backup_read(elf, svc, ID_GROUP)
    check(f"B:{label}:whole_word_returned", st["returned"] and st["r0"] == 0x12345678)


# ------------------------------------------------------------------ part C

PIN_IO_MAGIC = 0x50494E31
WHY = {n: i for i, n in enumerate(["ok", "arg", "lookup", "fn_size", "fn_code", "helper", "no_answer", "unset",
                                    "wide", "bit_range", "zero", "cfg_absent", "cfg_form", "cfg_twice",
                                    "cfg_differs", "profile_differs", "none", "not_read"])}
RS_E_CLASS = 9


def io_layout() -> dict[str, int]:
    """Offsets in pin_io (test_pin_arm.c), in field order."""
    off, lay = 0, {}
    for name, size in (("magic", 4), ("nmaps", 4), ("map", 8 * 16), ("mode", 4), ("prof_group", 4),
                       ("prof_bit", 4), ("prof_why", 4), ("cfg_len", 4), ("cfg", 256)):
        lay[name] = off
        off += size
    for name in ("add_rc", "open_rc", "dyn_form", "bias", "cam_why", "cam_fn", "cam_lookup_why", "cam_reads",
                 "cam_raw_group", "cam_raw_bit", "cam_group", "cam_bit", "cfg_why", "cfg_group", "cfg_bit",
                 "d_why", "d_group", "d_bit", "d_source", "d_shadow", "log_count"):
        lay[name] = off
        off += 4
    lay["log"] = off
    return lay


def run_c(drv: Driver, elf_bytes: Elf, svc: BackupService, mode: int, cfg: str = "",
          prof: tuple[int, int, int] = (9, 18, 0), relocate: bool = False, patch: tuple[str, int] | None = None,
          is64: bool = False, raw64: bytes = b"") -> dict:
    from unicorn import UC_HOOK_CODE
    uc = new_uc()
    drv.load(uc)
    calls: list[str] = []
    entries = {"n": 0}
    if is64:
        # A 64-bit library mapped as its first page: the resolver must refuse its header.
        uc.mem_map(LIB, 0x1000)
        uc.mem_write(LIB, raw64[:0x1000])
        maps = [{"addr": LIB, "len": 0x1000, "flags": 5, "off": 0}]
    else:
        map_lib(uc, elf_bytes, LIB, relocate)
        stub_plt(uc, elf_bytes, LIB, svc.effects(), calls)
        maps = elf_bytes.maps(LIB)
        fn_at = LIB + (elf_bytes.syms["Backup_read_4Byte"][0] & ~1)

        def entered(uc_, addr, size, _):
            entries["n"] += 1

        uc.hook_add(UC_HOOK_CODE, entered, begin=fn_at, end=fn_at)
        if patch:
            name, k = patch
            at = LIB + (elf_bytes.syms[name][0] & ~1) + k
            uc.mem_write(at, bytes([uc.mem_read(at, 1)[0] ^ 0x01]))
    lay = io_layout()
    io = drv.syms["ws_pin_io"]
    uc.mem_write(io + lay["magic"], struct.pack("<II", PIN_IO_MAGIC, len(maps)))
    for i, m in enumerate(maps):
        uc.mem_write(io + lay["map"] + 16 * i, struct.pack("<IIII", m["addr"], m["len"], m["flags"], m["off"]))
    uc.mem_write(io + lay["mode"], struct.pack("<IIIII", mode, prof[0], prof[1], prof[2], len(cfg)))
    uc.mem_write(io + lay["cfg"], cfg.encode()[:255])
    st = run(uc, drv.syms["ws_pin_arm_main"], {}, limit=20_000_000)
    res = {k: struct.unpack("<I", uc.mem_read(io + lay[k], 4))[0] for k in lay
           if k not in ("map", "cfg", "log", "magic", "nmaps", "mode", "prof_group", "prof_bit", "prof_why", "cfg_len")}
    logs = []
    for i in range(min(res["log_count"], 32)):
        raw = bytes(uc.mem_read(io + lay["log"] + 28 * i, 28))
        logs.append((raw[:24].split(b"\0")[0].decode(), struct.unpack_from("<I", raw, 24)[0]))
    res.update(st=st, calls=calls, entries=entries["n"], logs=logs, svc=svc)
    return res


def part_c(label: str, drv: Driver, elf: Elf) -> None:
    S, C = 1, 2   # WS_PIN_MODE_SHADOW, WS_PIN_MODE_CAMERA
    facts = FACTS.setdefault(label, {})

    def ok_run(r) -> bool:
        return (r["st"]["returned"] and r["st"]["r0"] == 0x600D and not r["st"]["fault"]
                and not [c for c in r["calls"] if c.startswith("unexpected:")] and not r["svc"].other_ids
                and not r["svc"].bad_msgs)

    for relocate in (False, True):
        tag = "relocated" if relocate else "file_form"
        svc = BackupService()
        r = run_c(drv, elf, svc, S, relocate=relocate)
        fn = elf.syms["Backup_read_4Byte"][0]
        names = [n for n, _ in r["logs"]]
        good = (ok_run(r) and r["open_rc"] == 0 and r["cam_why"] == 0 and r["cam_fn"] == LIB + fn
                and r["cam_reads"] == 2 and (r["cam_raw_group"], r["cam_raw_bit"]) == (9, 18)
                and (r["cam_group"], r["cam_bit"]) == (9, 18) and svc.asked == [ID_GROUP, ID_BIT]
                and r["entries"] == 2 and (r["d_why"], r["d_group"], r["d_bit"], r["d_source"], r["d_shadow"]) == (0, 9, 18, 3, 0)
                and names[:1] == ["pin_read_start"] and ("pin_raw_group", 9) in r["logs"] and ("pin_group", 9) in r["logs"])
        check(f"C:{label}:{tag}:shadow_reads_9_18_through_the_real_function", good,
              "" if good else f"open {r['open_rc']} cam {r['cam_why']} fn {r['cam_fn']:#x} asked {svc.asked} "
                              f"entries {r['entries']} d {r['d_why']} {r['st']} logs {r['logs'][:4]}")
        facts.setdefault("dyn_forms", []).append(r["dyn_form"])
        if not relocate:
            facts["derived_pin"] = [r["cam_group"], r["cam_bit"]]
            facts["log"] = r["logs"]

    svc = BackupService(group=3, bit=26)
    r = run_c(drv, elf, svc, S)
    check(f"C:{label}:shadow_other_pin_refuses_on",
          ok_run(r) and r["cam_why"] == 0 and (r["cam_group"], r["cam_bit"]) == (3, 26)
          and r["d_why"] == WHY["profile_differs"] and r["d_shadow"] == 1 and ("pin_refused", WHY["profile_differs"]) in r["logs"])
    svc = BackupService(group=3, bit=26)
    r = run_c(drv, elf, svc, C, prof=(0, 0, WHY["none"]))
    check(f"C:{label}:camera_mode_uses_the_camera_pin",
          ok_run(r) and (r["d_why"], r["d_group"], r["d_bit"], r["d_source"]) == (0, 3, 26, 1))
    svc = BackupService(send_fails=True)
    r = run_c(drv, elf, svc, C, cfg="ssid=Cam\r\nwl_reg_on=9,18\r\n", prof=(0, 0, WHY["none"]))
    check(f"C:{label}:no_answer_falls_back_to_wl_reg_on",
          ok_run(r) and r["cam_why"] == WHY["no_answer"] and r["cam_raw_group"] == 0xFFFFFFFF and r["cam_reads"] == 2
          and (r["d_why"], r["d_group"], r["d_bit"], r["d_source"]) == (0, 9, 18, 2))
    svc = BackupService(send_fails=True)
    r = run_c(drv, elf, svc, C, prof=(0, 0, WHY["none"]))
    check(f"C:{label}:no_answer_no_cfg_refuses_on", ok_run(r) and r["d_why"] == WHY["none"])
    svc = BackupService(alloc_fails=True)
    r = run_c(drv, elf, svc, S)
    check(f"C:{label}:no_message_is_no_answer_profile_kept",
          ok_run(r) and r["cam_why"] == WHY["no_answer"] and svc.sends == 0 and r["d_why"] == 0 and r["d_shadow"] == 2)
    svc = BackupService(group=0xFF)
    r = run_c(drv, elf, svc, C, prof=(0, 0, WHY["none"]))
    check(f"C:{label}:unset_refuses_on", ok_run(r) and r["cam_why"] == WHY["unset"] and r["d_why"] == WHY["none"])
    for name, k, want in (("Backup_read_4Byte", 10, "fn_code"), ("backup_sync_msg", 100, "helper")):
        svc = BackupService()
        r = run_c(drv, elf, svc, C, prof=(0, 0, WHY["none"]), patch=(name, k))
        check(f"C:{label}:{name}_one_byte_off_nothing_called",
              ok_run(r) and r["cam_why"] == WHY[want] and r["entries"] == 0 and svc.asked == [] and r["calls"] == []
              and r["cam_reads"] == 0 and r["d_why"] == WHY["none"] and "pin_read_start" not in [n for n, _ in r["logs"]])


def part_c_64(label: str, drv: Driver, path: Path) -> None:
    raw = path.read_bytes()
    r = run_c(drv, None, BackupService(), 2, prof=(0, 0, WHY["none"]), is64=True, raw64=raw)
    check(f"C:{label}:64_bit_refused_nothing_called",
          r["st"]["returned"] and r["st"]["r0"] == 0x600D and r["open_rc"] == RS_E_CLASS and r["cam_why"] == WHY["lookup"]
          and r["cam_lookup_why"] == RS_E_CLASS and r["cam_reads"] == 0 and r["d_why"] == WHY["none"],
          f"open {r['open_rc']} cam {r['cam_why']}")
    FACTS.setdefault(label, {})["libbackup.so"] = {"class": 64, "resolver": "class (9): refused"}


# ------------------------------------------------------------------ main

def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--fw-root", action="append", default=[])
    ap.add_argument("--firmware-dir", action="append", default=[])
    ap.add_argument("--resolver-dir")
    ap.add_argument("--require", action="store_true", help="a skip fails the run")
    ap.add_argument("--no-build", action="store_true")
    args = ap.parse_args()
    roots = args.fw_root or [p for p in os.environ.get("WIFISYNC_PIN_FW_ROOTS", "").split(os.pathsep) if p]
    try:
        import unicorn  # noqa: F401
    except ImportError:
        skip("unicorn", "Python module unicorn not installed")
        return 1 if args.require else 0
    resolver_dir = None
    for cand in (MOD, Path(args.resolver_dir) if args.resolver_dir else None,
                 Path(os.environ["WIFISYNC_RESOLVER_DIR"]) if os.environ.get("WIFISYNC_RESOLVER_DIR") else None):
        if cand and (cand / "wifisync_resolver.c").is_file() and (cand / "wifisync_resolver.h").is_file():
            resolver_dir = cand
            break
    consts = header_constants()
    pin_only_path, pin_arm_path = build_arm(resolver_dir)
    pin_only = Driver(pin_only_path) if pin_only_path else None
    pin_arm = Driver(pin_arm_path) if pin_arm_path else None
    sets = discover(roots, args.firmware_dir)
    if not sets:
        skip("firmware", "no firmware set given (--fw-root, --firmware-dir or WIFISYNC_PIN_FW_ROOTS)")
    for label in sorted(sets):
        files = sets[label]
        wl = files.get("libWlanResource.so")
        if wl:
            e = Elf(wl)
            if e.cls != 1:
                skip(f"A:{label}", "64-bit libWlanResource.so: not this mod's platform")
            else:
                part_a(label, e, pin_only)
        else:
            skip(f"A:{label}", "no libWlanResource.so")
        lb = files.get("libbackup.so")
        if not lb:
            skip(f"B,C:{label}", "no libbackup.so")
            continue
        e = Elf(lb)
        if e.cls != 1:
            skip(f"B:{label}", "64-bit libbackup.so: not this mod's platform")
            if pin_arm:
                part_c_64(label, pin_arm, lb)
            continue
        part_b(label, e, consts)
        if pin_arm:
            part_c(label, pin_arm, e)
        else:
            skip(f"C:{label}", "no ARM build with the resolver")
    OUT.mkdir(parents=True, exist_ok=True)
    fails = [c for c in CHECKS if not c["pass"]]
    receipt = {"checks": len(CHECKS), "failures": len(fails), "skips": SKIPS, "sets": FACTS,
               "failed": [c["name"] for c in fails]}
    (OUT / "receipt.json").write_text(json.dumps(receipt, indent=2, default=str), encoding="utf-8")
    print(f"pin unicorn checks: {len(CHECKS)}, failures: {len(fails)}, skips: {len(SKIPS)}")
    if fails:
        return 1
    return 1 if (args.require and SKIPS) else 0


if __name__ == "__main__":
    sys.exit(main())
