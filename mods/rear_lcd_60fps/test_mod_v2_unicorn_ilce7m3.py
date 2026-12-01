"""Offline Unicorn check of the ILCE-7M3 4.04 RearLcd60fps.mod (TARGET_ILCE7M3, E0808) against the real 4.04
libbackup.so (private firmware input, not in Git; the check is skipped when it is absent).

Usage: python mods/rear_lcd_60fps/test_mod_v2_unicorn_ilce7m3.py MOD_FILE [LIBBACKUP]

The library is mapped at its im.elf reference base (0x040b4000) and at a shifted base; the
SMOD v2 file is parsed, relocated (RLC1 table) and hooked the way core.c does it; Backup_read's IPC call
(PLT 0xda8, backup_sync_msg) is replaced by an ARM 'svc #0x5a; bx lr' stub served from a BK4 table."""
import struct, sys
import unicorn as uc
from unicorn import arm_const as A
from elftools.elf.elffile import ELFFile

MOD = open(sys.argv[1], 'rb').read()
from pathlib import Path
LIB = Path(sys.argv[2]) if len(sys.argv) > 2 else (Path(__file__).resolve().parents[2] / 'firmware/extracted_a7iii_v4.04/'
       'firmware.tar_unpacked/0700_part_image/dev/nflasha15_unpacked/lib/libbackup.so')
if not LIB.exists():
    print(f'SKIP: {LIB} not present (private 4.04 input)')
    sys.exit(0)
REF_LO = 0x040B4000
TABLE = {0x01071489: 0x02, 0x0107148A: 0x01, 0x01070C8A: 0x00, 0x0107147D: 0x01, 0x01071487: 0x02}

def fnv(b):
    h = 2166136261
    for c in b: h = ((h ^ c) * 16777619) & 0xffffffff
    return h

magic, ver, flags, name, csz, cfnv, bss, on_off, off_off, nh = struct.unpack_from('<III32s6I', MOD)
assert ver == 2 and nh == 1, (ver, nh)
hooks = [struct.unpack_from('<IBB2x16s16s', MOD, 68 + 40 * i) for i in range(nh)]
code = MOD[68 + 40 * nh:68 + 40 * nh + csz]
assert fnv(code) == cfnv
rt = 68 + 40 * nh + csz
rmagic, nlib, nrel = struct.unpack_from('<IHH', MOD, rt)
libs = [struct.unpack_from('<II24s', MOD, rt + 8 + 32 * i) for i in range(nlib)]
rels = struct.unpack_from(f'<{nrel}I', MOD, rt + 8 + 32 * nlib)
print('mod', name.rstrip(b'\0').decode(), 'code', csz, 'bss', bss, 'hook', hex(hooks[0][0]), 'libs',
      [(hex(a), hex(b), n.rstrip(b'\0').decode()) for a, b, n in libs], 'rels', [hex(r) for r in rels])
target, size, fix, orig, tmpl = hooks[0]
orig, tmpl = orig[:size], tmpl[:size]

