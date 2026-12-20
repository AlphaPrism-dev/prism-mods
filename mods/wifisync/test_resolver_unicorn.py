#!/usr/bin/env python3
"""The WiFiSync resolver on Cortex-A5 Thumb in Unicorn, on the real libraries.

wifisync_resolver.c and test_resolver_arm.c are cross-compiled with the mod's own flags
(build_wsl.sh) and run in Unicorn. Each library of each firmware set found (the same
inputs as tools/research/wifisync_resolver_check.py: FW_PROFILES_CACHE,
WIFISYNC_FIRMWARE_DIRS, WIFISYNC_RESOLVER_EXTRA) is mapped at its load address the way
ld.so maps it (tools/research/wifisync_resolver_check.py Layout), at three bases and with
.dynamic as in the file and relocated; only the readable mappings exist in the emulator, so
a read the resolver should not make stops the run (UC_HOOK_MEM_*_UNMAPPED). The resolver
reads the /proc/self/maps text of that layout and answers from memory, exactly as the mod
would; its answers must equal tools/fw_profiles (the oracle the check tool uses) and the
committed camera profiles. The firmware is data in the emulator's memory: none of its code
runs.

Run from the repository root (Python with Unicorn and pyelftools):
    python mods/wifisync/test_resolver_unicorn.py [--no-build] [--allow-skip]
    (--build-only cross-compiles and stops, for a computer whose ARM compiler is in Docker)
Without firmware files every set is a SKIP, which fails the run unless --allow-skip.
Receipt: artifacts/tests/wifisync-resolver-unicorn/receipt.json (names, offsets, reasons).
"""
from __future__ import annotations

import json
import struct
import subprocess
import sys
from pathlib import Path

from unicorn import (UC_ARCH_ARM, UC_HOOK_MEM_FETCH_UNMAPPED, UC_HOOK_MEM_READ_UNMAPPED,
                     UC_HOOK_MEM_WRITE_UNMAPPED, UC_MODE_THUMB, UC_PROT_ALL, UC_PROT_EXEC,
                     UC_PROT_READ, UC_PROT_WRITE, Uc, UcError)
from unicorn.arm_const import UC_ARM_REG_LR, UC_ARM_REG_R0, UC_ARM_REG_SP

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))

from tools.research import wifisync_resolver_check as rc  # noqa: E402

MOD = ROOT / "mods" / "wifisync"
OUT = ROOT / "artifacts" / "tests" / "wifisync-resolver-unicorn"
TEXT = 0x40000000
BOX = 0x41000000
STACK_TOP = 0x41900000
STOP = 0x41F00000
BASES = {"mpr": [0x07144000, 0x2A5F3000, 0x5C000000], "fsys": [0x06A6F000, 0x1B000000, 0x5E001000],
         "backup": [0x0401E000, 0x30200000, 0x7F000000]}
KINDS = {"mpr": 1, "fsys": 2, "imelf": 3, "backup": 4}
REASONS = ["ok", "arg", "maps_line", "maps_order", "maps_full", "maps_base_twice", "no_base", "bounds",
           "magic", "class", "data", "version", "machine", "type", "phdr", "load", "dynamic",
           "dyn_unterminated", "dyn_dup", "dyn_form", "dyn_ptr", "no_symtab", "syment", "no_hash",
           "gnu_hash", "hash", "chain", "not_found", "duplicate", "string", "sym_undef", "sym_bind",
           "sym_type", "sym_thumb", "sym_align", "sym_exec", "sym_size", "reltab", "no_import",
           "import_twice", "import_defined", "got_ro", "got_word", "str_none", "str_many", "xref_none",
           "xref_many", "xref_data", "ldr_none", "ldr_many", "sig", "site", "literal", "family", "sig_table"]
FLAGS = ["-mthumb", "-mcpu=cortex-a5", "-mno-unaligned-access", "-mfpu=vfpv3-d16", "-mfloat-abi=softfp", "-O2",
         "-ffreestanding", "-fno-builtin", "-nostdlib", "-fno-stack-protector", "-fno-tree-vectorize",
         "-fno-unwind-tables", "-fno-asynchronous-unwind-tables", "-Wall", "-Wextra", "-Werror", "-fpie",
         "-fvisibility=hidden"]

CHECKS: list[dict] = []
SKIPS: list[dict] = []


def check(name: str, cond: bool, detail: str = "") -> None:
    CHECKS.append({"name": name, "pass": bool(cond), "detail": detail})
    print(("PASS " if cond else "FAIL ") + name + (f"  {detail}" if detail and not cond else ""))


def skip(name: str, detail: str) -> None:
    SKIPS.append({"name": name, "detail": detail})
    print(f"SKIP {name}  {detail}")


