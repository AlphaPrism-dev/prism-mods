#!/usr/bin/env python3
"""Offline Unicorn verification for the WiFiSync mod and its portable core.

Three receipts in one run:

1. **Core behaviour on Cortex-A5 Thumb.** `wifisync_core.c` + `wifisync_checks.c`
   are cross-compiled with arm-linux-gnueabi-gcc, loaded into Unicorn and
   `ws_run_checks()` executes its assertions (CRC-32 vectors, RLC-free queue,
   Smart Single-Best, discovery window, burst quiet window, HTTP/1.1 parsing,
   Range bodies, ack watermark, long-poll wake, power machine, delivered-stem
   record and OFF/ON restore, backfill cursor, /preview TIFF walker and route, wifisync.cfg parsing).

2. **SMOD v2 packaging.** The produced `WiFiSync.mod` (one package for every
   camera profile) is parsed strictly: header/flags, no hook record (the mod
   writes the capture hook itself at the chosen profile's site), bss size
   (computed from sizeof(struct ws_mod_state), code + bss within the loader's
   1 MiB), the camera profile table compiled into the mod byte for byte equal
   to `tools/research/wifisync_camera_header.py`'s, one capture trampoline per
   profile (replaying the 12 bytes, loading the literal word through its
   address = libmpr reference base + offset + 0x10C, its resume word = that
   base + offset + 0x0D; these two RLC1 words per profile are the only
   relocated ones), submenu table (3 items), and the Thumb lifecycle entries.

3. **Camera profiles against firmware files.** For each profile whose files
   are at hand (`--firmware-dir DIR`, repeatable, or `WIFISYNC_FIRMWARE_DIRS`:
   an extracted /usr tree, a flat folder or an unpacked Sony updater; matched by
   SHA-256; `--im-elf PATH` adds an im.elf), every value is recomputed by
   `tools/wifisync_hook_profile.py`, and the mod's own code runs in Unicorn on
   those files mapped as data: `camera_profile_pick()` must choose that profile
   from the libraries' size and first-4 KiB hash, `camera_code_check()` must
   accept its Fsys entries and capture site (original or our jump) and refuse
   a changed byte, and `hook_ranges_match()` must accept its im.elf section and
   refuse a changed byte in each range. The start of that libmpr.so's
   ConPutWriteStill then runs twice, as it is and through the mod's jump and
   trampoline: both must reach `+0x0E` with the same registers and stack. An
   im.elf with no profile of its own reports which sections the mod could use.

A profile whose files are not given is skipped, which fails the run unless
`--allow-skip` is given; a profile that records no file hash is only noted.

Usage (from the repository root, Python with Unicorn installed):
    python mods/wifisync/test_wifisync_unicorn.py artifacts/tests/wifisync-build \
        --firmware-dir PATH/fw-ilce6400-2.00-8.2.5.7 --firmware-dir PATH/ilce6400-fw200-8260/usr \
        --firmware-dir PATH/fw-ilce6400a-1.01-extract
    python mods/wifisync/test_wifisync_unicorn.py artifacts/tests/wifisync-build --allow-skip
"""
from __future__ import annotations

import hashlib
import json
import os
import struct
import subprocess
import sys
from pathlib import Path

from unicorn import Uc, UcError, UC_ARCH_ARM, UC_HOOK_CODE, UC_MODE_THUMB
from unicorn.arm_const import UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_R4, UC_ARM_REG_SP

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))

from src.a6400.mod_manager.smod import (  # noqa: E402
    SMOD_V2_FLAG_RELOC,
    SMOD_V2_FLAG_SUBMENU,
    parse_smod,
)

MOD = ROOT / "mods" / "wifisync"
BUILD = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "artifacts" / "tests" / "wifisync-build"
OUT = ROOT / "artifacts" / "tests" / "wifisync-unicorn"

BASE = 0x40000000
STACK = 0x40800000
STOP = 0x40F00000
CHECKS: list[dict] = []
SKIPPED: list[dict] = []
NOTES: list[dict] = []


def option(name: str, default: str) -> str:
    for i, arg in enumerate(sys.argv):
        if arg == name and i + 1 < len(sys.argv):
            return sys.argv[i + 1]
        if arg.startswith(name + "="):
            return arg.split("=", 1)[1]
    return default


def options(name: str) -> list[str]:
    out = []
    for i, arg in enumerate(sys.argv):
        if arg == name and i + 1 < len(sys.argv):
            out.append(sys.argv[i + 1])
        elif arg.startswith(name + "="):
            out.append(arg.split("=", 1)[1])
    return out


TARGET = option("--target", "multi")     # one package for every profile; kept for the receipt name
ALLOW_SKIP = "--allow-skip" in sys.argv
LEGACY_USR = ROOT / "firmware/extracted_a6400/firmware.tar_unpacked/0700_part_image/dev/nflasha15_unpacked"
MPR_REF_BASE = 0x07144000


def check(name: str, cond: bool, detail: str = "") -> None:
    CHECKS.append({"name": name, "pass": bool(cond), "detail": detail})
    print(("PASS " if cond else "FAIL ") + name + (("  " + detail) if detail and not cond else ""))
    if not cond:
        raise AssertionError(name + (" " + detail if detail else ""))


def skip(name: str, detail: str) -> None:
    SKIPPED.append({"name": name, "detail": detail})
    print(f"SKIP {name}  {detail}")


def to_wsl(path: Path) -> str:
    s = str(path)
    if len(s) > 2 and s[1] == ":":
        drive = s[0].lower()
        return f"/mnt/{drive}" + s[2:].replace("\\", "/")
    return s.replace("\\", "/")


def arm_cc(cmd: list[str]) -> None:
    if sys.platform.startswith("win"):
        script = " && ".join(
            " ".join(f"'{c}'" if " " in c else c for c in part)
            for part in [cmd]
        )
        subprocess.run(["wsl.exe", "--exec", "bash", "-lc", script], check=True)
    else:
        subprocess.run(cmd, check=True)


