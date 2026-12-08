"""Offline Unicorn test of the SMOD v2 SilentShutterUnlock build (no camera).

Usage: python mods/silent_shutter_unlock/test_mod_v2_unicorn.py BUILD_DIR [BUILD_DIR ...]
"""
from __future__ import annotations

import os
import struct
import sys
from pathlib import Path

import unicorn as uc
from unicorn import arm_const as A

ROOT = Path(__file__).resolve().parents[2]
SYSDEF_PATHS = {
    "ilce_6400": ROOT / "artifacts" / "analysis" / "cam-usr" / "lib" / "libSysDef.so",
    "ilce_6400_8257": (
        ROOT
        / "firmware"
        / "extracted_a6400"
        / "firmware.tar_unpacked"
        / "0700_part_image"
        / "dev"
        / "nflasha15_unpacked"
        / "lib"
        / "libSysDef.so"
    ),
    "ilce_7c_203": ROOT / "artifacts" / "ilce7c-203" / "libSysDef.so",
}

TARGETS = {
    0x069888A0: {
        "name": "ilce_6400",
        "libobj_page": 0x06988000,
        "resume_thumb": 0x069888AD,
        "resume_addr": 0x069888AC,
        "gate_va": 0x067D4DF6,
        "gate_addr": 0x067D4DF0,
        "gate_page": 0x067D4000,
        "orig_bytes": bytes.fromhex("2de9f04104464cf2b60000af"),
        "exc_r0": 0xC0B6,
        "sysdef_rw_base": 0x05691000,
        "sysdef_rw_size": 0x160000,
        "inh_ref_tbl_va": 0x056918B8,
        "inh_tbl_file_off": 0x188B8,
        "inh_num_feat": 2190,
        "inh_words_per_feat": 160,
        "real_expected_total": 69 * 5 + 36 + 80,
        "real_sentinels": [0x0118, 0x0146, 0x051B],
    },
    0x06988920: {
        "name": "ilce_6400_8257",
        "libobj_page": 0x06988000,
        "resume_thumb": 0x0698892D,
        "resume_addr": 0x0698892C,
        "gate_va": 0x067D4E76,
        "gate_addr": 0x067D4E70,
        "gate_page": 0x067D4000,
        "orig_bytes": bytes.fromhex("2de9f04104464cf2b60000af"),
        "exc_r0": 0xC0B6,
        "sysdef_rw_base": 0x05691000,
        "sysdef_rw_size": 0x160000,
        "inh_ref_tbl_va": 0x056918B8,
        "inh_tbl_file_off": 0x188B8,
        "inh_num_feat": 2190,
        "inh_words_per_feat": 160,
        "real_expected_total": 69 * 5 + 36 + 80,
        "real_sentinels": [0x0118, 0x0146, 0x051B],
    },
    0x069A3D80: {
        "name": "ilce_7c_203",
        "libobj_page": 0x069A3000,
        "resume_thumb": 0x069A3D8D,
        "resume_addr": 0x069A3D8C,
        "gate_va": 0x06865E34,
        "gate_addr": 0x06865E2E,
        "gate_page": 0x06865000,
        "orig_bytes": bytes.fromhex("2de9f04104464cf23a0000af"),
        "exc_r0": 0xC03A,
        "sysdef_rw_base": 0x05692000,
        "sysdef_rw_size": 0x310000,
        "inh_ref_tbl_va": 0x05692E98,
        "inh_tbl_file_off": 0x19E98,
        "inh_num_feat": 3936,
        "inh_words_per_feat": 200,
        "real_expected_total": 261 + 80,
        "real_sentinels": [0x0146, 0x051B],
    },
}

BASE = 0x40AB3000
SYSDEF_RW_BASE = 0x05691000
SYSDEF_RW_SIZE = 0x160000
INH_REF_TBL_VA = 0x056918B8
INH_TBL_FILE_OFF = 0x188B8
INH_NUM_FEAT = 2190
INH_WORDS_PER_FEAT = 160
INH_TBL_BYTES_LEN = INH_NUM_FEAT * INH_WORDS_PER_FEAT * 4
SILENT_FACTORS = [0x0A83, 0x0DE2, 0x114F, 0x1296, 0x13BB]
FEAT_SILENT_SHUTTER = 0x0832
SILENT_MODE_FACTORS = (
    list(range(0x094B, 0x0963))
    + list(range(0x0967, 0x0969))
    + list(range(0x0B1F, 0x0B4C))
    + [0x0B8B, 0x0B8D]
    + list(range(0x0CDB, 0x0CE2))
)
assert len(SILENT_MODE_FACTORS) == 80

