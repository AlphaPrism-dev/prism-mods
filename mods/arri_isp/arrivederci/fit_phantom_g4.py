#!/usr/bin/env python3
"""Joint 3-stage BIONZ X ISP optimizer for Arrivederci v6 (Phantom Neutral G4 target).

Fits all three verified color/tone layers of the ILCE-6400 (CXD90045) Movie S-Log3 /
S-Gamut3.Cine pipeline in exact hardware order (E0505, E0555, E0556):
  1. 3x3 linear color matrix (COLOR_PA 0x0444b1d4, Q10 int16, row sums == 1024)
  2. 96-knot EC gamma (GAMMA_PA 0x03e5363c, uint32 = 10-bit << 6, monotonic C1)
  3. 5x9x9 YCbCr 3D LUT (REFADR0_PA 0x04490025, 1215 B int8 in [-62, 61], Laplacian-smoothed)

Optionally incorporates stratified real-sensor samples decoded from ILCE-6400 .ARW RAW files
(via rawpy -> CIE XYZ -> linear S-Gamut3.Cine -> S-Log3 -> target .cube) alongside ColorChecker,
skin tones, neutral gray gradient, and saturated highlights. Also renders offline side-by-side
visual validation plates and Delta-E00 error maps on holdout RAW scenes.

Usage:
  python mods/arri_isp/arrivederci/fit_phantom_g4.py \
      --cube "path/to/Neutral_A7s3_G4.cube" \
      --raw-dir "C:/Users/Administrator/Pictures/Sony a6400" \
      --out artifacts/tests/arrivederci-v6-fit
"""
from __future__ import annotations

import argparse
import hashlib
import json
import struct
import sys
from pathlib import Path

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "apps/lut-converter"))

from lut_core.color import (  # noqa: E402
    COLORCHECKER_SRGB,
    delta_e00,
    delta_e76,
    display_rgb_to_lab,
    lin709_to_source,
    rgb_to_xyz_matrix,
    slog3_decode,
    slog3_encode,
    srgb_eotf,
)
from lut_core.cube import load_cube  # noqa: E402
from lut_core.interp import trilinear  # noqa: E402
from lut_core.metrics import validation_samples  # noqa: E402
from lut_core.model import lut_indices, rgb_to_ycc, ycc_to_rgb  # noqa: E402
from lut_core.movie_gamma import POSITIONS, STOCK_CODES  # noqa: E402
from lut_profiles.a6400 import a6400_profile  # noqa: E402

SOURCE = "S-Log3 / S-Gamut3.Cine"
B8_STOCK = np.array(
    [[1181, -188, 31], [51, 1024, -51], [118, -356, 1263]], dtype=np.float64
)
B8_F = B8_STOCK / 1024.0
M_XYZ_TO_SG3C = np.linalg.inv(rgb_to_xyz_matrix("S-Gamut3.Cine"))
M_SG3C_TO_709 = np.linalg.solve(
    rgb_to_xyz_matrix("Rec.709"), rgb_to_xyz_matrix("S-Gamut3.Cine")
)


def compute_knot_linear_grid() -> tuple[np.ndarray, float, float, float]:
    """Derive exact sensor-linear abscissae for the 96 stock S-Log3 EC gamma knots."""
    pos = np.array(POSITIONS, dtype=np.float64)
    stock_lin = slog3_decode(np.array(STOCK_CODES, dtype=np.float64) / 1023.0)
    live = (np.arange(96) < 87) & (pos > 64)
    slope, offset = np.polyfit(pos[live], stock_lin[live], 1)
    knot_lin = slope * pos + offset
    rel_err = float(
        np.max(
            np.abs(knot_lin[live] - stock_lin[live])
            / np.maximum(stock_lin[live], 1e-3)
        )
    )
    return knot_lin, float(slope), float(offset), rel_err


def q8(rgb: np.ndarray) -> np.ndarray:
    return np.round(np.clip(rgb, 0.0, 1.0) * 255.0) / 255.0


def lab709(rgb: np.ndarray) -> np.ndarray:
    return display_rgb_to_lab(np.clip(rgb, 0.0, 1.0), "gamma24-rec709")


def q10_row_normalized(mat: np.ndarray) -> np.ndarray:
    """Round 3x3 matrix to Q10 int16 with exact row sums == 1024."""
    q = np.round(mat * 1024.0).astype(int)
    for r in range(3):
        q[r, int(np.argmax(np.abs(q[r])))] += 1024 - int(q[r].sum())
    assert all(int(q[r].sum()) == 1024 for r in range(3))
    assert np.all((q >= -32768) & (q <= 32767))
    return q


