#!/usr/bin/env python3
"""Checks of the generic capture trampoline (wifisync_trampoline.c), host then Unicorn.

1. **Host.** `test_trampoline_host.c` with the host compiler: the jump bytes, which of
   the 12 replayed bytes read the PC (decoded, one: the `ldr r1, [pc, #0x100]` at
   +0x0A), prepare's refusals and the order of its two word writes, the site states,
   install and restore with a three-step writer. With `--resolver-dir DIR` (or
   `WIFISYNC_RESOLVER_DIR`), the folder of `wifisync_resolver.h`, also the adapter.

2. **ARM build.** `wifisync_trampoline.c` and `test_trampoline_arm.c` with the mod's
   flags, linked by `mod_v2.ld` at 0 like the mod, and build_wsl.sh's checks: no
   absolute or GOT relocation, no runtime helper, no TBB/TBH table.

3. **Unicorn.** That build, loaded at several addresses, runs its own prepare,
   install and restore (ARM code) against a ConPutWriteStill mapped at several
   bases, then the call path: from the site, through the jump, the trampoline and its
   callback, the 12 replayed bytes, and the original code from +0x0C to the return to
   the caller. Every call the function makes out of itself is stopped at the callee's
   entry, its registers, flags, VFP registers and live stack recorded, and returns at
   once with fixed values. The hooked path must record exactly what the unhooked path
   records, at each call and at the return; it may write only the stack and the
   callback's counter, and the callback runs once. The callback of this build
   changes r0-r3, r12 and all flags on purpose. Then restore, and the path again;
   each half-written state of the 12 bytes (return stub); the jump with the words
   still 0 (code reloaded, not prepared); a wrong write order.
   - a synthetic function (the 12 bytes from the build, a few instructions of ours,
     a literal word): always, without any private file;
   - each firmware set's `libmpr.so` (`--firmware-dir DIR`, repeatable, or
     `WIFISYNC_FIRMWARE_DIRS`; DIR holds `libmpr.so`, `usr/lib/libmpr.so`, or folders
     that do), its PT_LOADs mapped as the dynamic linker does and its R_ARM_RELATIVE
     words relocated: the function found by name in `.dynsym`, 304 bytes, Thumb,
     4-aligned, its 12 first bytes equal to the build's, its word at +0x10C relocated,
     and capstone's reading of the 12 bytes (when installed): only +0x0A reads the PC.
     A 64-bit library (ILCE-6700) is noted, not run: it has no such function.
   The firmware is data: mapped and emulated, never run natively, never quoted.

No firmware given: the synthetic checks run, the firmware ones are skipped (not a
failure). No ARM cross-compiler or no Unicorn: steps 2 and 3 are skipped.

Usage (from the repository root):
    python mods/wifisync/test_wifisync_trampoline.py \
        --firmware-dir PATH/ref/fw-cache --firmware-dir PATH/ref/fw-ilce6400a-1.01-extract
Receipt: artifacts/tests/wifisync-trampoline/receipt.json
"""
from __future__ import annotations

import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
MOD = ROOT / "mods" / "wifisync"
OUT = ROOT / "artifacts" / "tests" / "wifisync-trampoline"
LINKER_SCRIPT = ROOT / "tools" / "native_camera" / "mlv2" / "mod_v2.ld"

MOD_FLAGS = ["-mthumb", "-mcpu=cortex-a5", "-mno-unaligned-access", "-mfpu=vfpv3-d16", "-mfloat-abi=softfp",
             "-O2", "-ffreestanding", "-fno-builtin", "-nostdlib", "-fno-stack-protector",
             "-fno-tree-vectorize", "-fno-unwind-tables", "-fno-asynchronous-unwind-tables",
             "-Wall", "-Wextra", "-Werror", "-fpie", "-fvisibility=hidden"]

CON_PUT = b"_ZNK10MprMonCtrl16ConPutWriteStillEPN5MprIf13Cb_WriteStillE"
CON_PUT_SIZE = 304
HEAD, RESUME, LITERAL = 12, 0x0C, 0x10C
STUB_WORD = 0xBF004770
JUMP_HEAD = bytes((0xDF, 0xF8, 0x04, 0xF0, 0x00, 0xBF, 0x00, 0xBF))

LIB_BASES = [0x07144000, 0x075CE000, 0x21000000, 0xA7F3D000]   # ILCE-6400 and 6400A references, two others
MOD_BASES = [0x40000000, 0xB6F21000]
STACK_LO, STACK_TOP, SP0 = 0x60000000, 0x60010000, 0x6000E000
THIS, CB = 0x61000000, 0x61001000                                # the MprMonCtrl and Cb_WriteStill objects
STOP, CALLRET = 0x62000000, 0x62001000
PLAN, SETUP_SP = 0x63000000, 0x63110000
FLAGS0 = 0xA8050000          # N, C, Q and GE = 0101 at the call
CB_COUNT_OFF = 0x44          # ConPutWriteStill loops over [r1 + 0x44] entries

