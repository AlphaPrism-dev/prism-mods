"""Offline Unicorn test of SMOD v2 OpenGateA1.mod (no camera).

Usage: python mods/opengate_a1/test_mod_v2_unicorn.py [BUILD_DIR]
"""
import struct
import sys
from pathlib import Path
from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_HOOK_INTR
from unicorn.arm_const import (
    UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3,
    UC_ARM_REG_R7, UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC,
    UC_ARM_REG_CPSR,
)

BUILD_DIR = Path(sys.argv[1]) if len(sys.argv) > 1 else Path("artifacts/mods/opengate_a1")
mod = (BUILD_DIR / "OpenGateA1.mod").read_bytes()

magic, ver, flags, name, code_sz, fnv, bss_sz, on_off, off_off, hooks_cnt = struct.unpack_from("<III32s6I", mod, 0)
assert magic == 0x444F4D53 and ver == 2 and hooks_cnt == 1, f"bad header: {hex(magic)} v{ver} h={hooks_cnt}"
code = mod[68 + 40 * hooks_cnt : 68 + 40 * hooks_cnt + code_sz]

# Read ELF symbol offsets for tkhd_hook_tramp, stsd_hook_tramp, ml_orig_tkhd, ml_orig_stsd
from elftools.elf.elffile import ELFFile
syms = {}
with (BUILD_DIR / "oga1.elf").open("rb") as f:
    elf = ELFFile(f)
    symtab = elf.get_section_by_name(".symtab")
    for s in symtab.iter_symbols():
        if s.name:
            syms[s.name] = s["st_value"]

MOD_BASE = 0x10000000
VU_BASE  = 0x155E6000
AV_BASE  = 0x20000000  # mock /dev/mem mmap region
STACK_TOP = 0x30010000
STOP_LR  = 0x70000000

import re

def load_av_patches():
    src = Path("mods/opengate_a1/opengate_a1.c").read_text(encoding="utf-8")
    m = re.search(r"AV_PATCHES\[AV_PATCH_COUNT\]\s*=\s*\{(.*?)\};", src, re.S)
    assert m, "AV_PATCHES not found in opengate_a1.c"
    rows = []
    for pa, st, pt in re.findall(r"\{\s*(0x[0-9A-Fa-f]+)u\s*,\s*(\d+)u\s*,\s*(\d+)u\s*\}", m.group(1)):
        rows.append((int(pa, 16), int(st), int(pt)))
    assert len(rows) == 26, f"expected 26 patches, got {len(rows)}"
    return rows

AV_PATCHES = load_av_patches()
AV_PAGE_MAP = {
    0x0376E: 0x1000,
    0x03DF1: 0x0000,
    0x03E36: 0x3000,
    0x03E37: 0x4000,
    0x04543: 0x5000,
    0x04570: 0x6000,
}
VU_CELLS = [0x77D0F0, 0x77D130, 0x77D210, 0x77D250, 0x77D450, 0x77D490, 0x77D570, 0x77D5B0]

uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
uc.mem_map(MOD_BASE, 0x10000)
uc.mem_write(MOD_BASE, code)
uc.mem_map(VU_BASE + 0x77D000, 0x2000)
for off in VU_CELLS:
    uc.mem_write(VU_BASE + off + 0x0C, struct.pack("<I", 0x404E0000))
    uc.mem_write(VU_BASE + off + 0x1C, struct.pack("<I", 0x40768000))

uc.mem_map(AV_BASE, 0x20000)
for pa, st, _ in AV_PATCHES:
    m_off = AV_PAGE_MAP[pa >> 12] + (pa & 0xFFF)
    uc.mem_write(AV_BASE + m_off, struct.pack("<H", st))

uc.mem_map(0x30000000, 0x20000)  # stack + scratch
uc.mem_map(STOP_LR, 0x1000)
uc.mem_map(0x40000000, 0x2000)  # mock orig_tkhd / orig_stsd stubs
MPR_BASE = 0x50000000
for pg in (0x00870000, 0x00A5A000, 0x007C7000, 0x007C9000, 0x008EB000):
    uc.mem_map(MPR_BASE + pg, 0x1000)
uc.mem_write(MPR_BASE + 0x00870266, struct.pack("<I", 0x6370f44f))
for o in (0x007C7FD0, 0x007C9868, 0x008EBC28, 0x00A5A0C4):
    uc.mem_write(MPR_BASE + o, struct.pack("<I", 0x08700f00))