def run(live_lo):
    bias = live_lo - REF_LO
    mu = uc.Uc(uc.UC_ARCH_ARM, uc.UC_MODE_THUMB)
    f = ELFFile(open(LIB, 'rb')); raw = open(LIB, 'rb').read()
    mu.mem_map(live_lo, 0x10000)
    for s in f.iter_segments():
        if s['p_type'] == 'PT_LOAD':
            mu.mem_write(live_lo + s['p_vaddr'], raw[s['p_offset']:s['p_offset'] + s['p_filesz']])
    mu.mem_write(live_lo + 0xda8, struct.pack('<II', 0xef00005a, 0xe12fff1e))   # svc #0x5a ; bx lr (ARM)
    MB, ST, RET, BUF = 0x30000000, 0x70000000, 0x60000000, 0x50000000
    for a in (MB, ST - 0x10000, RET, BUF): mu.mem_map(a, 0x10000)
    img = bytearray(code)
    for r in rels:
        off, li = r & 0xffffff, r >> 24
        w = struct.unpack_from('<I', img, off)[0] + (live_lo - libs[li][0])
        struct.pack_into('<I', img, off, w)
    mu.mem_write(MB, bytes(img))           # bss (zero) follows the code
    state = {'log': []}
    def intr(mu, n, _):
        pc = mu.reg_read(A.UC_ARM_REG_PC)
        r7 = mu.reg_read(A.UC_ARM_REG_R7); r0, r1, r2 = (mu.reg_read(x) for x in (A.UC_ARM_REG_R0, A.UC_ARM_REG_R1, A.UC_ARM_REG_R2))
        insn = struct.unpack('<I', mu.mem_read(pc - 4, 4))[0]
        if insn == 0xef00005a:             # backup_sync_msg(&ret, 0x3e014d, 3, 2) with [sp]=id [sp+4]=buf
            sp = mu.reg_read(A.UC_ARM_REG_SP)
            bid, buf = struct.unpack('<II', mu.mem_read(sp, 8))
            assert r1 == 0x3e014d and r2 == 3, (hex(r1), r2)   # r2 = -1 + 4
            if state.get('fail'):
                return                     # leave ret = -1, buffer untouched
            mu.mem_write(buf, bytes([TABLE.get(bid, 0xEE)]))
            mu.mem_write(r0, struct.pack('<i', 0))
        elif r7 == 5: mu.reg_write(A.UC_ARM_REG_R0, 9)
        elif r7 == 4: state['log'].append(bytes(mu.mem_read(r1, r2)).decode()); mu.reg_write(A.UC_ARM_REG_R0, r2)
        elif r7 == 6: mu.reg_write(A.UC_ARM_REG_R0, 0)
        else: raise RuntimeError(f'unexpected svc r7={r7} at {pc:#x}')
    mu.hook_add(uc.UC_HOOK_INTR, intr)
    def call(fn, *args):
        for reg, v in zip((A.UC_ARM_REG_R0, A.UC_ARM_REG_R1), args): mu.reg_write(reg, v)
        mu.reg_write(A.UC_ARM_REG_SP, ST - 0x200); mu.reg_write(A.UC_ARM_REG_LR, RET | 1)
        mu.emu_start(fn | 1, RET, count=20000)
        return mu.reg_read(A.UC_ARM_REG_R0)
    def bread(bid):
        mu.mem_write(BUF, b'\x77')
        rc = call(live_lo + 0x1204, bid, BUF)
        return rc, mu.mem_read(BUF, 1)[0]
    live_t = target + bias
    assert bytes(mu.mem_read(live_t, size)) == orig, 'live prologue differs from the mod preimage'
    assert bread(0x01071489) == (0, 2)                                 # stock before ON
    # ON: core applies the hook (fixup = load base + entry), then on()
    t = bytearray(tmpl); e = struct.unpack_from('<I', t, fix)[0]; struct.pack_into('<I', t, fix, MB + e)
    mu.mem_write(live_t, bytes(t)); mu.ctl_remove_cache(live_t & ~0xfff, (live_t & ~0xfff) + 0x1000)
    call(MB + on_off)
    r_on = [bread(i) for i in (0x01071489, 0x0107148A, 0x01070C8A, 0x01071487, 0x0107147D)]
    state['fail'] = True; r_fail = bread(0x01071489); state['fail'] = False
    call(MB + off_off)
    mu.mem_write(live_t, orig); mu.ctl_remove_cache(live_t & ~0xfff, (live_t & ~0xfff) + 0x1000)   # core hooks_revert
    r_off = bread(0x01071489)
    st = struct.unpack('<9I', mu.mem_read(MB + csz, 36))
    return r_on, r_fail, r_off, st, state['log']

for lo in (REF_LO, REF_LO + 0x00A73000):
    r_on, r_fail, r_off, st, log = run(lo)
    print(f'base {lo:#x}: ON {r_on} fail {r_fail} OFF {r_off}')
    print('  state enabled,ovr,hits,apply,dev,adp,orig,seq,all =', st)
    print('  log', [l.strip() for l in log])
    assert r_on == [(0, 1), (0, 1), (0, 0), (0, 2), (0, 1)], r_on    # only 0x01071489 changes (2 -> 1)
    assert r_fail == (-1 & 0xffffffff, 0x77), r_fail                   # failed read: buffer untouched
    assert r_off == (0, 2)
    assert all(len(l) <= 160 for l in log), [len(l) for l in log]   # write_log buffer (4.04 build: 160 B)
    assert st[0] == 0 and st[1] == 1 and st[2] == 1 and st[3] == 0 and st[6] == 2 and st[8] == 6, st
print('OK')