CHECKS: list[dict] = []
SKIPPED: list[dict] = []
NOTES: list[dict] = []
SETS: list[dict] = []


def check(name: str, cond: bool, detail: str = "") -> bool:
    CHECKS.append({"name": name, "pass": bool(cond), "detail": detail})
    print(("PASS " if cond else "FAIL ") + name + (f"  {detail}" if detail and not cond else ""))
    return bool(cond)


def skip(name: str, detail: str) -> None:
    SKIPPED.append({"name": name, "detail": detail})
    print(f"SKIP {name}  {detail}")


def note(name: str, detail: str) -> None:
    NOTES.append({"name": name, "detail": detail})
    print(f"NOTE {name}  {detail}")


def option(name: str) -> list[str]:
    out = []
    for i, arg in enumerate(sys.argv):
        if arg == name and i + 1 < len(sys.argv):
            out.append(sys.argv[i + 1])
        elif arg.startswith(name + "="):
            out.append(arg.split("=", 1)[1])
    return out


# ------------------------------------------------------------------ 1. host checks
def host_checks(work: Path) -> None:
    cc = os.environ.get("CC") or shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        skip("host", "no host C compiler")
        return
    variants = [("host", [])]
    rdir = (option("--resolver-dir") or [os.environ.get("WIFISYNC_RESOLVER_DIR", "")])[0]
    if rdir and (Path(rdir) / "wifisync_resolver.h").is_file():
        variants.append(("host_adapter", ["-DWS_TRAMP_TEST_RESOLVER", "-I", rdir]))
    else:
        skip("host_adapter", "no wifisync_resolver.h (--resolver-dir or WIFISYNC_RESOLVER_DIR)")
    # MinGW builds PE objects: GCC there warns that the ELF visibility attribute the mod uses is
    # unsupported, and -Werror would stop the host build. The attribute only matters on the ARM ELF build.
    pe_target = ["-Wno-attributes"] if os.name == "nt" else []
    for name, extra in variants:
        exe = work / f"test_trampoline_{name}"
        subprocess.run([cc, "-std=c11", "-Wall", "-Wextra", "-Werror", *pe_target, "-O2", "-I", str(MOD), *extra,
                        "-o", str(exe), str(MOD / "test_trampoline_host.c")], check=True)
        r = subprocess.run([str(exe)], capture_output=True, text=True, timeout=60)
        fails = [ln for ln in r.stdout.splitlines() if ln.startswith("FAIL")]
        m = re.search(r"checks=(\d+) failures=(\d+)", r.stdout)
        check(f"{name}:checks_pass", r.returncode == 0 and not fails and m is not None and m.group(2) == "0",
              "; ".join(fails) or r.stdout[-400:])
        if m:
            note(f"{name}_count", f"{m.group(1)} host checks")


# ------------------------------------------------------------------ 2. ARM build
def arm_build(work: Path) -> Path | None:
    gcc = shutil.which("arm-linux-gnueabi-gcc")
    if not gcc:
        skip("arm_build", "no arm-linux-gnueabi-gcc on PATH")
        return None
    objs = []
    for src in ("wifisync_trampoline.c", "test_trampoline_arm.c"):
        obj = work / src.replace(".c", ".o")
        subprocess.run([gcc, *MOD_FLAGS, "-I", str(MOD), "-c", str(MOD / src), "-o", str(obj)], check=True)
        rel = subprocess.run(["arm-linux-gnueabi-readelf", "-rW", str(obj)], capture_output=True, text=True,
                             check=True).stdout
        bad = re.findall(r"R_ARM_(?:ABS32|GOT\w*|TARGET1|PLT32|JUMP_SLOT|GLOB_DAT|MOV32\w*|PREL31)", rel)
        check(f"arm_build:{src}:position_independent", not bad, ", ".join(sorted(set(bad))))
        objs.append(obj)
    elf = work / "trampoline_test.elf"
    subprocess.run(["arm-linux-gnueabi-ld", "--build-id=none", "-T", str(LINKER_SCRIPT), "-e", "ws_tramp_entry_addr",
                    *map(str, objs), "-o", str(elf)], check=True)
    dis = subprocess.run(["arm-linux-gnueabi-objdump", "-d", str(elf)], capture_output=True, text=True,
                         check=True).stdout
    check("arm_build:no_runtime_helper",
          not re.search(r"<(__aeabi_[a-z0-9]+|memcpy|memset|memcmp|strlen|strcmp)>", dis))
    check("arm_build:no_tbb_tbh", not re.search(r"\stb[bh]\s", dis))
    # The trampoline's own instructions: no VFP, so it never touches d0-d15 or FPSCR.
    tramp = dis.split("<ws_tramp_entry>:", 1)[1].split("\n\n", 1)[0] if "<ws_tramp_entry>:" in dis else ""
    check("arm_build:trampoline_has_no_vfp_instruction", bool(tramp) and not re.search(r"\sv[a-z]+", tramp))
    return elf


