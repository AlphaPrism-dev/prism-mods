"""Offline Unicorn test for ModTagger.mod (SMOD v2 + RLC1 relocation, no camera)."""
import struct
import sys
from pathlib import Path

import unicorn as uc
from unicorn import arm_const as A

B = Path(sys.argv[1])
blob = (B / "ModTagger.mod").read_bytes()
magic, ver, flags, name, code_size, fnv, bss, on_off, off_off, nhooks = struct.unpack_from("<III32s6I", blob)
assert magic == 0x444F4D53 and ver == 2 and name.rstrip(b"\0") == b"Mod Tagger"
assert flags & 4 and nhooks == 1

off = 68 + nhooks * 40
code = bytearray(blob[off:off + code_size])
reloc = blob[off + code_size:]
rmagic, nlib, nrel = struct.unpack_from("<IHH", reloc)
assert rmagic == 0x31434C52

# Apply RLC1 relocation with synthetic biases for libObj.so and libtestcmd.so
LIBOBJ_BIAS = 0x00100000
TESTCMD_BIAS = 0x00200000
libs = []
rpos = 8
for _ in range(nlib):
    lo, hi, lname = struct.unpack_from("<II24s", reloc, rpos)
    libs.append(lname.split(b"\0")[0].decode())
    rpos += 32
for _ in range(nrel):
    entry = struct.unpack_from("<I", reloc, rpos)[0]
    rpos += 4
    w_off = entry & 0x00FFFFFF
    lib_idx = entry >> 24
    bias = LIBOBJ_BIAS if libs[lib_idx] == "libObj.so" else TESTCMD_BIAS
    val = struct.unpack_from("<I", code, w_off)[0]
    struct.pack_into("<I", code, w_off, (val + bias) & 0xFFFFFFFF)

# Hook entry offset from the first hook template
hook_rec = blob[68:68 + 40]
target, plen, fixup = struct.unpack_from("<IBB", hook_rec)
tmpl = hook_rec[20:20 + plen]
hook_entry_off = struct.unpack_from("<I", tmpl, fixup)[0]

BASE = 0x40000000
STOP = 0x41000000
RESUME_ADDR = 0x066b9460 + LIBOBJ_BIAS
SHIM_SLOT = 0x05662800 + TESTCMD_BIAS
SHIM_ADDR = 0x42000000
CTX_ADDR = 0x42001000

m = uc.Uc(uc.UC_ARCH_ARM, uc.UC_MODE_THUMB)
m.mem_map(BASE, ((len(code) + bss + 0x1000) + 0xFFF) & ~0xFFF)
m.mem_write(BASE, bytes(code))
m.mem_map(STOP, 0x1000)
m.mem_map(RESUME_ADDR & ~0xFFF, 0x2000)
# At RESUME_ADDR, return cleanly from tagger_orig_set_tags (pop {r4-r8, pc} after undoing sub sp,#16)
# Thumb: add sp, #16 (0x04b0); pop.w {r4,r5,r6,r7,r8,pc} (0xbde8f081 -> e8bd 81f0)
# Actually simpler: hook RESUME_ADDR with UC_HOOK_CODE to capture registers and return 0!
m.mem_map((SHIM_SLOT & ~0xFFF), 0x2000)
m.mem_write(SHIM_SLOT, struct.pack("<I", SHIM_ADDR))
m.mem_map(SHIM_ADDR, 0x2000)
# ShimState: magic=M2SH (0x4853324d), core_fnv, core_base, core_loads, ctx=CTX_ADDR
m.mem_write(SHIM_ADDR, struct.pack("<5I", 0x4853324D, 0, 0, 1, CTX_ADDR))
# TCtx: magic=2CTX (0x58544332), version=3, mod_count=3
m.mem_write(CTX_ADDR, struct.pack("<3I", 0x58544332, 3, 3))
# mods[] offset in TCtx: header(32) + vtable(288) + root_children(32) + tab_node(40) + pages(120) + items(640) + opts(80) + ptrs(84) = 1316?
# Let's compute exact offset:
# 8*4 (32) + 72*4 (288) + 8*4 (32) + 40 + 3*40 (120) + 16*40 (640) + 2*40 (80) + 3*4 (12) + 16*4 (64) + 2*4 (8) = 1316
MODS_OFF = 1316
MOD_SZ = 500  # 32+80+24+4 + 8 + 20 + 8*40 = 168 + 320 = 488
for idx, (mname, enabled) in enumerate([(b"Mod Tagger", 1), (b"Arrivederci", 1), (b"FilmTexture", 1)]):
    base_m = CTX_ADDR + MODS_OFF + idx * MOD_SZ
    m.mem_write(base_m, mname.ljust(32, b"\0"))
    m.mem_write(base_m + 140 + 1, bytes([enabled]))

