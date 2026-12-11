#!/usr/bin/env python3
"""Fit all Arrivederci Live presets into BIONZ X 3-stage ISP tables.

Produces a JSON bundle + C header (`arrivederci_live_data.h`) containing:
  0: STOCK (OFF)   -- restored from verified v5 baseline Arrivederci.mod
  1: Neutral G4    -- Phantom A7sIII Neutral_A7s3_G4.cube
  2: IceBlue G4    -- Phantom A7sIII IceBlue_A7s3_G4.cube
  3: Jamaica G4    -- Phantom A7sIII Jamaica_A7s3_G4.cube
  4: Tungsten G4   -- Phantom A7sIII Tungsten_A7s3_G4.cube
  5: Utopia G4     -- Phantom A7sIII Utopia_A7s3_G4.cube
  6: ARRI Classic  -- verified v5 ARRI Classic baseline (matrix + filmic shoulder + 3D LUT)
  7: S-Cinetone    -- optional --scinetone-cube or analytical S-Cinetone Rec.709 model

Usage:
  python mods/arri_isp/arrivederci/fit_presets.py \
      --phantom-dir "C:/Users/Administrator/Downloads/PHANTOM A7sIII LUTs/PHANTOM A7sIII LUTs/PHANTOM A7sIII LUTs" \
      --out artifacts/tests/arrivederci-live-presets
"""
from __future__ import annotations

import argparse
import hashlib
import json
import struct
import sys
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "mods/arri_isp/arrivederci"))
sys.path.insert(0, str(ROOT / "apps/lut-converter"))

import fit_phantom_g4 as fp  # noqa: E402
from lut_core.color import (  # noqa: E402
    COLORCHECKER_SRGB,
    lin709_to_source,
    slog3_decode,
    slog3_encode,
    srgb_eotf,
)
from lut_core.cube import load_cube  # noqa: E402
from lut_core.metrics import validation_samples  # noqa: E402
from lut_core.model import rgb_to_ycc, ycc_to_rgb  # noqa: E402
from lut_profiles.a6400 import a6400_profile  # noqa: E402

V5_MOD_SHA256 = "46c41981e7b37231a6cadb0d033f514c5b05a17ecb38c85f68d909d64a0b64b7"

PHANTOM_SPECS = [
    ("NEUTRAL G4", "Neutral_A7s3_G4.cube", 0xE62F, False),  # warm amber-orange dot
    ("ICEBLUE G4", "IceBlue_A7s3_G4.cube", 0x4BFF, True),   # cool ice-blue dot (linear WB shift)
    ("JAMAICA G4", "Jamaica_A7s3_G4.cube", 0x3D8F, False),  # tropical emerald-teal dot
    ("TUNGSTEN G4", "Tungsten_A7s3_G4.cube", 0xFA4F, True), # golden tungsten dot (linear WB shift)
    ("UTOPIA G4", "Utopia_A7s3_G4.cube", 0xD5BF, True),     # cinema magenta-rose dot (linear WB shift)
]