# ------------------------------------------------------------------ ELF helpers
def phdrs(data: bytes) -> list[tuple]:
    phoff, = struct.unpack_from("<I", data, 0x1C)
    phentsize, phnum = struct.unpack_from("<HH", data, 0x2A)
    return [struct.unpack_from("<8I", data, phoff + i * phentsize) for i in range(phnum)]


def loads(data: bytes) -> list[tuple[int, bytes, int, int]]:
    """PT_LOADs: (vaddr, file bytes, memsz, flags)."""
    return [(p[2], data[p[1]:p[1] + p[4]], p[5], p[6]) for p in phdrs(data) if p[0] == 1]


def symbols(data: bytes, sh_type: int) -> list[tuple[bytes, int, int, int, int]]:
    """(name, value, size, info, shndx) of every symbol of the SHT_SYMTAB (2) or SHT_DYNSYM (11) section."""
    shoff, = struct.unpack_from("<I", data, 0x20)
    shentsize, shnum = struct.unpack_from("<HH", data, 0x2E)
    secs = [struct.unpack_from("<10I", data, shoff + i * shentsize) for i in range(shnum)]
    out = []
    for s in secs:
        if s[1] != sh_type:
            continue
        strtab = secs[s[6]]
        for j in range(s[5] // 16):
            n, v, sz, info, _oth, shn = struct.unpack_from("<IIIBBH", data, s[4] + 16 * j)
            name = data[strtab[4] + n:data.index(b"\0", strtab[4] + n)]
            out.append((name, v, sz, info, shn))
    return out


def relative_offsets(data: bytes) -> list[int]:
    """r_offset of every R_ARM_RELATIVE in DT_REL."""
    ph = phdrs(data)
    dyn = {}
    for p in ph:
        if p[0] == 2:
            for tag, val in struct.iter_unpack("<II", data[p[1]:p[1] + (p[4] & ~7)]):
                if tag == 0:
                    break
                dyn.setdefault(tag, val)
    if 17 not in dyn or 18 not in dyn:
        return []
    off = next(dyn[17] - p[2] + p[1] for p in ph if p[0] == 1 and p[2] <= dyn[17] < p[2] + p[4])
    return [r for r, info in struct.iter_unpack("<II", data[off:off + (dyn[18] & ~7)]) if info & 0xFF == 23]


# ------------------------------------------------------------------ Unicorn
class Mod:
    def __init__(self, elf: Path):
        data = elf.read_bytes()
        self.segs = loads(data)
        self.sym = {n.decode(): v for n, v, _s, _i, shn in symbols(data, 2) if n and shn}
        self.size = max(v + m for v, _b, m, _f in self.segs)

    def bytes_at(self, addr: int, n: int) -> bytes:
        for v, blob, _m, _f in self.segs:
            if v <= addr and addr + n <= v + len(blob):
                return blob[addr - v:addr - v + n]
        raise AssertionError(f"{addr:#x}+{n} not in the test ELF")


class Lib:
    """A ConPutWriteStill in a library image: (vaddr, bytes, memsz, flags) segments,
    the function's vaddr and size, and the vaddrs of its R_ARM_RELATIVE words."""

    def __init__(self, label: str, segs: list, site: int, size: int, rel: list[int]):
        self.label, self.segs, self.site, self.size, self.rel = label, segs, site, size, rel

    def image(self, base: int) -> list[tuple[int, bytes, int, int]]:
        out = []
        for v, blob, memsz, flags in self.segs:
            b = bytearray(blob)
            for r in self.rel:
                if v <= r and r + 4 <= v + len(b):
                    w, = struct.unpack_from("<I", b, r - v)
                    struct.pack_into("<I", b, r - v, (w + base) & 0xFFFFFFFF)
            out.append((v, bytes(b), memsz, flags))
        return out

    def word(self, vaddr: int) -> int:
        for v, blob, _m, _f in self.segs:
            if v <= vaddr and vaddr + 4 <= v + len(blob):
                return struct.unpack_from("<I", blob, vaddr - v)[0]
        raise AssertionError(hex(vaddr))


class Emu:
    def __init__(self, lib: Lib, image: list, base: int, mod: Mod, mbase: int):
        from unicorn import UC_ARCH_ARM, UC_MODE_THUMB, UC_PROT_ALL, UC_PROT_EXEC, UC_PROT_READ, UC_PROT_WRITE, Uc
        from unicorn.arm_const import UC_ARM_REG_D0, UC_ARM_REG_D15, UC_ARM_REG_R0, UC_ARM_REG_R12
        assert UC_ARM_REG_R12 == UC_ARM_REG_R0 + 12 and UC_ARM_REG_D15 == UC_ARM_REG_D0 + 15   # consecutive ids
        self.uc = uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
        self.lib, self.base, self.mod, self.mbase = lib, base, mod, mbase
        pages: dict[int, int] = {}
        for v, _b, memsz, flags in image:
            perm = UC_PROT_READ | (UC_PROT_WRITE if flags & 2 else 0) | (UC_PROT_EXEC if flags & 1 else 0)
            for pg in range((base + v) & ~0xFFF, (base + v + memsz + 0xFFF) & ~0xFFF, 0x1000):
                pages[pg] = pages.get(pg, 0) | perm
        run = None
        for pg in sorted(pages) + [None]:
            if run and pg == run[1] and pages[pg] == run[2]:
                run[1] += 0x1000
                continue
            if run:
                uc.mem_map(run[0], run[1] - run[0], run[2])
            run = [pg, pg + 0x1000, pages[pg]] if pg is not None else None
        for v, blob, _m, _f in image:
            uc.mem_write(base + v, blob)
        self.lib_lo = min(base + v for v, _b, _m, _f in image)
        self.lib_hi = max(base + v + m for v, _b, m, _f in image)
        uc.mem_map(mbase, (mod.size + 0xFFF) & ~0xFFF, UC_PROT_ALL)     # Mod Loader v2 maps mods RWX
        for v, blob, _m, _f in mod.segs:
            uc.mem_write(mbase + v, blob)
        for lo, n in ((STACK_LO, STACK_TOP - STACK_LO), (THIS, 0x2000), (STOP, 0x2000), (PLAN, 0x111000)):
            uc.mem_map(lo, n, UC_PROT_ALL)
        uc.mem_write(SP0, bytes((i * 7 + 3) & 0xFF for i in range(STACK_TOP - SP0)))   # the caller's frames
        uc.mem_write(THIS, bytes((i * 13 + 5) & 0xFF for i in range(0x1000)))
        cb = bytearray((i * 11 + 1) & 0xFF for i in range(0x1000))
        struct.pack_into("<I", cb, CB_COUNT_OFF, 2)
        uc.mem_write(CB, bytes(cb))
        self.site = base + lib.site
        self.events: list[dict] = []
        self.writes: list[tuple[int, int]] = []
        self.recording = False
        from unicorn import UC_HOOK_CODE, UC_HOOK_MEM_WRITE
        uc.hook_add(UC_HOOK_CODE, self._on_code, None, self.lib_lo, self.lib_hi - 1)
        uc.hook_add(UC_HOOK_MEM_WRITE, self._on_write)

    def sym(self, name: str) -> int:
        return self.mbase + self.mod.sym[name]

    def u32(self, addr: int) -> int:
        return struct.unpack("<I", self.uc.mem_read(addr, 4))[0]

    def state(self) -> dict:
        from unicorn.arm_const import (UC_ARM_REG_CPSR, UC_ARM_REG_D0, UC_ARM_REG_FPSCR, UC_ARM_REG_LR,
                                       UC_ARM_REG_PC, UC_ARM_REG_R0, UC_ARM_REG_SP)
        uc = self.uc
        st = {f"r{i}": uc.reg_read(UC_ARM_REG_R0 + i) for i in range(13)}
        st.update({f"d{i}": uc.reg_read(UC_ARM_REG_D0 + i) for i in range(16)})
        sp = uc.reg_read(UC_ARM_REG_SP)
        st.update(sp=sp, lr=uc.reg_read(UC_ARM_REG_LR), pc=uc.reg_read(UC_ARM_REG_PC),
                  cpsr=uc.reg_read(UC_ARM_REG_CPSR), fpscr=uc.reg_read(UC_ARM_REG_FPSCR),
                  stack=hashlib.sha256(bytes(uc.mem_read(sp, STACK_TOP - sp))).hexdigest()
                  if STACK_LO <= sp <= STACK_TOP else "sp outside the stack")
        return st

    def _on_code(self, uc, addr, _size, _data) -> None:
        if not self.recording or self.site <= addr < self.site + self.lib.size:
            return
        from unicorn.arm_const import UC_ARM_REG_CPSR, UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_R0, UC_ARM_REG_R12
        self.events.append(self.state())
        n = len(self.events)
        for i in range(4):                      # a callee's results: same in every run
            uc.reg_write(UC_ARM_REG_R0 + i, 0xC0DE0000 | n << 4 | i)
        uc.reg_write(UC_ARM_REG_R12, 0xC0DE0000 | n << 4 | 12)
        cpsr = uc.reg_read(UC_ARM_REG_CPSR)
        uc.reg_write(UC_ARM_REG_CPSR, (cpsr & 0x0FFFFFFF) | (n & 0xF) << 28)
        uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))

    def _on_write(self, _uc, _access, addr, size, _value, _data) -> None:
        if self.recording:
            self.writes.append((addr, size))

    def call(self, name: str, *args: int) -> int:
        """r0 of one of the build's functions (setup, not recorded)."""
        from unicorn.arm_const import UC_ARM_REG_LR, UC_ARM_REG_R0, UC_ARM_REG_SP
        uc = self.uc
        for i, a in enumerate(args):
            uc.reg_write(UC_ARM_REG_R0 + i, a & 0xFFFFFFFF)
        uc.reg_write(UC_ARM_REG_SP, SETUP_SP)
        uc.reg_write(UC_ARM_REG_LR, CALLRET | 1)
        uc.emu_start(self.sym(name) | 1, CALLRET, 0, 200_000)
        return uc.reg_read(UC_ARM_REG_R0)

    def run(self) -> dict:
        """The call path from the site to the return to the caller."""
        from unicorn import UcError
        from unicorn.arm_const import UC_ARM_REG_CPSR, UC_ARM_REG_D0, UC_ARM_REG_FPSCR, UC_ARM_REG_LR, \
            UC_ARM_REG_PC, UC_ARM_REG_R0, UC_ARM_REG_SP
        uc = self.uc
        uc.reg_write(UC_ARM_REG_R0, THIS)
        uc.reg_write(UC_ARM_REG_R0 + 1, CB)
        for i in range(2, 13):
            uc.reg_write(UC_ARM_REG_R0 + i, 0x11110000 * (i & 0xF) + i)
        for i in range(16):
            uc.reg_write(UC_ARM_REG_D0 + i, 0x0123456789ABCDEF ^ (i * 0x1111111111111111))
        uc.reg_write(UC_ARM_REG_FPSCR, 0x00C00000)
        uc.reg_write(UC_ARM_REG_SP, SP0)
        uc.reg_write(UC_ARM_REG_LR, STOP | 1)
        cpsr = uc.reg_read(UC_ARM_REG_CPSR)
        uc.reg_write(UC_ARM_REG_CPSR, (cpsr & ~0xF80F0000) | FLAGS0 | 0x20)   # and T: the site is Thumb
        start = self.state()
        notes0 = self.u32(self.sym("tt_notes"))
        self.events, self.writes, self.recording = [], [], True
        err = ""
        try:
            uc.emu_start(self.site | 1, STOP, 0, 200_000)
        except UcError as exc:
            err = f"{exc} at pc {uc.reg_read(UC_ARM_REG_PC):#x}"
        self.recording = False
        final = self.state()
        return {"start": start, "events": self.events, "final": final, "writes": self.writes, "error": err,
                "returned": not err and final["pc"] == STOP, "notes": self.u32(self.sym("tt_notes")) - notes0}

    def put_site(self, b: bytes) -> None:
        self.uc.mem_write(self.site, b)


