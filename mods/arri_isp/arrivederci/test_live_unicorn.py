"""Offline Cortex-A5 Thumb-2 Unicorn verification for ArrivederciLive.mod v3.

Verifies:
  1. SMOD v2 header, 2 hooks (EventManager::push + GraphicsEngine::renderFrame),
     and trampoline relocation.
  2. Mode 1 (640x480, 0x96000, PA 0x23A80000/0x23B16000):
     - All 8 presets byte-exact on GAMMA_PA, COLOR_PA, REFADR0_PA, CC_TUNING_PA
       with 0x5A sentinels untouched.
     - Full-screen stock OSD clear (y=0..375 == 0x0000 even when pre-filled with 0xFFFF)
       + responsive cinema carousel dock rendering (y=376..470) on OSD_A & OSD_B.
     - Stock HUD suppression hook returns early when hud_suppressed==1 and calls
       invalidateAll(gfxeng+0x94) + original trampoline when hud_suppressed==0.
     - MENU -> S1_PRESS rewrite, synthetic S1 skipped, real S1/OK/MENU/REC/PLAY
       cleanly disarm, wipe dock, and restore stock HUD.
     - D-pad, Control Wheel, and Top Dial cycling.
     - Mode-switch REFADR0 scratch recovery + fail-closed foreign-memory guards.
  3. Mode 2 (0x81000, PA 0x23C30000/0x23CB0000 with 23A80000/23B16000 unmapped):
     - discover_maps selects 23C30000/23CB0000 safely as 640x384 (stride 1280, 0x78000 <= 0x81000).
     - Centered dock renders inside 0x81000 bounds with 0 out-of-bounds writes (guard sentinels +
       unmapped tail pages untouched).
     - OK and S1 cleanly wipe dock and restore stock HUD.
     - Renders full-frame 640x384 preview PNG.
  4. Mode 2b (Direct RenderTargetOGL -> BMP[0..1] ESRAM 532x400 discovery):
     - probe_gfx_osd discovers 532x400 (stride 1088) directly via g_gfx_ctx without /proc/self/maps.
  5. Mode 3 (Fail-Safe):
     - With NO valid OSD buffers mapped, hud_suppressed stays 0 and arri_osd_draw_hook
       NEVER suppresses renderFrame (always invokes original trampoline).

Usage:
  python mods/arri_isp/arrivederci/test_live_unicorn.py artifacts/tests/arrivederci-live-build-v8
"""
from __future__ import annotations

import re
import struct
import sys
import zlib
from pathlib import Path

import unicorn as uc
from unicorn import arm_const as A

BUILD_DIR = Path(sys.argv[1]) if len(sys.argv) > 1 else Path("artifacts/tests/arrivederci-live-build-v10")
MOD_PATH = BUILD_DIR / "Arrivederci.mod"
HDR_PATH = BUILD_DIR / "arrivederci_live_data.h"

GAMMA_PA = 0x03E5363C
COLOR_PA = 0x0444B1D4
CC_TUNING_PA = 0x0442D8B8
REFADR0_PA = 0x04490025
CC_OUT_PA = 0x043CC384
CC_LIVE_COPY1_PA = 0x043CC4B0
CC_LIVE_COPY2_PA = 0x043CCA0A
CC_LUT_BANK_PA = 0x043CC430
CC_LUT_REQ_PA = 0x043CC434
LUT_STAGE_BANK_PA = 0x04426B0C
LUT_STAGE_REQ_PA = 0x04426B10
SYNTH_BANK_VA = 0x644A0000
SYNTH_BANK_PA = 0x044A0000

# EventManager::push event IDs (ILCE-6400 FW 2.00)
KEY_MOVIE_PRESS = 0x15010042
KEY_ENTER_PRESS = 0x15010052
KEY_ENTER_REL = 0x15010051
KEY_UP_PRESS = 0x15010062
KEY_UP_REL = 0x15010061
KEY_DOWN_PRESS = 0x15010072
KEY_DOWN_REL = 0x15010071
KEY_RIGHT_PRESS = 0x15010082
KEY_RIGHT_REL = 0x15010081
KEY_LEFT_PRESS = 0x15010092
KEY_LEFT_REL = 0x15010091
KEY_PLAY_PRESS = 0x150100E2
KEY_MENU_EVENT = 0x15010102
KEY_S1_REL = 0x15010021
KEY_S1_PRESS = 0x15010022
KEY_USB_CONN = 0x15040012
KEY_DIAL_CW = 0x1507003A
KEY_DIAL_CCW = 0x1507003B
KEY_WHEEL_CW = 0x1507004A
KEY_WHEEL_CCW = 0x1507004B

# libObj.so reference addresses (ILCE-6400 FW 2.00)
LIBOBJ_BASE = 0x05D18000
HOOK_EVMGR_VA = 0x0655A528
HOOK_EVMGR_RESUME = 0x0655A535
HOOK_OSD_VA = 0x0630B400
HOOK_OSD_GS_CALL = 0x06356485
HOOK_OSD_RESUME = 0x0630B40D
INVALIDATE_ALL_VA = 0x064C9602  # libObj + 0x7B1602 (Thumb call target 0x064C9603)

# __smod_bss field offsets (struct arri_live_state, 128 B)
OFF_STATUS = 4
OFF_STATE = 20
OFF_HUD_SUPPRESSED = 24
OFF_FORCE_REDRAW = 28
OFF_SKIP_FIRST_MENU = 32
OFF_SKIP_SYNTH_S1 = 36
OFF_OSD_A = 68
OFF_OSD_B = 72
OFF_FB_W = 96
OFF_FB_H = 100
OFF_FB_STRIDE = 104
OFF_FB_BYTES = 108
OFF_OSD_SRC = 112
OFF_OSD_PA_A = 116
OFF_GFX_W = 120
OFF_GFX_H = 124

LIBOBJ_GFX_CTX_VA = LIBOBJ_BASE + 0x013F0118  # 0x07108118

BASE = 0x40AB3000
STACK = 0x20000000
STOP = 0x31000000
ORIG_EV_STUB = 0x31010000
ORIG_GS_STUB = 0x31011000
ORIG_OSD_STUB = 0x31012000
EV_ADDR = 0x31020000
GFXENG_ADDR = 0x31030000
GFX_MOCK_BASE = 0x31040000
ANON_MMAP_BASE = 0x34000000
GPAGE, CPAGE, CCPAGE, REFPAGE = 0x30000000, 0x30100000, 0x30200000, 0x30300000
CCOUT_PAGE, STAGE_PAGE, BANK_PAGE = 0x30400000, 0x30500000, 0x30600000
OSD_A, OSD_B = 0x32000000, 0x32100000
OSD_SIZE = 640 * 480 * 2  # 0x96000
# Mode 2: 0x81000 Live View buffers with UNMAPPED guard space immediately after each 0x81000 region
OSD_81_A, OSD_81_B = 0x32400000, 0x32500000
OSD_81_SIZE = 0x81000
# Mode 2b: ESRAM 532x400 (stride 1088, 0x6A400 -> 0x6B000 mapped)
OSD_ESRAM_A, OSD_ESRAM_B = 0x32600000, 0x32700000
OSD_ESRAM_SIZE = 544 * 400 * 2  # 0x6A400