class AnalyticalSCinetoneCube:
    """Analytical Sony S-Cinetone (S-Log3 / S-Gamut3.Cine -> Rec.709) model.

    Captures the defining characteristics of Sony's VENICE / FX-series S-Cinetone:
      - Smooth, gentle S-curve with lifted, natural shadow roll-off and creamy highlight shoulder
      - Slightly restrained mid-tone contrast for flattering skin transitions
      - Subtle warm-peach skin refinement, slightly muted cyan/green foliage, desaturated highlights
    """

    def __init__(self) -> None:
        # Subtle S-Gamut3.Cine -> Rec.709 matrix with gentle cinema color tuning
        # (slightly calmer greens, warmer skin-red separation, row-normalized)
        m_tune = np.array(
            [
                [1.045, -0.030, -0.015],
                [-0.018, 1.028, -0.010],
                [-0.008, -0.032, 1.040],
            ],
            dtype=np.float64,
        )
        self.m_total = m_tune @ fp.M_SG3C_TO_709

    def sample(self, u_slog3: np.ndarray) -> np.ndarray:
        x_lin = np.maximum(slog3_decode(np.asarray(u_slog3, dtype=np.float64)), 0.0)
        rgb709 = np.maximum(x_lin @ self.m_total.T, 0.0)

        # Highlight desaturation before tone curve (hallmark of VENICE / S-Cinetone)
        luma = 0.2126 * rgb709[..., 0:1] + 0.7152 * rgb709[..., 1:2] + 0.0722 * rgb709[..., 2:3]
        desat_t = np.clip((luma - 0.55) / 3.8, 0.0, 0.65)
        rgb709 = rgb709 * (1.0 - desat_t) + luma * desat_t

        # S-Cinetone filmic tone curve:
        #   - 18% gray maps to ~0.44 (clean, slightly soft midtone)
        #   - creamy exponential highlight shoulder approaching 0.965
        #   - gentle shadow toe (no crushed blacks)
        a = 0.165
        b = 0.012
        shoulder = (rgb709 + b) / (rgb709 + a + b)
        # Blend subtle power shaping to match Rec.709 display gamma with soft shadows
        tone = np.power(np.clip(shoulder, 0.0, 1.0), 0.56) * 0.965 + 0.018
        tone = np.clip(tone, 0.0, 1.0)

        # Gentle YCbCr cinema polish: slight chroma restraint in shadows/highlights, warm skin
        ycc = rgb_to_ycc(tone, a6400_profile)
        y_n = ycc[..., 0] / 255.0
        # Slight overall saturation restraint (0.94x) with gentle shadow/highlight roll-off
        sat_env = 0.94 * (1.0 - 0.18 * np.clip((0.18 - y_n) / 0.18, 0.0, 1.0)) * (
            1.0 - 0.22 * np.clip((y_n - 0.78) / 0.22, 0.0, 1.0)
        )
        ycc[..., 1] *= sat_env
        ycc[..., 2] *= sat_env
        return np.clip(ycc_to_rgb(ycc, a6400_profile), 0.0, 1.0)


def load_v5_stock_and_arri() -> dict[str, object]:
    mod_path = ROOT / "mods/arri_isp/arrivederci/Arrivederci_v5_baseline.mod"
    blob = mod_path.read_bytes()
    actual = hashlib.sha256(blob).hexdigest()
    if actual != V5_MOD_SHA256:
        raise SystemExit(f"Unexpected v5 baseline Arrivederci.mod SHA-256: {actual}")
    code_size = struct.unpack_from("<I", blob, 44)[0]
    code = blob[68 : 68 + code_size]
    gamma_stock = list(struct.unpack_from("<96I", code, 0x0790))
    gamma_v5 = list(struct.unpack_from("<96I", code, 0x0910))
    color_stock = list(struct.unpack_from("<9h", code, 0x0C10))
    color_v5 = list(struct.unpack_from("<9h", code, 0x0C22))
    refadr_v5 = list(code[0x0C46 : 0x0C46 + 1215])
    return {
        "gamma_stock": gamma_stock,
        "color_stock": color_stock,
        "gamma_v5": gamma_v5,
        "color_v5": color_v5,
        "refadr_v5": refadr_v5,
    }