def diff(a: dict, b: dict) -> str:
    keys = [k for k in a if a[k] != b.get(k)]
    return ", ".join(f"{k} {a[k]:#x}!={b[k]:#x}" if isinstance(a[k], int) else f"{k} differs" for k in keys[:6])


def compare_paths(name: str, native: dict, hooked: dict) -> bool:
    ok = len(hooked["events"]) == len(native["events"])
    detail = f"{len(native['events'])} calls vs {len(hooked['events'])}"
    if ok:
        for i, (a, b) in enumerate(zip(native["events"], hooked["events"])):
            if a != b:
                ok, detail = False, f"call {i}: {diff(a, b)}"
                break
    if ok and native["final"] != hooked["final"]:
        ok, detail = False, f"return: {diff(native['final'], hooked['final'])}"
    return check(name, ok and native["returned"] and hooked["returned"], detail + " " + hooked["error"])


def writes_within(run: dict, allowed: list[tuple[int, int]]) -> list[tuple[int, int]]:
    return [(a, n) for a, n in run["writes"] if not any(lo <= a and a + n <= hi for lo, hi in allowed)]


def path_checks(tag: str, lib: Lib, image: list, base: int, mod: Mod, mbase: int, full: bool) -> int:
    """Every check of one (library, base, build address); the number of calls the original path made."""
    from unicorn import UC_PROT_ALL, UcError
    stack = [(STACK_LO, STACK_TOP)]

    native_emu = Emu(lib, image, base, mod, mbase)
    native = native_emu.run()
    check(f"{tag}:original_returns", native["returned"] and len(native["events"]) >= 1,
          native["error"] or f"{len(native['events'])} calls")
    check(f"{tag}:original_writes_only_the_stack", not writes_within(native, stack))
    lit = base + lib.site + LITERAL
    e0 = native["events"][0] if native["events"] else {}
    check(f"{tag}:original_state_at_its_first_call",
          bool(e0) and e0["r1"] == native_emu.u32(lit) and e0["r4"] == THIS and e0["r5"] == CB and e0["r8"] == CB
          and e0["r7"] == e0["sp"] == SP0 - 24, str({k: hex(e0[k]) for k in ("r1", "r4", "r5", "r7", "r8")} if e0 else ""))

    emu = Emu(lib, image, base, mod, mbase)
    entry = emu.call("ws_tramp_entry_addr")
    check(f"{tag}:entry_is_the_trampoline", entry == emu.sym("ws_tramp_entry") | 1, hex(entry))
    rc = emu.call("ws_tramp_prepare", emu.site, emu.site, PLAN)
    plan = bytes(emu.uc.mem_read(PLAN, 40))
    site, pentry, plit, pres = struct.unpack_from("<4I", plan)
    check(f"{tag}:prepare", rc == 0 and site == emu.site and pentry == entry and plit == lit
          and pres == (emu.site + RESUME) | 1 and plan[16:28] == mod.bytes_at(mod.sym["ws_tramp_head"], HEAD)
          and plan[28:40] == JUMP_HEAD + struct.pack("<I", entry), f"rc {rc}")
    words = emu.sym("ws_tramp_words")
    check(f"{tag}:words_hold_site_plus_0x10c_and_resume", emu.u32(words) == lit and emu.u32(words + 4) == pres)
    page = emu.site & ~0xFFF                                        # site_change()'s mprotect
    emu.uc.mem_protect(page, ((emu.site + HEAD + 0xFFF) & ~0xFFF) - page, UC_PROT_ALL)
    rc = emu.call("ws_tramp_install", PLAN, emu.site, emu.sym("tt_site_change") | 1)
    check(f"{tag}:install", rc == 0 and bytes(emu.uc.mem_read(emu.site, HEAD)) == plan[28:40]
          and emu.u32(emu.sym("tt_writes")) == 1 and emu.u32(emu.sym("tt_words_at_write")) == 1, f"rc {rc}")
    rc = emu.call("ws_tramp_install", PLAN, emu.site, emu.sym("tt_site_change") | 1)
    check(f"{tag}:install_again_kept", rc == 1 and emu.u32(emu.sym("tt_writes")) == 1, f"rc {rc}")

    hooked = emu.run()
    compare_paths(f"{tag}:hooked_path_equals_original_path", native, hooked)
    notes = emu.sym("tt_notes")
    check(f"{tag}:hooked_path_writes_only_the_stack_and_the_callback_counter",
          not writes_within(hooked, stack + [(notes, notes + 4)]), str(writes_within(hooked, stack + [(notes, notes + 4)])[:4]))
    check(f"{tag}:callback_ran_once", hooked["notes"] == 1, str(hooked["notes"]))

    rc = emu.call("ws_tramp_restore", PLAN, emu.site, emu.sym("tt_site_change") | 1)
    check(f"{tag}:restore", rc == 0 and bytes(emu.uc.mem_read(emu.site, HEAD)) == plan[16:28]
          and emu.u32(words) == lit and emu.u32(words + 4) == pres, f"rc {rc}")
    again = emu.run()
    compare_paths(f"{tag}:restored_path_equals_original_path", native, again)
    check(f"{tag}:restored_path_no_callback", again["notes"] == 0, str(again["notes"]))
    if not full:
        return len(native["events"])

    # Each half-written state of the three-step write returns to the caller at once.
    orig, jump = plan[16:28], plan[28:40]
    stub = struct.pack("<I", STUB_WORD)
    states = []
    for name, b in (("stub_original_tail", stub + orig[4:]), ("stub_jump_tail", stub + jump[4:])):
        e = Emu(lib, image, base, mod, mbase)
        e.call("ws_tramp_prepare", e.site, e.site, PLAN)
        e.put_site(b)
        r = e.run()
        same = {k: v for k, v in r["start"].items() if k != "pc"} == {k: v for k, v in r["final"].items() if k != "pc"}
        states.append((name, r["returned"] and same and not r["events"] and not r["writes"] and r["notes"] == 0))
    check(f"{tag}:each_half_written_state_returns_to_the_caller", all(ok for _, ok in states), str(states))

    # Our jump, the words still 0 (the code reloaded and not prepared yet), or only the
    # first one written: back to the caller, every register and the live stack as they were.
    results = []
    for name, w0 in (("both_words_0", 0), ("resume_word_0", lit)):
        e = Emu(lib, image, base, mod, mbase)
        e.put_site(jump)
        e.uc.mem_write(e.sym("ws_tramp_words"), struct.pack("<II", w0, 0))
        r = e.run()
        same = {k: v for k, v in r["start"].items() if k != "pc"} == {k: v for k, v in r["final"].items() if k != "pc"}
        results.append((name, r["returned"] and same and not r["events"] and r["notes"] == 0
                        and not writes_within(r, [(STACK_LO, SP0)]), r["error"] or diff(r["start"], r["final"])))
    check(f"{tag}:unprepared_words_return_to_the_caller", all(ok for _, ok, _ in results), str(results))

    # The order matters: the jump's first word over the original tail does not arrive.
    e = Emu(lib, image, base, mod, mbase)
    e.call("ws_tramp_prepare", e.site, e.site, PLAN)
    e.put_site(jump[:4] + orig[4:])
    try:
        r = e.run()
        broken = not r["returned"] or r["events"] != native["events"]
    except UcError:
        broken = True
    check(f"{tag}:jump_word_over_the_original_tail_breaks", broken)
    return len(native["events"])