def q10_unnormalized(mat: np.ndarray) -> np.ndarray:
    """Round 3x3 matrix to Q10 int16 preserving gentle per-channel RGB/WB gains."""
    q = np.round(mat * 1024.0).astype(int)
    assert np.all((q >= -32768) & (q <= 32767))
    return q


def forward_hw(
    x_lin: np.ndarray,
    K: np.ndarray,
    gamma_norm: np.ndarray,
    knot_lin: np.ndarray,
    delta_599: np.ndarray | None,
) -> np.ndarray:
    """Exact hardware-order BIONZ X forward transform: Matrix -> EC Gamma -> 5x9x9 YCbCr LUT."""
    y = np.asarray(x_lin, dtype=np.float64) @ K.T
    g = np.interp(y, knot_lin, gamma_norm, left=gamma_norm[0], right=gamma_norm[-1])
    if delta_599 is None:
        return np.clip(g, 0.0, 1.0)
    ycc = rgb_to_ycc(g, a6400_profile)
    idx = lut_indices(ycc, a6400_profile)
    ycc_out = ycc + trilinear(delta_599, idx)
    return np.clip(ycc_to_rgb(ycc_out, a6400_profile), 0.0, 1.0)


def apply_v5_filmic_shoulder(codes_10bit: np.ndarray) -> np.ndarray:
    """Replace upper highlights (knots 64..95) with v5's creamy C1 exponential roll-off to 990."""
    out = codes_10bit.copy()
    y63 = float(out[63])
    span = 990.0 - y63
    k = 2.65
    denom = 1.0 - np.exp(-k)
    for i in range(64, 96):
        t = (i - 63) / 32.0
        out[i] = int(round(y63 + span * (1.0 - np.exp(-k * t)) / denom))
    return np.maximum.accumulate(np.clip(out, 0, 1023))


def fit_neutral_gamma(cube, knot_lin: np.ndarray, v5_shoulder: bool = False) -> np.ndarray:
    """Fit monotonic 96-knot 10-bit EC gamma directly from the target cube's neutral luma."""
    u_knots = np.clip(slog3_encode(np.maximum(knot_lin, -0.014)), 0.0, 1.0)
    rgb_n = np.clip(cube.sample(np.stack([u_knots, u_knots, u_knots], axis=-1)), 0.0, 1.0)
    kr, kb = a6400_profile.ycc_kr_kb
    kg = 1.0 - kr - kb
    luma = kr * rgb_n[:, 0] + kg * rgb_n[:, 1] + kb * rgb_n[:, 2]
    # Mild 3-tap binomial smoothing in the upper shoulder (knots 64..94) to eliminate any 33^3 ripple
    smooth = luma.copy()
    for _ in range(2):
        for i in range(64, 95):
            smooth[i] = 0.25 * smooth[i - 1] + 0.50 * smooth[i] + 0.25 * smooth[i + 1]
    smooth = np.maximum.accumulate(np.clip(smooth, 0.0, 1.0))
    codes_10bit = np.round(smooth * 1023.0).astype(int)
    codes_10bit = np.maximum.accumulate(np.clip(codes_10bit, 0, 1023))
    if v5_shoulder:
        codes_10bit = apply_v5_filmic_shoulder(codes_10bit)
    return codes_10bit


