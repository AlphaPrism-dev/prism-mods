"""Reference host generator and validator for the StillDetail natural low-halo table.

Implements the exact E0679 zero-DC Difference-of-Gaussians (DoG sigma1=0.45, sigma2=0.90)
still DCV table transform matching both `bionz-core::spatial::design_natural_still_table`
and the on-camera ARM code in `mods/arri_isp/still_detail/still_detail.c` (zero firmware
bytes stored in source).

Usage:
    python3 mods/arri_isp/still_detail/make_data.py check STOCK_STILL_BIN
    python3 mods/arri_isp/still_detail/make_data.py build STOCK_STILL_BIN OUT_BIN [--strength 1.0]
"""
from __future__ import annotations

import argparse
import hashlib
import math
import struct
import sys
from pathlib import Path

STILL_SIZE = 57848
STILL_DATA_OFF = 248
STILL_OFFSETS_OFF = 0xA0
STILL_ENTRIES = 6
STILL_CHANNELS = 3
STILL_ZONES = 20
STILL_KERNEL_W = 11
STILL_KERNEL_H = 7
STILL_KERNEL_TAPS = STILL_KERNEL_W * STILL_KERNEL_H
STILL_STRIDE_HW = 80
STILL_CENTRE_TAP = 3 * STILL_KERNEL_W + 5

RETAIL_STOCK_FNV = 0xD5955FB2
RETAIL_STOCK_SHA256 = "b3b82d875733c17f9c4193a1208a996421d16eeb97208a92939e9a0c21624a17"
NATURAL_STRENGTH1_FNV = 0x9B1EE6F2
NATURAL_STRENGTH1_SHA256 = "458976a79e0140dd97f09ee91750e8e4c964bdd60a322b0a06666f691352500f"


def fnv1a32(data: bytes) -> int:
    h = 0x811C9DC5
    for b in data:
        h = ((h ^ b) * 0x01000193) & 0xFFFFFFFF
    return h


def _round_half_away(x: float) -> int:
    return int(math.floor(x + 0.5)) if x >= 0.0 else -int(math.floor(-x + 0.5))


def validate_still_layout(blob: bytes) -> dict:
    if len(blob) != STILL_SIZE:
        raise ValueError(f"expected {STILL_SIZE}-byte still DCV table, got {len(blob)}")
    if struct.unpack_from("<I", blob, 0x30)[0] != STILL_SIZE:
        raise ValueError("header size field @0x30 does not match file length")
    if struct.unpack_from("<2H", blob, 0x40) != (5, 4):
        raise ValueError("zone grid @0x40 is not (5, 4)")
    if struct.unpack_from("<3I", blob, 0x54) != (1600, 1600, 1600):
        raise ValueError("block strides @0x54 are not (1600, 1600, 1600)")
    if struct.unpack_from("<3I", blob, 0x60) != (1, STILL_ENTRIES, 1):
        raise ValueError("axis counts @0x60 are not (1, 6, 1)")

    asym = 0
    non_zero_pads = 0
    centres = []
    sums = []
    max_r2_pos = 0
    min_r1_neg = 0

    for e in range(STILL_ENTRIES):
        for ch in range(STILL_CHANNELS):
            off = struct.unpack_from("<I", blob, STILL_OFFSETS_OFF + (e * STILL_CHANNELS + ch) * 4)[0]
            if off < STILL_DATA_OFF or off + STILL_ZONES * STILL_STRIDE_HW * 2 > STILL_SIZE or (off & 1):
                raise ValueError(f"invalid block offset 0x{off:x} for entry {e} ch {ch}")
            for z in range(STILL_ZONES):
                rec = struct.unpack_from(f"<{STILL_STRIDE_HW}h", blob, off + z * STILL_STRIDE_HW * 2)
                if rec[STILL_KERNEL_TAPS:] != (0, 0, 0):
                    non_zero_pads += 1
                k = rec[:STILL_KERNEL_TAPS]
                g = [k[r * STILL_KERNEL_W : (r + 1) * STILL_KERNEL_W] for r in range(STILL_KERNEL_H)]
                if not all(
                    g[r][c] == g[STILL_KERNEL_H - 1 - r][c] == g[r][STILL_KERNEL_W - 1 - c]
                    for r in range(STILL_KERNEL_H)
                    for c in range(STILL_KERNEL_W)
                ):
                    asym += 1
                centres.append(k[STILL_CENTRE_TAP])
                sums.append(sum(k))
                r1 = min(g[3][4], g[3][6], g[2][5], g[4][5])
                r2 = max(g[3][3], g[3][7], g[1][5], g[5][5])
                min_r1_neg = min(min_r1_neg, r1)
                max_r2_pos = max(max_r2_pos, r2)

    return {
        "bytes": len(blob),
        "fnv1a32": f"0x{fnv1a32(blob):08x}",
        "sha256": hashlib.sha256(blob).hexdigest(),
        "records": STILL_ENTRIES * STILL_CHANNELS * STILL_ZONES,
        "asymmetric_zones": asym,
        "non_zero_pads": non_zero_pads,
        "centre_min": min(centres),
        "centre_max": max(centres),
        "sum_min": min(sums),
        "sum_max": max(sums),
        "min_r1_neg": min_r1_neg,
        "max_r2_pos": max_r2_pos,
    }