def thumb_bl(at: int, target: int) -> bytes:
    """BL (T1) at `at` to the Thumb code at `target`."""
    imm = ((target - (at + 4)) >> 1) & 0xFFFFFF       # S:I1:I2:imm10:imm11
    s, i1, i2 = imm >> 23 & 1, imm >> 22 & 1, imm >> 21 & 1
    j1, j2 = (1 - i1) ^ s, (1 - i2) ^ s
    hw1 = 0xF000 | s << 10 | (imm >> 11) & 0x3FF
    hw2 = 0xD000 | j1 << 13 | j2 << 11 | imm & 0x7FF
    return struct.pack("<HH", hw1, hw2)


def synthetic_lib(mod: Mod) -> Lib:
    """Two pages of our own: at +0x100 the build's 12 bytes, then mov r8, r5; bl +0x800;
    pop.w {r4-r8, pc}; at +0x100 + 0x10C a word that carries R_ARM_RELATIVE (to +0x900);
    at +0x800 a callee (never run: the path stops at its entry)."""
    img = bytearray(0x2000)
    site = 0x100
    img[site:site + HEAD] = mod.bytes_at(mod.sym["ws_tramp_head"], HEAD)
    img[site + 0x0C:site + 0x16] = (struct.pack("<H", 0x46A8) + thumb_bl(site + 0x0E, 0x800)
                                    + struct.pack("<HH", 0xE8BD, 0x81F0))
    struct.pack_into("<I", img, site + LITERAL, 0x900)
    struct.pack_into("<H", img, 0x800, 0x4770)
    return Lib("synthetic", [(0, bytes(img), len(img), 5)], site, 0x16, [site + LITERAL])