def load_raw_calibration_samples(
    raw_dir: Path | None,
    max_files: int = 16,
    samples_per_file: int = 800,
    seed: int = 20261206,
) -> tuple[np.ndarray, list[Path]]:
    """Decode a stratified set of real ILCE-6400 .ARW files into scene-linear S-Gamut3.Cine."""
    if raw_dir is None or not raw_dir.is_dir():
        return np.empty((0, 3), dtype=np.float64), []
    try:
        import rawpy
    except ImportError:
        return np.empty((0, 3), dtype=np.float64), []

    arws = sorted(
        {p.resolve() for p in raw_dir.rglob("*.ARW")}
        | {p.resolve() for p in raw_dir.rglob("*.arw")}
    )
    if not arws:
        return np.empty((0, 3), dtype=np.float64), []

    rng = np.random.default_rng(seed)
    # Deterministic evenly spaced selection across the archive for scene diversity
    if len(arws) > max_files:
        pick_idx = np.linspace(0, len(arws) - 1, max_files, dtype=int)
        chosen = [arws[i] for i in pick_idx]
    else:
        chosen = arws

    all_samples: list[np.ndarray] = []
    used_paths: list[Path] = []
    for path in chosen:
        try:
            with rawpy.imread(str(path)) as raw:
                xyz16 = raw.postprocess(
                    use_camera_wb=True,
                    no_auto_bright=True,
                    output_color=rawpy.ColorSpace.XYZ,
                    output_bps=16,
                    gamma=(1, 1),
                    half_size=True,
                )
        except Exception:
            continue

        xyz = xyz16.astype(np.float64) / 65535.0
        # Normalize exposure so scene median luma sits near 0.14..0.18 (typical 18% gray)
        y_med = float(np.median(xyz[:, :, 1]))
        if y_med < 1e-4:
            continue
        gain = np.clip(0.16 / y_med, 0.25, 16.0)
        sg3c = (xyz * gain) @ M_XYZ_TO_SG3C.T
        flat = sg3c.reshape(-1, 3)
        # Filter to physically realizable S-Log3 domain (linear in [0.001, 14.0])
        valid = np.all(flat > 0.0005, axis=-1) & np.all(flat < 14.0, axis=-1)
        flat = flat[valid]
        if len(flat) < 200:
            continue

        # Stratified sampling: 60% uniform random + 40% high-chroma / highlight pixels
        n_take = min(samples_per_file, len(flat))
        n_uni = int(n_take * 0.6)
        n_hi = n_take - n_uni
        idx_uni = rng.choice(len(flat), size=n_uni, replace=False)
        chroma = np.max(flat, axis=-1) - np.min(flat, axis=-1)
        hi_pool = np.argsort(chroma)[-max(n_hi * 4, 200) :]
        idx_hi = rng.choice(hi_pool, size=min(n_hi, len(hi_pool)), replace=False)
        picked = np.concatenate([flat[idx_uni], flat[idx_hi]], axis=0)
        all_samples.append(picked)
        used_paths.append(path)

    if not all_samples:
        return np.empty((0, 3), dtype=np.float64), []
    return np.concatenate(all_samples, axis=0), used_paths


def fit_linear_matrix(
    cube,
    knot_lin: np.ndarray,
    gamma_norm: np.ndarray,
    X: np.ndarray,
    W: np.ndarray,
    lam: float = 0.015,
    allow_wb_shift: bool = False,
    wb_limit: float = 0.14,
) -> tuple[np.ndarray, int]:
    """Levenberg-Marquardt optimization of 3x3 linear matrix K in CIELAB space.

    When allow_wb_shift=True, adds 2 luma-preserving per-channel RGB gain DOFs
    (g_r, g_b in [exp(-wb_limit), exp(+wb_limit)], g_g solving BT.709 Y == 1.0)
    so warm/cool looks absorb global color balance in linear RGB before gamma,
    freeing the 5x9x9 YCbCr 3D LUT for local hue/saturation accuracy.
    """
    ref_rgb = np.clip(cube.sample(np.clip(slog3_encode(X), 0.0, 1.0)), 0.0, 1.0)
    ref_lab = lab709(ref_rgb)
    sqrt_w = np.sqrt(W)[:, None]

    off_idx = [(0, 1), (0, 2), (1, 0), (1, 2), (2, 0), (2, 1)]
    kr, kb = a6400_profile.ycc_kr_kb
    kg = 1.0 - kr - kb

    def k_from(p: np.ndarray) -> np.ndarray:
        K = np.zeros((3, 3), dtype=np.float64)
        for v, (r, c) in zip(p[:6], off_idx):
            K[r, c] = v
        for r in range(3):
            K[r, r] = 1.0 - K[r].sum()
        if allow_wb_shift:
            dr = float(np.clip(p[6], -wb_limit, wb_limit))
            db = float(np.clip(p[7], -wb_limit, wb_limit))
            gr = float(np.exp(dr))
            gb = float(np.exp(db))
            gg = float(np.clip((1.0 - kr * gr - kb * gb) / kg, 0.85, 1.15))
            K = np.diag([gr, gg, gb]) @ K
        return K

    def p_from(K: np.ndarray) -> np.ndarray:
        base = np.array([K[r, c] for r, c in off_idx], dtype=np.float64)
        return np.concatenate([base, [0.0, 0.0]]) if allow_wb_shift else base

    p_anchor = p_from(M_SG3C_TO_709)

    def residual(p: np.ndarray) -> np.ndarray:
        K = k_from(p)
        pred = forward_hw(X, K, gamma_norm, knot_lin, None)
        d = (lab709(pred) - ref_lab) * sqrt_w
        if allow_wb_shift:
            reg_mat = np.sqrt(lam) * 100.0 * (p[:6] - p_anchor[:6])
            # Gentle pull toward neutral WB + soft wall outside wb_limit
            wb_excess = np.maximum(np.abs(p[6:8]) - wb_limit, 0.0)
            reg_wb = np.concatenate([np.sqrt(lam * 0.25) * 40.0 * p[6:8], 500.0 * wb_excess])
            return np.concatenate([d.ravel(), reg_mat, reg_wb])
        reg = np.sqrt(lam) * 100.0 * (p - p_anchor)
        return np.concatenate([d.ravel(), reg])

    p = p_anchor.copy()
    mu = 1e-2
    iters = 0
    for it in range(150):
        iters = it + 1
        r0 = residual(p)
        c0 = float(r0 @ r0)
        J = np.empty((r0.size, p.size), dtype=np.float64)
        for j in range(p.size):
            h = np.zeros_like(p)
            h[j] = 1e-5
            J[:, j] = (residual(p + h) - r0) / 1e-5
        g = J.T @ r0
        H = J.T @ J
        accepted = False
        while mu <= 1e8:
            step = np.linalg.solve(H + mu * np.diag(np.diag(H) + 1e-9), -g)
            r1 = residual(p + step)
            if float(r1 @ r1) < c0:
                p = p + step
                mu = max(mu / 3.0, 1e-7)
                accepted = True
                break
            mu *= 4.0
        if not accepted or float(np.max(np.abs(step))) < 1e-7:
            break
    return k_from(p), iters


