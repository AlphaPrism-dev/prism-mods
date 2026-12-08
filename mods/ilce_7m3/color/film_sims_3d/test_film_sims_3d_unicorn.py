#!/usr/bin/env python3
"""Dual-side Unicorn ARMv7 end-to-end test: FilmSims3D.mod + A7 III 4.04 LIRO 3D LUT hook."""
import pathlib
import struct

def banner_ok(n):
    """a7_banner.h card: 460x74 minus the transparent rounded-corner pixels."""
    return 460 * 74 - 4 * 12 * 12 < n <= 460 * 74
from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_HOOK_INTR, UC_HOOK_CODE
from unicorn import arm_const as ac
from unicorn.arm_const import (
    UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3, UC_ARM_REG_R4, UC_ARM_REG_R5,
    UC_ARM_REG_R7, UC_ARM_REG_SP, UC_ARM_REG_LR,
)

MOD_PATH = pathlib.Path(
    __import__("os").environ.get("MOD_PATH", "FilmSims3D.mod")
)

MOD_BASE  = 0x50000000
STACK_TOP = 0x50400000
OSD_A_VA  = 0x51000000
OSD_B_VA  = 0x51100000
OSD_SIZE  = 0x00096000
LR_SENT   = 0x503ff000

# A7 III 4.04 av-cam RTOS VMA = PA + 0x60000000
PA_BASE   = 0x04720000
PA_SIZE   = 0x001E0000  # covers 0x04720000..0x04900000 (VTable A/B, EC_DIR, SHM, CODE, page-map survey range)
VA_OFF    = 0x60000000