def unicorn_synthetic(mod: Mod) -> None:
    lib = synthetic_lib(mod)
    for base in LIB_BASES:
        image = lib.image(base)
        for mbase in MOD_BASES:
            path_checks(f"synthetic@{base:08x}/mod@{mbase:08x}", lib, image, base, mod, mbase, mbase == MOD_BASES[0])


# ------------------------------------------------------------------ firmware sets
def firmware_libs() -> list[tuple[str, Path]]:
    dirs = [Path(p) for p in option("--firmware-dir")]
    dirs += [Path(p) for p in os.environ.get("WIFISYNC_FIRMWARE_DIRS", "").split(os.pathsep) if p]
    found = []
    for d in dirs:
        if not d.is_dir():
            check("firmware_dir_exists", False, str(d))
            continue
        for sub in [d] + sorted(x for x in d.iterdir() if x.is_dir()):
            for rel in ("libmpr.so", "usr/lib/libmpr.so", "lib/libmpr.so"):
                if (sub / rel).is_file():
                    found.append((sub.name, sub / rel))
    return found


def firmware_lib(label: str, data: bytes, mod: Mod) -> Lib | None:
    if data[:4] != b"\x7fELF":
        check(f"{label}:is_elf", False)
        return None
    if data[4] != 1:
        note(f"{label}", f"ELFCLASS{32 if data[4] == 1 else 64} library: no 32-bit ConPutWriteStill, "
             "nothing for this trampoline (the ILCE-6700's libmpr.so is AArch64)")
        return None
    defs = [(v, sz, info, shn) for n, v, sz, info, shn in symbols(data, 11) if n == CON_PUT and shn]
    check(f"{label}:conput_defined_once_by_name", len(defs) == 1, str(len(defs)))
    if len(defs) != 1:
        return None
    value, size, info, _shn = defs[0]
    site = value & ~1
    check(f"{label}:conput_global_func_304_thumb_4_aligned",
          info == 0x12 and size == CON_PUT_SIZE and value & 1 and site & 3 == 0,
          f"info {info:#x} size {size} value {value:#x}")
    segs = loads(data)
    text = next((s for s in segs if s[0] <= site and site + size <= s[0] + len(s[1]) and s[3] & 1), None)
    if not check(f"{label}:conput_in_an_executable_load", text is not None):
        return None
    head = text[1][site - text[0]:site - text[0] + HEAD]
    check(f"{label}:first_12_bytes_are_the_ones_the_trampoline_replays", head == mod.bytes_at(mod.sym["ws_tramp_head"], HEAD))
    rel = relative_offsets(data)
    inside = sorted(r for r in rel if site <= r < site + size)
    check(f"{label}:literal_word_carries_r_arm_relative", site + LITERAL in inside,
          f"{len(inside)} relocated words in the function")
    pc_check(label, head)
    lib = Lib(label, segs, site, size, rel)
    lit_target = lib.word(site + LITERAL)
    check(f"{label}:literal_word_points_inside_the_library", any(v <= lit_target < v + m for v, _b, m, _f in segs),
          hex(lit_target))
    SETS[-1].update(site=f"{site:#x}", relocated_words_in_function=len(inside), r_arm_relative=len(rel))
    return lib