def build() -> Path:
    OUT.mkdir(parents=True, exist_ok=True)
    elf = OUT / "resolver_arm.elf"
    if "--no-build" in sys.argv and elf.is_file():
        return elf
    objs = []
    for src in ("wifisync_resolver.c", "test_resolver_arm.c"):
        obj = OUT / src.replace(".c", ".o")
        subprocess.run(["arm-linux-gnueabi-gcc", *FLAGS, "-I", str(MOD), "-c", str(MOD / src), "-o", str(obj)], check=True)
        objs.append(str(obj))
    subprocess.run(["arm-linux-gnueabi-ld", "--build-id=none", f"-Ttext={TEXT:#x}", "-e", "rs_arm_entry", *objs,
                    "-o", str(elf)], check=True)
    return elf


def load_driver(elf_path: Path) -> tuple[list[tuple[int, bytes, int]], int]:
    from elftools.elf.elffile import ELFFile  # noqa: PLC0415
    with open(elf_path, "rb") as fh:
        e = ELFFile(fh)
        segs = [(s["p_vaddr"], s.data(), s["p_memsz"]) for s in e.iter_segments() if s["p_type"] == "PT_LOAD"]
        entry = next(s["st_value"] for s in e.get_section_by_name(".symtab").iter_symbols() if s.name == "rs_arm_entry")
    return segs, entry


class Machine:
    """One emulator: the driver, a stack, the box, and one library's readable mappings."""

    def __init__(self, driver, lay: rc.Layout):
        segs, self.entry = driver
        self.uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
        for va, blob, msz in segs:
            lo = va & ~0xFFF
            self.uc.mem_map(lo, (va + msz - lo + 0xFFF) & ~0xFFF, UC_PROT_ALL)
            self.uc.mem_write(va, blob)
        self.uc.mem_map(BOX, 0x4000, UC_PROT_READ | UC_PROT_WRITE)
        self.uc.mem_map(STACK_TOP - 0x100000, 0x100000, UC_PROT_READ | UC_PROT_WRITE)
        self.uc.mem_map(STOP, 0x1000, UC_PROT_ALL)
        for start, mem, perms, _ in lay.regions:
            if perms[0] != "r":
                continue
            prot = UC_PROT_READ | (UC_PROT_WRITE if perms[1] == "w" else 0) | (UC_PROT_EXEC if perms[2] == "x" else 0)
            self.uc.mem_map(start, len(mem), prot)
            self.uc.mem_write(start, bytes(mem))
        self.fault: dict = {}

        def unmapped(uc_, access, addr, size, value, _):
            self.fault.update(access=access, addr=addr, size=size)
            return False

        self.uc.hook_add(UC_HOOK_MEM_READ_UNMAPPED | UC_HOOK_MEM_WRITE_UNMAPPED | UC_HOOK_MEM_FETCH_UNMAPPED, unmapped)

    def run(self, kind: str, path: str, maps: str, orig: bytes = b"\0" * 12, jump: bytes | None = None,
            libc: tuple[int, int] = (0, 0)) -> list[int]:
        mt = maps.encode()
        assert len(mt) <= 8192
        box = struct.pack("<5I", KINDS[kind], len(mt), 1 if jump else 0, libc[0], libc[1])
        box += orig + (jump or b"\0" * 12) + path.encode().ljust(64, b"\0") + b"\0" * 128 + mt
        self.uc.mem_write(BOX, box)
        self.uc.reg_write(UC_ARM_REG_R0, BOX)
        self.uc.reg_write(UC_ARM_REG_SP, STACK_TOP - 0x100)
        self.uc.reg_write(UC_ARM_REG_LR, STOP)
        try:
            self.uc.emu_start(self.entry | 1, STOP, 0, 50_000_000)
        except UcError as exc:
            raise AssertionError(f"emulation stopped: {exc} {self.fault}") from exc
        out_off = 5 * 4 + 24 + 64
        return list(struct.unpack("<32I", self.uc.mem_read(BOX + out_off, 128)))


def name(code: int) -> str:
    return REASONS[code] if code < len(REASONS) else f"?{code}"


