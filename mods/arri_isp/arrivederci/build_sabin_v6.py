#!/usr/bin/env python3
"""Rebuild Arrivederci v6 SABIN spatial/texture tables with the E0678 0x90 DCV layout fix.

Fixes the v4/v5 offset defect documented in E0678 (0xEC vs 0x90) where zone (0,0) retained
stock sharpening and 47 of 63 zones in movie_4k received asymmetric kernels.
Also produces clean Spica Musashi 4K Y/C tap tables (0.00x chroma, configurable luma gain,
default 0.00x per E0610 for halo-free 6K->4K organic ARRI texture).

Usage:
  python mods/arri_isp/arrivederci/build_sabin_v6.py --out artifacts/tests/arrivederci-v6-sabin
"""
from __future__ import annotations

import argparse
import hashlib
import json
import struct
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
STOCK_SABIN_DIR = (
    ROOT
    / "firmware/extracted_a6400/firmware.tar_unpacked/0700_part_image/dev/nflasha15_unpacked/sabin"
)

STOCK_SHA256 = {
    "dcv_psf_table_movie_bayer.bin": "8fdc685767baecbf42049fbf990fbe0b65773ea05f47ece1a9f936b4c04d7cb4",
    "dcv_psf_table_movie_4k.bin": "4e0d8847b9f721d281c9d92080b1c49662eb85867b53f38d6a7d5e9a69d470a0",
    "spica_musashi_mov_4k_c_tap_step1.bin": None,
    "spica_musashi_mov_4k_c_tap_step2.bin": None,
    "spica_musashi_mov_4k_y_tap_step1.bin": None,
    "spica_musashi_mov_4k_y_tap_step2.bin": None,
}


def _scale_kernel(vals: list[int], gain: float, center_idx: int) -> list[int]:
    orig_sum = sum(vals)
    target_sum = int(round(orig_sum * gain))
    out = [int(round(v * gain)) for v in vals]
    out[center_idx] += target_sum - sum(out)
    assert all(-32768 <= v <= 32767 for v in out)
    return out


def _check_2d_mirror_symmetry(mat: list[list[int]]) -> bool:
    h, w = len(mat), len(mat[0])
    for r in range(h):
        for c in range(w):
            if mat[r][c] != mat[r][w - 1 - c] or mat[r][c] != mat[h - 1 - r][c]:
                return False
    return True


def rebuild_dcv_movie_4k(stock: bytes, gain: float) -> tuple[bytes, dict[str, object]]:
    assert len(stock) == 10728
    hdr = stock[:0x90]
    body = bytearray()
    asym = 0
    centres: list[int] = []
    sums: list[int] = []
    for z in range(63):
        off = 0x90 + z * 84 * 2
        raw = list(struct.unpack_from("<84h", stock, off))
        k81 = _scale_kernel(raw[:81], gain, 40)  # center of 9x9
        grid = [k81[r * 9 : (r + 1) * 9] for r in range(9)]
        if not _check_2d_mirror_symmetry(grid):
            asym += 1
        centres.append(k81[40])
        sums.append(sum(k81))
        body.extend(struct.pack("<84h", *(k81 + [0, 0, 0])))
    out = hdr + bytes(body)
    assert len(out) == len(stock)
    return out, {
        "zones": 63,
        "asymmetric_kernels": asym,
        "centre_min": min(centres),
        "centre_max": max(centres),
        "sum_min": min(sums),
        "sum_max": max(sums),
    }