def design_natural_still(stock_bytes: bytes, strength: float = 1.0) -> bytes:
    """Reproduce `bionz-core::spatial::design_natural_still_table(stock_bytes, strength)`."""
    validate_still_layout(stock_bytes)
    s1, s2 = 0.45, 0.90
    g1 = [0.0] * STILL_KERNEL_TAPS
    g2 = [0.0] * STILL_KERNEL_TAPS
    for r in range(STILL_KERNEL_H):
        dy = float(r) - 3.0
        for c in range(STILL_KERNEL_W):
            dx = float(c) - 5.0
            if abs(dx) <= 2.0 and abs(dy) <= 2.0:
                d2 = dx * dx + dy * dy
                g1[r * STILL_KERNEL_W + c] = math.exp(-d2 / (2.0 * s1 * s1))
                g2[r * STILL_KERNEL_W + c] = math.exp(-d2 / (2.0 * s2 * s2))
    sum1, sum2 = sum(g1), sum(g2)
    base = [g1[i] / sum1 - g2[i] / sum2 for i in range(STILL_KERNEL_TAPS)]
    scale = (4200.0 * float(strength)) / max(base[STILL_CENTRE_TAP], 1e-9)

    out = bytearray(stock_bytes)
    for e in range(STILL_ENTRIES):
        off0 = struct.unpack_from("<I", stock_bytes, STILL_OFFSETS_OFF + (e * STILL_CHANNELS) * 4)[0]
        stock_c = float(max(abs(struct.unpack_from("<h", stock_bytes, off0 + STILL_CENTRE_TAP * 2)[0]), 1))
        ratio = max(0.45, min(1.45, stock_c / 5624.0))
        k = [max(-32768, min(32767, _round_half_away(base[i] * scale * ratio))) for i in range(STILL_KERNEL_TAPS)]
        k[STILL_CENTRE_TAP] = max(-32768, min(32767, k[STILL_CENTRE_TAP] - sum(k)))
        rec_bytes = struct.pack(f"<{STILL_KERNEL_TAPS}h3h", *k, 0, 0, 0)
        for ch in range(STILL_CHANNELS):
            off = struct.unpack_from("<I", stock_bytes, STILL_OFFSETS_OFF + (e * STILL_CHANNELS + ch) * 4)[0]
            for z in range(STILL_ZONES):
                zbase = off + z * STILL_STRIDE_HW * 2
                out[zbase : zbase + len(rec_bytes)] = rec_bytes
    assert out[:STILL_DATA_OFF] == stock_bytes[:STILL_DATA_OFF]
    return bytes(out)


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Validate or build StillDetail natural low-halo DCV tables.")
    sub = ap.add_subparsers(dest="cmd", required=True)
    p_chk = sub.add_parser("check", help="Validate a 57,848-byte dcv_psf_table_still.bin")
    p_chk.add_argument("src", type=Path)
    p_bld = sub.add_parser("build", help="Generate natural low-halo DoG table from stock still bin")
    p_bld.add_argument("src", type=Path)
    p_bld.add_argument("out", type=Path)
    p_bld.add_argument("--strength", type=float, default=1.0)
    args = ap.parse_args(argv)

    src_bytes = args.src.read_bytes()
    if args.cmd == "check":
        print(validate_still_layout(src_bytes))
        return 0
    built = design_natural_still(src_bytes, strength=args.strength)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_bytes(built)
    print(validate_still_layout(built))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