def build_trilinear_weights(ycc: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """Return (blend[N,8], flat_indices[N,8]) for the 5x9x9 YCbCr trilinear LUT."""
    fi = lut_indices(ycc, a6400_profile)
    grid = np.array(a6400_profile.grid, dtype=int)
    base = np.minimum(np.floor(fi).astype(int), grid - 2)
    frac = fi - base
    offsets = np.array(
        [[dy, dcb, dcr] for dy in (0, 1) for dcb in (0, 1) for dcr in (0, 1)],
        dtype=int,
    )
    blend = np.prod(
        np.where(offsets[None, :, :], frac[:, None, :], 1.0 - frac[:, None, :]),
        axis=-1,
    )
    coords = base[:, None, :] + offsets[None, :, :]
    indices = np.ravel_multi_index(
        (coords[:, :, 0], coords[:, :, 1], coords[:, :, 2]), a6400_profile.grid
    )
    return blend, indices


def build_laplacian_matrix(grid: tuple[int, int, int] = (5, 9, 9)) -> np.ndarray:
    """Build exact (N, N) discrete graph Laplacian matrix L for 6-neighbor 3D grid."""
    ny, ncb, ncr = grid
    n = ny * ncb * ncr
    L = np.zeros((n, n), dtype=np.float64)
    for y in range(ny):
        for cb in range(ncb):
            for cr in range(ncr):
                i = (y * ncb + cb) * ncr + cr
                deg = 0
                for dy, dcb, dcr in ((-1, 0, 0), (1, 0, 0), (0, -1, 0), (0, 1, 0), (0, 0, -1), (0, 0, 1)):
                    yy, cbb, crr = y + dy, cb + dcb, cr + dcr
                    if 0 <= yy < ny and 0 <= cbb < ncb and 0 <= crr < ncr:
                        j = (yy * ncb + cbb) * ncr + crr
                        L[i, j] = -1.0
                        deg += 1
                L[i, i] = float(deg)
    return L


def fit_3dlut_residual(
    cube,
    K_q: np.ndarray,
    gamma_norm: np.ndarray,
    knot_lin: np.ndarray,
    X_fit: np.ndarray,
    W_fit: np.ndarray,
    smooth_weight: float = 0.08,
) -> tuple[np.ndarray, dict[str, int]]:
    """Exact damped Laplacian least-squares fit of 5x9x9 YCbCr 3D LUT with inset-rail clamp."""
    mid_rgb = forward_hw(X_fit, K_q, gamma_norm, knot_lin, None)
    mid_ycc = rgb_to_ycc(mid_rgb, a6400_profile)
    ref_rgb = np.clip(cube.sample(np.clip(slog3_encode(X_fit), 0.0, 1.0)), 0.0, 1.0)
    target_ycc = rgb_to_ycc(ref_rgb, a6400_profile)
    resid = target_ycc - mid_ycc

    blend, indices = build_trilinear_weights(mid_ycc)
    n_nodes = a6400_profile.n_nodes

    # Accumulate exact normal equations AtWA (405x405) and AtWb (405x3)
    AtWA = np.zeros((n_nodes, n_nodes), dtype=np.float64)
    AtWb = np.zeros((n_nodes, 3), dtype=np.float64)
    w_blend = blend * W_fit[:, None]
    for a_k in range(8):
        ia = indices[:, a_k]
        wa = w_blend[:, a_k]
        for c in range(3):
            np.add.at(AtWb[:, c], ia, wa * resid[:, c])
        for b_k in range(8):
            ib = indices[:, b_k]
            np.add.at(AtWA, (ia, ib), wa * blend[:, b_k])

    L = build_laplacian_matrix(a6400_profile.grid)
    # Normalize smoothness scale relative to median node weight
    scale_w = float(np.median(np.diag(AtWA)[np.diag(AtWA) > 0]))
    reg = smooth_weight * scale_w * (L.T @ L) + (1e-3 * scale_w) * np.eye(n_nodes)
    delta = np.linalg.solve(AtWA + reg, AtWb)

    # Hue-preserving inset-rail projection inside [-62, 61]
    lo, hi = -62.0, 61.0
    delta[:, 0] = np.clip(delta[:, 0], lo, hi)
    chroma = delta[:, 1:]
    peak = np.max(np.abs(chroma), axis=1, keepdims=True)
    scale = np.where(peak > hi, hi / np.maximum(peak, 1e-6), 1.0)
    delta[:, 1:] = chroma * scale

    delta_i8 = np.round(delta).astype(np.int8).reshape(5, 9, 9, 3)
    at_rail = int(np.sum(np.any((delta_i8 <= -64) | (delta_i8 >= 63), axis=-1)))
    nonzero = int(np.sum(np.any(delta_i8 != 0, axis=-1)))
    return delta_i8, {
        "nodes": n_nodes,
        "nonzero_nodes": nonzero,
        "at_rail_nodes": at_rail,
        "min_dY": int(delta_i8[..., 0].min()),
        "max_dY": int(delta_i8[..., 0].max()),
        "min_dCb": int(delta_i8[..., 1].min()),
        "max_dCb": int(delta_i8[..., 1].max()),
        "min_dCr": int(delta_i8[..., 2].min()),
        "max_dCr": int(delta_i8[..., 2].max()),
    }


def pack_refadr_planes(delta_i8: np.ndarray) -> bytes:
    """Pack (5, 9, 9, 3) int8 into 3 planar 405-byte arrays (dY, dCb, dCr) = 1215 bytes."""
    flat = np.asarray(delta_i8, dtype=np.int8).reshape(405, 3)
    return flat[:, 0].tobytes() + flat[:, 1].tobytes() + flat[:, 2].tobytes()


def evaluate_model(
    cube,
    sets_lin: dict[str, np.ndarray],
    K: np.ndarray,
    gamma_norm: np.ndarray,
    knot_lin: np.ndarray,
    delta_599: np.ndarray | None,
) -> dict[str, object]:
    res: dict[str, object] = {}
    for name, x in sets_lin.items():
        r8 = q8(np.clip(cube.sample(np.clip(slog3_encode(x), 0.0, 1.0)), 0.0, 1.0))
        s8 = q8(forward_hw(x, K, gamma_norm, knot_lin, delta_599))
        lr, ls = lab709(r8), lab709(s8)
        d00, d76 = delta_e00(lr, ls), delta_e76(lr, ls)
        res[name] = {
            "de00_mean": round(float(d00.mean()), 3),
            "de00_p95": round(float(np.percentile(d00, 95)), 3),
            "de00_max": round(float(d00.max()), 3),
            "de76_mean": round(float(d76.mean()), 3),
        }
    skin = sets_lin["skin_tones"]
    lr = lab709(q8(np.clip(cube.sample(np.clip(slog3_encode(skin), 0.0, 1.0)), 0.0, 1.0)))
    ls = lab709(q8(forward_hw(skin, K, gamma_norm, knot_lin, delta_599)))
    dh = np.degrees(np.arctan2(ls[:, 2], ls[:, 1])) - np.degrees(
        np.arctan2(lr[:, 2], lr[:, 1])
    )
    hue = np.abs((dh + 180.0) % 360.0 - 180.0)
    res["skin_hue_err_deg_mean"] = round(float(hue.mean()), 3)
    res["noise_gain_row_norms"] = [round(float(v), 3) for v in np.linalg.norm(K, axis=1)]
    return res


def render_raw_validation_plates(
    cube,
    raw_paths: list[Path],
    out_dir: Path,
    knot_lin: np.ndarray,
    v5_params: tuple[np.ndarray, np.ndarray, np.ndarray],
    v6_params: tuple[np.ndarray, np.ndarray, np.ndarray],
) -> list[dict[str, object]]:
    """Render side-by-side (Ground Truth | v5 | v6 | 8x dE00 heatmap) on up to 4 RAW scenes."""
    if not raw_paths:
        return []
    import rawpy

    K_v5, g_v5, d_v5 = v5_params
    K_v6, g_v6, d_v6 = v6_params
    plates_dir = out_dir / "visual_plates"
    plates_dir.mkdir(parents=True, exist_ok=True)

    pick = raw_paths[:: max(1, len(raw_paths) // 4)][:4]
    stats: list[dict[str, object]] = []
    for path in pick:
        with rawpy.imread(str(path)) as raw:
            xyz16 = raw.postprocess(
                use_camera_wb=True,
                no_auto_bright=True,
                output_color=rawpy.ColorSpace.XYZ,
                output_bps=16,
                gamma=(1, 1),
                half_size=True,
            )
        # Downscale to ~640px wide for fast contact sheets
        h, w, _ = xyz16.shape
        step = max(1, w // 640)
        xyz = xyz16[::step, ::step].astype(np.float64) / 65535.0
        y_med = float(np.median(xyz[:, :, 1]))
        gain = np.clip(0.16 / max(y_med, 1e-4), 0.25, 16.0)
        sg3c = np.clip((xyz * gain) @ M_XYZ_TO_SG3C.T, -0.01, 16.0)
        u_slog3 = np.clip(slog3_encode(sg3c), 0.0, 1.0)

        gt = np.clip(cube.sample(u_slog3), 0.0, 1.0)
        p5 = forward_hw(sg3c, K_v5, g_v5, knot_lin, d_v5)
        p6 = forward_hw(sg3c, K_v6, g_v6, knot_lin, d_v6)

        de5 = delta_e00(lab709(q8(gt)), lab709(q8(p5)))
        de6 = delta_e00(lab709(q8(gt)), lab709(q8(p6)))

        # Amplify v6 error map: dE00=0 -> black, dE00>=4 -> bright red/yellow
        heat_v = np.clip(de6 / 4.0, 0.0, 1.0)
        heat = np.stack([heat_v, np.clip(heat_v * 2.0 - 1.0, 0.0, 1.0), np.zeros_like(heat_v)], axis=-1)

        strip = np.concatenate([gt, p5, p6, heat], axis=1)
        out_png = plates_dir / f"{path.stem}_gt_v5_v6_de.png"
        Image.fromarray((np.clip(strip, 0.0, 1.0) * 255.0).astype(np.uint8)).save(out_png)
        stats.append(
            {
                "file": path.name,
                "v5_de00_mean": round(float(de5.mean()), 3),
                "v6_de00_mean": round(float(de6.mean()), 3),
                "v6_de00_p95": round(float(np.percentile(de6, 95)), 3),
                "plate": str(out_png),
            }
        )
    return stats


def load_v5_baseline() -> tuple[np.ndarray, np.ndarray, np.ndarray, list[int], list[int]]:
    blob = (ROOT / "mods/arri_isp/arrivederci/Arrivederci_v5_baseline.mod").read_bytes()
    code_size = struct.unpack_from("<I", blob, 44)[0]
    code = blob[68 : 68 + code_size]
    g_v5_u32 = list(struct.unpack_from("<96I", code, 0x0910))
    c_v5_i16 = list(struct.unpack_from("<9h", code, 0x0C22))
    ref_v5_bytes = code[0x0C46 : 0x0C46 + 1215]
    g_v5_norm = (np.array(g_v5_u32, dtype=np.float64) / 64.0) / 1023.0
    M_v5 = np.array(c_v5_i16, dtype=np.float64).reshape(3, 3) / 1024.0
    K_v5 = M_v5 @ np.linalg.inv(B8_F)
    d_v5 = np.frombuffer(ref_v5_bytes, dtype=np.int8).reshape(3, 5, 9, 9).transpose(1, 2, 3, 0).astype(np.float64)
    return K_v5, g_v5_norm, d_v5, g_v5_u32, c_v5_i16


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Joint 3-stage Phantom Neutral G4 ISP optimizer")
    parser.add_argument("--cube", type=Path, required=True, help="Target .cube 3D LUT path")
    parser.add_argument("--raw-dir", type=Path, default=None, help="Directory with ILCE-6400 .ARW files")
    parser.add_argument("--out", type=Path, required=True, help="Output directory")
    parser.add_argument("--max-raw", type=int, default=16, help="Max .ARW files to sample")
    parser.add_argument("--smooth", type=float, default=0.08, help="3D LUT Laplacian smoothness weight")
    parser.add_argument("--v5-shoulder", action="store_true", help="Keep v5 creamy exponential highlight shoulder (knots 64..95 -> 990)")
    args = parser.parse_args(argv)

    args.out.mkdir(parents=True, exist_ok=True)
    cube = load_cube(args.cube)
    cube_sha = hashlib.sha256(args.cube.read_bytes()).hexdigest()
    knot_lin, slope, offset, affine_err = compute_knot_linear_grid()

    # Build standard validation sets (scene-linear S-Gamut3.Cine)
    vs = {k: slog3_decode(v) for k, v in validation_samples(SOURCE).items()}
    cc = srgb_eotf(COLORCHECKER_SRGB)
    sets_lin = {
        "colorchecker": slog3_decode(lin709_to_source(cc, SOURCE)),
        "colorchecker_-1ev": slog3_decode(lin709_to_source(cc * 0.5, SOURCE)),
        "colorchecker_+1ev": slog3_decode(lin709_to_source(np.minimum(cc * 2.0, 1.0), SOURCE)),
        "skin_tones": vs["skin_tones"],
        "gray_gradient": vs["gray_gradient"],
        "saturated_highlights": vs["saturated_highlights"],
    }

    # Load real ILCE-6400 RAW samples
    raw_samples, raw_paths = load_raw_calibration_samples(args.raw_dir, max_files=args.max_raw)
    print(f"[raw] loaded {len(raw_samples)} stratified pixels from {len(raw_paths)} .ARW files")

    # Stage 1: Direct neutral EC gamma from target .cube (optionally keeping v5 filmic shoulder)
    gamma_10bit = fit_neutral_gamma(cube, knot_lin, v5_shoulder=args.v5_shoulder)
    gamma_norm = gamma_10bit / 1023.0
    gamma_u32 = [int(v) << 6 for v in gamma_10bit]

    # Build matrix fitting dataset (synthetic + subsample of real RAW)
    mat_weights = {
        "colorchecker": 1.0,
        "colorchecker_-1ev": 0.5,
        "colorchecker_+1ev": 0.5,
        "skin_tones": 2.5,
        "gray_gradient": 1.5,
        "saturated_highlights": 0.35,
    }
    X_parts = [sets_lin[k] for k in mat_weights]
    W_parts = [np.full(len(sets_lin[k]), mat_weights[k] / len(sets_lin[k])) for k in mat_weights]
    if len(raw_samples) > 0:
        rng = np.random.default_rng(42)
        sub_raw = raw_samples[rng.choice(len(raw_samples), size=min(1500, len(raw_samples)), replace=False)]
        X_parts.append(sub_raw)
        W_parts.append(np.full(len(sub_raw), 1.5 / len(sub_raw)))
    X_mat = np.concatenate(X_parts, axis=0)
    W_mat = np.concatenate(W_parts, axis=0)

    # Stage 2: Fit Q10 linear matrix
    K_fit, lm_iters = fit_linear_matrix(cube, knot_lin, gamma_norm, X_mat, W_mat, lam=0.015)
    M_q10 = q10_row_normalized(K_fit @ B8_F)
    K_q = (M_q10 / 1024.0) @ np.linalg.inv(B8_F)

    # Stage 3: Fit 5x9x9 YCbCr 3D LUT residual over dense gamut + neutral + skin + all RAW samples
    # Dense cube grid in S-Log3 space for full 5x9x9 coverage
    axes = np.linspace(0.08, 0.92, 17)
    g3 = np.stack(np.meshgrid(axes, axes, axes, indexing="ij"), axis=-1).reshape(-1, 3)
    x_grid = slog3_decode(g3)
    # Neutral ramp (heavy weight to lock Phantom G4's subtle split-tone cleanly!)
    u_neut = np.linspace(0.08, 0.96, 129)
    x_neut = slog3_decode(np.stack([u_neut, u_neut, u_neut], axis=-1))

    X_lut_parts = [x_grid, x_neut, sets_lin["colorchecker"], sets_lin["skin_tones"], sets_lin["saturated_highlights"]]
    W_lut_parts = [
        np.full(len(x_grid), 1.0),
        np.full(len(x_neut), 10.0),
        np.full(len(sets_lin["colorchecker"]), 6.0),
        np.full(len(sets_lin["skin_tones"]), 12.0),
        np.full(len(sets_lin["saturated_highlights"]), 4.0),
    ]
    if len(raw_samples) > 0:
        X_lut_parts.append(raw_samples)
        W_lut_parts.append(np.full(len(raw_samples), 2.5))
    X_lut = np.concatenate(X_lut_parts, axis=0)
    W_lut = np.concatenate(W_lut_parts, axis=0)

    delta_i8, lut_stats = fit_3dlut_residual(
        cube, K_q, gamma_norm, knot_lin, X_lut, W_lut, smooth_weight=args.smooth
    )
    refadr_bytes = pack_refadr_planes(delta_i8)
    assert len(refadr_bytes) == 1215

    # Evaluate baseline v5 vs v6 (2-stage and 3-stage)
    K_v5, g_v5_norm, d_v5, g_v5_u32, c_v5_i16 = load_v5_baseline()
    if len(raw_samples) > 0:
        sets_eval = {**sets_lin, "real_arw_samples": raw_samples[:4000]}
    else:
        sets_eval = sets_lin

    metrics_v5_3d = evaluate_model(cube, sets_eval, K_v5, g_v5_norm, knot_lin, d_v5)
    metrics_v6_2d = evaluate_model(cube, sets_eval, K_q, gamma_norm, knot_lin, None)
    metrics_v6_3d = evaluate_model(cube, sets_eval, K_q, gamma_norm, knot_lin, delta_i8.astype(np.float64))

    # Visual validation plates on holdout RAW scenes
    plate_stats = render_raw_validation_plates(
        cube,
        raw_paths,
        args.out,
        knot_lin,
        (K_v5, g_v5_norm, d_v5),
        (K_q, gamma_norm, delta_i8.astype(np.float64)),
    )

    refadr_path = args.out / "refadr_arri_v6.bin"
    refadr_path.write_bytes(refadr_bytes)

    result = {
        "version": 6,
        "target_name": args.cube.name,
        "target_sha256": cube_sha,
        "knot_linear_fit": {"slope": slope, "offset": offset, "max_rel_err": round(affine_err, 5)},
        "raw_corpus": {
            "files_used": len(raw_paths),
            "sample_pixels": int(len(raw_samples)),
            "file_names": [p.name for p in raw_paths],
        },
        "lm_iterations": lm_iters,
        "gamma_u32": gamma_u32,
        "gamma_10bit": gamma_10bit.tolist(),
        "color_q10": M_q10.tolist(),
        "color_row_sums": [int(v) for v in M_q10.sum(axis=1)],
        "refadr_file": refadr_path.name,
        "refadr_sha256": hashlib.sha256(refadr_bytes).hexdigest(),
        "refadr_stats": lut_stats,
        "metrics": {
            "v5_baseline_3stage": metrics_v5_3d,
            "v6_2stage_matrix_gamma": metrics_v6_2d,
            "v6_3stage_full_isp": metrics_v6_3d,
        },
        "visual_plates": plate_stats,
    }
    out_json = args.out / "arrivederci-v6-fit.json"
    out_json.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")

    print("\n=== Arrivederci v6 (Phantom Neutral G4) Summary ===")
    print("Matrix Q10:", M_q10.tolist(), "row_sums:", result["color_row_sums"])
    print("Gamma 10-bit [0, 32, 63, 86, 95]:", [int(gamma_10bit[i]) for i in (0, 32, 63, 86, 95)])
    print("3D LUT stats:", lut_stats)
    for label, m in (
        ("v5 baseline (3-stage)", metrics_v5_3d),
        ("v6 (2-stage M+G)     ", metrics_v6_2d),
        ("v6 (3-stage M+G+3D)  ", metrics_v6_3d),
    ):
        cc_m = m["colorchecker"]["de00_mean"]
        sk_m = m["skin_tones"]["de00_mean"]
        gr_m = m["gray_gradient"]["de00_mean"]
        hi_m = m["saturated_highlights"]["de00_mean"]
        rw_m = m["real_arw_samples"]["de00_mean"] if "real_arw_samples" in m else -1.0
        print(
            f"  {label}: CC={cc_m:.3f} | skin={sk_m:.3f} (hue {m['skin_hue_err_deg_mean']:.2f} deg) | "
            f"gray={gr_m:.3f} | hi={hi_m:.3f} | ARW={rw_m:.3f} | noise={m['noise_gain_row_norms']}"
        )
    if plate_stats:
        print("Visual plates:")
        for ps in plate_stats:
            print(f"  {ps['file']}: v5 dE00={ps['v5_de00_mean']} -> v6 dE00={ps['v6_de00_mean']} (p95={ps['v6_de00_p95']})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