def build_arm_checks() -> Path:
    OUT.mkdir(parents=True, exist_ok=True)
    elf = OUT / "wifisync_checks_arm.elf"
    if "--no-build" in sys.argv and elf.is_file():
        return elf
    objs = []
    common = [
        "arm-linux-gnueabi-gcc", "-mthumb", "-mcpu=cortex-a5", "-mfloat-abi=soft",
        "-mgeneral-regs-only", "-O2", "-ffreestanding", "-fno-builtin", "-fno-common",
        "-nostdlib", "-fno-stack-protector", "-Wall", "-Wextra", "-Werror", "-I", to_wsl(MOD),
    ]
    try:
        for src in ("wifisync_core.c", "wifisync_checks.c"):
            obj = OUT / (src.replace(".c", ".o"))
            arm_cc(common + ["-c", to_wsl(MOD / src), "-o", to_wsl(obj)])
            objs.append(to_wsl(obj))
        arm_cc([
            "arm-linux-gnueabi-ld", "--build-id=none", f"-Ttext={BASE:#x}", "-e", "ws_run_checks",
            *objs, "-o", to_wsl(elf),
        ])
    except subprocess.CalledProcessError:
        if elf.is_file():
            print(f"note: cross-build unavailable; using prebuilt {elf}", file=sys.stderr)
            return elf
        raise
    return elf