def rebuild_dcv_movie_bayer(stock: bytes, gain: float) -> tuple[bytes, dict[str, object]]:
    assert len(stock) == 18288
    hdr = stock[:0x90]
    body = bytearray()
    asym = 0
    centres_g: list[int] = []
    centres_rb: list[int] = []
    for g in range(3):
        for z in range(63):
            off = 0x90 + (g * 63 + z) * 48 * 2
            raw = list(struct.unpack_from("<48h", stock, off))
            if g == 0:
                # 5x5 same-phase + 4x4 half-offset quincunx packed in rows of 10 + 3 zero pad
                k45 = _scale_kernel(raw[:45], gain, 22)
                g5 = [k45[r * 10 : r * 10 + 5] for r in range(5)]
                g4 = [k45[r * 10 + 5 : r * 10 + 9] for r in range(4)]
                if not (_check_2d_mirror_symmetry(g5) and _check_2d_mirror_symmetry(g4)):
                    asym += 1
                centres_g.append(k45[22])
                body.extend(struct.pack("<48h", *(k45 + [0, 0, 0])))
            else:
                # Row-major 5x5 + 23 zeros
                k25 = _scale_kernel(raw[:25], gain, 12)
                g5 = [k25[r * 5 : (r + 1) * 5] for r in range(5)]
                if not _check_2d_mirror_symmetry(g5):
                    asym += 1
                centres_rb.append(k25[12])
                body.extend(struct.pack("<48h", *(k25 + [0] * 23)))
    out = hdr + bytes(body)
    assert len(out) == len(stock)
    return out, {
        "zones_per_group": 63,
        "groups": 3,
        "asymmetric_kernels": asym,
        "green_centre_range": [min(centres_g), max(centres_g)],
        "rb_centre_range": [min(centres_rb), max(centres_rb)],
    }


def scale_spica_i16(stock: bytes, gain: float) -> tuple[bytes, dict[str, object]]:
    n = len(stock) // 2
    vals = struct.unpack(f"<{n}h", stock)
    if gain == 0.0:
        out_vals = [0] * n
    else:
        out_vals = [int(round(v * gain)) for v in vals]
    out = struct.pack(f"<{n}h", *out_vals)
    return out, {
        "gain": gain,
        "orig_min": min(vals),
        "orig_max": max(vals),
        "new_min": min(out_vals),
        "new_max": max(out_vals),
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Rebuild symmetric E0678-fixed SABIN tables for Arrivederci v6")
    parser.add_argument("--stock-dir", type=Path, default=STOCK_SABIN_DIR)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--dcv-gain", type=float, default=0.06, help="Symmetric DCV PSF gain (default 0.06)")
    parser.add_argument("--y-gain", type=float, default=0.0, help="Spica 4K Y tap gain (default 0.00 per E0610)")
    parser.add_argument("--c-gain", type=float, default=0.0, help="Spica 4K C tap gain (default 0.00)")
    args = parser.parse_args(argv)

    args.out.mkdir(parents=True, exist_ok=True)
    manifest: dict[str, object] = {
        "dcv_gain": args.dcv_gain,
        "spica_y_gain": args.y_gain,
        "spica_c_gain": args.c_gain,
        "tables": [],
    }

    for name, expected_sha in STOCK_SHA256.items():
        stock = (args.stock_dir / name).read_bytes()
        if expected_sha is not None:
            actual = hashlib.sha256(stock).hexdigest()
            assert actual == expected_sha, f"{name} SHA-256 mismatch: {actual}"

        if name == "dcv_psf_table_movie_bayer.bin":
            out_bytes, stats = rebuild_dcv_movie_bayer(stock, args.dcv_gain)
            assert stats["asymmetric_kernels"] == 0
        elif name == "dcv_psf_table_movie_4k.bin":
            out_bytes, stats = rebuild_dcv_movie_4k(stock, args.dcv_gain)
            assert stats["asymmetric_kernels"] == 0
        elif "_c_tap_" in name:
            out_bytes, stats = scale_spica_i16(stock, args.c_gain)
        else:
            out_bytes, stats = scale_spica_i16(stock, args.y_gain)

        (args.out / name).write_bytes(out_bytes)
        manifest["tables"].append(
            {
                "name": name,
                "size": len(out_bytes),
                "sha256": hashlib.sha256(out_bytes).hexdigest(),
                **stats,
            }
        )

    (args.out / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(manifest, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