m.mem_map(0x20000000, 0x10000)

artist_file = b""
captured = []

def hook_resume(mu, addr, size, user):
    r0 = mu.reg_read(A.UC_ARM_REG_R0)
    r1 = mu.reg_read(A.UC_ARM_REG_R1)
    r2 = mu.reg_read(A.UC_ARM_REG_R2)
    r3 = mu.reg_read(A.UC_ARM_REG_R3)
    sp = mu.reg_read(A.UC_ARM_REG_SP)
    # Note: trampoline pushed 6 regs (24 bytes) + sub sp,#16 (16 bytes) = 40 bytes before jumping to RESUME_ADDR
    copy_ptr = struct.unpack("<I", mu.mem_read(sp + 40, 4))[0]
    a_str = None
    c_str = None
    if r1 and r2:
        ap, asz = struct.unpack("<II", mu.mem_read(r2, 8))
        a_str = bytes(mu.mem_read(ap, asz)).rstrip(b"\0").decode()
    if r3 and copy_ptr:
        cp, csz = struct.unpack("<II", mu.mem_read(copy_ptr, 8))
        c_str = bytes(mu.mem_read(cp, csz)).rstrip(b"\0").decode()
    captured.append((r0, r1, a_str, r3, c_str))
    # Simulate return 0 from SetArtistAndCopyRightTags
    lr = struct.unpack("<I", mu.mem_read(sp + 36, 4))[0]
    mu.reg_write(A.UC_ARM_REG_SP, sp + 40)
    mu.reg_write(A.UC_ARM_REG_R0, 0)
    mu.reg_write(A.UC_ARM_REG_PC, lr)

m.hook_add(uc.UC_HOOK_CODE, hook_resume, begin=RESUME_ADDR, end=RESUME_ADDR + 2)

def intr(mu, _n, _):
    nr = mu.reg_read(A.UC_ARM_REG_R7)
    r0 = mu.reg_read(A.UC_ARM_REG_R0)
    r1 = mu.reg_read(A.UC_ARM_REG_R1)
    r2 = mu.reg_read(A.UC_ARM_REG_R2)
    ret = -2
    if nr == 5:
        path = bytes(mu.mem_read(r0, 80)).split(b"\0")[0]
        ret = 7 if (path == b"/tmp_bt/mods/exif_artist" and artist_file) else -2
    elif nr == 3 and r0 == 7:
        n = min(r2, len(artist_file))
        mu.mem_write(r1, artist_file[:n])
        ret = n
    elif nr == 6:
        ret = 0
    mu.reg_write(A.UC_ARM_REG_R0, ret & 0xFFFFFFFF)

m.hook_add(uc.UC_HOOK_INTR, intr)

def call(fn, r0=0, r1=0, r2=0, r3=0, arg4=0):
    sp = 0x20008000
    m.mem_write(sp, struct.pack("<I", arg4))
    m.reg_write(A.UC_ARM_REG_SP, sp)
    m.reg_write(A.UC_ARM_REG_R0, r0)
    m.reg_write(A.UC_ARM_REG_R1, r1)
    m.reg_write(A.UC_ARM_REG_R2, r2)
    m.reg_write(A.UC_ARM_REG_R3, r3)
    m.reg_write(A.UC_ARM_REG_LR, STOP | 1)
    m.emu_start(fn | 1, STOP)

# 1. Sony calls SetArtistAndCopyRightTags(this=0x12345678, 0, 0, 0, 0)
call(BASE + hook_entry_off, 0x12345678, 0, 0, 0, 0)
assert captured[-1] == (0x12345678, 0, None, 1, "Arrivederci,FilmTexture"), captured[-1]

# 2. FilmSimLive writes "Velvia" and triggers synthetic refresh (this=0)
artist_file = b"Velvia"
call(BASE + hook_entry_off, 0, 0, 0, 0, 0)
assert captured[-1] == (0x12345678, 1, "Velvia", 1, "Arrivederci,FilmTexture"), captured[-1]

# 3. ModTagger OFF clears both tags
call(BASE + off_off, 0)
assert captured[-1] == (0x12345678, 0, None, 0, None), captured[-1]

print("PASS: ModTagger.mod Unicorn test (3/3 assertions)")