maps_bytes = (
    b"155e6000-15e92000 r-xp 00000000 fc:0f 22532 /usr/lib/viewUnified2.so\n"
    b"50000000-50d00000 r-xp 00000000 fc:0f 22533 /usr/lib/libmpr.so\n"
)
open_fds = {}
next_fd = 10
log_buf = bytearray()

def svc_hook(u, intno, user_data):
    global next_fd
    r7 = u.reg_read(UC_ARM_REG_R7)
    r0 = u.reg_read(UC_ARM_REG_R0)
    r1 = u.reg_read(UC_ARM_REG_R1)
    r2 = u.reg_read(UC_ARM_REG_R2)
    r5 = u.reg_read(0x47)  # UC_ARM_REG_R5
    if r7 == 5:  # open
        bs = bytearray()
        for i in range(128):
            c = u.mem_read(r0 + i, 1)[0]
            if c == 0: break
            bs.append(c)
        path = bs.decode("latin1")
        fd = next_fd; next_fd += 1
        open_fds[fd] = [path, 0]
        u.reg_write(UC_ARM_REG_R0, fd)
    elif r7 == 3:  # read
        info = open_fds[r0]
        if info[0] == "/proc/self/maps":
            chunk = maps_bytes[info[1]:info[1] + r2]
            u.mem_write(r1, chunk)
            info[1] += len(chunk)
            u.reg_write(UC_ARM_REG_R0, len(chunk))
        else:
            u.reg_write(UC_ARM_REG_R0, 0)
    elif r7 == 4:  # write
        if r0 in open_fds and "opengate_a1.log" in open_fds[r0][0]:
            log_buf.extend(u.mem_read(r1, r2))
        u.reg_write(UC_ARM_REG_R0, r2)
    elif r7 == 6:  # close
        u.reg_write(UC_ARM_REG_R0, 0)
    elif r7 == 192:  # mmap2 (r5 = pgoffset)
        pgoff = u.reg_read(UC_ARM_REG_R5 if False else 71)  # R5=71? let's use enum
        u.reg_write(UC_ARM_REG_R0, AV_BASE + (0x0000 if pgoff == 0x03E19 else 0x1000))
    elif r7 == 91 or r7 == 125:  # munmap / mprotect
        u.reg_write(UC_ARM_REG_R0, 0)

from unicorn.arm_const import UC_ARM_REG_R5
def svc_hook2(u, intno, user_data):
    global next_fd
    r7 = u.reg_read(UC_ARM_REG_R7)
    r0 = u.reg_read(UC_ARM_REG_R0)
    r1 = u.reg_read(UC_ARM_REG_R1)
    r2 = u.reg_read(UC_ARM_REG_R2)
    if r7 == 5:
        bs = bytearray()
        for i in range(128):
            c = u.mem_read(r0 + i, 1)[0]
            if c == 0: break
            bs.append(c)
        fd = next_fd; next_fd += 1
        open_fds[fd] = [bs.decode("latin1"), 0]
        u.reg_write(UC_ARM_REG_R0, fd)
    elif r7 == 3:
        info = open_fds[r0]
        chunk = maps_bytes[info[1]:info[1] + r2] if info[0] == "/proc/self/maps" else b""
        if chunk: u.mem_write(r1, chunk)
        info[1] += len(chunk)
        u.reg_write(UC_ARM_REG_R0, len(chunk))
    elif r7 == 4:
        if r0 in open_fds and "opengate_a1.log" in open_fds[r0][0]:
            log_buf.extend(u.mem_read(r1, r2))
        u.reg_write(UC_ARM_REG_R0, r2)
    elif r7 == 6:
        u.reg_write(UC_ARM_REG_R0, 0)
    elif r7 == 192:
        pgoff = u.reg_read(UC_ARM_REG_R5)
        u.reg_write(UC_ARM_REG_R0, AV_BASE + AV_PAGE_MAP[pgoff])
    elif r7 in (91, 125, 0x0f0002):
        u.reg_write(UC_ARM_REG_R0, 0)

uc.hook_add(UC_HOOK_INTR, svc_hook2)