def main():
    raw = MOD_PATH.read_bytes()
    magic, ver, flags, name, csz, fnv, bss, on_off, off_off, nh = struct.unpack_from("<III32sIIIIII", raw, 0)
    assert magic == 0x444f4d53 and ver == 2
    assert (flags & 4) and (flags & 16)
    assert name.split(b"\x00")[0] == b"Film Sims 3D"
    code = bytearray(raw[68 + nh * 40 : 68 + nh * 40 + csz])

    mu = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
    mu.mem_map(MOD_BASE, 0x100000)
    mu.mem_map(STACK_TOP - 0x10000, 0x10000)
    mu.mem_map(OSD_A_VA, 0x100000)
    mu.mem_map(OSD_B_VA, 0x100000)
    # Map A7 III physical RAM window directly at PA (for /dev/mem mmap) AND at VA (for LIRO execution)
    mu.mem_map(PA_BASE, PA_SIZE)
    mu.mem_map(PA_BASE + VA_OFF, PA_SIZE)
    # Mock stock av-cam functions & coord_out/param2
    mu.mem_map(0x63b00000, 0x300000)
    mu.mem_map(0x65000000, 0x10000)
    mu.mem_map(0x05000000, 0x10000)   # PA view of the mock coord (read by the OFF diagnostics)

    mu.mem_write(MOD_BASE, bytes(code))

    # Populate stock A7 III 4.04 VTable A, VTable B, EC_DIR in PA
    mu.mem_write(0x04725618, struct.pack("<8I",
        0x63b0d455, 0x63d99b3d, 0x63d99b07, 0x63d99ae9,
        0x63d99bbb, 0x63d99a97, 0x63d99a1f, 0x63d999fd))
    mu.mem_write(0x04725638, struct.pack("<24I",
        0x63d9a40f, 0x63d9a3a3, 0x63d9a34f, 0x63d9a2fb,
        0x63d9a293, 0x63d9a293, 0x63b0d9dd, 0x63d9a293,
        0x63d9a26d, 0x63d9a26d, 0x63b0da15, 0x63d9a1ad,
        0x63ae1065, 0x63d91c29, 0x63d91c39, 0x63d91c3b,
        0x63d9a22d, 0x63d9a211, 0x63b0da15, 0x63d9a2fb,
        0x63d9a175, 0x63d9a293, 0x63d9a177, 0x00000000))
    mu.mem_write(0x047293a0, struct.pack("<2I", 0x63e7f708, 0x63e84dfc))
    # Put Thumb `bx lr` at stock live_0 (0x63d9a34e)
    mu.mem_write(0x63d9a34e, b"\x70\x47")

    maps_bytes = (
        f"{OSD_A_VA:08x}-{OSD_A_VA+OSD_SIZE:08x} rw-s 22a80000 00:0f 0 /dev/mem\n"
        f"{OSD_B_VA:08x}-{OSD_B_VA+OSD_SIZE:08x} rw-s 22b16000 00:0f 0 /dev/mem\n"
    ).encode()
    maps_pos = [0]
    LOGW = []      # bytes written to /tmp_bt/mods/film_sims_3d.log
    MMAPS = []     # (pa, prot) of every /dev/mem mmap2

    def on_svc(uc, intno, user_data):
        nr = uc.reg_read(UC_ARM_REG_R7)
        if nr == 5:  # open
            p = uc.mem_read(uc.reg_read(UC_ARM_REG_R0), 64).split(b"\x00")[0].decode()
            if p == "/proc/self/maps":
                maps_pos[0] = 0
                uc.reg_write(UC_ARM_REG_R0, 10)
            elif p == "/dev/mem":
                uc.reg_write(UC_ARM_REG_R0, 20)
            else:
                uc.reg_write(UC_ARM_REG_R0, 30)
        elif nr == 3:  # read
            fd = uc.reg_read(UC_ARM_REG_R0)
            buf = uc.reg_read(UC_ARM_REG_R1)
            cnt = uc.reg_read(UC_ARM_REG_R2)
            if fd == 10:
                chunk = maps_bytes[maps_pos[0] : maps_pos[0] + cnt]
                maps_pos[0] += len(chunk)
                uc.mem_write(buf, chunk)
                uc.reg_write(UC_ARM_REG_R0, len(chunk))
            else:
                uc.reg_write(UC_ARM_REG_R0, 0)
        elif nr == 192:  # mmap2
            pgoff = uc.reg_read(UC_ARM_REG_R5)
            pa = pgoff << 12
            MMAPS.append((pa, uc.reg_read(UC_ARM_REG_R2)))
            uc.reg_write(UC_ARM_REG_R0, pa)
        elif nr in (4, 6, 91):  # write, close, munmap
            if nr == 4 and uc.reg_read(UC_ARM_REG_R0) == 30:
                LOGW.append(bytes(uc.mem_read(uc.reg_read(UC_ARM_REG_R1), uc.reg_read(UC_ARM_REG_R2))))
            uc.reg_write(UC_ARM_REG_R0, uc.reg_read(UC_ARM_REG_R2) if nr == 4 else 0)
        else:
            uc.reg_write(UC_ARM_REG_R0, 0)


    # Syscalls of the banner keeper: clone (120), anonymous mmap2 (192, fd=-1), sigprocmask (175),
    # nanosleep (162). clone() returns a fake tid; the test runs the keeper body itself (step K).
    KSTACK = 0x66000000
    mu.mem_map(KSTACK, 0x10000)
    kev = {"clone": [], "sleep": 0, "sigmask": [], "on_sleep": None}

    OSD_GONE = set()          # OSD VAs the "camera" has unmapped (movie round trip)
    OSD_EXTRA = []            # OSD VAs it mapped instead

    def keeper_svc(uc):
        nr = uc.reg_read(UC_ARM_REG_R7)
        if nr == 144:  # msync: 0 if the whole range is a live OSD map, else -ENOMEM
            lo, ln = uc.reg_read(UC_ARM_REG_R0), uc.reg_read(UC_ARM_REG_R1)
            ok = any(b not in OSD_GONE and b <= lo and lo + ln <= b + 0x100000
                     for b in [OSD_A_VA, OSD_B_VA] + OSD_EXTRA)
            uc.reg_write(UC_ARM_REG_R0, 0 if ok else (-12) & 0xffffffff)
            return True
        if nr == 120:
            kev["clone"].append((uc.reg_read(UC_ARM_REG_R0), uc.reg_read(UC_ARM_REG_R1), uc.reg_read(UC_ARM_REG_R4)))
            uc.reg_write(UC_ARM_REG_R0, 4242)
            return True
        if nr == 192 and uc.reg_read(UC_ARM_REG_R4) == 0xFFFFFFFF:
            uc.reg_write(UC_ARM_REG_R0, KSTACK)
            return True
        if nr == 175:
            kev["sigmask"].append((uc.reg_read(UC_ARM_REG_R0), bytes(uc.mem_read(uc.reg_read(UC_ARM_REG_R1), 8)),
                                   uc.reg_read(UC_ARM_REG_R3)))
            uc.reg_write(UC_ARM_REG_R0, 0)
            return True
        if nr == 162:
            kev["sleep"] += 1
            if kev["on_sleep"]:
                kev["on_sleep"]()
            uc.reg_write(UC_ARM_REG_R0, 0)
            return True
        return False

    mu.hook_add(UC_HOOK_INTR, lambda uc, i, u: keeper_svc(uc) or on_svc(uc, i, u))

    def sync_pa_to_va():
        mu.mem_write(PA_BASE + VA_OFF, bytes(mu.mem_read(PA_BASE, PA_SIZE)))

    def sync_va_to_pa():
        mu.mem_write(PA_BASE, bytes(mu.mem_read(PA_BASE + VA_OFF, PA_SIZE)))

    def call_thumb(entry, r0=0, r1=0, r2=0):
        mu.reg_write(UC_ARM_REG_SP, STACK_TOP)
        mu.reg_write(UC_ARM_REG_LR, LR_SENT | 1)
        mu.reg_write(UC_ARM_REG_R0, r0)
        mu.reg_write(UC_ARM_REG_R1, r1)
        mu.reg_write(UC_ARM_REG_R2, r2)
        mu.emu_start(entry | 1, LR_SENT)

    STOCK_PA = {a: bytes(mu.mem_read(a, n)) for a, n in ((0x04725618, 32), (0x04725638, 96), (0x047293a0, 288))}
    # The kit window must be checked, never assumed free: it starts all zero here.
    assert bytes(mu.mem_read(0x04860000, 0x8000)) == bytes(0x8000)

    # 1. Launch FilmSims3D (fs3d_life(1)) -> installs LIRO hook & activates ClassicChrome (idx=16)
    call_thumb(MOD_BASE + on_off, 1)
    sync_pa_to_va()

    shm_magic, proto, mode, active_bank, gen = struct.unpack("<5I", mu.mem_read(0x64860000, 20))
    print(f"SHM after fs3d_life(1): magic={shm_magic:#x} mode={mode} bank={active_bank} gen={gen}")
    assert shm_magic == 0x5A50434C and mode == 1 and active_bank == 1 and gen == 1

    # Verify VTable A[0] and VTable B[2] were patched into 0x64864xxx
    vt_a0 = struct.unpack("<I", mu.mem_read(0x64725618, 4))[0]
    vt_b2 = struct.unpack("<I", mu.mem_read(0x64725638 + 8, 4))[0]
    print(f"Patched VTable A[0]={vt_a0:#x}, VTable B[2]={vt_b2:#x}")
    assert 0x64864000 <= vt_a0 < 0x64865000 and 0x64864000 <= vt_b2 < 0x64865000

    # Verify OSD banner drawn
    osd_a_nz = sum(1 for x in struct.unpack(f"<{OSD_SIZE//2}H", mu.mem_read(OSD_A_VA, OSD_SIZE)) if x != 0)
    print(f"OSD_A non-zero px={osd_a_nz}")
    assert banner_ok(osd_a_nz), osd_a_nz
    if __import__("os").environ.get("OSD_DUMP"):
        open(__import__("os").environ["OSD_DUMP"], "wb").write(bytes(mu.mem_read(OSD_A_VA, OSD_SIZE)))

    # 2. Execute the actual A7 III LIRO thunk (vt_b2) in RTOS VA space!
    PARAM2    = 0x65000000
    P58       = 0x65001000
    AUX       = 0x65002000
    COORD_OUT = 0x65003000
    mu.mem_write(PARAM2 + 0x58, struct.pack("<I", P58))
    mu.mem_write(P58, struct.pack("<I", AUX))
    mu.mem_write(PARAM2 + 0x64, struct.pack("<I", COORD_OUT))
    # Stock identity 3x3 Q10 matrix at coord_out + 0x50
    mu.mem_write(COORD_OUT + 0x50, struct.pack("<9h", 1024, 0, 0, 0, 1024, 0, 0, 0, 1024))
    # Firmware ("stock") LUT state and coef8 in the coord, as the camera leaves them
    STOCK_COEF = (10, -20, 30, -40, 50, 60, 70, 80)
    mu.mem_write(COORD_OUT + 0x0C, bytes([0, 0x11, 0x12, 2, 0]))          # lut_en, blend y/c, mode, bypass_hi
    mu.mem_write(COORD_OUT + 0x14, struct.pack("<I", 0x63c00000))           # stock LUT table
    mu.mem_write(COORD_OUT + 0x18, b"\x00")
    mu.mem_write(COORD_OUT + 0x36, struct.pack("<8h", *STOCK_COEF))

    def coord_state():
        return (bytes(mu.mem_read(COORD_OUT + 0x0C, 5)), struct.unpack("<I", mu.mem_read(COORD_OUT + 0x14, 4))[0],
                struct.unpack("<8h", mu.mem_read(COORD_OUT + 0x36, 16)), struct.unpack("<9h", mu.mem_read(COORD_OUT + 0x50, 18)))

    call_thumb(vt_b2, 0, PARAM2)
    lut_en = mu.mem_read(COORD_OUT + 0x0C, 1)[0]
    lut_ptr = struct.unpack("<I", mu.mem_read(COORD_OUT + 0x14, 4))[0]
    mat_out = struct.unpack("<9h", mu.mem_read(COORD_OUT + 0x50, 18))
    aux_out = struct.unpack("<9h", mu.mem_read(AUX + 0xAE, 18))
    ec0_new = struct.unpack("<I", mu.mem_read(0x647293a0, 4))[0]
    ec0_bit_depth = struct.unpack("<H", mu.mem_read(ec0_new + 105 * 2, 2))[0]
    print(f"After LIRO thunk_live_0 (ACTIVE):")
    print(f"  lut_en={lut_en}, lut_ptr={lut_ptr:#x}, ec_dir[0]={ec0_new:#x} (bit_depth={ec0_bit_depth})")
    print(f"  mat_out[0..2]={mat_out[:3]}, aux_out[0..2]={aux_out[:3]}")
    assert lut_en == 1 and 0x64860000 <= lut_ptr < 0x64864000
    assert 0x64860000 <= ec0_new < 0x64864000 and ec0_bit_depth == 7
    assert mat_out == aux_out and mat_out[0] != 1024

    # 3. Switch OFF (fs3d_life(0)) -> BYPASS, run thunk_live_0 -> verify stock EC_DIR restored!
    mu.mem_write(COORD_OUT + 0x18, b"\x00")   # the LUT driver consumed the look's reload request
    sync_va_to_pa()
    call_thumb(MOD_BASE + off_off, 0)
    sync_pa_to_va()
    call_thumb(vt_b2, 0, PARAM2)
    ec0_restored = struct.unpack("<I", mu.mem_read(0x647293a0, 4))[0]
    print(f"After fs3d_life(0) + thunk_live_0 (BYPASS): ec_dir[0]={ec0_restored:#x}")
    assert ec0_restored == 0x63e7f708, f"Expected stock EC_DIR[0] 0x63e7f708, got {ec0_restored:#x}"
    IDENT = (1024, 0, 0, 0, 1024, 0, 0, 0, 1024)
    st_ = coord_state()
    assert st_ == (bytes([0, 0x11, 0x12, 2, 0]), 0x63c00000, STOCK_COEF, IDENT), f"OFF restores stock colour: {st_}"
    assert mu.mem_read(COORD_OUT + 0x18, 1)[0] == 0, "no LUT reload when the stock LUT is disabled"
    assert struct.unpack("<9h", mu.mem_read(AUX + 0xAE, 18)) == IDENT, "aux matrix restored too"
    for _ in range(2):
        call_thumb(vt_b2, 0, PARAM2)
    mu.mem_write(COORD_OUT + 0x36, struct.pack("<8h", *([7] * 8)))           # firmware writes later
    call_thumb(vt_b2, 0, PARAM2)
    assert struct.unpack("<8h", mu.mem_read(COORD_OUT + 0x36, 16)) == (7,) * 8, "restore stops after 3 calls"
    print("OFF writes the saved stock LUT/coef/matrix back for 3 calls, then leaves the coord alone: OK")

    # 3b. Firmware rewrites the coord while a look is on (setting change): that becomes the new stock
    mu.mem_write(COORD_OUT + 0x36, struct.pack("<8h", *STOCK_COEF))
    sync_va_to_pa()
    call_thumb(MOD_BASE + on_off, 1)
    sync_pa_to_va()
    call_thumb(vt_b2, 0, PARAM2)                                              # look applied
    assert coord_state()[0][0] == 1, "look active again"
    FW2 = (1, 2, 3, 4, 5, 6, 7, 8)
    mu.mem_write(COORD_OUT + 0x36, struct.pack("<8h", *FW2))                 # firmware rewrites coef8
    mu.mem_write(COORD_OUT + 0x0C, bytes([1, 0x21, 0x22, 3, 0]))
    mu.mem_write(COORD_OUT + 0x14, struct.pack("<I", 0x63c10000))            # and its own LUT
    call_thumb(vt_b2, 0, PARAM2)
    sync_va_to_pa()
    call_thumb(MOD_BASE + off_off, 0)
    sync_pa_to_va()
    mu.mem_write(COORD_OUT + 0x18, b"\x00")
    call_thumb(vt_b2, 0, PARAM2)
    st_ = coord_state()
    assert st_ == (bytes([1, 0x21, 0x22, 3, 0]), 0x63c10000, FW2, IDENT), f"refreshed stock restored: {st_}"
    assert mu.mem_read(COORD_OUT + 0x18, 1)[0] == 1, "enabled stock LUT is reloaded"
    for _ in range(2):
        call_thumb(vt_b2, 0, PARAM2)
    print("Stock refreshed when the firmware rewrites the coord under a look: OK")

    # 4. Key handling with the A7 III 4.04 event IDs (d-pad 0x62..0xa2, MENU 0x112; core post 0x102).
    assert nh == 1
    # The hook sits at EventManager::push+0x14 (ref VA 0x06b23f9c) so it chains behind RecipeLab's
    # push+0 hook. Run the real ILCE-7M3 4.04 libObj.so bytes of push up to 0x06b23fa8 (32 B) and
    # its callee 0x06b23e74 (`return ev->u8[9]`), patched exactly as the loader patches them.
    PUSH = 0x06b23f88
    PUSH_HEAD = bytes.fromhex("2de9f04184b0044602af08460d461646fff76cff0128804601d0032836d12046")
    TYPE_FN = bytes.fromhex("80b500af407a80bd")
    BODY, EXIT = 0x06b23fa8, 0x06b24014           # resume points: queue (type 1/3), other types
    h_target, h_size, fixup_off, h_orig, h_tmpl = struct.unpack_from("<IBB2x16s16s", raw, 68)
    assert h_target == 0x06b23f9c and h_size == 12 and h_orig[:12] == PUSH_HEAD[0x14:0x20], "hook site"
    handler_off = struct.unpack_from("<I", h_tmpl, fixup_off)[0]
    hook_patch = bytearray(h_tmpl[:h_size])
    hook_patch[fixup_off:fixup_off + 4] = struct.pack("<I", (MOD_BASE + handler_off) | 1)
    mu.mem_map(0x06b20000, 0x10000)
    mu.mem_write(PUSH, PUSH_HEAD)
    mu.mem_write(0x06b23e74, TYPE_FN)
    mu.mem_write(h_target, bytes(hook_patch))
    # A RecipeLab-style push+0 hook: its trampoline replays the 12-byte prologue and resumes at +0xc.
    RL_STUB = 0x06b2c000
    rl_stub = PUSH_HEAD[:12] + b"\xdf\xf8\x00\xf0" + struct.pack("<I", 0x06b23f95)
    rl_patch = b"\xdf\xf8\x04\xf0\x00\xbf\x00\xbf" + struct.pack("<I", RL_STUB | 1)
    mu.mem_write(RL_STUB, rl_stub)
    stopped = {}

    def stop_at(uc, addr, size, user):
        stopped["at"] = addr
        stopped["regs"] = {r: uc.reg_read(getattr(ac, f"UC_ARM_REG_{r.upper()}"))
                           for r in ("r0", "r4", "r5", "r6", "r8", "sp")}
        uc.emu_stop()
    mu.hook_add(UC_HOOK_CODE, stop_at, begin=BODY, end=BODY + 1)
    mu.hook_add(UC_HOOK_CODE, stop_at, begin=EXIT, end=EXIT + 1)
    EV = 0x65008000
    MGR = 0x65009000
    SENT = {"r4": 0x44440004, "r5": 0x55550005, "r6": 0x66660006, "r7": 0x77770007, "r8": 0x88880008}
    STATE_LOG = []

    def push(ev_id, ev_type=1):
        """Run push(MGR, EV, 1). Returns True when the event went on to the camera's queue code."""
        mu.mem_write(EV, struct.pack("<II", 0, ev_id) + bytes([0, ev_type, 0, 0]))
        for r, v in SENT.items():
            mu.reg_write(getattr(ac, f"UC_ARM_REG_{r.upper()}"), v)
        mu.reg_write(UC_ARM_REG_SP, STACK_TOP)
        mu.reg_write(UC_ARM_REG_LR, LR_SENT | 1)
        mu.reg_write(UC_ARM_REG_R0, MGR)
        mu.reg_write(UC_ARM_REG_R1, EV)
        mu.reg_write(UC_ARM_REG_R2, 1)
        stopped.clear()
        mu.emu_start(PUSH | 1, LR_SENT)
        if "at" in stopped:
            g = stopped["regs"]
            want_at = BODY if ev_type in (1, 3) else EXIT
            assert stopped["at"] == want_at, f"type {ev_type}: resumed at {stopped['at']:#x}, want {want_at:#x}"
            assert g["r4"] == MGR and g["r5"] == EV and g["r6"] == 1 and g["r8"] == ev_type, g
            assert g["r0"] == (MGR if ev_type in (1, 3) else ev_type), g
            assert g["sp"] == STACK_TOP - 40, "push frame intact"
            return True
        # swallowed: push's own epilogue returned 0 with the caller's registers and stack restored
        assert mu.reg_read(ac.UC_ARM_REG_PC) == LR_SENT and mu.reg_read(UC_ARM_REG_R0) == 0
        assert mu.reg_read(UC_ARM_REG_SP) == STACK_TOP
        for r, v in SENT.items():
            assert mu.reg_read(getattr(ac, f"UC_ARM_REG_{r.upper()}")) == v, f"{r} not restored on swallow"
        return False

    key = push

    def banner_px():
        return sum(1 for x in struct.unpack(f"<{OSD_SIZE//2}H", mu.mem_read(OSD_A_VA, OSD_SIZE)) if x != 0)

    def shm_gen():
        sync_pa_to_va()
        return struct.unpack("<I", mu.mem_read(0x64860000 + 16, 4))[0]

    call_thumb(MOD_BASE + on_off, 1)
    assert banner_ok(banner_px())
    assert key(0x15010102), "core MENU post passes through and does not disarm"
    assert struct.unpack("<I", mu.mem_read(EV + 4, 4))[0] == 0x15010112, "core post retagged to A7 III MENU"
    assert key(0x15010102) and struct.unpack("<I", mu.mem_read(EV + 4, 4))[0] == 0x15010102, "later 0x15010102 untouched"
    assert banner_ok(banner_px())
    g0 = shm_gen()
    for ev_id, what in ((0x15010092, "Right"), (0x150100a2, "Left"), (0x15010082, "Down"), (0x15010072, "Up")):
        assert not key(ev_id), f"{what} must be captured while armed"
    assert shm_gen() > g0, "look changes must reach the SHM"
    assert key(0x15010051), "unknown key release passes through"
    assert banner_ok(banner_px()), "and does not lock"
    g1 = shm_gen()
    assert key(0x15010052), "any other key press (old Enter ID here) passes through"
    assert banner_px() == 0, "and auto-locks: banner cleared"
    assert shm_gen() == g1, "auto-lock keeps the look"
    assert key(0x15010092), "after auto-lock, Right reaches the camera"
    call_thumb(MOD_BASE + on_off, 1)
    assert banner_ok(banner_px())
    assert key(0x11012002) and key(0x11012002), "dial position event at arm passes"
    assert banner_ok(banner_px()), "same dial position does not lock"
    assert key(0x11012001), "changed dial position passes through"
    assert banner_px() == 0, "and auto-locks"
    call_thumb(MOD_BASE + on_off, 1)
    assert key(0x11012001) and banner_ok(banner_px()), "on() resets the dial baseline"
    g2 = shm_gen()
    assert key(0x15070050), "dial-turn event 0x15070050 passes through"
    assert banner_px() == 0, "and auto-locks"
    assert shm_gen() == g2, "dial auto-lock keeps the look"
    call_thumb(MOD_BASE + on_off, 1)
    assert banner_ok(banner_px())
    assert not key(0x15010062), "Enter (0x15010062) locks and is swallowed"
    assert banner_px() == 0, "lock clears the banner"
    assert not key(0x15010061), "Enter release after lock is swallowed"
    assert key(0x15010092), "after lock, Right reaches the camera"
    call_thumb(MOD_BASE + on_off, 1)
    assert banner_ok(banner_px())
    assert key(0x15010112), "MENU (0x15010112) passes through"
    assert banner_px() == 0, "MENU disarms"
    assert key(0x15010082), "after MENU disarm, Down reaches the camera"
    print("Key handling (A7 III 4.04 IDs): OK")

    # C. Chaining behind a RecipeLab-style push+0 hook, and every push branch through the trampoline.
    for ev_type in (1, 3, 0, 5):
        assert push(0x15070300, ev_type), f"unarmed: type {ev_type} must pass"
    mu.mem_write(PUSH, rl_patch)
    for ev_type in (1, 3, 5):
        assert push(0x15010092, ev_type), f"chained, unarmed: type {ev_type} must pass"
    st_c = MOD_BASE + csz + bytes(mu.mem_read(MOD_BASE + csz, 0x1000)).find(struct.pack("<I", 0x46533344))
    mu.mem_write(st_c + 32, struct.pack("<I", 0))
    call_thumb(MOD_BASE + on_off, 1)
    assert push(0x15010102), "chained: core MENU post passes"
    assert not push(0x15010092), "chained: Right reaches FilmSims3D and is swallowed"
    assert not push(0x15010062), "chained: Enter locks"
    assert not push(0x15010061), "chained: Enter release swallowed"
    assert push(0x15010092, 3), "chained: after lock, Right passes"
    mu.mem_write(PUSH, PUSH_HEAD[:12])
    print("Chained hook at push+0x14 (behind a push+0 hook), all push branches: OK")


    # K. Banner keeper thread: started by on(), redraws only when the camera painted over the banner.
    assert kev["clone"], "earlier on() calls spawned keepers"
    blob = bytes(mu.mem_read(MOD_BASE + csz, 0x1000))
    st = MOD_BASE + csz + blob.find(struct.pack("<I", 0x46533344))
    mu.mem_write(st + 32, struct.pack("<I", 0))   # the previous keeper exited (it never ran here)
    n0 = len(kev["clone"])
    call_thumb(MOD_BASE + on_off, 1)
    assert len(kev["clone"]) == n0 + 1, "on() must spawn the keeper thread"
    kflags, kstk, kentry = kev["clone"][-1]
    assert kflags == 0x50F00 and KSTACK < kstk <= KSTACK + 0x10000 and kstk % 8 == 0, kev["clone"][-1]
    n1 = len(kev["clone"])
    call_thumb(MOD_BASE + on_off, 1)
    assert len(kev["clone"]) == n1, "no second keeper while one is running"
    assert st >= MOD_BASE + csz and struct.unpack("<I", mu.mem_read(st + 32, 4))[0] == 1, "keeper flag set"
    BX, BY, BW, BH, BORDER = 90, 336, 460, 74, 0x000D   # a7_banner.h card; BORDER = edge-midpoint panel value
    MX, MY = BX + BW // 2, BY + BH // 2

    def px(base, x, y):
        return struct.unpack("<H", mu.mem_read(base + (y * 640 + x) * 2, 2))[0]

    def run_keeper(disarm_after):
        mu.mem_write(st + 4, struct.pack("<I", 1))      # armed
        mu.mem_write(st + 32, struct.pack("<I", 1))     # keeper running (as after spawn)
        kev["sleep"] = 0
        seen = []

        def on_sleep():
            seen.append((px(OSD_A_VA, MX, BY), px(OSD_B_VA, BX + BW - 1, MY), px(OSD_A_VA, 300, 345)))
            if kev["sleep"] >= disarm_after:
                mu.mem_write(st + 4, struct.pack("<I", 0))
        kev["on_sleep"] = on_sleep
        call_thumb(kentry)
        kev["on_sleep"] = None
        assert struct.unpack("<I", mu.mem_read(st + 32, 4))[0] == 0, "keeper clears its flag on exit"
        assert kev["sigmask"][-1] == (0, b"\xff" * 8, 8), "keeper blocks all signals"
        return seen

    # K1: banner intact -> no redraw (a marker inside the banner survives)
    mu.mem_write(OSD_A_VA + (345 * 640 + 300) * 2, struct.pack("<H", 0x1234))
    seen = run_keeper(1)
    assert seen == [(BORDER, BORDER, 0x1234)], f"intact banner must not be redrawn ({seen})"
    # K2: camera repaints the top band of both planes -> redrawn before the next sleep
    for base in (OSD_A_VA, OSD_B_VA):
        for y in range(BY, BY + BH):
            mu.mem_write(base + (y * 640 + BX) * 2, b"\x00" * (BW * 2))
    seen = run_keeper(2)
    assert len(seen) == 2 and all(s[0] == BORDER and s[1] == BORDER and s[2] != 0x1234 for s in seen), seen
    # K4: idle auto-lock: ~10 s (200 keeper ticks) without a d-pad press locks; a d-pad press resets the count
    mu.mem_write(st + 48, struct.pack("<I", 150))
    mu.mem_write(st + 4, struct.pack("<I", 1))
    assert not key(0x150100a2), "Left captured while armed"
    assert struct.unpack("<I", mu.mem_read(st + 48, 4))[0] == 0, "Left press resets the idle count"
    mu.mem_write(st + 48, struct.pack("<I", 197))
    seen = run_keeper(10)
    assert len(seen) == 3, f"keeper locks on the 200th tick ({len(seen)} sleeps)"
    assert struct.unpack("<I", mu.mem_read(st + 4, 4))[0] == 0, "idle auto-lock disarms"
    assert banner_px() == 0, "idle auto-lock clears the banner"
    print("Auto-lock (other key press, 10 s idle): OK")
    # K3: off() with the keeper gone returns at once and clears the banner
    call_thumb(MOD_BASE + off_off, 0)
    assert px(OSD_A_VA, MX, BY) == 0 and px(OSD_B_VA, MX, BY) == 0, "off() clears the banner"
    print("Banner keeper: spawn, no-op when intact, redraw after repaint, exit on disarm: OK")

    # M. Movie round trip moves the camera's OSD map: off() of an armed mod must re-find it and never
    #    write the stale address; the keeper/draw must skip an unmapped address.
    NEW_A = 0x52000000
    mu.mem_map(NEW_A, 0x100000)
    call_thumb(MOD_BASE + on_off, 1)
    assert px(OSD_A_VA, MX, BY) == BORDER, "armed banner drawn at the old map"
    OSD_GONE.add(OSD_A_VA); OSD_EXTRA.append(NEW_A)
    maps_bytes = (
        f"{NEW_A:08x}-{NEW_A+OSD_SIZE:08x} rw-s 22a80000 00:0f 0 /dev/mem\n"
        f"{OSD_B_VA:08x}-{OSD_B_VA+OSD_SIZE:08x} rw-s 22b16000 00:0f 0 /dev/mem\n"
    ).encode()
    mu.mem_write(OSD_A_VA + (BY * 640 + MX) * 2, struct.pack("<H", 0x5555))
    mu.mem_write(NEW_A + (BY * 640 + MX) * 2, struct.pack("<H", BORDER))
    mu.mem_write(OSD_A_VA + (BY * 640 + MX + 5) * 2, struct.pack("<H", 0x6666))
    assert not key(0x15010092), "armed Right with a stale map: captured, no crash"
    assert px(OSD_A_VA, MX + 5, BY) == 0x6666, "draw skips the unmapped old address"
    call_thumb(MOD_BASE + off_off, 0)
    assert px(OSD_A_VA, MX, BY) == 0x5555, "off() never writes the stale (unmapped) map"
    assert px(NEW_A, MX, BY) == 0, "off() re-finds the map and clears the banner there"
    OSD_GONE.clear(); OSD_EXTRA.clear()
    maps_bytes = (
        f"{OSD_A_VA:08x}-{OSD_A_VA+OSD_SIZE:08x} rw-s 22a80000 00:0f 0 /dev/mem\n"
        f"{OSD_B_VA:08x}-{OSD_B_VA+OSD_SIZE:08x} rw-s 22b16000 00:0f 0 /dev/mem\n"
    ).encode()
    mu.mem_write(OSD_A_VA, b"\x00" * OSD_SIZE)
    call_thumb(MOD_BASE + on_off, 1)
    assert px(OSD_A_VA, MX, BY) == BORDER, "next on() finds the map again"
    assert key(0x15010052) and px(OSD_A_VA, MX, BY) == 0, "auto-lock clears the banner"
    mu.mem_write(OSD_A_VA + (BY * 640 + MX) * 2, struct.pack("<H", 0x7777))   # camera's own pixels
    call_thumb(MOD_BASE + off_off, 0)
    assert px(OSD_A_VA, MX, BY) == 0x7777, "off() of a locked mod writes nothing to the OSD"
    print("OSD map moved by a movie round trip: no stale writes, off() re-finds it: OK")

    # I. Install safety: the 32 KiB kit window (PA 0x04860000..0x04868000) and warm-boot re-hook.
    INSTALL_ERR = st + 40
    KIT, KIT_LEN = 0x04860000, 0x8000

    def u32(a):
        return struct.unpack("<I", mu.mem_read(a, 4))[0]

    def stock_tables():
        for a, b in STOCK_PA.items():
            mu.mem_write(a, b)

    def hooked():
        return 0x64864000 <= u32(0x04725618) < 0x64868000 and 0x64864000 <= u32(0x04725638 + 8) < 0x64868000

    def arm():
        mu.mem_write(st + 32, struct.pack("<I", 0))      # no keeper running
        call_thumb(MOD_BASE + on_off, 1)

    # I1: foreign data anywhere in the window -> refused, nothing written, error shown on the banner
    stock_tables()
    mu.mem_write(KIT, bytes(KIT_LEN))
    mu.mem_write(KIT + 0x6124, struct.pack("<I", 0xA5A5A5A5))   # one word in the CODE half
    before = bytes(mu.mem_read(KIT, KIT_LEN))
    arm()
    assert u32(INSTALL_ERR) == 25, f"region busy must refuse with ERR 25, got {u32(INSTALL_ERR)}"
    assert bytes(mu.mem_read(KIT, KIT_LEN)) == before, "refused install must not write the window"
    assert not hooked() and all(bytes(mu.mem_read(a, len(b))) == b for a, b in STOCK_PA.items()), "vtables untouched"
    assert banner_px() > 0, "banner still drawn (shows NOT INSTALLED)"

    # P. Read-only page map, logged with the refusal (once per ON).
    def log_text():
        return b"".join(LOGW).decode()

    def pmap_lines(text):
        return [l for l in text.splitlines() if l.startswith(("pmap ", "liro_tail ", "liro_limit "))]

    stock_tables()
    mu.mem_write(0x04800000, bytes(0x100000))                     # survey range 0x04800000..0x04900000 starts all zero
    mu.mem_write(KIT, bytes(KIT_LEN))
    mu.mem_write(0x0481b300, struct.pack("<I", 0x6487a5c0))       # tail word
    mu.mem_write(0x048c5ffc, struct.pack("<I", 0x648c6000))       # limit word
    mu.mem_write(0x04801000, struct.pack("<I", 1))                # page 1: 1 word -> '0'
    mu.mem_write(0x04802000, b"\xff" * 4096)                      # page 2: full -> 'f'
    mu.mem_write(0x04803000, b"\x01\x00\x00\x00" * 512)            # page 3: 512 words -> '8'
    mu.mem_write(KIT, struct.pack("<I", 0x12345678))              # kit window busy -> refused
    mu.mem_write(st + 4, struct.pack("<I", 0))
    LOGW.clear(); MMAPS.clear()
    before = bytes(mu.mem_read(0x04800000, 0x100000))
    arm()
    assert u32(INSTALL_ERR) == 25
    lines = pmap_lines(log_text())
    assert lines[0] == "liro_tail 6487a5c0" and lines[1] == "liro_limit 648c6000", lines[:2]
    rows = lines[2:]
    assert [r.split()[1] for r in rows] == ["04800000", "04840000", "04880000", "048c0000"], rows
    assert all(len(r.split()[2]) == 64 for r in rows), rows
    assert rows[0].split()[2][:5] == ".0f8.", rows[0]
    assert rows[1].split()[2][32] != ".", "kit window page (0x04860000) shows busy"
    assert all(prot == 1 for pa, prot in MMAPS), "every /dev/mem mapping during a refused install is PROT_READ"
    assert bytes(mu.mem_read(0x04800000, 0x100000)) == before, "the survey writes nothing"
    LOGW.clear()
    mu.mem_write(EV, struct.pack("<II", 0, 0x15010092) + bytes([0, 1, 0, 0]))
    push(0x15010092)                                              # Right while armed: apply again, no map
    assert not pmap_lines(log_text()), "map is taken once per ON, not per key"
    arm()
    assert len(pmap_lines(log_text())) == 6, "a new ON takes a new map"
    mu.mem_write(KIT, bytes(KIT_LEN))
    print("Read-only RTOS page map (tail/limit words + 256 pages, PROT_READ, once per ON): OK")
    print("Install refused on foreign data in the kit window: OK")

    # I2: fresh install into an all-zero window (QEMU-like RAM)
    mu.mem_write(KIT, bytes(KIT_LEN))
    arm()
    assert u32(INSTALL_ERR) == 0 and hooked() and u32(KIT) == 0x5A50434C, "fresh install"

    # I3: camera OFF/ON warm boot restores .data (stock vtables + EC dir) but keeps RAM -> re-hooked
    stock_tables()
    assert not hooked() and u32(KIT) == 0x5A50434C
    arm()
    assert u32(INSTALL_ERR) == 0 and hooked(), "must re-hook after a warm boot"
    print("Re-hook after warm boot (magic kept, vtables stock): OK")

    # I4: magic present but the CODE window is not this blob -> refused (ERR 22), vtables stay stock
    stock_tables()
    code0 = bytes(mu.mem_read(0x04864000, 4))
    mu.mem_write(0x04864000, bytes(b ^ 0xFF for b in code0))
    arm()
    assert u32(INSTALL_ERR) == 22 and not hooked(), f"foreign code must be refused (err {u32(INSTALL_ERR)})"
    print("Install refused when magic is present but code differs: OK")

    # I4b (E0867, camera ERR 22): magic kept after a power cycle, CODE header still ours but the body
    #      decayed / from another build -> treated as a dead kit of ours and reinstalled
    stock_tables()
    mu.mem_write(0x04864000, code0)                       # header back
    body = bytearray(mu.mem_read(0x04864000 + 0x200, 0x400))
    for k in range(0, len(body), 16):
        body[k] ^= 0x5A                                   # 4 bits flipped every 16 bytes
    mu.mem_write(0x04864000 + 0x200, bytes(body))
    arm()
    assert u32(INSTALL_ERR) == 0 and hooked(), f"decayed own kit must be reinstalled (err {u32(INSTALL_ERR)})"
    print("Stale/decayed own kit after power cycle reinstalled (was ERR 22): OK")

    # I5: the previous kit (pack 2207c9f6, no stock restore) after a power cycle -> upgraded in place
    import pathlib
    prev_p = pathlib.Path(__file__).resolve().parent / "build_liro" / "prev_kit_2207c9f6.bin"
    if prev_p.exists():  # the previous kit binary is not shipped; I5 is skipped without it
        prev = prev_p.read_bytes()
        stock_tables()
        mu.mem_write(0x04864000, bytes(0x4000))
        mu.mem_write(0x04864000, prev)
        LOGW.clear()
        arm()
        assert u32(INSTALL_ERR) == 0 and hooked(), f"previous kit must be upgraded (err {u32(INSTALL_ERR)})"
        assert "kit_upgrade" in b"".join(LOGW).decode()
    else:
        print("I5 (previous kit upgrade): SKIP, prev_kit_2207c9f6.bin not in the zip")
    if prev_p.exists():  # I6 builds on the state I5 leaves (hooked by the upgraded kit)
        # I6: vtables still pointing at a kit whose code is not this one -> not treated as installed
        code0 = bytes(mu.mem_read(0x04864000 + 0x400, 4))
        mu.mem_write(0x04864000 + 0x400, bytes(b ^ 0xFF for b in code0))
        arm()
        assert u32(INSTALL_ERR) == 26, f"hooked but foreign code -> ERR 26 (got {u32(INSTALL_ERR)})"
        mu.mem_write(0x04864000 + 0x400, code0)
        print("Previous kit upgraded after a power cycle; hooked-but-different code refused: OK")
    stock_tables()

    # F. Real-camera RAM: unused RTOS memory holds the boot fill 0xAAAAAAAA (camera page maps, HANDOFF 4.13).
    # 256 words sampled on the camera (camera_logs/20261207_231409): fill 0xAAAAAAAA with 0-4 bits decayed.
    CAMERA_WORDS = " ".join((
        "aaaaaaaa aaaaaaaa aaaaaeaa aaaaaaaa aaaaaaaa aaaaaaaa aaaaabaa aaaaafaa",
        "aaaaaaea aaaaaaaa aaaaeeaa aaaaaaaa 2aeaa8aa a2aaeeaa aaaaaaaa aaaaaaaa",
        "aaaaaaaa aaaaaaaa aaaaaaaa aaaaaeae aaaaaaee aaaaaaaa aaaaaaaa aaeaeeaa",
        "aaaaaaaa aaaaaaaa aaaaaaaa aaaaaaea aaeaaaaa aaaaaaaa aaaaaaaa a8aaaaaa",
        "aaaaaaaa aaeaaaaa aaaaaaaa eaaaaaaa 8aaaaa2a aaaaaaaa aaaaeaaa aaaaaaaa",
        "aaaaaaaa aaaaaaaa aaaaaaaa baaaaaaa aaaaaaaa aaaaaaaa aaaaaaaa aaaaaaaa",
        "aaaaaeaa aaaaaaaa aaaaaaee aaaaaaaa aaaaaaaa aaaaaaae aaeaaaaa aaaaaaaa",
        "aaaaa8aa aaaaaaaa aaaaaaae aaaaaaaa aaaaaaaa aaaaaaaa aa8aaaaa aaaaaaea",
        "aaaaaaaa aaaaaaaa aaaaaeaa aaaaaaaa aaaaaaaa aaaaaaaa aaaaaaaa aaaaafaa",
        "aaaaaaea aaaaaaaa aaaaeeaa aaaaaaaa 2aeaa8aa a2aaaeaa aaaaaaea aaaaaaaa",
        "aaaaaaaa aaaaaaaa aaaaaaaa aaaaaeaa aaaaaaee aaaaaaaa aaaaaaaa aaeaeeaa",
        "aaaaaaaa aaaaaaaa aaaaaaaa aaaaaaea aaeaaaaa aaaaaaaa aaaaaaaa a8aaaaaa",
        "aaaaaaaa aaaaaaaa aaaaaaaa eaaaaaaa 8aeaba2a aaaaaaaa aaaaeaaa aaaaaaaa",
        "a8aaaaaa aaaaaaaa aaaaaaaa aaaaaaaa aaaaaaaa aaaaaaaa aaaaaaaa aaaaaaaa",
        "aaaaaeaa aaaaaaaa aaaaaaee aaaaaaaa aaaaaaaa aaaaaaaa aaeaaaaa aaaaaaaa",
        "aaaaa8aa aaaaaaaa aaaaaaae aaaaaaaa aaaaaaaa aaaaeaaa aa8aaaaa aaaaaaea",
        "aaaaaaaa aaaaaaaa aaaaaaaa aaaaaaaa aaaaaaaa aaaaaaaa aaaaabaa aaaaafaa",
        "aaaaaaea aaaaaaaa aaaaeeaa aaaaaaaa 2aeaa8aa a2aaeeaa aaaaaaea aaaaaaaa",
        "aaaaaaaa aaaaaaaa aaaaaaaa aeaaaeaa aaaaaaee aaaaaaaa aaaaaaaa aaeaeeaa",
        "aaaaaaaa aaaaaaaa aaaaaaaa aaaaaaea aaeaaaaa aaaaaaaa aaaaaaaa a8aaaaaa",
        "aaaaaaaa aaaaaaaa aaaaaaaa eaaaaaaa 8aaaaa2a aaaaaaaa aaaaeaaa aaaaaaaa",
        "a8aaaaaa aaaaaaaa aaaaaaaa aaaaaaaa aaaaaaaa aaaaaaaa aaaaaaaa aaaaaaaa",
        "aaaaaeaa aaaaaaaa aaaaaaee aaaaaaaa aaaaaaaa aaaaaaae aaeaaaaa aaaaaaaa",
        "aaaaa8aa aaaaaaaa eaaaaaae aaaaaaea aaaaaaaa aaaaeaaa aa8aaaaa aaaaaaea",
        "eaaaaeaa aaaaaaaa aaaaaaaa aaaaaaaa aaaaaaaa aaaaaaaa aeaaaaaa eeaaaaae",
        "aaaaaaaa aaaaeaaa 8aeaeaaa aeaaaaaa aaaaaaaa aeaaaaaa aaaaaaaa aaaaeaaa",
        "aaaaaaaa aaaaaaaa aaaaaaaa aaaaaaaa aaaaaaea aaaafaaa aaaaaaaa aaaa8aa8",
        "eaaaaaaa aaaaaaaa aaaaaa88 aaaaaaaa aaaaaaaa 8aaaaaaa aaaaaaaa aaaaeaaa",
        "aaaaaaaa aaaaaaaa aaaeaaaa aaaaaaea aaeaaaaa aaaaaaaa aaaaa8aa aaaaaafa",
        "aaaaaaaa aaeaaaaa aaaaeaaa eaaeaaaa aaaeaaaa aaaaaaaa aaaaaaaa aaaaaaaa",
        "aaaaaaae aaaaaaae aaaaaaaa aaaa8aaa aaaaaaaa aafaaaaa aaaaaaaa aaaaaaaa",
        "aaaeeaaa aaeaaaae aaaaaaaa aaaaaaa8 aaaeeaaa 8aaaaaaa aaaaaaaa aaaaaaa8",
    )).split()
    assert len(CAMERA_WORDS) == 256
    FILL = b"".join(struct.pack("<I", int(w, 16)) for w in CAMERA_WORDS)
    G_LO, G_HI = KIT - 0x10000, KIT + KIT_LEN + 0x10000

    def fill_span():
        mu.mem_write(G_LO, FILL * ((G_HI - G_LO) // len(FILL)))

    # F1: window + both 64 KiB guards = fill only -> fresh install, map shows 'a' pages
    stock_tables()
    fill_span()
    LOGW.clear(); MMAPS.clear()
    arm()
    assert u32(INSTALL_ERR) == 0 and hooked() and u32(KIT) == 0x5A50434C, ("install over the fill pattern", u32(INSTALL_ERR), [l for l in b"".join(LOGW).decode().splitlines() if l.startswith(("region_busy","dump 0485","dump 0486"))][:4])
    rows = [l.split() for l in b"".join(LOGW).decode().splitlines() if l.startswith("pmap ")]
    row1 = dict((r[1], r[2]) for r in rows)["04840000"]
    assert row1[16:32] == "a" * 16 and row1[48:56] == "a" * 8, f"guard pages show as fill: {row1}"
    assert row1[32] == "a", "the map is taken before the install writes the window"
    assert bytes(mu.mem_read(G_LO, len(FILL))) == FILL and bytes(mu.mem_read(G_HI - len(FILL), len(FILL))) == FILL, "guards untouched"
    assert "fill_maxbits 00000004" in b"".join(LOGW).decode(), "max decay of the camera words is logged"
    print("Install over the camera's decayed 0xAAAAAAAA fill (window + 64 KiB guards), map before install: OK")

    # F2: one data word inside the lower guard -> refused (ERR 25), nothing written
    stock_tables()
    fill_span()
    mu.mem_write(G_LO + 0x10, struct.pack("<I", 0x63b0d455))
    before = bytes(mu.mem_read(G_LO, G_HI - G_LO))
    arm()
    assert u32(INSTALL_ERR) == 25 and not hooked(), "data in the guard must refuse"
    assert bytes(mu.mem_read(G_LO, G_HI - G_LO)) == before, "refused install writes nothing"
    txt = b"".join(LOGW).decode()
    assert "region_busy 04850010" in txt, "first data word is logged"
    dumps = [l.split() for l in txt.splitlines() if l.startswith("dump ")]
    assert len(dumps) == 32 and all(len(d) == 10 for d in dumps), "4 samples x 8 lines x (pa + 8 words)"
    assert [d[1] for d in dumps[::8]] == ["04850000", "04860000", "048a0000", "0481c000"], [d[1] for d in dumps[::8]]
    assert dumps[0][2:6] == CAMERA_WORDS[:4] and dumps[0][6] == "63b0d455", dumps[0]
    assert bytes(mu.mem_read(G_LO, G_HI - G_LO)) == before, "sampling writes nothing"
    # F3: data just outside the guard does not block
    stock_tables()
    fill_span()
    mu.mem_write(G_LO - 4, struct.pack("<I", 0x12345678))
    mu.mem_write(G_HI, struct.pack("<I", 0x12345678))
    arm()
    assert u32(INSTALL_ERR) == 0 and hooked(), "data outside the guards is not our business"
    print("Guard margins: data inside refuses (ERR 25, nothing written), data outside does not: OK")

    # F4: decay limit: 10 bits from the fill is fill, 11 bits is data (inside the upper guard)
    for bits, want in ((10, 0), (11, 25)):
        stock_tables()
        fill_span()
        mu.mem_write(G_HI - 0x100, struct.pack("<I", 0xAAAAAAAA ^ ((1 << bits) - 1)))
        LOGW.clear()
        arm()
        assert u32(INSTALL_ERR) == want, f"{bits} bits from fill -> ERR {u32(INSTALL_ERR)}, want {want}"
    assert f"region_busy {G_HI - 0x100:08x}" in b"".join(LOGW).decode()
    stock_tables()
    # F5: the camera's 7-bit word (0x2e2298aa at 0x04860f4c, 2026-12-07 23:56) is fill
    stock_tables()
    fill_span()
    mu.mem_write(KIT + 0xf4c, struct.pack("<I", 0x2e2298aa))
    LOGW.clear()
    arm()
    assert u32(INSTALL_ERR) == 0 and hooked(), "camera 7-bit decayed word must not refuse"
    stock_tables()
    print("Decay limit: <= 10 bits from 0xAAAAAAAA is fill (camera 7-bit word ok), 11 bits refuses: OK")

    # C: cold-boot RAM after a battery pull on the test body = DRAM power-up noise that repeats
    # every 64 KiB with a few bits flipped (0x04850000 vs 0x04860000: 1.6 bits mean, 6 max), no 0xAAAAAAAA fill.
    import random
    rng = random.Random(7)
    C_LO, C_HI = G_LO, G_HI + 0x10000            # window + guards + the 64 KiB reference above them
    def noise_word():
        return sum(1 << b for b in range(32) if rng.random() < 0.68)
    def flip(w, k):
        for b in rng.sample(range(32), k):
            w ^= 1 << b
        return w
    def cold_span(base_words, flips=(0, 0, 1, 1, 1, 2)):  # ~1.7 bits/word between copies, as on the camera
        out = bytearray()
        for _ in range((C_HI - C_LO + 0xffff) // 0x10000):
            out += b"".join(struct.pack("<I", flip(w, rng.choice(flips))) for w in base_words)
        mu.mem_write(C_LO, bytes(out[:C_HI - C_LO]))
    def try_install():
        mu.mem_write(INSTALL_ERR, struct.pack("<I", 0))
        LOGW.clear()
        before = bytes(mu.mem_read(C_LO, C_HI - C_LO))
        arm()
        return before, b"".join(LOGW).decode()
    def refused(before, txt, why):
        assert u32(INSTALL_ERR) == 25 and not hooked(), (why, u32(INSTALL_ERR))
        assert bytes(mu.mem_read(C_LO, C_HI - C_LO)) == before, f"refusal {why} must write nothing"
        assert any(l.startswith("cold_reject " + format(why, "x")) for l in txt.splitlines()), (why, txt[:400])
    base = [noise_word() for _ in range(0x4000)]
    # C1: the camera's cold-boot pattern -> installed
    stock_tables(); cold_span(base)
    _, txt = try_install()
    assert u32(INSTALL_ERR) == 0 and hooked() and u32(KIT) == 0x5A50434C, ("cold boot install", u32(INSTALL_ERR), txt[:600])
    assert "cold_boot_ram" in txt
    stock_tables()
    # C2: an exact copy every 64 KiB (real data duplicated) -> refused (block diff 0)
    cold_span(base, flips=(0,)); before, txt = try_install(); refused(before, txt, 2); stock_tables()
    # C3: unrelated data in each 64 KiB -> refused (a word differs by > 10 bits)
    mu.mem_write(C_LO, b"".join(struct.pack("<I", noise_word()) for _ in range((C_HI - C_LO) // 4)))
    before, txt = try_install(); refused(before, txt, 1); stock_tables()
    # C4: flat, low-entropy data (e.g. a uniform image) repeating with noise -> refused (entropy)
    cold_span([0x7f7f7f7f] * 0x4000); before, txt = try_install(); refused(before, txt, 4); stock_tables()
    # C5: the window changes between the two reads 0.5 s apart -> refused (live memory)
    cold_span(base)
    kev["on_sleep"] = lambda: mu.mem_write(KIT + 0x2000, struct.pack("<I", u32(KIT + 0x2000) ^ 1))
    before, txt = try_install()
    kev["on_sleep"] = None
    assert u32(INSTALL_ERR) == 25 and not hooked(), ("unstable", u32(INSTALL_ERR))
    assert any(l.startswith("cold_reject 5") for l in txt.splitlines()), txt[:400]
    stock_tables()
    print("Cold-boot RAM: noisy 64 KiB repeat installs; exact copy, unrelated, flat and changing data refuse: OK")

    print("\nALL DUAL-SIDE UNICORN TESTS PASSED! FilmSims3D.mod + A7 III LIRO 3D LUT hook verified!")

if __name__ == "__main__":
    main()