def pc_check(label: str, head: bytes) -> None:
    """capstone's reading of the 12 bytes: which instructions read the PC."""
    try:
        from capstone import CS_ARCH_ARM, CS_MODE_THUMB, Cs
        from capstone.arm import ARM_OP_MEM, ARM_OP_REG, ARM_REG_PC
    except ImportError:
        skip(f"{label}:capstone_pc_readers", "capstone not installed (the host decoder in test_trampoline_host.c covers the bytes)")
        return
    md = Cs(CS_ARCH_ARM, CS_MODE_THUMB)
    md.detail = True
    ins = list(md.disasm(head, 0x1000))
    readers = []
    for i in ins:
        reads_pc = any((op.type == ARM_OP_REG and op.reg == ARM_REG_PC) or
                       (op.type == ARM_OP_MEM and op.mem.base == ARM_REG_PC) for op in i.operands)
        if reads_pc:
            readers.append((i.address - 0x1000, i.mnemonic, i.operands[-1].mem.disp if i.operands[-1].type == ARM_OP_MEM else None))
    check(f"{label}:capstone_five_instructions_one_pc_reader_ldr_at_0x0a_disp_0x100",
          len(ins) == 5 and sum(i.size for i in ins) == HEAD and readers == [(0x0A, "ldr", 0x100)], str(readers))