UNLOCK_RANGES = [
    (0x00B6, 0x00B6),
    (0x00B8, 0x00C4),
    (0x0180, 0x0182),
    (0x0184, 0x0187),
    (0x036D, 0x0376),
    (0x0379, 0x0379),
    (0x037B, 0x0387),
    (0x03E8, 0x03E9),
    (0x041B, 0x041F),
    (0x0509, 0x050A),
    (0x0769, 0x0769),
    (0x076B, 0x076B),
    (0x07A2, 0x07B7),
]
UNLOCK_FEATS = [f for lo, hi in UNLOCK_RANGES for f in range(lo, hi + 1)]
assert len(UNLOCK_FEATS) == 78
SENTINEL_UNTOUCHED = [0x0118, 0x0146, 0x051B]
MODE_SENTINEL_UNTOUCHED = [0x113C, 0x0B88]

OUT_BUF_ADDR = 0x20008000
SELF_PTR = 0x12345678
STOP = 0x31000000
GATE_STOCK = bytes.fromhex("40f25143984203d042f2e633984206d12046ab21")
GATE_PATCH = bytes.fromhex("40f2514398420ae042f2e633984206d12046ab21")

# Mock original body at resume_addr (after the 12-byte prologue has executed):
# By then: r4 == self, r0 == 0xc0b6, r1..r3 == args 2..4, [sp,#24] == dst_val, [sp,#28] == out_buf
MOCK_ORIG_CODE = (
    bytes.fromhex("ddf81c50")  # ldr r5, [sp, #28] (out_buf)
    + bytes.fromhex("2c60")    # str r4, [r5, #0]
    + bytes.fromhex("6860")    # str r0, [r5, #4]
    + bytes.fromhex("a960")    # str r1, [r5, #8]
    + bytes.fromhex("eb60")    # str r3, [r5, #12]
    + bytes.fromhex("ddf81860")  # ldr r6, [sp, #24] (dst_val)
    + bytes.fromhex("2e61")    # str r6, [r5, #16]
    + bytes.fromhex("3a20")    # movs r0, #0x3a
    + bytes.fromhex("bde8f081")  # ldmia.w sp!, {r4-r8, pc}
)


def load_inh_table(tgt: dict) -> tuple[bytes, bool]:
    tbl_off = tgt["inh_tbl_file_off"]
    words_per_feat = tgt["inh_words_per_feat"]
    tbl_len = tgt["inh_num_feat"] * words_per_feat * 4
    if os.environ.get("SILENT_TEST_SYNTHETIC") != "1":
        name = tgt["name"]
        keys = [name]
        if name in ("ilce_6400", "ilce_6400_8257"):
            keys.append("ilce_6400" if name == "ilce_6400_8257" else "ilce_6400_8257")
        for key in keys:
            p = SYSDEF_PATHS[key]
            if p.is_file():
                tbl = p.read_bytes()[tbl_off : tbl_off + tbl_len]
                assert len(tbl) == tbl_len
                return tbl, True

    buf = bytearray(tbl_len)

    def set_bit(feat: int, fac: int) -> None:
        off = (feat * words_per_feat + (fac >> 5)) * 4
        w = struct.unpack_from("<I", buf, off)[0]
        struct.pack_into("<I", buf, off, w | (1 << (fac & 31)))

    for feat in UNLOCK_FEATS + SENTINEL_UNTOUCHED:
        for fac in SILENT_FACTORS:
            set_bit(feat, fac)
    for fac in SILENT_MODE_FACTORS + MODE_SENTINEL_UNTOUCHED:
        set_bit(FEAT_SILENT_SHUTTER, fac)
    return bytes(buf), False