def parse_header(hdr_text: str):
    names = re.findall(r'"([^"]*)"', re.search(r"ARRI_NAMES\[.*?\]\[16\] = \{([^}]*)\};", hdr_text, re.S).group(1))
    g_stock = [int(v.rstrip("u"), 0) for v in re.search(r"GAMMA_STOCK\[96\] = \{([^}]*)\};", hdr_text).group(1).split(",")]
    c_stock = [int(v, 0) for v in re.search(r"COLOR_STOCK\[9\] = \{([^}]*)\};", hdr_text).group(1).split(",")]

    def parse_2d(sym: str):
        blk = re.search(rf"{sym}\[ARRI_N_LOOKS\]\[\d+\] = \{{(.*?)\n\}};", hdr_text, re.S).group(1)
        rows = []
        for m in re.finditer(r"\{([^}]*)\}", blk):
            rows.append([int(v.strip().rstrip("u"), 0) for v in m.group(1).split(",") if v.strip()])
        return rows

    g_looks = parse_2d("GAMMA_LOOKS")
    c_looks = parse_2d("COLOR_LOOKS")
    r_looks = parse_2d("REFADR_LOOKS")
    perm_m = re.search(r"ESRAM_PERM\[405\] = \{([^}]*)\};", hdr_text)
    esram_perm = [int(v.strip(), 0) for v in perm_m.group(1).split(",") if v.strip()] if perm_m else []
    return names, g_stock, c_stock, g_looks, c_looks, r_looks, esram_perm


def rgba4444_to_png(osd_bytes: bytes, out_path: Path, w: int = 640, h: int = 480, stride_px: int | None = None) -> None:
    """Composite RGBA4444 OSD over a subtle dark cinema backdrop (pure stdlib PNG)."""
    sp = stride_px if stride_px is not None else w
    total_px = sp * h
    vals = struct.unpack(f"<{total_px}H", osd_bytes[: total_px * 2])
    raw = bytearray()
    for y in range(h):
        raw.append(0)
        bg_r = 28 + (y * 18) // h
        bg_g = 36 + (y * 16) // h
        bg_b = 44 + (y * 14) // h
        row_off = y * sp
        for x in range(w):
            v = vals[row_off + x]
            a = v & 0xF
            if a == 0:
                raw.extend((bg_r, bg_g, bg_b))
            else:
                r = ((v >> 12) & 0xF) * 17
                g = ((v >> 8) & 0xF) * 17
                b = ((v >> 4) & 0xF) * 17
                af = a / 15.0
                raw.extend((
                    int(r * af + bg_r * (1.0 - af)),
                    int(g * af + bg_g * (1.0 - af)),
                    int(b * af + bg_b * (1.0 - af)),
                ))

    def chunk(tag: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    ihdr = struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(bytes(raw), 6)) + chunk(b"IEND", b"")
    out_path.write_bytes(png)


def patch_literal(code: bytearray, target_word: int, replacement: int, label: str) -> None:
    lit = struct.pack("<I", target_word)
    off = code.find(lit)
    assert off >= 0, f"trampoline literal {label} ({target_word:#x}) not found"
    struct.pack_into("<I", code, off, replacement)