def call_thumb(addr, r0=0, r1=0, r2=0, r3=0):
    uc.reg_write(UC_ARM_REG_CPSR, 0x33)
    uc.reg_write(UC_ARM_REG_SP, STACK_TOP)
    uc.reg_write(UC_ARM_REG_LR, STOP_LR)
    uc.reg_write(UC_ARM_REG_R0, r0)
    uc.reg_write(UC_ARM_REG_R1, r1)
    uc.reg_write(UC_ARM_REG_R2, r2)
    uc.reg_write(UC_ARM_REG_R3, r3)
    uc.emu_start((addr | 1), STOP_LR)
    return uc.reg_read(UC_ARM_REG_R0)

# 1. Test oga1_on
call_thumb(MOD_BASE + on_off)
for pa, _, pt in AV_PATCHES:
    m_off = AV_PAGE_MAP[pa >> 12] + (pa & 0xFFF)
    got = struct.unpack("<H", uc.mem_read(AV_BASE + m_off, 2))[0]
    assert got == pt, f"ON av {hex(pa)}: {got} != {pt}"
for off in VU_CELLS:
    assert struct.unpack("<I", uc.mem_read(VU_BASE + off + 0x0C, 4))[0] == 0x403A0000
    assert struct.unpack("<I", uc.mem_read(VU_BASE + off + 0x1C, 4))[0] == 0x407AC000
assert struct.unpack("<I", uc.mem_read(MPR_BASE + 0x00870266, 4))[0] == 0x43a8f640

# 2. Test oga1_off
call_thumb(MOD_BASE + off_off)
for pa, st, _ in AV_PATCHES:
    m_off = AV_PAGE_MAP[pa >> 12] + (pa & 0xFFF)
    got = struct.unpack("<H", uc.mem_read(AV_BASE + m_off, 2))[0]
    assert got == st, f"OFF av {hex(pa)}: {got} != {st}"
for off in VU_CELLS:
    assert struct.unpack("<I", uc.mem_read(VU_BASE + off + 0x0C, 4))[0] == 0x404E0000
    assert struct.unpack("<I", uc.mem_read(VU_BASE + off + 0x1C, 4))[0] == 0x40768000
assert struct.unpack("<I", uc.mem_read(MPR_BASE + 0x00870266, 4))[0] == 0x6370f44f

# 3. Test 5-arg XAVC size hook (ml_orig_tkhd reads arg5 [sp,#0], writes 13 to *out_ptr, returns 0)
# Thumb: ldr r0, [sp, #0]; movs r1, #13; str r1, [r0, #0]; movs r0, #0; bx lr
# 00 98 0d 21 01 60 00 20 70 47
uc.mem_write(MOD_BASE + (syms["ml_orig_tkhd"] & ~1), bytes.fromhex("00980d21016000207047"))
out_id_ptr = 0x30002000
uc.mem_write(out_id_ptr, struct.pack("<I", 0xFFFFFFFF))
uc.mem_write(STACK_TOP, struct.pack("<I", out_id_ptr))
ret_t = call_thumb(MOD_BASE + syms["tkhd_hook_tramp"], 0x1234, 3840, 2160, 5)
assert ret_t == 0
assert struct.unpack("<I", uc.mem_read(out_id_ptr, 4))[0] == 13

log_text = log_buf.decode("latin1")
lines = log_text.strip().splitlines()
assert "HOOK t kind=00000005 w=00000f00 h=0870000d r=00000000" in lines, lines
assert not any(line.startswith("DIAG") for line in lines), lines

# 4. A site holding neither the stock nor the patched value yields MIXED counts and a DIAG line.
bad_pa = AV_PATCHES[5][0]
bad_off = AV_PAGE_MAP[bad_pa >> 12] + (bad_pa & 0xFFF)
uc.mem_write(AV_BASE + bad_off, struct.pack("<H", 0xBEEF))
log_buf.clear()
call_thumb(MOD_BASE + on_off)
on_lines = log_buf.decode("latin1").strip().splitlines()
assert on_lines[0] == "DIAG x i=0005 v=beef", on_lines
assert on_lines[-1].startswith("ON av=w0019,a0000,x0001 vu=wwwwwwwwwwwwwwww mpr=w ok="), on_lines
log_buf.clear()
call_thumb(MOD_BASE + off_off)
off_lines = log_buf.decode("latin1").strip().splitlines()
assert off_lines[0] == "DIAG x i=0005 v=beef", off_lines
assert struct.unpack("<H", uc.mem_read(AV_BASE + bad_off, 2))[0] == 0xBEEF  # foreign value untouched

print(log_text.strip())
print("\n".join(on_lines))
print(f"UNICORN OPENGATE_A1 PASS ({len(code)} B, hooks=1)")