def fit_cube_preset(
    name: str,
    cube,
    swatch_rgba4444: int,
    knot_lin: np.ndarray,
    sets_lin: dict[str, np.ndarray],
    X_mat: np.ndarray,
    W_mat: np.ndarray,
    X_lut: np.ndarray,
    W_lut: np.ndarray,
    smooth: float = 0.08,
    allow_wb_shift: bool = False,
) -> dict[str, object]:
    gamma_10bit = fp.fit_neutral_gamma(cube, knot_lin, v5_shoulder=False)
    gamma_norm = gamma_10bit / 1023.0
    gamma_u32 = [int(v) << 6 for v in gamma_10bit]

    K_fit, lm_iters = fp.fit_linear_matrix(
        cube, knot_lin, gamma_norm, X_mat, W_mat, lam=0.015, allow_wb_shift=allow_wb_shift
    )
    if allow_wb_shift:
        M_q10 = fp.q10_unnormalized(K_fit @ fp.B8_F)
    else:
        M_q10 = fp.q10_row_normalized(K_fit @ fp.B8_F)
    K_q = (M_q10 / 1024.0) @ np.linalg.inv(fp.B8_F)

    delta_i8, lut_stats = fp.fit_3dlut_residual(
        cube, K_q, gamma_norm, knot_lin, X_lut, W_lut, smooth_weight=smooth
    )
    refadr_bytes = fp.pack_refadr_planes(delta_i8)
    assert len(refadr_bytes) == 1215

    row_sums = [int(r.sum()) for r in M_q10]
    metrics = fp.evaluate_model(cube, sets_lin, K_q, gamma_norm, knot_lin, delta_i8.astype(np.float64))
    wb_tag = f"wb={row_sums}" if allow_wb_shift else "wb=norm"
    print(
        f"  [{name:12s}] iters={lm_iters:2d} | {wb_tag:20s} | CC dE00={metrics['colorchecker']['de00_mean']:.3f} | "
        f"skin={metrics['skin_tones']['de00_mean']:.3f} | gray={metrics['gray_gradient']['de00_mean']:.3f} | "
        f"hi={metrics['saturated_highlights']['de00_mean']:.3f} | lut_max={int(np.max(np.abs(delta_i8)))}"
    )
    return {
        "name": name,
        "swatch": swatch_rgba4444,
        "gamma_u32": gamma_u32,
        "color_q10": sum(M_q10.tolist(), []),
        "refadr": list(refadr_bytes),
        "metrics": metrics,
        "lut_stats": lut_stats,
    }