def main() -> int:
    allow_skip = "--allow-skip" in sys.argv
    if "--build-only" in sys.argv:          # e.g. in the wifisync-build image, then run elsewhere with --no-build
        print(f"built {build().relative_to(ROOT)}")
        return 0
    driver = load_driver(build())
    sets, notes = rc.firmware_sets()
    for n in notes:
        print("NOTE " + n)
    if not sets:
        skip("firmware", "no firmware set found (FW_PROFILES_CACHE, WIFISYNC_FIRMWARE_DIRS)")
    cams = rc.camera_profiles()
    live = rc.live_oracle()
    for s in sets:
        sid = s["id"]
        rows = rc.Rows()
        prof = rc.oracle_profile(s, rows, live)
        sites = prof["sites"] if prof else {}
        cam = cams.get(rc.sha256(s["files"]["mpr"])) if "mpr" in s["files"] else None
        for kind in ("mpr", "fsys", "imelf", "backup"):
            if kind not in s["files"]:
                skip(f"{sid}:{kind}", "file not at hand")
                continue
            data = s["files"][kind].read_bytes()
            path = rc.LIBS[kind][1]
            is64 = rc.Elf(data).cls != 1
            bases = [0] if kind == "imelf" else BASES[kind]
            for base in bases:
                for reloc in ((True,) if kind == "imelf" or is64 else (False, True)):
                    lay = rc.Layout(data, path, base, reloc)
                    out = Machine(driver, lay).run(kind, path, lay.maps_text(), rc.CON_PUT_REPLAY,
                                                   libc=rc.FAKE_LIBC)
                    tag = f"{sid}:{kind}@{lay.base:08x}:{'relocated' if reloc and lay.bias else 'file' if lay.bias else 'same'}"
                    if is64:
                        check(tag + ":refuses_64_bit", name(out[1]) == "class", name(out[1]))
                        continue
                    check(tag + ":dyn_form", out[2] == (3 if reloc and lay.bias else 2 if lay.bias else 1), str(out[2]))
                    if kind == "mpr":
                        check(tag + ":accepted", name(out[1]) == "ok", name(out[1]))
                        if prof:
                            want = rc.hexv(sites.get("WiFiSync.CON_PUT", {}).get("value"))
                            check(tag + ":site_is_the_oracle's", want is not None and out[4] == want, f"{out[4]:#x} vs {want}")
                        else:
                            skip(tag + ":oracle", "no oracle profile")
                        check(tag + ":literal_relocated", out[8] == 3 and out[7] - lay.bias == struct.unpack_from(
                            "<I", data, rc.Elf(data).file_off(out[4] + 0x10C, 4))[0], f"{out[7]:#x}")
                        if cam:
                            check(tag + ":camera_profile", out[4] == rc.hexv(cam["sites"]["WiFiSync.CON_PUT"]["value"]) and
                                  out[7] - lay.bias == rc.hexv(cam["sites"]["WiFiSync.CON_PUT"]["literal_word"]))
                    elif kind == "fsys":
                        if prof:
                            want = [rc.hexv(sites.get(f"WiFiSync.{k}", {}).get("value")) for k in rc.FSYS_SITES]
                            check(tag + ":addresses_are_the_oracle's", out[4:10] == want, f"{out[4:10]} vs {want}")
                        else:
                            skip(tag + ":oracle", "no oracle profile")
                        sizes = [rc.pyelf_symbol(s["files"]["fsys"], n)["size"] for n in rc.FSYS_NAMES]
                        fam = next((f for f, fs in rc.FSYS_FAMILY_SIZES.items() if fs == sizes), 0)
                        if fam:
                            check(tag + f":family_{'ab'[fam - 1]}", name(out[1]) == "ok" and out[10] == fam, name(out[1]))
                        else:
                            check(tag + ":no_family_refused", name(out[1]) == "family" and out[11] == 0 and
                                  name(out[12]) == "sym_size", f"{name(out[1])} fn={out[11]} why={name(out[12])}")
                        if cam:
                            check(tag + ":camera_profile", out[4:10] == [rc.hexv(cam["sites"][f"WiFiSync.{k}"]["value"])
                                                                          for k in rc.FSYS_SITES])
                    elif kind == "imelf":
                        it = rc.susp_item(prof)
                        check(tag + ":accepted", name(out[1]) == "ok", f"{name(out[1])} step {out[14]}")
                        if it:
                            rg = it["ranges"]
                            lo, n = rc.hexv(rg["suspend_fn"]["addr"]), rg["suspend_fn"]["len"]
                            check(tag + ":got_open_close_are_the_oracle's",
                                  (out[7], out[8]) == (rc.hexv(it["got"]["open"]), rc.hexv(it["got"]["close"])))
                            check(tag + ":path_and_plt_are_the_oracle's",
                                  (out[4], out[10], out[11]) == (rc.hexv(rg["path"]["addr"]), rc.hexv(rg["open_plt"]["addr"]),
                                                                 rc.hexv(rg["close_plt"]["addr"])))
                            check(tag + ":literal_and_load_in_the_suspend_function",
                                  lo <= out[5] < lo + n and lo <= out[6] < lo + n, f"{out[5]:#x} {out[6]:#x}")
                        else:
                            skip(tag + ":oracle", "no suspend section in the oracle")
                    else:
                        want = rc.pyelf_symbol(s["files"]["backup"], "Backup_read_4Byte")
                        check(tag + ":Backup_read_4Byte", name(out[1]) == "ok" and want is not None and
                              (out[4], out[5]) == (want["value"], want["size"]), f"{name(out[1])} {out[4]:#x}")
        for r in rows.items:
            if r["status"] == "differs":
                check(f"{sid}:{r['item']}", False, r["detail"])
    fails = sum(1 for c in CHECKS if not c["pass"])
    OUT.mkdir(parents=True, exist_ok=True)
    (OUT / "receipt.json").write_text(json.dumps({"checks": CHECKS, "skips": SKIPS, "notes": notes,
                                                  "oracle": "live tools/fw_profiles" if live else "cached profile.json"},
                                                 indent=1) + "\n", encoding="utf-8")
    print(f"checks={len(CHECKS)} failures={fails} skips={len(SKIPS)} oracle={'live' if live else 'cached'}")
    if fails or (SKIPS and not allow_skip and not sets):
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