def elf_load_segments(path: Path) -> tuple[list[tuple[int, bytes, int]], dict[str, tuple[int, int]]]:
    data = path.read_bytes()
    if data[:4] != b"\x7fELF":
        raise ValueError("not an ELF")
    e_phoff = struct.unpack_from("<I", data, 0x1C)[0]
    e_phentsize = struct.unpack_from("<H", data, 0x2A)[0]
    e_phnum = struct.unpack_from("<H", data, 0x2C)[0]
    segs = []
    for i in range(e_phnum):
        off = e_phoff + i * e_phentsize
        p_type, p_offset, p_vaddr, _, p_filesz, p_memsz, _ = struct.unpack_from("<IIIIIII", data, off)
        if p_type == 1:
            segs.append((p_vaddr, data[p_offset:p_offset + p_filesz], p_memsz))
    e_shoff = struct.unpack_from("<I", data, 0x20)[0]
    e_shentsize = struct.unpack_from("<H", data, 0x2E)[0]
    e_shnum = struct.unpack_from("<H", data, 0x30)[0]
    e_shstrndx = struct.unpack_from("<H", data, 0x32)[0]
    shstr = None
    sections = []
    for i in range(e_shnum):
        off = e_shoff + i * e_shentsize
        sections.append(struct.unpack_from("<10I", data, off))
    shstr = sections[e_shstrndx]
    names = data[shstr[4]:shstr[4] + shstr[5]]
    syms: dict[str, tuple[int, int]] = {}
    for sec in sections:
        name_off = sec[0]
        name = names[name_off:names.index(0, name_off)].decode() if name_off < len(names) else ""
        if name not in (".symtab", ".dynsym") or sec[4] == 0:
            continue
        strtab = sections[sec[6]]
        strtab_data = data[strtab[4]:strtab[4] + strtab[5]]
        for j in range(sec[5] // sec[9]):
            st_off = sec[4] + j * sec[9]
            st_name, st_value, st_size, st_info, _, st_shndx = struct.unpack_from("<IIIBBH", data, st_off)
            if st_name and st_shndx != 0:
                nm = strtab_data[st_name:strtab_data.index(0, st_name)].decode()
                syms[nm] = (st_value, st_size)
    return segs, syms


def run_unicorn(elf: Path) -> None:
    from unicorn import UC_HOOK_MEM_WRITE_UNMAPPED

    segs, syms = elf_load_segments(elf)
    uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
    for vaddr, blob, memsz in segs:
        base = vaddr & ~0xFFF
        size = ((memsz + (vaddr & 0xFFF) + 0xFFF) & ~0xFFF)
        uc.mem_map(base, size)
        uc.mem_write(vaddr, blob)
    uc.mem_map(0x40800000, 0x100000)
    uc.mem_map(0x40F00000, 0x1000)

    stop_hit = {"v": False}
    last = {"pc": 0}

    def hook(uc_, addr, size, _):
        last["pc"] = addr
        if addr == STOP:
            stop_hit["v"] = True
            uc_.emu_stop()

    uc.hook_add(UC_HOOK_CODE, hook)
    bad = {}

    def unmapped(uc_, access, addr, size, value, _):
        bad["pc"] = uc_.reg_read(UC_ARM_REG_PC)
        bad["addr"] = addr
        bad["size"] = size
        bad["access"] = access
        bad["value"] = value
        bad["sp"] = uc_.reg_read(UC_ARM_REG_SP)
        bad["r4"] = uc_.reg_read(UC_ARM_REG_R4)
        uc_.emu_stop()
        return False

    uc.hook_add(UC_HOOK_MEM_WRITE_UNMAPPED, unmapped)
    fn = syms["ws_run_checks"][0] | 1
    uc.reg_write(UC_ARM_REG_SP, 0x408FF000)
    uc.reg_write(UC_ARM_REG_LR, STOP)
    try:
        uc.emu_start(fn, STOP, 0, 600_000_000)
    except UcError as exc:
        if bad:
            raise AssertionError(
                f"unmapped write pc={bad['pc']:#x} addr={bad['addr']:#x} size={bad['size']} "
                f"access={bad['access']} value={bad['value']:#x} r4={bad['r4']:#x} sp={bad['sp']:#x}"
            ) from exc
        raise AssertionError(f"{exc} at pc={last['pc']:#x}") from exc
    check("unicorn_returned", stop_hit["v"] or uc.reg_read(UC_ARM_REG_PC) == STOP,
          hex(uc.reg_read(UC_ARM_REG_PC)))

    count = struct.unpack("<I", uc.mem_read(syms["g_check_count"][0], 4))[0]
    fails = struct.unpack("<I", uc.mem_read(syms["g_check_fail"][0], 4))[0]
    check("unicorn_check_count", count >= 70, str(count))
    check("unicorn_no_failures", fails == 0, str(fails))
    table = syms["g_checks"][0]
    for i in range(count):
        name_ptr, passed = struct.unpack("<II", uc.mem_read(table + i * 8, 8))
        raw = bytes(uc.mem_read(name_ptr, 64))
        name = raw.split(b"\x00", 1)[0].decode()
        CHECKS.append({"name": f"core:{name}", "pass": bool(passed), "detail": ""})
        if not passed:
            print("FAIL core:" + name)
    check("unicorn_all_named_checks_pass", all(c["pass"] for c in CHECKS if c["name"].startswith("core:")))


def symbol(name: str) -> int:
    for line in (BUILD / "wifisync.sym").read_text().splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[2] == name:
            return int(parts[0], 16)
    raise AssertionError(f"{name} missing from wifisync.sym")


def struct_bss_bytes() -> int:
    """sizeof(struct ws_mod_state), read from the ws_bss_size_bytes word the
    mod embeds (the same value build_wsl.sh passes to the packer)."""
    segs, _ = elf_load_segments(BUILD / "wifisync.elf")
    addr = symbol("ws_bss_size_bytes")
    for vaddr, blob, _memsz in segs:
        if vaddr <= addr < vaddr + len(blob):
            return struct.unpack_from("<I", blob, addr - vaddr)[0]
    raise AssertionError("ws_bss_size_bytes not in a loaded segment")


def elf_bytes_at(addr: int, n: int) -> bytes:
    for vaddr, blob, _memsz in mod_segments():
        if vaddr <= addr and addr + n <= vaddr + len(blob):
            return blob[addr - vaddr:addr - vaddr + n]
    raise AssertionError(f"{addr:#x}+{n} not in a loaded segment of wifisync.elf")


def trampolines(count: int) -> list[dict]:
    """Each capture trampoline of the mod, found through ws_capture_hooks: its address and
    the two words its ldr r1 / ldr.w pc read (ldr r1, [pc]; ldr r1, [r1]; ldr.w pc, [pc])."""
    table = symbol("ws_capture_hooks")
    offs = struct.unpack("<%dI" % count, elf_bytes_at(table, 4 * count))
    out = []
    for i, off in enumerate(offs):
        entry = (table + off) & 0xFFFFFFFF
        code = elf_bytes_at(entry & ~1, 0x1E)
        lit_ins, deref, pc_ins = struct.unpack_from("<H", code, 0x16)[0], code[0x18:0x1A], code[0x1A:0x1E]
        lit_at = ((entry & ~1) + 0x16 + 4 & ~3) + (lit_ins & 0xFF) * 4
        pc_imm = struct.unpack_from("<H", pc_ins, 2)[0] & 0xFFF
        pc_at = ((entry & ~1) + 0x1A + 4 & ~3) + pc_imm
        out.append({"entry": entry, "sym": symbol(f"ws_capture_hook_{i}"), "code": code,
                    "lit_ins": lit_ins, "deref": deref, "pc_ins": pc_ins, "lit_at": lit_at, "pc_at": pc_at,
                    "lit_addr": struct.unpack("<I", elf_bytes_at(lit_at, 4))[0],
                    "resume": struct.unpack("<I", elf_bytes_at(pc_at, 4))[0]})
    return out


def verify_mod() -> None:
    from tools.research.wifisync_camera_header import (
        CON_PUT_REPLAY, literal_address, load_profiles, mpr_reference, resume_word, table_bytes)

    mod_path = BUILD / "WiFiSync.mod"
    check("mod_exists", mod_path.is_file(), str(mod_path))
    blob = mod_path.read_bytes()
    info = parse_smod(blob)
    pack = json.loads((BUILD / "pack.json").read_text()) if (BUILD / "pack.json").is_file() else {}
    check("mod_name", info.name == "WiFiSync", info.name)
    check("mod_version", info.version == 2, str(info.version))
    check("mod_reloc_flag", bool(info.flags & SMOD_V2_FLAG_RELOC))
    check("mod_submenu_flag", bool(info.flags & SMOD_V2_FLAG_SUBMENU))
    check("mod_no_hook_record", info.hook_count == 0, str(info.hook_count))
    want_bss = struct_bss_bytes()
    check("mod_bss_matches_struct", info.bss_size == (want_bss + 4095) & ~4095,
          f"{info.bss_size} != sizeof(struct ws_mod_state) {want_bss} page-aligned")
    check("mod_code_plus_bss_within_loader_limit", info.code_size + info.bss_size <= 1024 * 1024,
          f"{info.code_size} + {info.bss_size} > 1 MiB (tools/native_camera/mlv2/core.c)")

    vals = load_profiles()
    ref_lo, ref_hi, _ = mpr_reference()
    check("mpr_reference_base", ref_lo == MPR_REF_BASE, hex(ref_lo))
    table = symbol("ws_camera_profiles")
    want = table_bytes(vals)
    check("camera_profile_table_matches_json", elf_bytes_at(table, len(want)) == want, f"{len(vals)} profile(s)")
    code = blob[68:68 + info.code_size]
    tr = trampolines(len(vals))
    reloc_off = 68 + info.code_size
    rlc_magic, nlib, nrel = struct.unpack_from("<IHH", blob, reloc_off)
    rel = struct.unpack_from(f"<{nrel}I", blob, reloc_off + 8 + 32 * nlib)
    lib_name = blob[reloc_off + 8 + 8:reloc_off + 8 + 32].split(b"\0", 1)[0].decode()
    check("rlc1_one_library_libmpr", rlc_magic == 0x31434C52 and nlib == 1 and lib_name == "libmpr.so",
          f"{nlib} {lib_name}")
    check("rlc1_two_words_per_profile", nrel == 2 * len(vals) and len(pack.get("reloc_words", [])) == nrel,
          f"{nrel} words for {len(vals)} profiles")
    for i, (v, t) in enumerate(zip(vals, tr)):
        pid = v["id"]
        check(f"trampoline_{pid}:symbol", t["entry"] | 1 == t["sym"] | 1, f"{t['entry']:#x} {t['sym']:#x}")
        check(f"trampoline_{pid}:replays_the_12_bytes", t["code"][0x0C:0x16] == CON_PUT_REPLAY[:10]
              and t["lit_ins"] >> 8 == 0x49 and t["deref"] == b"\x09\x68", t["code"].hex())
        check(f"trampoline_{pid}:ldr_pc_resume", t["pc_ins"][:2] == b"\xdf\xf8" and t["pc_ins"][3] == 0xF0,
              t["pc_ins"].hex())
        check(f"trampoline_{pid}:literal_address_is_site_plus_0x10c",
              t["lit_addr"] == literal_address(v, ref_lo) == ref_lo + v["capture"][0] + 0x10C
              and code[t["lit_at"]:t["lit_at"] + 4] == struct.pack("<I", t["lit_addr"]), hex(t["lit_addr"]))
        check(f"trampoline_{pid}:resume_is_site_plus_0x0d", t["resume"] == resume_word(v, ref_lo)
              and code[t["pc_at"]:t["pc_at"] + 4] == struct.pack("<I", ref_lo + v["capture"][0] + 0x0D),
              hex(t["resume"]))
        check(f"trampoline_{pid}:resume_relocated", t["pc_at"] in [w & 0xFFFFFF for w in rel]
              and ref_lo <= t["resume"] < ref_hi, hex(t["pc_at"]))
        check(f"trampoline_{pid}:literal_address_relocated", t["lit_at"] in [w & 0xFFFFFF for w in rel]
              and ref_lo <= t["lit_addr"] < ref_hi, hex(t["lit_at"]))
    check_profiles_against_firmware(vals, list(rel), ref_lo)
    check_gpio_requests(vals, code, info.code_size, info.bss_size)
    # Mod Loader v2's only size bound on an SMOD v2 file is code + bss <= 1 MiB
    # (tools/native_camera/mlv2/core.c, parse_mod; checked above), and the
    # phone's installer applies the same bound. The 64 KiB of MLV2_CORE_MAX
    # (mlv2.h) caps the loader's own core image, not a mod. This cap only keeps
    # code growth visible. The file outgrew the former 128 KiB cap (a Linux
    # build of this tree is about 147 KiB, the committed package about
    # 195 KiB), so the cap is 256 KiB: with this line's bss (576 KiB
    # page-aligned) that still leaves 192 KiB of the loader's 1 MiB.
    check("mod_size_under_256k", len(blob) < 256 * 1024 and len(blob) + info.bss_size <= 1024 * 1024,
          f"{len(blob)} (+ bss {info.bss_size})")

    # SMNU trailer follows header + code + RLC1 (no hook record).
    reloc_len = 8 + nlib * 32 + nrel * 4 + 4
    sub = 68 + info.code_size + reloc_len
    magic, count, cfg_off, _reserved, cfg_call = struct.unpack_from("<IBBHI", blob, sub)
    check("submenu_magic", magic == 0x554E4D53, hex(magic))
    check("submenu_items_3", count == 3, str(count))
    check("submenu_cfg_offset_4", cfg_off == 4, str(cfg_off))
    check("submenu_cfg_hook", cfg_call != 0, hex(cfg_call))
    check("pack_on_off_present", bool(pack) and "code_bytes" in pack, str(pack.get("code_bytes")))


PROFILE_DIR = MOD / "camera_profiles"
MOD_BASE = 0x40000000                  # the mod is position-independent, linked at 0
FSYS_BASE = 0x20000000                 # where the checks map libInfraFsys.so and libmpr.so
MPR_BASE = 0x21000000


def note(name: str, detail: str) -> None:
    NOTES.append({"name": name, "detail": detail})
    print(f"NOTE {name}  {detail}")


def mod_segments() -> list[tuple[int, bytes, int]]:
    segs, _ = elf_load_segments(BUILD / "wifisync.elf")
    return segs


def map_pages(uc: Uc, regions: list[tuple[int, int]]) -> None:
    pages = sorted({p for lo, hi in regions for p in range(lo & ~0xFFF, (hi + 0xFFF) & ~0xFFF, 0x1000)})
    start = prev = None
    for page in pages + [None]:
        if page is not None and prev is not None and page == prev + 0x1000:
            prev = page
            continue
        if start is not None:
            uc.mem_map(start, prev + 0x1000 - start)
        start = prev = page


def run_mod_fn(name: str, args: list[int], data: list[tuple[int, bytes]]) -> int:
    """r0 of one of the mod's functions, the given bytes mapped as data (never executed).
    Arguments past the fourth go on the stack (AAPCS)."""
    from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3
    uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
    segs = mod_segments()
    regions = [(MOD_BASE + v, MOD_BASE + v + m) for v, _, m in segs]
    regions += [(a, a + len(b)) for a, b in data]
    regions += [(0x40800000, 0x40900000), (STOP, STOP + 0x1000)]
    map_pages(uc, regions)
    for v, blob, _ in segs:
        uc.mem_write(MOD_BASE + v, blob)
    for a, b in data:
        uc.mem_write(a, b)
    for reg, val in zip((UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3), args):
        uc.reg_write(reg, val & 0xFFFFFFFF)
    sp = 0x408FF000 - 4 * len(args[4:])
    for k, val in enumerate(args[4:]):
        uc.mem_write(sp + 4 * k, struct.pack("<I", val & 0xFFFFFFFF))
    uc.reg_write(UC_ARM_REG_SP, sp)
    uc.reg_write(UC_ARM_REG_LR, STOP | 1)
    uc.emu_start((MOD_BASE + symbol(name)) | 1, STOP, 0, 20_000_000)
    return uc.reg_read(UC_ARM_REG_R0)


SONY_GPIO_SET_MODE = 0xC0104702        # wifisync_mod.c SONY_GPIO_CMD_SET_MODE
GPIO_MODES = (9, 17)                   # output high, output low (GPIO_MODE_OUT_HIGH, _LOW)
GPIO_FD = 7


def run_package_fn(code: bytes, bss_size: int, name: str, args: list[int], bss_words: dict[int, int],
                   watch_bss: bool = False) -> tuple[int, list[tuple], set[int]]:
    """One of the package's functions run from the .mod's own code bytes (linked at 0, the
    bss right after the code, as Mod Loader v2 maps them): r0, its syscalls and, with
    watch_bss, the bss words it reads. open gives GPIO_FD, ioctl and close 0; the ioctl's
    16 argument bytes are taken as it is made. The stack is filled with 0xAA, so a request
    byte the code did not write shows."""
    from unicorn import UC_HOOK_INTR, UC_HOOK_MEM_READ
    from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R7
    uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
    lo, hi = MOD_BASE + len(code), MOD_BASE + len(code) + bss_size
    uc.mem_map(MOD_BASE, (hi - MOD_BASE + 0xFFF) & ~0xFFF)
    uc.mem_write(MOD_BASE, code)
    for off, word in bss_words.items():
        uc.mem_write(lo + off, struct.pack("<I", word))
    uc.mem_map(0x40800000, 0x100000)
    uc.mem_write(0x40800000, b"\xAA" * 0x100000)
    uc.mem_map(STOP, 0x1000)
    calls: list[tuple] = []
    reads: set[int] = set()

    def on_intr(uc_, _intno, _data):
        nr = uc_.reg_read(UC_ARM_REG_R7)
        r0, r1, r2 = (uc_.reg_read(r) for r in (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2))
        ret = 0
        if nr == 5:
            calls.append(("open", bytes(uc_.mem_read(r0, 32)).split(b"\0")[0].decode(errors="replace"), r1))
            ret = GPIO_FD
        elif nr == 54:
            calls.append(("ioctl", r0, r1, bytes(uc_.mem_read(r2, 16))))
        elif nr == 6:
            calls.append(("close", r0))
        else:
            calls.append(("syscall", nr))
        uc_.reg_write(UC_ARM_REG_R0, ret)

    def on_read(_uc, _access, addr, _size, _value, _data):
        reads.add((addr - lo) & ~3)

    uc.hook_add(UC_HOOK_INTR, on_intr)
    if watch_bss:
        uc.hook_add(UC_HOOK_MEM_READ, on_read, begin=lo, end=hi - 1)
    for reg, val in zip((UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2), args):
        uc.reg_write(reg, val & 0xFFFFFFFF)
    uc.reg_write(UC_ARM_REG_SP, 0x408FF000)
    uc.reg_write(UC_ARM_REG_LR, STOP | 1)
    uc.emu_start((MOD_BASE + symbol(name)) | 1, STOP, 0, 100_000)
    return uc.reg_read(UC_ARM_REG_R0), calls, reads


def check_gpio_requests(vals: list[dict], code: bytes, code_size: int, bss_size: int) -> None:
    """WL_REG_ON as the package drives it: gpio_mode() run from the .mod's code, for the pin of
    every profile (as ON decides it: the two state words WS_STATE->pin_group and pin_bit) and
    both modes. A pin: open("/dev/gpio", O_RDWR), ioctl 0xC0104702 with exactly 00000000
    GG000000 BB000000 <mode>, the group and bit of the profile's JSON file, then close. No pin
    decided (0, 0), a profile whose pin is not known (0xFF, 0xFF) or a value out of range:
    nothing opened, nothing driven, -1."""
    check("gpio_package_bss_follows_code", symbol("__smod_bss") == code_size == len(code),
          f"__smod_bss {symbol('__smod_bss'):#x}, code {code_size:#x}")
    # The state words gpio_mode() reads (the pin decided at ON): with both 0 it returns at once.
    rc, calls, reads = run_package_fn(code, bss_size, "gpio_mode", [GPIO_MODES[0]], {}, watch_bss=True)
    check("gpio_mode_reads_two_state_words", len(reads) == 2 and rc == 0xFFFFFFFF and not calls,
          f"reads {sorted(hex(r) for r in reads)}, rc {rc:#x}, calls {calls}")
    if len(reads) != 2:
        return
    group_off, bit_off = sorted(reads)
    for v in vals:
        group, bit = v["wl_reg"]
        got = []
        for mode in GPIO_MODES:
            rc, calls, _ = run_package_fn(code, bss_size, "gpio_mode", [mode], {group_off: group, bit_off: bit})
            got.append((mode, rc, calls))
        if (group, bit) == (0xFF, 0xFF):
            check(f"gpio_{v['id']}:pin_not_known_nothing_driven",
                  all(rc == 0xFFFFFFFF and not calls for _, rc, calls in got), str(got))
            continue
        want = [(mode, 0, [("open", "/dev/gpio", 2),
                           ("ioctl", GPIO_FD, SONY_GPIO_SET_MODE, struct.pack("<IBxxxBxxxI", 0, group, bit, mode)),
                           ("close", GPIO_FD)]) for mode in GPIO_MODES]
        check(f"gpio_{v['id']}:ioctl_bytes_group_{group}_bit_{bit}", got == want,
              f"{got} != {want}")
    outside = [run_package_fn(code, bss_size, "gpio_mode", [GPIO_MODES[1]], {group_off: g, bit_off: b})[:2]
               for g, b in ((0, 0), (255, 18), (9, 32), (0xFFFFFFFF, 0xFFFFFFFF))]
    check("gpio_no_pin_nothing_driven", all(rc == 0xFFFFFFFF and not calls for rc, calls in outside),
          str(outside))


def relative_reloc_at(lib: bytes, va: int) -> bool:
    """True when the library's dynamic relocations hold an R_ARM_RELATIVE for the word at va."""
    phoff, = struct.unpack_from("<I", lib, 0x1C)
    phentsize, phnum = struct.unpack_from("<HH", lib, 0x2A)
    phdrs = [struct.unpack_from("<8I", lib, phoff + i * phentsize) for i in range(phnum)]

    def off(addr: int) -> int:
        return next(addr - p[2] + p[1] for p in phdrs if p[0] == 1 and p[2] <= addr < p[2] + p[4])

    dyn = {}
    for p in phdrs:
        if p[0] == 2:
            for tag, val in struct.iter_unpack("<II", lib[p[1]:p[1] + (p[4] & ~7)]):
                if tag == 0:
                    break
                dyn.setdefault(tag, val)
    if 17 not in dyn or 18 not in dyn:                  # DT_REL, DT_RELSZ
        return False
    table = off(dyn[17])
    return any(r_off == va and r_info & 0xFF == 23      # R_ARM_RELATIVE
               for r_off, r_info in struct.iter_unpack("<II", lib[table:table + (dyn[18] & ~7)]))


def capture_entry_state(mpr: bytes, site: int, tramp: int | None, rel: list[int], ref_lo: int,
                        site_bytes: bytes | None = None) -> dict:
    """Registers and stack when ConPutWriteStill reaches +0x0E (the call after the 12 replaced
    bytes and "mov r8, r5"), through its own first bytes (tramp None) or through the mod's jump
    and that trampoline; or, with site_bytes, entered with those 12 bytes in place (a step of
    the mod's change of them), until +0x0E or the return to the caller (pc STOP). libmpr.so's two pages are mapped at MPR_BASE as the dynamic linker
    leaves them (the literal word plus the load base when it carries R_ARM_RELATIVE), the mod at
    MOD_BASE with its RLC1 words moved to MPR_BASE. The mod's state (the bss the loader puts
    after the code) is zero, so ws_hook_note() returns at once."""
    from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R12
    from tools.research.wifisync_camera_header import LITERAL_FROM_HOOK
    assert UC_ARM_REG_R12 == UC_ARM_REG_R0 + 12        # r0..r12 are consecutive ids
    uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
    segs = mod_segments()
    page = site & ~0xFFF
    bss = MOD_BASE + symbol("__smod_bss")
    regions = [(MOD_BASE + v, MOD_BASE + v + m) for v, _, m in segs]
    regions += [(bss, bss + struct_bss_bytes()), (MPR_BASE + page, MPR_BASE + page + 0x2000),
                (0x40800000, 0x40900000), (0x40A00000, 0x40A01000)]
    map_pages(uc, regions)
    for v, blob, _ in segs:
        uc.mem_write(MOD_BASE + v, blob)
    for w in rel:                                       # what Mod Loader v2's reloc_apply does
        at = MOD_BASE + (w & 0xFFFFFF)
        word, = struct.unpack("<I", uc.mem_read(at, 4))
        uc.mem_write(at, struct.pack("<I", (word + MPR_BASE - ref_lo) & 0xFFFFFFFF))
    img = bytearray(mpr[page:page + 0x2000])
    lit = site + LITERAL_FROM_HOOK
    raw, = struct.unpack_from("<I", img, lit - page)
    if relative_reloc_at(mpr, lit):
        struct.pack_into("<I", img, lit - page, (raw + MPR_BASE) & 0xFFFFFFFF)
    if tramp is not None:
        img[site - page:site - page + 12] = b"\xdf\xf8\x04\xf0\x00\xbf\x00\xbf" + struct.pack("<I", tramp)
    if site_bytes is not None:
        img[site - page:site - page + 12] = site_bytes
    uc.mem_write(MPR_BASE + page, bytes(img))
    uc.mem_map(STOP, 0x1000)
    for i in range(13):                                 # r0..r12, each its own value
        uc.reg_write(UC_ARM_REG_R0 + i, 0x40A00100 + 0x10 * i)
    uc.reg_write(UC_ARM_REG_SP, 0x408FF000)
    uc.reg_write(UC_ARM_REG_LR, STOP | 1)
    stops = {MPR_BASE + site + 0x0E, STOP}
    uc.hook_add(UC_HOOK_CODE, lambda uc_, addr, size, _: uc_.emu_stop() if addr in stops else None)
    uc.emu_start((MPR_BASE + site) | 1, 0xFFFFFFFF, 0, 1000)
    sp = uc.reg_read(UC_ARM_REG_SP)
    state = {f"r{i}": uc.reg_read(UC_ARM_REG_R0 + i) for i in range(13)}
    state.update(sp=sp, lr=uc.reg_read(UC_ARM_REG_LR), pc=uc.reg_read(UC_ARM_REG_PC),
                 stack=bytes(uc.mem_read(sp, 0x408FF000 - sp)).hex(),
                 literal=(raw + MPR_BASE) & 0xFFFFFFFF if relative_reloc_at(mpr, lit) else raw)
    return state


def im_loads_of(data: bytes) -> list[tuple[int, bytes, int]]:
    phoff, = struct.unpack_from("<I", data, 0x1C)
    phentsize, phnum = struct.unpack_from("<HH", data, 0x2A)
    out = []
    for i in range(phnum):
        p_type, p_off, p_vaddr, _, p_filesz, p_memsz, _, _ = struct.unpack_from("<8I", data, phoff + i * phentsize)
        if p_type == 1:
            out.append((p_vaddr, data[p_off:p_off + p_filesz], p_memsz))
    return out


def mod_ranges_match(im_loads: list[tuple[int, bytes, int]], entry: int) -> int:
    """r0 of the mod's hook_ranges_match(&table[entry].suspend) with im.elf's PT_LOADs mapped."""
    from tools.research.wifisync_camera_header import PROFILE_BYTES, SUSPEND_OFFSET
    sec = MOD_BASE + symbol("ws_camera_profiles") + entry * PROFILE_BYTES + SUSPEND_OFFSET
    return run_mod_fn("hook_ranges_match", [sec], [(v, b) for v, b, _ in im_loads])


def firmware_dirs() -> list[Path]:
    dirs = [Path(p) for p in options("--firmware-dir")]
    dirs += [Path(p) for p in os.environ.get("WIFISYNC_FIRMWARE_DIRS", "").split(os.pathsep) if p]
    if LEGACY_USR.is_dir():
        dirs.append(LEGACY_USR)
    for d in dirs:
        if not d.is_dir():
            check("firmware_dir_given_exists", False, str(d))
    return dirs


def check_profiles_against_firmware(vals: list[dict], rel: list[int], ref_lo: int) -> None:
    """Each camera profile against its firmware files, when given, through the tool and the
    mod's own code in Unicorn. `rel` is the package's RLC1 word list, `ref_lo` libmpr.so's
    reference base."""
    from tools.research.wifisync_camera_header import PROFILE_BYTES
    from tools.wifisync_hook_profile import Image, firmware_files, system_version, verify, verify_camera

    from tools.research.wifisync_camera_header import profile_files
    raw = [json.loads(text) for _, text in profile_files(PROFILE_DIR)]   # the table's order
    by_sha: dict[str, Path] = {}
    versions: dict[str, Path] = {}        # system version -> a version.txt that holds it
    for d in firmware_dirs():
        for name, path in firmware_files(d).items():
            if path is None:
                continue
            if name == "version.txt":
                sv = system_version({"version.txt": path})
                if sv:
                    versions.setdefault(sv, path)
                continue
            by_sha.setdefault(hashlib.sha256(path.read_bytes()).hexdigest(), path)
    for p in [Path(x) for x in options("--im-elf")] + ([Path(os.environ["WIFISYNC_IM_ELF"])]
                                                     if os.environ.get("WIFISYNC_IM_ELF") else []):
        if not p.is_file():
            check("im_elf_given_exists", False, str(p))
        by_sha.setdefault(hashlib.sha256(p.read_bytes()).hexdigest(), p)
    used: set[str] = set()
    table = MOD_BASE + symbol("ws_camera_profiles")
    tr = trampolines(len(vals))
    for n, (prof, v) in enumerate(zip(raw, vals)):
        pid = prof["id"]
        shas = {lib: prof["files"][lib]["sha256"] for lib in ("libmpr.so", "libInfraFsys.so")}
        sec = prof.get("suspend_hook")
        if sec:
            shas["im.elf"] = sec["im_elf"]["sha256"]
        if not shas["libmpr.so"]:
            note(f"profile_{pid}", "no file hash recorded (values pinned from the live capture): "
                 "nothing to check them against here; tools/wifisync_hook_profile.py verify on its firmware")
            continue
        files = {lib: by_sha.get(sha) for lib, sha in shas.items()}
        files["version.txt"] = versions.get(prof["identity"]["system_version"])
        used.update(sha for sha in shas.values() if sha in by_sha)
        if files["libmpr.so"] is None or files["libInfraFsys.so"] is None:
            skip(f"profile_{pid}", "its libmpr.so/libInfraFsys.so are not in any --firmware-dir "
                 "(SHA-256 " + shas["libmpr.so"][:16] + "...)")
        else:
            for name, ok, detail in verify_camera(prof, {**files, "im.elf": files.get("im.elf")}):
                if name.startswith("suspend_") or name == "im.elf_present":
                    continue                      # checked below, with the mod's code
                if name == "version.txt_present":
                    skip(f"profile_{pid}:system_version", "no version.txt with " + prof["identity"]["system_version"]
                         + " in any --firmware-dir (the root file system's /version.txt)")
                    continue
                check(f"profile_{pid}:{name}", ok, detail)
            fsys = files["libInfraFsys.so"].read_bytes()
            mpr = files["libmpr.so"].read_bytes()
            body = int(prof["identity"]["system_version"].split("_", 1)[0])   # equal to the file's (above)
            prints = [len(fsys), int(prof["files"]["libInfraFsys.so"]["fnv1a32_first_4096"], 16),
                      len(mpr), int(prof["files"]["libmpr.so"]["fnv1a32_first_4096"], 16)]
            pick = run_mod_fn("camera_profile_pick", prints + [body], [])
            check(f"profile_{pid}:mod_picks_it_from_its_libraries_and_body", pick == n + 1 and body > 0,
                  f"pick {pick}, body {body}")
            # On another body these libraries pick that body's own profile with the same
            # fingerprints (the ILCE-6100 one for the ILCE-6400 8.2.6.0's), or none.
            bodies = (0, body + 4, 38115 if body != 38115 else 38111)
            twin = {int(r["identity"]["system_version"].split("_", 1)[0]): i + 1
                    for i, r in reversed(list(enumerate(raw)))
                    if [r["files"]["libInfraFsys.so"]["size"], int(r["files"]["libInfraFsys.so"]["fnv1a32_first_4096"], 16),
                        r["files"]["libmpr.so"]["size"], int(r["files"]["libmpr.so"]["fnv1a32_first_4096"], 16)] == prints}
            other = [run_mod_fn("camera_profile_pick", prints + [b], []) for b in bodies]
            check(f"profile_{pid}:mod_refuses_its_libraries_on_another_body",
                  other == [twin.get(b, 0) for b in bodies], f"{other} for bodies {list(bodies)}")
            entry = table + n * PROFILE_BYTES
            tramp = (MOD_BASE + tr[n]["entry"]) | 1

            def code_check(fsys_b: bytes, mpr_b: bytes) -> int:
                return run_mod_fn("camera_code_check", [entry, FSYS_BASE, MPR_BASE, tramp],
                                  [(FSYS_BASE, fsys_b), (MPR_BASE, mpr_b)])

            site = v["capture"][0]
            check(f"profile_{pid}:mod_accepts_its_code", code_check(fsys, mpr) == 0)
            jumped = bytearray(mpr)
            jumped[site:site + 12] = b"\xdf\xf8\x04\xf0\x00\xbf\x00\xbf" + struct.pack("<I", tramp)
            check(f"profile_{pid}:mod_accepts_its_own_jump", code_check(fsys, bytes(jumped)) == 1)
            other = bytearray(jumped)
            other[site + 8] ^= 0x40
            check(f"profile_{pid}:mod_refuses_another_jump", code_check(fsys, bytes(other)) == 3)
            changed = bytearray(mpr)
            changed[site + 5] ^= 0x01
            check(f"profile_{pid}:mod_refuses_a_changed_capture_byte", code_check(fsys, bytes(changed)) == 3)
            refused = []
            for off, length, _h in v["fsys"]:
                f2 = bytearray(fsys)
                f2[off + length - 1] ^= 0x01
                refused.append(code_check(bytes(f2), mpr) == 2)
            check(f"profile_{pid}:mod_refuses_a_changed_byte_in_each_fsys_entry", all(refused), str(refused))
            lit_at = site + 0x10C
            check(f"profile_{pid}:literal_is_the_file_word", struct.unpack_from("<I", mpr, lit_at)[0] == v["literal"])
            native = capture_entry_state(mpr, site, None, rel, ref_lo)
            hooked = capture_entry_state(mpr, site, tramp, rel, ref_lo)
            check(f"profile_{pid}:original_code_loads_the_literal", native["pc"] == MPR_BASE + site + 0x0E
                  and native["r1"] == native["literal"], f"pc {native['pc']:#x} r1 {native['r1']:#x}")
            check(f"profile_{pid}:trampoline_arrives_as_the_original_code", hooked == native,
                  ", ".join(f"{k} {native[k]:#x} != {hooked[k]:#x}" if isinstance(native[k], int)
                            else f"{k} differs" for k in native if native[k] != hooked[k]))
            # Every state of the 12 bytes a thread can enter while the mod changes them (whole
            # aligned words: site_change() in wifisync_mod.c): the original and the jump arrive
            # at +0x0E as the original code does; behind the return stub the call returns to
            # its caller with every register and the stack as they were.
            orig = mpr[site:site + 12]
            jump = b"\xdf\xf8\x04\xf0\x00\xbf\x00\xbf" + struct.pack("<I", tramp)
            stub = struct.pack("<I", 0xBF004770)
            fresh = {f"r{i}": 0x40A00100 + 0x10 * i for i in range(13)}
            results = []
            for name, bytes12 in (("original", orig), ("stub_original_tail", stub + orig[4:]),
                                  ("stub_jump_tail", stub + jump[4:]), ("jump", jump)):
                st = capture_entry_state(mpr, site, None, rel, ref_lo, site_bytes=bytes12)
                if name in ("original", "jump"):
                    ok = st == native
                else:
                    ok = (st["pc"] == STOP and all(st[k] == v for k, v in fresh.items())
                          and st["sp"] == 0x408FF000 and st["stack"] == "")
                results.append((name, ok))
            check(f"profile_{pid}:every_patch_step_is_entered_whole", all(ok for _, ok in results), str(results))
            # And the order matters: the jump's first word over the original +8 (a one-store
            # change, or a core with the jump cached after +8 was restored) does not arrive.
            try:
                mixed = capture_entry_state(mpr, site, None, rel, ref_lo, site_bytes=jump[:4] + orig[4:])
                broken = mixed != native and mixed["pc"] != STOP
            except UcError:
                broken = True
            check(f"profile_{pid}:jump_word_over_the_original_tail_breaks", broken)
        if not sec:
            note(f"profile_{pid}_suspend", "no suspend-hook section")
            continue
        im = files.get("im.elf")
        if im is None:
            skip(f"profile_{pid}_suspend", f"its im.elf (SHA-256 {sec['im_elf']['sha256'][:16]}...) is not in "
                 "any --firmware-dir; pass --firmware-dir or --im-elf (docs/WIFISYNC_PORTING.md)")
            continue
        img = Image.from_file(im)
        for name, ok, detail in verify(sec, img):
            check(f"profile_{pid}_suspend:{name}", ok, detail)
        loads = im_loads_of(img.data)
        picks = [mod_ranges_match(loads, i) if vals[i]["suspend"] else 0 for i in range(len(vals))]
        check(f"profile_{pid}_suspend:mod_accepts_it", picks[n] == 1, str(picks))
        refused = []
        for addr, length, _ in v["suspend"]["ranges"]:
            data = bytearray(img.data)
            off = img.off(addr + length // 2)
            data[off] ^= 0xFF
            refused.append(mod_ranges_match(im_loads_of(bytes(data)), n) == 0)
        check(f"profile_{pid}_suspend:mod_refuses_a_changed_byte_in_each_range", all(refused), str(refused))
    # A firmware folder of another body whose libraries have a profile's fingerprint (the
    # ILCE-6100 8.2.6.0 has the ILCE-6400 8.2.6.0's): the mod does not pick that profile there
    # (its own body's profile, or none).
    from tools.wifisync_hook_profile import body_code_of, library_print
    for d in firmware_dirs():
        f = firmware_files(d)
        sv = system_version(f)
        if not sv or f["libmpr.so"] is None or f["libInfraFsys.so"] is None:
            continue
        lm, lf = library_print(f["libmpr.so"].read_bytes()), library_print(f["libInfraFsys.so"].read_bytes())
        twins = [r["id"] for r in raw
                 if (r["files"]["libmpr.so"]["size"], r["files"]["libmpr.so"]["fnv1a32_first_4096"],
                     r["files"]["libInfraFsys.so"]["size"], r["files"]["libInfraFsys.so"]["fnv1a32_first_4096"])
                 == (lm["size"], lm["fnv1a32_first_4096"], lf["size"], lf["fnv1a32_first_4096"])
                 and r["identity"]["system_version"].split("_", 1)[0] != sv.split("_", 1)[0]]
        if not twins:
            continue
        own = [i + 1 for i, r in enumerate(raw) if body_code_of(r["identity"]["system_version"]) == body_code_of(sv)]
        pick = run_mod_fn("camera_profile_pick", [lf["size"], int(lf["fnv1a32_first_4096"], 16), lm["size"],
                                                  int(lm["fnv1a32_first_4096"], 16), body_code_of(sv)], [])
        check(f"firmware_{sv}:not_taken_for_{twins[0]}", pick == 0 or pick in own, f"pick {pick}")
    for sha, path in by_sha.items():
        if sha in used or path.name != "im.elf":
            continue
        loads = im_loads_of(path.read_bytes())
        picks = [mod_ranges_match(loads, i) if vals[i]["suspend"] else 0 for i in range(len(vals))]
        chosen = [raw[i]["id"] for i, r in enumerate(picks) if r == 1]
        if chosen:
            # The mod tries its own profile's section first (hook_profile_find), and the
            # profile comes from the libraries, which a lone im.elf does not name.
            note(f"im_elf_{sha[:8]}", f"{path}: no profile of its own; sections that fit: {', '.join(chosen)}; "
                 f"the mod uses its own profile's when that one is listed, else {chosen[0]}")
        else:
            skip(f"im_elf_{sha[:8]}:mod_selects_a_section",
                 f"{path}: no section matches, the mod would run without the suspend hook; "
                 "run tools/wifisync_hook_profile.py check on it (docs/WIFISYNC_PORTING.md)")


def main() -> int:
    elf = build_arm_checks()
    verify_mod()
    run_unicorn(elf)
    OUT.mkdir(parents=True, exist_ok=True)
    receipt = {
        "status": "wifisync_unicorn",
        "target": TARGET,
        "checks": CHECKS,
        "skipped": SKIPPED,
        "notes": NOTES,
        "failures": [c for c in CHECKS if not c["pass"]],
        "arm_elf": str(elf),
        "mod": str(BUILD / "WiFiSync.mod"),
    }
    name = "receipt.json" if TARGET in ("multi", "ilce_6400") else f"receipt-{TARGET}.json"
    (OUT / name).write_text(json.dumps(receipt, indent=2), encoding="utf-8")
    failures = receipt["failures"]
    print(f"checks={len(CHECKS)} failures={len(failures)} skipped={len(SKIPPED)}")
    if SKIPPED and not ALLOW_SKIP:
        print("skipped checks fail the run; pass --allow-skip to accept them")
    return 1 if failures or (SKIPPED and not ALLOW_SKIP) else 0


if __name__ == "__main__":
    raise SystemExit(main())