def emit_header(
    out_h: Path,
    stock_gamma: list[int],
    stock_color: list[int],
    presets: list[dict[str, object]],
    sabin_dir: Path | None,
) -> None:
    lines: list[str] = [
        "/* Auto-generated by mods/arri_isp/arrivederci/fit_presets.py -- do not edit by hand. */",
        "#ifndef ARRIVEDERCI_LIVE_DATA_H",
        "#define ARRIVEDERCI_LIVE_DATA_H",
        "#include <stdint.h>",
        "",
        f"#define ARRI_N_PRESETS {len(presets) + 1}u /* 0=STOCK + {len(presets)} looks */",
        f"#define ARRI_N_LOOKS   {len(presets)}u",
        "",
    ]

    # Preset display names (fixed 16-byte strings, zero pointer relocations!)
    all_names = ["STOCK (OFF)"] + [p["name"] for p in presets]
    all_swatches = [0x889F] + [int(p["swatch"]) for p in presets]
    lines.append(f"static const char ARRI_NAMES[ARRI_N_PRESETS][16] = {{")
    for nm in all_names:
        lines.append(f'    "{nm[:15]}",')
    lines.append("};")
    lines.append(
        "static const uint16_t ARRI_SWATCH[ARRI_N_PRESETS] = {"
        + ", ".join(f"0x{s:04x}u" for s in all_swatches)
        + "};"
    )
    lines.append("")

    # Stock tables
    lines.append(
        "static const uint32_t GAMMA_STOCK[96] = {"
        + ",".join(f"0x{v:x}u" for v in stock_gamma)
        + "};"
    )
    lines.append(
        "static const int16_t COLOR_STOCK[9] = {"
        + ",".join(str(v) for v in stock_color)
        + "};"
    )
    lines.append("")

    # Look tables indexed by [0 .. ARRI_N_LOOKS-1] (preset idx - 1)
    lines.append("static const uint32_t GAMMA_LOOKS[ARRI_N_LOOKS][96] = {")
    for p in presets:
        lines.append("    {" + ",".join(f"0x{v:x}u" for v in p["gamma_u32"]) + "},")
    lines.append("};")

    lines.append("static const int16_t COLOR_LOOKS[ARRI_N_LOOKS][9] = {")
    for p in presets:
        lines.append("    {" + ",".join(str(v) for v in p["color_q10"]) + "},")
    lines.append("};")

    lines.append("static const uint8_t REFADR_LOOKS[ARRI_N_LOOKS][1215] = {")
    for p in presets:
        lines.append("    {" + ",".join(f"0x{b:02x}" for b in p["refadr"]) + "},")
    lines.append("};")
    lines.append(
        "/* E0505 av-cam.bin 0x63e69238: eSRAM slot s <- natural node ESRAM_PERM[s] (405 words = 0x654 B) */"
    )
    lines.append(
        "static const uint16_t ESRAM_PERM[405] = {"
        + ",".join(str(int(v)) for v in a6400_profile.permutation)
        + "};"
    )
    lines.append("")

    # Optional embedded SABIN tables (E0678-fixed v6 SABIN)
    if sabin_dir is not None and (sabin_dir / "dcv_psf_table_movie_bayer.bin").exists():
        dcv_bayer = (sabin_dir / "dcv_psf_table_movie_bayer.bin").read_bytes()
        dcv_4k = (sabin_dir / "dcv_psf_table_movie_4k.bin").read_bytes()
        y_tap_1 = (sabin_dir / "spica_musashi_mov_4k_y_tap_step1.bin").read_bytes()
        y_tap_2 = (sabin_dir / "spica_musashi_mov_4k_y_tap_step2.bin").read_bytes()
        assert len(dcv_bayer) == 18288 and len(dcv_4k) == 10728
        assert len(y_tap_1) == 48000 and len(y_tap_2) == 48000
        lines.append("#define SABIN_EMBEDDED 1")
        lines.append(
            f"static const uint8_t SABIN_DCV_BAYER[{len(dcv_bayer)}] = {{"
            + ",".join(f"0x{b:02x}" for b in dcv_bayer)
            + "};"
        )
        lines.append(
            f"static const uint8_t SABIN_DCV_4K[{len(dcv_4k)}] = {{"
            + ",".join(f"0x{b:02x}" for b in dcv_4k)
            + "};"
        )
        if all(b == 0 for b in y_tap_1) and all(b == 0 for b in y_tap_2):
            lines.append("#define SABIN_Y_TAP_ZERO 1")
        else:
            lines.append(
                f"static const uint8_t SABIN_Y_TAP_1[{len(y_tap_1)}] = {{"
                + ",".join(f"0x{b:02x}" for b in y_tap_1)
                + "};"
            )
            lines.append(
                f"static const uint8_t SABIN_Y_TAP_2[{len(y_tap_2)}] = {{"
                + ",".join(f"0x{b:02x}" for b in y_tap_2)
                + "};"
            )

    lines.append("")
    lines.append("#endif /* ARRIVEDERCI_LIVE_DATA_H */")
    out_h.write_text("\n".join(lines) + "\n", encoding="utf-8")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Fit all Arrivederci Live 3-stage ISP presets")
    parser.add_argument("--phantom-dir", type=Path, required=True, help="Directory with Phantom A7sIII G4 .cube files")
    parser.add_argument("--scinetone-cube", type=Path, default=None, help="Optional reference S-Cinetone .cube file")
    parser.add_argument("--sabin-dir", type=Path, default=ROOT / "artifacts/tests/arrivederci-v6-sabin", help="SABIN dir")
    parser.add_argument("--no-sabin", action="store_true", help="Do not embed SABIN tables")
    parser.add_argument("--out", type=Path, required=True, help="Output directory")
    args = parser.parse_args(argv)

    args.out.mkdir(parents=True, exist_ok=True)
    base = load_v5_stock_and_arri()
    knot_lin, _, _, _ = fp.compute_knot_linear_grid()

    # Standard fitting datasets
    vs = {k: slog3_decode(v) for k, v in validation_samples(fp.SOURCE).items()}
    cc = srgb_eotf(COLORCHECKER_SRGB)
    sets_lin = {
        "colorchecker": slog3_decode(lin709_to_source(cc, fp.SOURCE)),
        "colorchecker_-1ev": slog3_decode(lin709_to_source(cc * 0.5, fp.SOURCE)),
        "colorchecker_+1ev": slog3_decode(lin709_to_source(np.minimum(cc * 2.0, 1.0), fp.SOURCE)),
        "skin_tones": vs["skin_tones"],
        "gray_gradient": vs["gray_gradient"],
        "saturated_highlights": vs["saturated_highlights"],
    }
    mat_weights = {
        "colorchecker": 1.0,
        "colorchecker_-1ev": 0.5,
        "colorchecker_+1ev": 0.5,
        "skin_tones": 2.5,
        "gray_gradient": 1.5,
        "saturated_highlights": 0.35,
    }
    X_mat = np.concatenate([sets_lin[k] for k in mat_weights], axis=0)
    W_mat = np.concatenate(
        [np.full(len(sets_lin[k]), mat_weights[k] / len(sets_lin[k])) for k in mat_weights],
        axis=0,
    )

    axes = np.linspace(0.08, 0.92, 17)
    g3 = np.stack(np.meshgrid(axes, axes, axes, indexing="ij"), axis=-1).reshape(-1, 3)
    x_grid = slog3_decode(g3)
    u_neut = np.linspace(0.08, 0.96, 129)
    x_neut = slog3_decode(np.stack([u_neut, u_neut, u_neut], axis=-1))
    X_lut = np.concatenate(
        [x_grid, x_neut, sets_lin["colorchecker"], sets_lin["skin_tones"], sets_lin["saturated_highlights"]],
        axis=0,
    )
    W_lut = np.concatenate(
        [
            np.full(len(x_grid), 1.0),
            np.full(len(x_neut), 10.0),
            np.full(len(sets_lin["colorchecker"]), 6.0),
            np.full(len(sets_lin["skin_tones"]), 12.0),
            np.full(len(sets_lin["saturated_highlights"]), 4.0),
        ],
        axis=0,
    )

    presets: list[dict[str, object]] = []
    print("Fitting Phantom A7sIII G4 presets...")
    for label, fname, swatch, wb_shift in PHANTOM_SPECS:
        cube_path = args.phantom_dir / fname
        if not cube_path.is_file():
            raise SystemExit(f"Missing Phantom LUT: {cube_path}")
        cube = load_cube(cube_path)
        presets.append(
            fit_cube_preset(
                label,
                cube,
                swatch,
                knot_lin,
                sets_lin,
                X_mat,
                W_mat,
                X_lut,
                W_lut,
                allow_wb_shift=wb_shift,
            )
        )

    # Preset 6: Camera-verified v5 ARRI Classic baseline
    print("Adding verified v5 ARRI Classic baseline...")
    presets.append(
        {
            "name": "ARRI CLASSIC",
            "swatch": 0xF83F,  # classic cinema gold-orange
            "gamma_u32": base["gamma_v5"],
            "color_q10": base["color_v5"],
            "refadr": base["refadr_v5"],
            "metrics": {"source": "v5_baseline_verified_camera"},
            "lut_stats": {"nodes": 405},
        }
    )

    # Preset 7: S-Cinetone
    if args.scinetone_cube is not None:
        print(f"Fitting S-Cinetone from {args.scinetone_cube}...")
        sc_cube = load_cube(args.scinetone_cube)
    else:
        print("Fitting analytical S-Cinetone (S-Log3 / S-Gamut3.Cine -> Rec.709)...")
        sc_cube = AnalyticalSCinetoneCube()
    presets.append(
        fit_cube_preset("S-CINETONE", sc_cube, 0xE57F, knot_lin, sets_lin, X_mat, W_mat, X_lut, W_lut)
    )

    sabin_dir = None if args.no_sabin else args.sabin_dir
    out_h = args.out / "arrivederci_live_data.h"
    emit_header(out_h, base["gamma_stock"], base["color_stock"], presets, sabin_dir)

    summary = {
        "n_presets": len(presets) + 1,
        "presets": [
            {
                "index": i + 1,
                "name": p["name"],
                "color_q10": p["color_q10"],
                "metrics": p["metrics"],
            }
            for i, p in enumerate(presets)
        ],
    }
    (args.out / "presets_summary.json").write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
    print(f"Wrote {out_h} ({out_h.stat().st_size} bytes)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