def main() -> int:
    blob = MOD_PATH.read_bytes()
    hdr_text = HDR_PATH.read_text(encoding="utf-8")
    names, g_stock, c_stock, g_looks, c_looks, r_looks, esram_perm = parse_header(hdr_text)
    assert len(esram_perm) == 405, f"expected 405-entry ESRAM_PERM, got {len(esram_perm)}"

    magic, ver, flags, mod_name, code_size, fnv, bss_sz, on_off, off_off, n_hooks = struct.unpack_from("<III32s6I", blob)
    assert magic == 0x444F4D53 and ver == 2, f"bad SMOD header: {magic:#x} v{ver}"
    assert (flags & 0x10) != 0, f"expected SMOD_V2_FLAG_ACTION (0x10), got {flags:#x}"
    assert mod_name.rstrip(b"\0") == b"Arrivederci", f"unexpected mod name: {mod_name!r}"
    assert n_hooks == 2 and off_off == 0, f"expected 2 hooks and off_off==0, got {n_hooks}, {off_off}"

    # Parse both 40-byte hook table entries
    hooks: dict[int, int] = {}
    for i in range(n_hooks):
        hook_target, orig_len, fix_off, _orig, tmpl = struct.unpack_from("<IBB2x16s16s", blob, 68 + i * 40)
        assert orig_len == 12, f"hook {i} expected orig_len=12, got {orig_len}"
        hooks[hook_target] = struct.unpack_from("<I", tmpl, fix_off)[0]

    assert HOOK_EVMGR_VA in hooks, f"missing EventManager::push hook {HOOK_EVMGR_VA:#x}"
    assert HOOK_OSD_VA in hooks, f"missing GraphicsEngine::renderFrame hook {HOOK_OSD_VA:#x}"
    ev_handler_off = hooks[HOOK_EVMGR_VA]
    osd_handler_off = hooks[HOOK_OSD_VA]

    code_off = 68 + n_hooks * 40
    code = bytearray(blob[code_off : code_off + code_size])

    # Relocate libObj.so trampoline literals to Unicorn stubs
    patch_literal(code, HOOK_EVMGR_RESUME, ORIG_EV_STUB | 1, "EventManager::push resume")
    patch_literal(code, HOOK_OSD_GS_CALL, ORIG_GS_STUB | 1, "GraphicsSystem slot+0x0C")
    patch_literal(code, HOOK_OSD_RESUME, ORIG_OSD_STUB | 1, "GraphicsEngine::renderFrame resume")

    m = uc.Uc(uc.UC_ARCH_ARM, uc.UC_MODE_THUMB)
    map_sz = ((len(code) + bss_sz + 0x2000) + 0xFFF) & ~0xFFF
    m.mem_map(BASE, map_sz)
    m.mem_write(BASE, bytes(code))
    m.mem_map(STACK, 0x10000)
    m.mem_map(STOP, 0x1000)
    m.mem_map(EV_ADDR, 0x1000)
    m.mem_map(GFXENG_ADDR, 0x1000)
    m.mem_map(ANON_MMAP_BASE, 0x30000)

    # Stub 1: original EventManager::push -> movw r0, #0xCAFE; add sp, #16; pop.w {r4-r8, pc}
    m.mem_map(ORIG_EV_STUB, 0x1000)
    m.mem_write(ORIG_EV_STUB, bytes([0x4C, 0xF6, 0xFE, 0x20, 0x04, 0xB0, 0xBD, 0xE8, 0xF0, 0x81]))

    # Stub 2a: GraphicsSystem slot +0x0C called by trampoline 2 -> bx lr
    m.mem_map(ORIG_GS_STUB, 0x1000)
    m.mem_write(ORIG_GS_STUB, bytes([0x70, 0x47]))

    # Stub 2b: original GraphicsEngine::renderFrame resume -> add sp, #8; pop {r4, r5, r7, pc}
    m.mem_map(ORIG_OSD_STUB, 0x1000)
    m.mem_write(ORIG_OSD_STUB, bytes([0x02, 0xB0, 0xB0, 0xBD]))

    # Stub 3: invalidateAll(gfxeng + 0x94) at libObj + 0x7B1602 -> bx lr
    m.mem_map(INVALIDATE_ALL_VA & ~0xFFF, 0x1000)
    m.mem_write(INVALIDATE_ALL_VA, bytes([0x70, 0x47]))

    # Map EventManager singleton slot page (0x07089984 = 0 so post_libobj_event returns 0 cleanly)
    m.mem_map(0x07089000, 0x1000)
    # Map GraphicsSystem context pointer page (LIBOBJ_BASE + 0x013F0118 = 0x07108118)
    m.mem_map(LIBOBJ_GFX_CTX_VA & ~0xFFF, 0x1000)
    m.mem_map(GFX_MOCK_BASE, 0x2000)

    # Track calls to OSD trampoline and invalidateAll
    osd_stub_stats = {"gs": 0, "osd": 0, "invalidate_args": []}

    def on_code(mu, address, _size, _ud):
        if address == ORIG_GS_STUB:
            osd_stub_stats["gs"] += 1
        elif address == ORIG_OSD_STUB:
            osd_stub_stats["osd"] += 1
        elif address == INVALIDATE_ALL_VA:
            osd_stub_stats["invalidate_args"].append(mu.reg_read(A.UC_ARM_REG_R0))

    m.hook_add(uc.UC_HOOK_CODE, on_code, begin=ORIG_GS_STUB, end=ORIG_GS_STUB + 2)
    m.hook_add(uc.UC_HOOK_CODE, on_code, begin=ORIG_OSD_STUB, end=ORIG_OSD_STUB + 2)
    m.hook_add(uc.UC_HOOK_CODE, on_code, begin=INVALIDATE_ALL_VA, end=INVALIDATE_ALL_VA + 2)

    # Map OSD_A and OSD_B (640x480x2 = 0x96000 -> 0x97000)
    m.mem_map(OSD_A, 0x97000)
    m.mem_map(OSD_B, 0x97000)
    # Map Mode 2 0x81000 buffers with exact 0x81000 size (unmapped guard immediately after!)
    m.mem_map(OSD_81_A, OSD_81_SIZE)
    m.mem_map(OSD_81_B, OSD_81_SIZE)
    # Map Mode 2b ESRAM 532x400 buffers (0x6A400 -> 0x6B000)
    m.mem_map(OSD_ESRAM_A, 0x6B000)
    m.mem_map(OSD_ESRAM_B, 0x6B000)

    # Map /dev/mem target pages with 0x5A sentinels around each table
    goff, coff, ccoff, refoff = GAMMA_PA & 0xFFF, COLOR_PA & 0xFFF, CC_TUNING_PA & 0xFFF, REFADR0_PA & 0xFFF
    for page, off, init in (
        (GPAGE, goff, struct.pack("<96I", *g_stock)),
        (CPAGE, coff, struct.pack("<9h", *c_stock)),
        (CCPAGE, ccoff, b"\xff\xff"),
        (REFPAGE, refoff, b"\x00" * 1215),
    ):
        m.mem_map(page, 0x1000)
        m.mem_write(page, b"\x5a" * 0x1000)
        m.mem_write(page + off, init)

    # Map live CC output page (0x043cc000: +0x430 bank VA, +0x434 req, +0x4b0 copy1, +0xa0a copy2),
    # LUT stage page (0x04426000: +0xb0c bank VA, +0xb10 req), and synthetic eSRAM bank page (0x044a0000).
    m.mem_map(CCOUT_PAGE, 0x1000)
    m.mem_write(CCOUT_PAGE, b"\x5a" * 0x1000)
    m.mem_write(CCOUT_PAGE + (CC_LIVE_COPY1_PA & 0xFFF), struct.pack("<9h", *c_stock))
    m.mem_write(CCOUT_PAGE + (CC_LIVE_COPY2_PA & 0xFFF), struct.pack("<9h", *c_stock))
    m.mem_write(CCOUT_PAGE + (CC_LUT_BANK_PA & 0xFFF), struct.pack("<I", SYNTH_BANK_VA))
    m.mem_write(CCOUT_PAGE + (CC_LUT_REQ_PA & 0xFFF), b"\x00")

    m.mem_map(STAGE_PAGE, 0x1000)
    m.mem_write(STAGE_PAGE, b"\x5a" * 0x1000)
    m.mem_write(STAGE_PAGE + (LUT_STAGE_BANK_PA & 0xFFF), struct.pack("<I", SYNTH_BANK_VA))
    m.mem_write(STAGE_PAGE + (LUT_STAGE_REQ_PA & 0xFFF), b"\x00")

    m.mem_map(BANK_PAGE, 0x1000)
    m.mem_write(BANK_PAGE, b"\x5a" * 0x1000)
    m.mem_write(BANK_PAGE, b"\x00" * 1620)

    maps_holder = [(
        f"{LIBOBJ_BASE:08x}-07118000 r-xp 00000000 00:05 2 /usr/lib/libObj.so\n"
        f"{OSD_A:08x}-{OSD_A + OSD_SIZE:08x} rw-s 23a80000 00:05 1 /dev/stream\n"
        f"{OSD_B:08x}-{OSD_B + OSD_SIZE:08x} rw-s 23b16000 00:05 1 /dev/stream\n"
    ).encode()]
    maps_eintr = [0]

    logs: list[str] = []
    stream_diag_logs: list[str] = []
    mounts: list[tuple[str, str]] = []
    umounts: list[str] = []
    open_fds: dict[int, dict[str, object]] = {}
    next_fd = [10]

    def intr(mu, _intno, _ud):
        nr = mu.reg_read(A.UC_ARM_REG_R7)
        a = [mu.reg_read(r) for r in (A.UC_ARM_REG_R0, A.UC_ARM_REG_R1, A.UC_ARM_REG_R2,
                                      A.UC_ARM_REG_R3, A.UC_ARM_REG_R4, A.UC_ARM_REG_R5)]
        ret = 0
        if nr == 5:  # open
            path = bytes(mu.mem_read(a[0], 96)).split(b"\0")[0].decode(errors="replace")
            fd = next_fd[0]
            next_fd[0] += 1
            open_fds[fd] = {"path": path, "pos": 0}
            ret = fd
        elif nr == 3:  # read
            info = open_fds[a[0]]
            if info["path"] == "/proc/self/maps":
                if maps_eintr[0] > 0:
                    maps_eintr[0] -= 1
                    ret = (-4) & 0xFFFFFFFF  # simulated -EINTR
                else:
                    pos = int(info["pos"])
                    chunk = maps_holder[0][pos : pos + a[2]]
                    mu.mem_write(a[1], chunk)
                    info["pos"] = pos + len(chunk)
                    ret = len(chunk)
            else:
                ret = 0
        elif nr == 4:  # write
            data = bytes(mu.mem_read(a[1], a[2]))
            info = open_fds[a[0]]
            if info["path"].endswith("arrivederci_live.log"):
                logs.append(data.decode())
            elif info["path"].endswith("arrivederci_stream.log"):
                stream_diag_logs.append(data.decode())
            ret = len(data)
        elif nr == 6:  # close
            open_fds.pop(a[0], None)
            ret = 0
        elif nr == 192:  # mmap2
            if (a[3] & 0x20) != 0:  # MAP_ANONYMOUS (e.g. clone() thread stack)
                ret = ANON_MMAP_BASE
            else:
                assert a[1] in (4096, 8192) and a[2:4] == [3, 1], f"unexpected mmap2 args: {a}"
                ret = {
                    GAMMA_PA >> 12: GPAGE,
                    COLOR_PA >> 12: CPAGE,
                    CC_TUNING_PA >> 12: CCPAGE,
                    REFADR0_PA >> 12: REFPAGE,
                    CC_OUT_PA >> 12: CCOUT_PAGE,
                    LUT_STAGE_BANK_PA >> 12: STAGE_PAGE,
                    SYNTH_BANK_PA >> 12: BANK_PAGE,
                }[a[5]]
        elif nr == 91:  # munmap
            ret = 0
        elif nr == 120:  # clone -> -ENOSYS in single-threaded Unicorn (triggers immediate STATE_ARMED)
            ret = (-38) & 0xFFFFFFFF
        elif nr == 39:  # mkdir
            ret = 0
        elif nr == 21:  # mount
            src = bytes(mu.mem_read(a[0], 96)).split(b"\0")[0].decode()
            dst = bytes(mu.mem_read(a[1], 96)).split(b"\0")[0].decode()
            mounts.append((src, dst))
            ret = 0
        elif nr == 52:  # umount2
            dst = bytes(mu.mem_read(a[0], 96)).split(b"\0")[0].decode()
            umounts.append(dst)
            ret = 0
        elif nr == 0x000F0002:  # ARM cacheflush
            ret = 0
        else:
            raise AssertionError(f"unexpected syscall {nr}")
        mu.reg_write(A.UC_ARM_REG_R0, ret)

    m.hook_add(uc.UC_HOOK_INTR, intr)

    bss_addr = BASE + code_size

    def read_u32_bss(off: int) -> int:
        return struct.unpack("<I", bytes(m.mem_read(bss_addr + off, 4)))[0]

    def write_u32_bss(off: int, val: int) -> None:
        m.mem_write(bss_addr + off, struct.pack("<I", val))

    def call_life(arg: int) -> None:
        m.reg_write(A.UC_ARM_REG_R0, arg)
        m.reg_write(A.UC_ARM_REG_SP, STACK + 0xF000)
        m.reg_write(A.UC_ARM_REG_LR, STOP | 1)
        m.emu_start((BASE + (on_off & ~1)) | 1, STOP, count=25_000_000)
        assert m.reg_read(A.UC_ARM_REG_PC) == STOP, f"call_life({arg}) did not return (PC={m.reg_read(A.UC_ARM_REG_PC):#x})"

    def send_event(ev_id: int) -> int:
        m.mem_write(EV_ADDR, struct.pack("<II", 0, ev_id))
        m.reg_write(A.UC_ARM_REG_R0, 0x12340000)
        m.reg_write(A.UC_ARM_REG_R1, EV_ADDR)
        m.reg_write(A.UC_ARM_REG_R2, 1)
        m.reg_write(A.UC_ARM_REG_SP, STACK + 0xF000)
        m.reg_write(A.UC_ARM_REG_LR, STOP | 1)
        m.emu_start((BASE + (ev_handler_off & ~1)) | 1, STOP, count=25_000_000)
        assert m.reg_read(A.UC_ARM_REG_PC) == STOP, f"send_event({ev_id:#x}) did not return (PC={m.reg_read(A.UC_ARM_REG_PC):#x})"
        return m.reg_read(A.UC_ARM_REG_R0)

    def call_osd_draw(gfxeng: int = GFXENG_ADDR) -> None:
        m.reg_write(A.UC_ARM_REG_R0, gfxeng)
        m.reg_write(A.UC_ARM_REG_SP, STACK + 0xF000)
        m.reg_write(A.UC_ARM_REG_LR, STOP | 1)
        m.emu_start((BASE + (osd_handler_off & ~1)) | 1, STOP, count=25_000_000)
        assert m.reg_read(A.UC_ARM_REG_PC) == STOP, f"call_osd_draw did not return (PC={m.reg_read(A.UC_ARM_REG_PC):#x})"

    def check_preset(idx: int, expect_lut_req: bool = True) -> None:
        gp = bytes(m.mem_read(GPAGE, 0x1000))
        cp = bytes(m.mem_read(CPAGE, 0x1000))
        ccp = bytes(m.mem_read(CCPAGE, 0x1000))
        rfp = bytes(m.mem_read(REFPAGE, 0x1000))

        # Guard sentinels untouched
        assert gp[:goff] == b"\x5a" * goff and gp[goff + 384 :] == b"\x5a" * (0x1000 - goff - 384)
        assert cp[:coff] == b"\x5a" * coff and cp[coff + 18 :] == b"\x5a" * (0x1000 - coff - 18)
        assert ccp[:ccoff] == b"\x5a" * ccoff and ccp[ccoff + 2 :] == b"\x5a" * (0x1000 - ccoff - 2)
        assert rfp[:refoff] == b"\x5a" * refoff and rfp[refoff + 1215 :] == b"\x5a" * (0x1000 - refoff - 1215)

        exp_g = struct.pack("<96I", *(g_stock if idx == 0 else g_looks[idx - 1]))
        exp_c = struct.pack("<9h", *(c_stock if idx == 0 else c_looks[idx - 1]))
        exp_cc = b"\xff\xff" if idx == 0 else b"\x00\x00"
        exp_r = b"\x00" * 1215 if idx == 0 else bytes(r_looks[idx - 1])

        assert gp[goff : goff + 384] == exp_g, f"gamma mismatch for preset {idx}"
        assert cp[coff : coff + 18] == exp_c, f"color mismatch for preset {idx}"
        assert ccp[ccoff : ccoff + 2] == exp_cc, f"cc_tuning mismatch for preset {idx}"
        assert rfp[refoff : refoff + 1215] == exp_r, f"refadr mismatch for preset {idx}"

        # Live CC matrix copies (PA 0x043cc4b0 & PA 0x043cca0a) + eSRAM bank + upload trigger
        cc_out = bytes(m.mem_read(CCOUT_PAGE, 0x1000))
        c1_off = CC_LIVE_COPY1_PA & 0xFFF
        c2_off = CC_LIVE_COPY2_PA & 0xFFF
        assert cc_out[c1_off : c1_off + 18] == exp_c, f"CC live copy 1 mismatch for preset {idx}"
        assert cc_out[c2_off : c2_off + 18] == exp_c, f"CC live copy 2 mismatch for preset {idx}"
        assert cc_out[c1_off - 2 : c1_off] == b"\x5a\x5a" and cc_out[c1_off + 18 : c1_off + 20] == b"\x5a\x5a"
        assert cc_out[c2_off - 2 : c2_off] == b"\x5a\x5a" and cc_out[c2_off + 18 : c2_off + 20] == b"\x5a\x5a"

        bank_raw = bytes(m.mem_read(BANK_PAGE, 0x1000))
        assert bank_raw[1620:] == b"\x5a" * (0x1000 - 1620), "eSRAM bank tail sentinel corrupted"
        if idx == 0:
            exp_bank = b"\x00" * 1620
        else:
            planes = r_looks[idx - 1]
            words = [
                ((planes[node] & 0x7F) << 16) | ((planes[node + 405] & 0x7F) << 8) | (planes[node + 810] & 0x7F)
                for node in esram_perm
            ]
            exp_bank = struct.pack("<405I", *words)
        assert bank_raw[:1620] == exp_bank, f"eSRAM 1620-B bank mismatch for preset {idx}"
        if expect_lut_req:
            assert cc_out[CC_LUT_REQ_PA & 0xFFF] == 1, f"CC+0xb0 upload request not asserted for preset {idx}"
            st_out = bytes(m.mem_read(STAGE_PAGE, 0x1000))
            assert st_out[LUT_STAGE_REQ_PA & 0xFFF] == 1, f"stage+0x18 upload request not asserted for preset {idx}"
            # Clear request bytes so next preset switch proves re-assertion
            m.mem_write(CCOUT_PAGE + (CC_LUT_REQ_PA & 0xFFF), b"\x00")
            m.mem_write(STAGE_PAGE + (LUT_STAGE_REQ_PA & 0xFFF), b"\x00")

        status = bytes(m.mem_read(bss_addr + OFF_STATUS, 16)).split(b"\0")[0].decode()
        exp_status = "Off" if idx == 0 else names[idx]
        assert status == exp_status, f"status {status!r} != {exp_status!r}"

    # 1. Pre-fill OSD_A & OSD_B with simulated Sony stock HUD pixels (0xFFFF) before arming!
    m.mem_write(OSD_A, b"\xff" * OSD_SIZE)
    m.mem_write(OSD_B, b"\xff" * OSD_SIZE)

    has_sabin = "SABIN_EMBEDDED" in hdr_text
    call_life(1)
    check_preset(1)
    assert read_u32_bss(OFF_STATE) == 2, f"expected STATE_ARMED (2), got {read_u32_bss(OFF_STATE)}"
    assert read_u32_bss(OFF_HUD_SUPPRESSED) == 1, "expected hud_suppressed==1 when armed"
    assert len(mounts) == (6 if has_sabin else 0) and len(umounts) == 0

    osd_a_active = bytes(m.mem_read(OSD_A, OSD_SIZE))
    osd_b_active = bytes(m.mem_read(OSD_B, OSD_SIZE))
    assert osd_a_active == osd_b_active, "OSD_A and OSD_B must match"
    assert read_u32_bss(OFF_FB_W) == 640 and read_u32_bss(OFF_FB_H) == 480
    assert read_u32_bss(OFF_FB_STRIDE) == 1280 and read_u32_bss(OFF_FB_BYTES) == OSD_SIZE
    dock_y_480 = 480 - 94 - 10  # 376
    assert any(b != 0 for b in osd_a_active[dock_y_480 * 640 * 2 :]), "OSD dock (y>=376) should be drawn"
    # Full-screen stock OSD clear: y = 0..375 must be 100% 0x0000 even though pre-filled with 0xFFFF!
    assert osd_a_active[: dock_y_480 * 640 * 2] == b"\x00" * (dock_y_480 * 640 * 2), "y=0..375 must be cleared to 0x0000"

    preview_png = BUILD_DIR / "osd_preview_neutral_g4.png"
    rgba4444_to_png(osd_a_active, preview_png, 640, 480)

    # 2. Stock HUD suppression hook: while hud_suppressed==1, must return early (0 trampoline calls)
    call_osd_draw(GFXENG_ADDR)
    call_osd_draw(GFXENG_ADDR)
    assert osd_stub_stats["gs"] == 0 and osd_stub_stats["osd"] == 0, f"HUD hook leaked while suppressed: {osd_stub_stats}"
    assert osd_stub_stats["invalidate_args"] == [], "invalidateAll must not be called while suppressed"

    # 3. Synthetic MENU (from core.c post_menu_key) rewrites ev+4 in-place to KEY_S1_PRESS & passes through without disarming!
    assert send_event(KEY_MENU_EVENT) == 0xCAFE
    assert struct.unpack("<I", bytes(m.mem_read(EV_ADDR + 4, 4)))[0] == KEY_S1_PRESS, "skip_first_menu must rewrite MENU -> S1_PRESS"
    assert read_u32_bss(OFF_STATE) == 2 and read_u32_bss(OFF_HUD_SUPPRESSED) == 1

    write_u32_bss(OFF_SKIP_SYNTH_S1, 2)
    assert send_event(KEY_S1_PRESS) == 0xCAFE
    assert read_u32_bss(OFF_STATE) == 2 and read_u32_bss(OFF_HUD_SUPPRESSED) == 1
    assert send_event(KEY_S1_REL) == 0xCAFE
    assert read_u32_bss(OFF_STATE) == 2 and read_u32_bss(OFF_HUD_SUPPRESSED) == 1
    assert read_u32_bss(OFF_SKIP_SYNTH_S1) == 0

    # 4. Cycle RIGHT through all 8 presets: 2, 3, 4, 5, 6, 7, 0 (STOCK), 1 (NEUTRAL G4)
    for expected in (2, 3, 4, 5, 6, 7, 0, 1):
        assert send_event(KEY_RIGHT_PRESS) == 0
        assert send_event(KEY_RIGHT_REL) == 0
        check_preset(expected)
        if expected == 7:
            rgba4444_to_png(bytes(m.mem_read(OSD_A, OSD_SIZE)), BUILD_DIR / "osd_preview_scinetone.png")

    # 5. Cycle LEFT / UP / DOWN / Wheel CW+CCW / Top Dial CW+CCW
    assert send_event(KEY_LEFT_PRESS) == 0
    check_preset(0)
    assert send_event(KEY_LEFT_PRESS) == 0
    check_preset(7)
    assert send_event(KEY_DOWN_PRESS) == 0
    check_preset(0)
    assert send_event(KEY_UP_PRESS) == 0
    check_preset(7)
    assert send_event(KEY_WHEEL_CW) == 0
    check_preset(0)
    assert send_event(KEY_WHEEL_CCW) == 0
    check_preset(7)
    assert send_event(KEY_DIAL_CW) == 0
    check_preset(0)
    assert send_event(KEY_DIAL_CCW) == 0
    check_preset(7)

    # 6. ENTER (OK) locks S-Cinetone, wipes OSD A & B, disarms, clears hud_suppressed, sets force_stock_redraw
    assert send_event(KEY_ENTER_PRESS) == 0
    assert read_u32_bss(OFF_STATE) == 0
    assert read_u32_bss(OFF_HUD_SUPPRESSED) == 0
    assert read_u32_bss(OFF_FORCE_REDRAW) == 1
    assert bytes(m.mem_read(OSD_A, OSD_SIZE)) == b"\x00" * OSD_SIZE
    assert bytes(m.mem_read(OSD_B, OSD_SIZE)) == b"\x00" * OSD_SIZE
    assert send_event(KEY_ENTER_REL) == 0  # swallowed release

    # Next GraphicsEngine::renderFrame calls invalidateAll(gfxeng + 0x94) once + original trampoline
    call_osd_draw(GFXENG_ADDR)
    assert osd_stub_stats["invalidate_args"] == [GFXENG_ADDR + 0x94], f"unexpected invalidateAll args: {osd_stub_stats}"
    assert osd_stub_stats["gs"] == 1 and osd_stub_stats["osd"] == 1
    assert read_u32_bss(OFF_FORCE_REDRAW) == 0
    # Second renderFrame calls trampoline without re-calling invalidateAll
    call_osd_draw(GFXENG_ADDR)
    assert len(osd_stub_stats["invalidate_args"]) == 1
    assert osd_stub_stats["gs"] == 2 and osd_stub_stats["osd"] == 2

    # Subsequent LEFT passes through to Sony; preset 7 remains locked
    assert send_event(KEY_LEFT_PRESS) == 0xCAFE
    check_preset(7, expect_lut_req=False)

    # 7. Real S1 / MENU / REC / PLAY each disarm cleanly, wipe OSD, pass through, and restore stock HUD
    for label, ev_id, consume_first_menu in (
        ("S1", KEY_S1_PRESS, False),
        ("MENU", KEY_MENU_EVENT, True),
        ("REC", KEY_MOVIE_PRESS, False),
        ("PLAY", KEY_PLAY_PRESS, False),
    ):
        call_life(1)
        assert read_u32_bss(OFF_STATE) == 2 and read_u32_bss(OFF_HUD_SUPPRESSED) == 1
        assert any(b != 0 for b in bytes(m.mem_read(OSD_A, OSD_SIZE)))
        if consume_first_menu:
            assert send_event(KEY_MENU_EVENT) == 0xCAFE  # consumes skip_first_menu
            assert read_u32_bss(OFF_STATE) == 2
        prev_inv = len(osd_stub_stats["invalidate_args"])
        prev_osd = osd_stub_stats["osd"]
        assert send_event(ev_id) == 0xCAFE, f"{label} must pass through"
        assert read_u32_bss(OFF_STATE) == 0, f"{label} must disarm"
        assert read_u32_bss(OFF_HUD_SUPPRESSED) == 0, f"{label} must clear hud_suppressed"
        assert read_u32_bss(OFF_FORCE_REDRAW) == 1, f"{label} must set force_stock_redraw"
        assert bytes(m.mem_read(OSD_A, OSD_SIZE)) == b"\x00" * OSD_SIZE, f"{label} must wipe OSD_A"
        assert bytes(m.mem_read(OSD_B, OSD_SIZE)) == b"\x00" * OSD_SIZE, f"{label} must wipe OSD_B"
        call_osd_draw(GFXENG_ADDR)
        assert len(osd_stub_stats["invalidate_args"]) == prev_inv + 1
        assert osd_stub_stats["osd"] == prev_osd + 1

    # 7b. Alternate Movie-mode DMM offsets + simulated -EINTR during /proc/self/maps read
    maps_holder[0] = (
        f"{LIBOBJ_BASE:08x}-07118000 r-xp 00000000 00:05 2 /usr/lib/libObj.so\n"
        f"08a5f000-0aa5f000 rw-s 202e0000 00:05 1 /dev/stream\n"
        f"{OSD_A:08x}-{OSD_A + OSD_SIZE:08x} rw-s 23c00000 00:05 1 /dev/stream\n"
        f"{OSD_B:08x}-{OSD_B + OSD_SIZE:08x} rw-s 23d00000 00:05 1 /dev/stream\n"
    ).encode()
    maps_eintr[0] = 2
    m.mem_write(OSD_A, b"\x00" * OSD_SIZE)
    m.mem_write(OSD_B, b"\x00" * OSD_SIZE)
    call_life(1)
    assert maps_eintr[0] == 0, "simulated -EINTR must have been retried"
    assert read_u32_bss(68) == OSD_A and read_u32_bss(72) == OSD_B, "alternate DMM offsets must be discovered"
    assert any(b != 0 for b in bytes(m.mem_read(OSD_A, OSD_SIZE))), "dock must render to alternate OSD_A"
    assert send_event(KEY_ENTER_PRESS) == 0

    # 8. Mode 2: 0x81000 Live View pair ONLY (PA 0x23C30000 / 0x23CB0000; 23A80000/23B16000 unmapped!)
    maps_holder[0] = (
        f"{LIBOBJ_BASE:08x}-07118000 r-xp 00000000 00:05 2 /usr/lib/libObj.so\n"
        f"08a5f000-0aa5f000 rw-s 202e0000 00:05 1 /dev/stream\n"
        f"{OSD_81_A:08x}-{OSD_81_A + OSD_81_SIZE:08x} rw-s 23c30000 00:05 1 /dev/stream\n"
        f"{OSD_81_B:08x}-{OSD_81_B + OSD_81_SIZE:08x} rw-s 23cb0000 00:05 1 /dev/stream\n"
    ).encode()
    # Pre-fill 0..0x78000 with 0xFFFF (simulated stock HUD) and 0x78000..0x81000 with 0x5A tail sentinels
    tail_len_81 = OSD_81_SIZE - 0x78000
    m.mem_write(OSD_81_A, b"\xff" * 0x78000 + b"\x5a" * tail_len_81)
    m.mem_write(OSD_81_B, b"\xff" * 0x78000 + b"\x5a" * tail_len_81)
    call_life(1)
    assert read_u32_bss(OFF_STATE) == 2 and read_u32_bss(OFF_HUD_SUPPRESSED) == 1
    assert read_u32_bss(OFF_OSD_A) == OSD_81_A and read_u32_bss(OFF_OSD_B) == OSD_81_B, "Mode 2 must select 23C30000/23CB0000"
    assert read_u32_bss(OFF_FB_W) == 640 and read_u32_bss(OFF_FB_H) == 384, (
        f"Mode 2 geometry mismatch: {read_u32_bss(OFF_FB_W)}x{read_u32_bss(OFF_FB_H)}"
    )
    assert read_u32_bss(OFF_FB_STRIDE) == 1280 and read_u32_bss(OFF_FB_BYTES) == 0x78000
    assert read_u32_bss(OFF_OSD_PA_A) == 0x23C30000

    osd81_a = bytes(m.mem_read(OSD_81_A, OSD_81_SIZE))
    osd81_b = bytes(m.mem_read(OSD_81_B, OSD_81_SIZE))
    assert osd81_a == osd81_b, "Mode 2 OSD_A and OSD_B must match"
    # Verify 0 out-of-bounds writes past 0x78000 (and unmapped guard past 0x81000 did not fault)
    assert osd81_a[0x78000:] == b"\x5a" * tail_len_81, "Mode 2 wrote past 0x78000 into 0x81000 tail!"
    assert osd81_b[0x78000:] == b"\x5a" * tail_len_81, "Mode 2 wrote past 0x78000 into OSD_B tail!"
    dock_y_384 = 384 - 94 - 10  # 280
    assert osd81_a[: dock_y_384 * 640 * 2] == b"\x00" * (dock_y_384 * 640 * 2), "Mode 2 y=0..279 must be cleared"
    assert any(b != 0 for b in osd81_a[dock_y_384 * 640 * 2 : 0x78000]), "Mode 2 dock (y=280..373) must be rendered"

    preview_81_png = BUILD_DIR / "osd_preview_0x81000_640x384.png"
    rgba4444_to_png(osd81_a[:0x78000], preview_81_png, 640, 384)

    # Mode 2 HUD suppression + OK & S1 clean wipe + stock HUD restore
    prev_osd = osd_stub_stats["osd"]
    call_osd_draw(GFXENG_ADDR)
    assert osd_stub_stats["osd"] == prev_osd, "Mode 2 must suppress stock renderFrame while armed"
    prev_inv = len(osd_stub_stats["invalidate_args"])
    assert send_event(KEY_ENTER_PRESS) == 0
    assert read_u32_bss(OFF_STATE) == 0 and read_u32_bss(OFF_HUD_SUPPRESSED) == 0
    assert bytes(m.mem_read(OSD_81_A, 0x78000)) == b"\x00" * 0x78000, "Mode 2 OK must wipe OSD_81_A"
    assert bytes(m.mem_read(OSD_81_B, 0x78000)) == b"\x00" * 0x78000, "Mode 2 OK must wipe OSD_81_B"
    assert bytes(m.mem_read(OSD_81_A + 0x78000, tail_len_81)) == b"\x5a" * tail_len_81
    call_osd_draw(GFXENG_ADDR)
    assert len(osd_stub_stats["invalidate_args"]) == prev_inv + 1
    assert osd_stub_stats["osd"] == prev_osd + 1

    # Mode 2 S1 exit check
    call_life(1)
    assert read_u32_bss(OFF_STATE) == 2 and read_u32_bss(OFF_HUD_SUPPRESSED) == 1
    prev_inv = len(osd_stub_stats["invalidate_args"])
    prev_osd = osd_stub_stats["osd"]
    assert send_event(KEY_S1_PRESS) == 0xCAFE
    assert read_u32_bss(OFF_STATE) == 0 and read_u32_bss(OFF_HUD_SUPPRESSED) == 0
    assert bytes(m.mem_read(OSD_81_A, 0x78000)) == b"\x00" * 0x78000, "Mode 2 S1 must wipe OSD_81_A"
    assert bytes(m.mem_read(OSD_81_B, 0x78000)) == b"\x00" * 0x78000, "Mode 2 S1 must wipe OSD_81_B"
    call_osd_draw(GFXENG_ADDR)
    assert len(osd_stub_stats["invalidate_args"]) == prev_inv + 1
    assert osd_stub_stats["osd"] == prev_osd + 1

    # 8b. Mode 2b: Direct RenderTargetOGL -> BMP[0..1] ESRAM 532x400 discovery (no /dev/stream in maps)
    ctx_a = GFX_MOCK_BASE + 0x000
    rt_a = GFX_MOCK_BASE + 0x100
    surf_a = GFX_MOCK_BASE + 0x300
    nwin_a = GFX_MOCK_BASE + 0x400
    dwin_a = GFX_MOCK_BASE + 0x500
    vec_a = GFX_MOCK_BASE + 0x600
    bmp0_a = GFX_MOCK_BASE + 0x700
    bmp1_a = GFX_MOCK_BASE + 0x740
    info0_a = GFX_MOCK_BASE + 0x800
    info1_a = GFX_MOCK_BASE + 0x840
    m.mem_write(LIBOBJ_GFX_CTX_VA, struct.pack("<I", ctx_a))
    m.mem_write(ctx_a + 0x10, struct.pack("<I", rt_a))
    m.mem_write(rt_a + 0x14, struct.pack("<HH", 532, 400))
    m.mem_write(rt_a + 0x16C, struct.pack("<I", surf_a))
    m.mem_write(surf_a + 0x70, struct.pack("<I", nwin_a))
    m.mem_write(nwin_a + 0x04, struct.pack("<I", 0))
    m.mem_write(nwin_a + 0x0C, struct.pack("<I", dwin_a))
    m.mem_write(dwin_a + 0x58 + 0x58, struct.pack("<II", vec_a, vec_a + 16))
    m.mem_write(vec_a, struct.pack("<IIII", bmp0_a, 0, bmp1_a, 0))
    m.mem_write(bmp0_a + 0x04, struct.pack("<II", info0_a, OSD_ESRAM_A))
    m.mem_write(bmp1_a + 0x04, struct.pack("<II", info1_a, OSD_ESRAM_B))
    for info_a, pa_val in ((info0_a, 0xFE100000), (info1_a, 0xFE180000)):
        m.mem_write(info_a + 0x10, struct.pack("<HH", 532, 400))
        m.mem_write(info_a + 0x18, struct.pack("<HH", 544, 400))
        m.mem_write(info_a + 0x1C, struct.pack("<I", 1))  # RGBA4444
        m.mem_write(info_a + 0x24, struct.pack("<I", pa_val))

    maps_holder[0] = (
        f"{LIBOBJ_BASE:08x}-07118000 r-xp 00000000 00:05 2 /usr/lib/libObj.so\n"
    ).encode()
    m.mem_write(OSD_ESRAM_A, b"\xff" * OSD_ESRAM_SIZE)
    m.mem_write(OSD_ESRAM_B, b"\xff" * OSD_ESRAM_SIZE)
    call_life(1)
    assert read_u32_bss(OFF_OSD_SRC) == 1, "Mode 2b must use direct BMP[0..1] discovery (osd_src=1)"
    assert read_u32_bss(OFF_OSD_A) == OSD_ESRAM_A and read_u32_bss(OFF_OSD_B) == OSD_ESRAM_B
    assert read_u32_bss(OFF_FB_W) == 532 and read_u32_bss(OFF_FB_H) == 400
    assert read_u32_bss(OFF_FB_STRIDE) == 1088 and read_u32_bss(OFF_OSD_PA_A) == 0xFE100000
    esram_a = bytes(m.mem_read(OSD_ESRAM_A, OSD_ESRAM_SIZE))
    assert any(b != 0 for b in esram_a[296 * 1088 :]), "Mode 2b ESRAM dock (y>=296) must be rendered"
    assert esram_a[: 296 * 1088] == b"\x00" * (296 * 1088), "Mode 2b y=0..295 must be cleared"
    assert send_event(KEY_ENTER_PRESS) == 0
    # Clear mock g_gfx_ctx before Mode 3
    m.mem_write(LIBOBJ_GFX_CTX_VA, struct.pack("<I", 0))

    # 9. Mode 3 (Fail-Safe): NO valid OSD buffers mapped -> NEVER suppress renderFrame!
    stream_diag_logs.clear()
    maps_holder[0] = (
        f"{LIBOBJ_BASE:08x}-07118000 r-xp 00000000 00:05 2 /usr/lib/libObj.so\n"
        f"08a5f000-0aa5f000 rw-s 202e0000 00:05 1 /dev/stream\n"
    ).encode()
    call_life(1)
    assert read_u32_bss(OFF_OSD_A) == 0 and read_u32_bss(OFF_FB_W) == 0 and read_u32_bss(OFF_FB_H) == 0
    assert read_u32_bss(OFF_HUD_SUPPRESSED) == 0, "Mode 3 fail-safe: hud_suppressed must be 0 when no OSD mapped"
    assert len(stream_diag_logs) > 0, "Mode 3 fail-safe: expected arrivederci_stream.log diagnostic dump"

    # Even if hud_suppressed were forced to 1, arri_osd_draw_hook must NOT suppress renderFrame!
    write_u32_bss(OFF_HUD_SUPPRESSED, 1)
    prev_gs = osd_stub_stats["gs"]
    prev_osd = osd_stub_stats["osd"]
    call_osd_draw(GFXENG_ADDR)
    assert osd_stub_stats["gs"] == prev_gs + 1 and osd_stub_stats["osd"] == prev_osd + 1, (
        "Mode 3 fail-safe violated: renderFrame was suppressed without a valid OSD surface!"
    )
    assert send_event(KEY_ENTER_PRESS) == 0

    # 10. REFADR0 mode-switch scratch recovery + fail-closed foreign memory guards
    # 10a. Mode-switch scratch bytes in REFADR0_PA while CC_TUNING_PA == 0x0000 must recover cleanly
    m.mem_write(CCPAGE + ccoff, b"\x00\x00")
    m.mem_write(REFPAGE + refoff, b"\xAB" * 1215)
    call_life(1)
    assert bytes(m.mem_read(CCPAGE + ccoff, 2)) == b"\x00\x00"
    assert bytes(m.mem_read(REFPAGE + refoff, 1215)) == bytes(r_looks[read_u32_bss(44) - 1]), (
        "REFADR0 mode-switch scratch bytes must be overwritten when CC_TUNING_PA is valid (0x0000)"
    )
    # 10b. Foreign CC_TUNING_PA (0x1234) must fail closed (l=x, zero overwrite)
    m.mem_write(CCPAGE + ccoff, b"\x34\x12")
    m.mem_write(REFPAGE + refoff, b"\xCD" * 1215)
    assert send_event(KEY_RIGHT_PRESS) == 0
    assert bytes(m.mem_read(CCPAGE + ccoff, 2)) == b"\x34\x12", "foreign CC_TUNING_PA must stay untouched"
    assert bytes(m.mem_read(REFPAGE + refoff, 1215)) == b"\xCD" * 1215, "REFADR0_PA must stay untouched on foreign CC_TUNING_PA"
    assert any("l=x" in line for line in logs[-3:]), f"expected l=x in logs: {logs[-3:]}"
    m.mem_write(CCPAGE + ccoff, b"\xff\xff")
    m.mem_write(REFPAGE + refoff, b"\x00" * 1215)

    # 10c. Foreign COLOR_PA guard: corrupt COLOR_PA, re-arm, verify untouched
    foreign = b"\x11\x22" * 9
    m.mem_write(CPAGE + coff, foreign)
    call_life(1)
    assert send_event(KEY_RIGHT_PRESS) == 0
    assert bytes(m.mem_read(CPAGE + coff, 18)) == foreign, "foreign color bytes must stay untouched"
    assert any("c=x" in line for line in logs), f"expected c=x in logs: {logs[-3:]}"

    print(f"PASS: ArrivederciLive.mod v3 ({len(blob)} B, 2 hooks) verified across all {len(names)} presets + 3 OSD modes in Unicorn!")
    print(f"  Modes: 640x480 (0x96000), 640x384 (0x81000 PA 23C30000/23CB0000), ESRAM 532x400 (direct BMP), Fail-Safe (no OSD)")
    print(f"  Presets: {', '.join(names)}")
    print(f"  HUD suppress/restore: invalidateAll={len(osd_stub_stats['invalidate_args'])}x, orig_osd={osd_stub_stats['osd']}x")
    print(f"  Log lines: {len(logs)} | Previews: {preview_png}, {preview_81_png}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