def unicorn_firmware(mod: Mod) -> None:
    libs = firmware_libs()
    if not libs:
        skip("firmware", "no --firmware-dir or WIFISYNC_FIRMWARE_DIRS: the firmware sets were not run")
        return
    by_sha: dict[str, list] = {}
    for label, path in libs:
        data = path.read_bytes()
        by_sha.setdefault(hashlib.sha256(data).hexdigest(), []).append((label, path, data))
    for sha, group in by_sha.items():
        labels = sorted({g[0] for g in group})
        label = labels[0] if len(labels) == 1 else "+".join(labels)
        data = group[0][2]
        SETS.append({"set": label, "sha256": sha, "size": len(data), "paths": [str(g[1]) for g in group]})
        if len(group) > 1:
            note(f"{label}", f"{len(group)} copies of one file (SHA-256 {sha[:16]}...), run once")
        lib = firmware_lib(label, data, mod)
        if lib is None:
            SETS[-1]["run"] = False
            continue
        n0 = len(CHECKS)
        calls = set()
        for base in LIB_BASES:
            image = lib.image(base)
            for mbase in MOD_BASES:
                calls.add(path_checks(f"{label}@{base:08x}/mod@{mbase:08x}", lib, image, base, mod, mbase,
                                      mbase == MOD_BASES[0]))
        mine = CHECKS[n0:]
        SETS[-1].update(run=True, checks=len(mine), failures=sum(not c["pass"] for c in mine),
                        calls_per_path=sorted(calls))


def main() -> int:
    OUT.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="wifisync-tramp-") as tmp:
        work = Path(tmp)
        host_checks(work)
        elf = arm_build(work)
        try:
            import unicorn  # noqa: F401
        except ImportError:
            unicorn = None
            skip("unicorn", "unicorn not installed")
        if elf is not None and unicorn is not None:
            mod = Mod(elf)
            head = mod.bytes_at(mod.sym["ws_tramp_head"], HEAD)
            code = mod.bytes_at(mod.sym["ws_tramp_entry"] & ~1, mod.sym["ws_tramp_words"] - (mod.sym["ws_tramp_entry"] & ~1))
            check("arm_build:trampoline_replays_the_first_10_bytes_verbatim", code.count(head[:10]) == 1)
            check("arm_build:words_are_0_in_the_image", mod.bytes_at(mod.sym["ws_tramp_words"], 8) == bytes(8))
            unicorn_synthetic(mod)
            unicorn_firmware(mod)
    receipt = {"status": "wifisync_trampoline", "checks": CHECKS, "skipped": SKIPPED, "notes": NOTES,
               "firmware_sets": SETS, "lib_bases": [hex(b) for b in LIB_BASES],
               "mod_bases": [hex(b) for b in MOD_BASES], "failures": [c for c in CHECKS if not c["pass"]]}
    (OUT / "receipt.json").write_text(json.dumps(receipt, indent=2), encoding="utf-8")
    for s in SETS:
        print(f"SET {s['set']}: " + (f"{s['checks']} checks, {s['failures']} failures, "
                                      f"{s['calls_per_path']} calls out of the function per path" if s.get("run")
                                      else "not run") + f" (site {s.get('site', '-')})")
    print(f"checks={len(CHECKS)} failures={len(receipt['failures'])} skipped={len(SKIPPED)}")
    return 1 if receipt["failures"] else 0


if __name__ == "__main__":
    raise SystemExit(main())