def run_for_build(build_dir: Path) -> None:
    mod = (build_dir / "SilentShutterUnlock.mod").read_bytes()

    magic, ver, flags, name, code_size, _fnv, bss, on_off, off_off, hooks = struct.unpack_from(
        "<III32s6I", mod
    )
    assert magic == 0x444F4D53, f"bad magic {magic:#x}"
    assert ver == 2, f"bad ver {ver}"
    assert name.rstrip(b"\0") == b"Silent Unlock", name
    assert bss == 88, f"unexpected bss {bss}"
    assert hooks == 1, f"expected 1 hook, got {hooks}"
    assert (flags & 4) != 0, "expected FLAG_RELOC (4)"

    hook_off = 68
    target_va, orig_len, fix_off, orig_bytes, tmpl_bytes = struct.unpack_from(
        "<IBB2x16s16s", mod, hook_off
    )
    assert target_va in TARGETS, f"unexpected target_va {target_va:#x}"
    tgt = TARGETS[target_va]
    assert orig_len == 12, f"unexpected orig_len {orig_len}"
    assert orig_bytes[:orig_len] == tgt["orig_bytes"], orig_bytes.hex()
    hook_entry_off = struct.unpack_from("<I", tmpl_bytes, fix_off)[0]
    assert (hook_entry_off & 1) == 1, f"hook_entry_off must be Thumb: {hook_entry_off:#x}"

    code_off = hook_off + hooks * 40
    code = mod[code_off : code_off + code_size]

    rlc_off = code_off + code_size
    rlc_magic, rlc_libs, rlc_count = struct.unpack_from("<IHH", mod, rlc_off)
    assert rlc_magic == 0x31434C52, f"expected RLC1 trailer, got {rlc_magic:#x}"
    assert rlc_libs == 2 and rlc_count == 3, f"expected 2 libs / 3 words, got {rlc_libs}/{rlc_count}"
    libs = {}
    for i in range(rlc_libs):
        lib_lo, lib_hi, lib_name = struct.unpack_from("<II24s", mod, rlc_off + 8 + i * 32)
        libs[i] = (lib_lo, lib_hi, lib_name.rstrip(b"\0").decode())
    assert {v[2] for v in libs.values()} == {"libObj.so", "libSysDef.so"}, libs

    reloc_vals: dict[str, set[int]] = {}
    rel_base = rlc_off + 8 + rlc_libs * 32
    for i in range(rlc_count):
        rel_entry = struct.unpack_from("<I", mod, rel_base + i * 4)[0]
        lib_idx = rel_entry >> 24
        word_off = rel_entry & 0xFFFFFF
        val = struct.unpack_from("<I", code, word_off)[0]
        reloc_vals.setdefault(libs[lib_idx][2], set()).add(val)
    inh_ref_tbl_va = tgt["inh_ref_tbl_va"]
    inh_words_per_feat = tgt["inh_words_per_feat"]
    inh_tbl_bytes_len = tgt["inh_num_feat"] * inh_words_per_feat * 4
    exc_r0 = tgt["exc_r0"]

    assert reloc_vals == {
        "libObj.so": {tgt["resume_thumb"], tgt["gate_va"]},
        "libSysDef.so": {inh_ref_tbl_va},
    }, reloc_vals

    orig_inh_tbl, is_real_sysdef = load_inh_table(tgt)
    gate_page = tgt["gate_page"]
    gate_addr = tgt["gate_addr"]
    gate_va = tgt["gate_va"]
    mprotect_calls: list[tuple[int, int, int]] = []
    cacheflush_calls: list[tuple[int, int]] = []
    mprotect_rc = [0]

    m = uc.Uc(uc.UC_ARCH_ARM, uc.UC_MODE_THUMB)
    map_sz = ((len(code) + bss + 0x2000) + 0xFFF) & ~0xFFF
    m.mem_map(BASE, map_sz)
    m.mem_write(BASE, code)
    m.mem_write(BASE + len(code), b"\x00" * bss)

    m.mem_map(tgt["libobj_page"], 0x1000)
    patched_tmpl = bytearray(tmpl_bytes[:orig_len])
    struct.pack_into("<I", patched_tmpl, fix_off, BASE + hook_entry_off)
    m.mem_write(target_va, bytes(patched_tmpl))
    mock_code = bytearray(MOCK_ORIG_CODE)
    m.mem_write(tgt["resume_addr"], bytes(mock_code))

    m.mem_map(0x20000000, 0x10000)
    m.mem_map(tgt["sysdef_rw_base"], tgt["sysdef_rw_size"])
    m.mem_write(inh_ref_tbl_va, orig_inh_tbl)
    m.mem_map(gate_page, 0x1000)
    m.mem_write(gate_addr, GATE_STOCK)
    m.mem_map(STOP, 0x1000)

    logs: list[str] = []

    def intr(mu, _n, _):
        nr = mu.reg_read(A.UC_ARM_REG_R7)
        a = [mu.reg_read(r) for r in (A.UC_ARM_REG_R0, A.UC_ARM_REG_R1, A.UC_ARM_REG_R2)]
        ret = 0
        if nr == 5:  # open
            path = bytes(mu.mem_read(a[0], 80)).split(b"\0")[0].decode(errors="replace")
            assert path == "/tmp_bt/mods/silent_shutter_unlock.log", f"unexpected open {path}"
            ret = 4
        elif nr == 125:  # mprotect
            assert a[0] == gate_page and a[1] == 4096 and a[2] in (5, 7), (hex(a[0]), a[1], a[2])
            mprotect_calls.append((a[0], a[1], a[2]))
            ret = mprotect_rc[0]
        elif nr == 0x0F0002:  # __ARM_NR_cacheflush
            assert a[0] == gate_va and a[1] == gate_va + 4 and a[2] == 0, [hex(x) for x in a]
            cacheflush_calls.append((a[0], a[1]))
            ret = 0
        elif nr == 4:  # write
            assert a[0] == 4
            logs.append(bytes(mu.mem_read(a[1], a[2])).decode())
            ret = a[2]
        elif nr == 6:  # close
            ret = 0
        else:
            raise AssertionError(f"unexpected syscall {nr:#x}")
        mu.reg_write(A.UC_ARM_REG_R0, ret & 0xFFFFFFFF)

    m.hook_add(uc.UC_HOOK_INTR, intr)

    def call_life(entry_off: int) -> None:
        m.reg_write(A.UC_ARM_REG_SP, 0x20010000)
        m.reg_write(A.UC_ARM_REG_LR, STOP | 1)
        m.emu_start((BASE + entry_off) | 1, STOP, count=20000)
        assert m.reg_read(A.UC_ARM_REG_R0) == 0

    def call_hook(src_param: int, src_val: int, dst_param: int, dst_val: int) -> tuple[int, list[int]]:
        m.mem_write(OUT_BUF_ADDR, struct.pack("<5I", 0, 0, 0, 0, 0))
        sp = 0x2000F000
        m.mem_write(sp, struct.pack("<II", dst_val, OUT_BUF_ADDR))
        m.reg_write(A.UC_ARM_REG_SP, sp)
        m.reg_write(A.UC_ARM_REG_LR, STOP | 1)
        m.reg_write(A.UC_ARM_REG_R0, SELF_PTR)
        m.reg_write(A.UC_ARM_REG_R1, src_param)
        m.reg_write(A.UC_ARM_REG_R2, src_val)
        m.reg_write(A.UC_ARM_REG_R3, dst_param)
        m.emu_start(target_va | 1, STOP, count=20000)
        ret = m.reg_read(A.UC_ARM_REG_R0)
        out = list(struct.unpack("<5I", m.mem_read(OUT_BUF_ADDR, 20)))
        return ret, out

    def read_inh_word(feat: int, fac: int) -> int:
        addr = inh_ref_tbl_va + (feat * inh_words_per_feat + (fac >> 5)) * 4
        return struct.unpack("<I", m.mem_read(addr, 4))[0]

    def orig_inh_word(feat: int, fac: int) -> int:
        return struct.unpack_from("<I", orig_inh_tbl, (feat * inh_words_per_feat + (fac >> 5)) * 4)[0]

    # 0. Before ON: verify target bits are set in DefInh::sm_refTbl
    exp_cleared = 0
    for feat in UNLOCK_FEATS:
        for fac in SILENT_FACTORS:
            mask = 1 << (fac & 31)
            if (read_inh_word(feat, fac) & mask) != 0:
                exp_cleared += 1
    sentinels = tgt["real_sentinels"] if is_real_sysdef else SENTINEL_UNTOUCHED
    for feat in sentinels:
        for fac in SILENT_FACTORS:
            mask = 1 << (fac & 31)
            assert (read_inh_word(feat, fac) & mask) != 0, f"expected sentinel {fac:#x} set for {feat:#x}"
    for fac in SILENT_MODE_FACTORS:
        mask = 1 << (fac & 31)
        assert (read_inh_word(FEAT_SILENT_SHUTTER, fac) & mask) != 0, f"expected mode {fac:#x} set for 0x832"
        exp_cleared += 1
    for fac in MODE_SENTINEL_UNTOUCHED:
        mask = 1 << (fac & 31)
        assert (read_inh_word(FEAT_SILENT_SHUTTER, fac) & mask) != 0, f"expected mode sentinel {fac:#x} set for 0x832"
    expected_total = tgt["real_expected_total"] if is_real_sysdef else (len(UNLOCK_FEATS) * 5 + 80)
    assert exp_cleared == expected_total, (exp_cleared, expected_total, is_real_sysdef)

    # 1. While OFF, even unlocked pairs fall through to original handler
    ret, out = call_hook(0x9983, 0x451, 0x9A53, 0x100)
    assert ret == 0x3A and out == [SELF_PTR, exc_r0, 0x9983, 0x9A53, 0x100], (hex(ret), out)

    # 2. Toggle ON
    call_life(on_off)
    assert f"silent_unlock on=1 bypass=0x00000000 total=0x00000000 inh=0x{exp_cleared:08x} gate=w" in logs[-1], logs[-1]
    assert bytes(m.mem_read(gate_addr, 20)) == GATE_PATCH, "libObj gate not patched"
    assert mprotect_calls == [(gate_page, 4096, 7), (gate_page, 4096, 5)], mprotect_calls
    assert cacheflush_calls == [(gate_va, gate_va + 4)], cacheflush_calls
    inh_cleared = struct.unpack("<I", m.mem_read(BASE + len(code) + 16, 4))[0]
    assert inh_cleared == exp_cleared, f"expected {exp_cleared} cleared bits, got {inh_cleared}"

    for feat in UNLOCK_FEATS:
        for fac in SILENT_FACTORS:
            got = read_inh_word(feat, fac)
            assert (got & (1 << (fac & 31))) == 0, f"feat {feat:#x} factor {fac:#x} still set"
    for feat in sentinels:
        for fac in SILENT_FACTORS:
            got = read_inh_word(feat, fac)
            exp = orig_inh_word(feat, fac)
            assert got == exp, f"sentinel {feat:#x} factor {fac:#x} modified: {got:#x} != {exp:#x}"
    for fac in SILENT_MODE_FACTORS:
        got = read_inh_word(FEAT_SILENT_SHUTTER, fac)
        assert (got & (1 << (fac & 31))) == 0, f"0x832 mode factor {fac:#x} still set"
    for fac in MODE_SENTINEL_UNTOUCHED:
        got = read_inh_word(FEAT_SILENT_SHUTTER, fac)
        exp = orig_inh_word(FEAT_SILENT_SHUTTER, fac)
        if fac == 0x0B88:
            assert (got & (1 << (fac & 31))) != 0 and (got | (1 << 11) | (1 << 13)) == exp, (
                f"0x832 mode sentinel {fac:#x} modified: {got:#x} vs {exp:#x}"
            )
        else:
            assert got == exp, f"0x832 mode sentinel {fac:#x} modified: {got:#x} != {exp:#x}"

    # 3. Unlocked pairs (both directions) return 0 and leave out_buf untouched
    unlocked_pairs = [
        (0x9983, 0x9A53),
        (0x9983, 0x9685),
        (0x9983, 0x9754),
        (0x9983, 0x9A19),
        (0x9983, 0x95CE),
        (0x9983, 0x9818),
        (0x9983, 0x95CB),
        (0x9983, 0x951E),
        (0x9983, 0x9811),
        (0x9983, 0x9989),
        (0x95C8, 0x9983),
        (0x9B7F, 0x9983),
        (0xC00D, 0x9983),
        (0xC0F1, 0xA013),
        (0x9A53, 0x9983),
        (0xA013, 0x9A53),
        (0x9983, 0x956F),
        (0x956F, 0x9983),
        (0xA013, 0x956F),
        (0x9983, 0x9F62),
        (0x9983, 0x95FF),
        (0x9983, 0x96F0),
        (0x9983, 0x972C),
        (0x9925, 0xA013),
    ]
    for sp, dp in unlocked_pairs:
        ret, out = call_hook(sp, 0x451, dp, 0x222)
        assert ret == 0 and out == [0, 0, 0, 0, 0], f"pair ({sp:#x}, {dp:#x}) failed: {ret:#x} {out}"

    # 4. Stock-preserved pairs fall through to mock original with all 6 args intact
    stock_pairs = [
        (0x9983, 0x95A4),
        (0x9983, 0x9B50),
        (0x9983, 0x956C),
        (0x95C8, 0x9754),
    ]
    for sp, dp in stock_pairs:
        ret, out = call_hook(sp, 0x451, dp, 0x777)
        assert ret == 0x3A and out == [SELF_PTR, exc_r0, sp, dp, 0x777], (
            f"stock pair ({sp:#x}, {dp:#x}) failed: {ret:#x} {out}"
        )

    # 5. Toggle OFF and verify log records exact bypass/total counts, inh_cleared reset, and gate=w
    call_life(off_off)
    assert (
        f"silent_unlock on=0 bypass=0x{len(unlocked_pairs):08x} total=0x{len(unlocked_pairs)+len(stock_pairs):08x} inh=0x00000000 gate=w"
        in logs[-1]
    ), logs[-1]

    # 6. Verify OFF restores fall-through, byte-for-byte DefInh::sm_refTbl, and stock libObj.so gate
    cur_tbl = bytes(m.mem_read(inh_ref_tbl_va, inh_tbl_bytes_len))
    assert cur_tbl == orig_inh_tbl, "DefInh::sm_refTbl was not restored byte-for-byte on OFF"
    assert bytes(m.mem_read(gate_addr, 20)) == GATE_STOCK, "libObj gate was not restored on OFF"
    ret, out = call_hook(0x9983, 0x451, 0x9A53, 0x333)
    assert ret == 0x3A and out == [SELF_PTR, exc_r0, 0x9983, 0x9A53, 0x333], (hex(ret), out)

    # 7. Gate safety tests: foreign context ('x'), already patched ('a'), and mprotect failure ('p')
    mprotect_calls.clear()
    cacheflush_calls.clear()
    bad_gate = bytearray(GATE_STOCK)
    bad_gate[-1] = 0x00
    m.mem_write(gate_addr, bytes(bad_gate))
    call_life(on_off)
    assert bytes(m.mem_read(gate_addr, 20)) == bytes(bad_gate) and logs[-1].rstrip().endswith("gate=x"), logs[-1]
    assert mprotect_calls == [] and cacheflush_calls == []
    call_life(off_off)
    assert bytes(m.mem_read(gate_addr, 20)) == bytes(bad_gate) and logs[-1].rstrip().endswith("gate=x"), logs[-1]

    m.mem_write(gate_addr, GATE_PATCH)
    call_life(on_off)
    assert logs[-1].rstrip().endswith("gate=a"), logs[-1]
    assert mprotect_calls == [] and cacheflush_calls == []
    call_life(off_off)
    assert bytes(m.mem_read(gate_addr, 20)) == GATE_STOCK and logs[-1].rstrip().endswith("gate=w"), logs[-1]

    mprotect_calls.clear()
    cacheflush_calls.clear()
    mprotect_rc[0] = -13
    call_life(on_off)
    assert logs[-1].rstrip().endswith("gate=p"), logs[-1]
    assert bytes(m.mem_read(gate_addr, 20)) == GATE_STOCK
    assert mprotect_calls == [(gate_page, 4096, 7)] and cacheflush_calls == []
    mprotect_rc[0] = 0
    call_life(off_off)

    kind = "real-libSysDef" if is_real_sysdef else "synthetic-DefInh"
    print(
        f"UNICORN SILENT_SHUTTER_UNLOCK PASS [{tgt['name']} {kind}]: "
        f"{len(unlocked_pairs)} unlocked, {len(stock_pairs)} stock-preserved, "
        f"inh_cleared={inh_cleared}, logs={len(logs)}"
    )


def main() -> None:
    if len(sys.argv) < 2:
        raise SystemExit("Usage: test_mod_v2_unicorn.py BUILD_DIR [BUILD_DIR ...]")
    for arg in sys.argv[1:]:
        run_for_build(Path(arg))


if __name__ == "__main__":
    main()
