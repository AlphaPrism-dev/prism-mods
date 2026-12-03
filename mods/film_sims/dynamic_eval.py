"""Layers 1-2 dynamic scene-referred evaluation for compiled `.bzlook` presets.

Every check and report block is tagged with explicit provenance so model
self-consistency is never confused with Fujifilm LUT ground truth or physical
camera captures:

- ``lut-ground-truth``: end-to-end comparison against official 65^3 Fujifilm
  ``.cube`` LUTs (requires user-downloaded archives in the drop folder).
- ``model-consistency``: internal invariants, continuity ramps, and hardware
  health checks (runs without external LUTs).
- ``real-camera-capture``: reserved for Layer 4 ``.ARW`` + ``.JPG`` pairs.

Reuses existing ISP, color, bridge, and look-lint modules instead of duplicating
math.  Incorporates PR #865's Sony S-Log3 Movie EC record-31 ceiling insight:
stock ``STOCK_CODES`` flattens at 10-bit code ``803`` (``+4.94 EV`` above 18%
grey), while ``SLog3Ext`` extends knots ``88..95`` to ``816..882`` (``+5.94 EV``).
"""
from __future__ import annotations

import argparse
import hashlib
import io
import json
import struct
import sys
import zipfile
from dataclasses import dataclass
from datetime import datetime, timezone
from pathlib import Path
from typing import Any, Sequence

import numpy as np

_CONVERTER_ROOT = Path(__file__).resolve().parents[2] / "apps/lut-converter"
if str(_CONVERTER_ROOT) not in sys.path:
    sys.path.insert(0, str(_CONVERTER_ROOT))

from lut_core.aces_fuji import FUJI_SPACES, gamut_matrix  # noqa: E402
from lut_core.color import (  # noqa: E402
    COLORCHECKER_SRGB,
    delta_e00,
    display_rgb_to_lab,
    lin709_to_gamut_matrix,
    lin709_to_source,
    slog3_decode,
    slog3_encode,
    srgb_eotf,
)
from lut_core.cube import Cube  # noqa: E402
from lut_core.model import Preset, apply_preset, apply_ycc, simulate_8bit, ycc_to_rgb  # noqa: E402
from lut_core.movie_gamma import POSITIONS, STOCK_CODES, movie_profile  # noqa: E402
from lut_profiles.a6400 import a6400_profile  # noqa: E402

from mods.film_sims import look_lint  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
PRESETS_DIR = ROOT / "mods/film_sims/presets"

# Explicit provenance tags (never conflate model self-consistency with ground truth).
PROVENANCE_LUT_GROUND_TRUTH = "lut-ground-truth"
PROVENANCE_MODEL_CONSISTENCY = "model-consistency"
PROVENANCE_REAL_CAMERA_CAPTURE = "real-camera-capture"
SCHEMA = "fuji-dynamic-eval/v1"

# PR #865: Sony ILCE-6400 S-Log3 Movie EC record-31 ceiling (knot 87 @ 4096 -> code 803)
# vs SLog3Ext knots 88..95 -> (816, 828, 839, 849, 858, 867, 874, 882).
SLOG3_STOCK_CEILING_CODE = 803
SLOG3_STOCK_CEILING_NORM = SLOG3_STOCK_CEILING_CODE / 1023.0
SLOG3_STOCK_CEILING_LINEAR = float(slog3_decode(SLOG3_STOCK_CEILING_NORM))
SLOG3_STOCK_CEILING_EV = float(np.log2(SLOG3_STOCK_CEILING_LINEAR / 0.18))
SLOG3_EXT_KNOTS_88_95 = (816, 828, 839, 849, 858, 867, 874, 882)
SLOG3_EXT_STOCK_CODES = tuple(STOCK_CODES[:88]) + SLOG3_EXT_KNOTS_88_95
SLOG3_EXT_CEILING_CODE = SLOG3_EXT_KNOTS_88_95[-1]
SLOG3_EXT_CEILING_NORM = SLOG3_EXT_CEILING_CODE / 1023.0
SLOG3_EXT_CEILING_LINEAR = float(slog3_decode(SLOG3_EXT_CEILING_NORM))
SLOG3_EXT_CEILING_EV = float(np.log2(SLOG3_EXT_CEILING_LINEAR / 0.18))

# Calibrated ILCE-6400 Creative Style Standard FC curve (apps/isp-studio/crates/bionz-core/src/integer.rs:180-187).
STILL_STANDARD_FC: tuple[int, ...] = (
    0, 84, 173, 241, 301, 357, 409, 449, 485, 518, 550, 578, 606, 634, 658, 682,
    702, 718, 734, 750, 766, 778, 790, 802, 810, 822, 830, 842, 850, 859, 867, 875,
    883, 891, 899, 903, 907, 915, 919, 923, 927, 931, 931, 939, 943, 947, 947, 951,
    955, 959, 963, 963, 967, 967, 967, 971, 971, 971, 975, 975, 979, 979, 983, 983,
    983, 987, 987, 987, 991, 991, 991, 991, 995, 995, 995, 995, 995, 995, 995, 995,
    999, 999, 999, 999, 1003, 1003, 1003, 1003, 1003, 1007, 1007, 1007, 1011, 1011, 1011, 1023,
)
# Anchors 18% linear grey (0.18 / 2.2690 = 0.07933) to STILL_STANDARD_FC = 0.458 (Official PROVIA at 0 EV).
STILL_STANDARD_WHITE_SCALE = 2.2690

# Map shipped Fujifilm preset slugs to official simulation tokens (None = no official cube).
PRESET_TO_OFFICIAL_TOKEN: tuple[tuple[str, str | None], ...] = (
    ("acros", "acros"),
    ("astia", "astia"),
    ("classic-chrome", "classic-chrome"),
    ("classic-neg", "classic-neg"),
    ("eterna", "eterna"),
    ("eterna-bleach-bypass", "eterna-bb"),
    ("nostalgic-neg", None),
    ("pro-negative", "pro-neg"),
    ("reala-ace", "reala-ace"),
    ("velvia", "velvia"),
)

# Per-profile regression budgets (pinned from verified measurements + tight headroom).
# Observed baseline: dynamic-20261201T194729Z.json (GFX ETERNA 55 F-Log2 65grid).
DYNAMIC_REGRESSION_BUDGETS: dict[str, dict[str, float | int]] = {
    "acros": {"photo_0ev_de00_max": 3.4, "photo_2ev_de00_max": 4.0, "photo_skin_max_dh_max": 1.0, "movie_0ev_de00_max": 1.0},
    "astia": {"photo_0ev_de00_max": 3.6, "photo_2ev_de00_max": 6.2, "photo_skin_max_dh_max": 20.0, "movie_0ev_de00_max": 1.7},
    "classic-chrome": {"photo_0ev_de00_max": 3.7, "photo_2ev_de00_max": 5.5, "photo_skin_max_dh_max": 13.0, "movie_0ev_de00_max": 1.8},
    "classic-neg": {"photo_0ev_de00_max": 3.5, "photo_2ev_de00_max": 5.2, "photo_skin_max_dh_max": 15.0, "movie_0ev_de00_max": 3.5},
    "eterna": {"photo_0ev_de00_max": 3.6, "photo_2ev_de00_max": 5.6, "photo_skin_max_dh_max": 20.0, "movie_0ev_de00_max": 1.8},
    "eterna-bleach-bypass": {"photo_0ev_de00_max": 3.0, "photo_2ev_de00_max": 4.1, "photo_skin_max_dh_max": 23.0, "movie_0ev_de00_max": 3.6},
    "pro-negative": {"photo_0ev_de00_max": 3.5, "photo_2ev_de00_max": 5.8, "photo_skin_max_dh_max": 18.5, "movie_0ev_de00_max": 1.5},
    "reala-ace": {"photo_0ev_de00_max": 3.5, "photo_2ev_de00_max": 5.8, "photo_skin_max_dh_max": 21.5, "movie_0ev_de00_max": 2.0},
    "velvia": {"photo_0ev_de00_max": 3.7, "photo_2ev_de00_max": 5.3, "photo_skin_max_dh_max": 19.5, "movie_0ev_de00_max": 1.8},
}


# ---------------------------------------------------------------------------
# Layer 1: Shared Linear-Scene Probe Suite
# ---------------------------------------------------------------------------

def _normalize_wb_gains(r: float, g: float, b: float) -> np.ndarray:
    """Normalize RGB WB gains so Rec.709 neutral luminance stays 1.0."""
    lum = 0.2126 * r + 0.7152 * g + 0.0722 * b
    return np.array([r / lum, g / lum, b / lum], dtype=np.float64)


WB_ILLUMINANTS: dict[str, np.ndarray] = {
    "3200K": _normalize_wb_gains(1.38, 1.00, 0.62),
    "5500K": _normalize_wb_gains(1.00, 1.00, 1.00),
    "7500K": _normalize_wb_gains(0.84, 1.00, 1.24),
    "tint_green": _normalize_wb_gains(0.92, 1.08, 0.92),
    "tint_magenta": _normalize_wb_gains(1.08, 0.92, 1.08),
}


def build_probe_banks() -> dict[str, Any]:
    """Build the 4 deterministic linear-light probe banks for Layers 1-3."""
    cc_lin = srgb_eotf(COLORCHECKER_SRGB)
    skin_base = np.array(
        [
            [0.17, 0.085, 0.056],
            [0.33, 0.18, 0.12],
            [0.49, 0.32, 0.23],
            [0.077, 0.037, 0.025],
            [0.63, 0.38, 0.28],
        ],
        dtype=np.float64,
    )
    neutral_18 = np.array([[0.18, 0.18, 0.18]], dtype=np.float64)

    # 1. Exposure sweep: -2..+3 EV
    exposure_sweep: dict[int, dict[str, np.ndarray]] = {}
    for ev in (-2, -1, 0, 1, 2, 3):
        gain = 2.0 ** ev
        exposure_sweep[ev] = {
            "colorchecker": cc_lin * gain,
            "skin": skin_base * gain,
            "neutral_18": neutral_18 * gain,
        }

    # 2. Highlight shoulder & chroma roll-off (split at PR #865 +4.94 EV S-Log3 ceiling)
    ramp_vals = np.geomspace(0.18, 16.0, 64)
    neutral_ramp = np.repeat(ramp_vals[:, None], 3, axis=1)
    hues = np.array(
        [
            [1.0, 0.04, 0.01],
            [1.0, 0.60, 0.02],
            [0.03, 1.0, 0.02],
            [0.01, 0.80, 1.0],
            [0.02, 0.05, 1.0],
            [1.0, 0.02, 0.53],
        ],
        dtype=np.float64,
    )
    sat_scales = np.geomspace(1.1, 15.0, 12)
    sat_highlights = (hues[:, None, :] * sat_scales[None, :, None]).reshape(-1, 3)

    highlight_shoulder = {
        "neutral_ramp": neutral_ramp,
        "neutral_in_slog3_headroom": ramp_vals <= SLOG3_STOCK_CEILING_LINEAR,
        "neutral_above_slog3_ceiling": ramp_vals > SLOG3_STOCK_CEILING_LINEAR,
        "saturated_highlights": sat_highlights,
        "sat_in_slog3_headroom": sat_highlights.max(axis=-1) <= SLOG3_STOCK_CEILING_LINEAR,
        "sat_above_slog3_ceiling": sat_highlights.max(axis=-1) > SLOG3_STOCK_CEILING_LINEAR,
    }

    # 3. WB / illuminant & wide-gamut sweep
    wb_sweeps = {}
    for label, gains in WB_ILLUMINANTS.items():
        wb_sweeps[label] = {
            "colorchecker": cc_lin * gains,
            "skin": skin_base * gains,
        }

    wide_base = np.array(
        [
            [0.35, 0.01, 0.01],
            [0.01, 0.35, 0.01],
            [0.01, 0.01, 0.35],
            [0.35, 0.30, 0.01],
            [0.01, 0.35, 0.30],
            [0.35, 0.01, 0.30],
            [0.45, 0.04, 0.02],
            [0.02, 0.45, 0.04],
            [0.02, 0.04, 0.45],
            [0.45, 0.35, 0.03],
            [0.03, 0.45, 0.35],
            [0.45, 0.03, 0.35],
        ],
        dtype=np.float64,
    )
    wb_and_wide_gamut = {
        "wb": wb_sweeps,
        "rec2020_out_of_709": wide_base.copy(),
        "fgamutc_out_of_709": wide_base.copy(),
    }

    # 4. Continuity ramps: 512-step neutral luma + 360-deg OKLCh hue rings at 3 luminances
    neutral_512 = np.repeat(np.linspace(0.0, 1.0, 512)[:, None], 3, axis=1)
    neutral_scene_512 = np.repeat(np.linspace(0.0, SLOG3_STOCK_CEILING_LINEAR, 512)[:, None], 3, axis=1)
    hue_angles = np.linspace(0.0, 360.0, 360, endpoint=False)
    hue_rings: dict[str, np.ndarray] = {}
    for tag, lum_ok in (("low", 0.35), ("mid", 0.65), ("high", 0.85)):
        ring = np.empty((360, 3), dtype=np.float64)
        for idx, deg in enumerate(hue_angles):
            srgb = look_lint.oklab_to_srgb(look_lint.lch_to_lab((lum_ok, 0.10, float(deg))))
            ring[idx] = srgb_eotf(np.asarray(srgb, dtype=np.float64))
        hue_rings[tag] = ring

    continuity_ramps = {
        "neutral_512": neutral_512,
        "neutral_scene_512": neutral_scene_512,
        "hue_rings": hue_rings,
    }

    return {
        "exposure_sweep": exposure_sweep,
        "highlight_shoulder": highlight_shoulder,
        "wb_and_wide_gamut": wb_and_wide_gamut,
        "continuity_ramps": continuity_ramps,
    }


# ---------------------------------------------------------------------------
# Shared Metrics, Skin Guardrail, Continuity
# ---------------------------------------------------------------------------

def _scalar_stats(arr: np.ndarray, *, abs_mode: bool = False) -> dict[str, Any]:
    a = np.asarray(arr, dtype=np.float64).ravel()
    if a.size == 0:
        return {"count": 0, "mean": 0.0, "p95": 0.0, "max": 0.0}
    mag = np.abs(a) if abs_mode else a
    out: dict[str, Any] = {
        "count": int(a.size),
        "mean": float(a.mean()),
        "p95": float(np.percentile(mag, 95)),
        "max": float(mag.max()),
    }
    if abs_mode:
        out["abs_mean"] = float(mag.mean())
    return out


def score_rgb_pair(ref_rgb: np.ndarray, test_rgb: np.ndarray, output_space: str = "srgb") -> dict[str, Any]:
    """Compute CIEDE2000 split into dL*, dC*, dh* plus RGB MAE/RMSE%."""
    ref = np.clip(np.asarray(ref_rgb, dtype=np.float64), 0.0, 1.0)
    test = np.clip(np.asarray(test_rgb, dtype=np.float64), 0.0, 1.0)
    lab_ref = display_rgb_to_lab(ref, output_space)
    lab_test = display_rgb_to_lab(test, output_space)

    de = delta_e00(lab_ref, lab_test)
    dl = lab_test[..., 0] - lab_ref[..., 0]
    c_ref = np.hypot(lab_ref[..., 1], lab_ref[..., 2])
    c_test = np.hypot(lab_test[..., 1], lab_test[..., 2])
    dc = c_test - c_ref

    chroma_mask = np.minimum(c_ref, c_test) > 1.0
    h_ref = np.degrees(np.arctan2(lab_ref[..., 2], lab_ref[..., 1])) % 360.0
    h_test = np.degrees(np.arctan2(lab_test[..., 2], lab_test[..., 1])) % 360.0
    dh_signed = ((h_test - h_ref + 180.0) % 360.0) - 180.0
    dh_valid = dh_signed[chroma_mask]

    diff = test - ref
    mae_pct = float(np.mean(np.abs(diff)) * 100.0)
    rmse_pct = float(np.sqrt(np.mean(diff * diff)) * 100.0)

    return {
        "de00": _scalar_stats(de),
        "delta_L": _scalar_stats(dl, abs_mode=True),
        "delta_C": _scalar_stats(dc, abs_mode=True),
        "delta_h_deg": _scalar_stats(dh_valid, abs_mode=True),
        "rgb_mae_pct": mae_pct,
        "rgb_rmse_pct": rmse_pct,
    }


def score_skin_guardrail(
    skin_ev_pairs: dict[int, tuple[np.ndarray, np.ndarray]],
    skin_wb_pairs: dict[str, tuple[np.ndarray, np.ndarray]],
    output_space: str = "srgb",
) -> dict[str, Any]:
    """Skin-tone guardrail across -1..+2 EV and 3200K..7500K."""
    per_ev: dict[str, Any] = {}
    all_ref: list[np.ndarray] = []
    all_test: list[np.ndarray] = []
    for ev in (-1, 0, 1, 2):
        if ev not in skin_ev_pairs:
            continue
        ref, test = skin_ev_pairs[ev]
        per_ev[f"{ev:+d}EV"] = score_rgb_pair(ref, test, output_space)
        all_ref.append(ref)
        all_test.append(test)

    per_wb: dict[str, Any] = {}
    for wb_key in ("3200K", "5500K", "7500K"):
        if wb_key not in skin_wb_pairs:
            continue
        ref, test = skin_wb_pairs[wb_key]
        per_wb[wb_key] = score_rgb_pair(ref, test, output_space)
        all_ref.append(ref)
        all_test.append(test)

    if not all_ref:
        return {"max_abs_dh_deg": 0.0, "p95_de00": 0.0, "mean_de00": 0.0, "per_ev": {}, "per_wb": {}}

    combined = score_rgb_pair(np.concatenate(all_ref, axis=0), np.concatenate(all_test, axis=0), output_space)
    return {
        "max_abs_dh_deg": combined["delta_h_deg"]["max"],
        "p95_de00": combined["de00"]["p95"],
        "mean_de00": combined["de00"]["mean"],
        "per_ev": per_ev,
        "per_wb": per_wb,
    }


def score_continuity(
    neutral_rgb: np.ndarray,
    hue_ring_rgbs: dict[str, np.ndarray],
    output_space: str = "srgb",
) -> dict[str, Any]:
    """Measure neutral-ramp monotonicity/banding and 360-deg hue-ring smoothness."""
    neutral = np.clip(np.asarray(neutral_rgb, dtype=np.float64), 0.0, 1.0)
    lab_n = display_rgb_to_lab(neutral, output_space)
    l_star = lab_n[:, 0]
    c_star = np.hypot(lab_n[:, 1], lab_n[:, 2])
    inversions = int(np.count_nonzero(np.diff(l_star) < -1e-4))
    step_de = delta_e00(lab_n[:-1], lab_n[1:])
    y8 = np.rint(np.clip(0.2126 * neutral[:, 0] + 0.7152 * neutral[:, 1] + 0.0722 * neutral[:, 2], 0.0, 1.0) * 255.0).astype(int)

    rings_out: dict[str, Any] = {}
    for tag, rgb in hue_ring_rgbs.items():
        lab_r = display_rgb_to_lab(np.clip(rgb, 0.0, 1.0), output_space)
        lab_next = np.roll(lab_r, -1, axis=0)
        r_de = delta_e00(lab_r, lab_next)
        h = np.degrees(np.arctan2(lab_r[:, 2], lab_r[:, 1])) % 360.0
        h_next = np.roll(h, -1, axis=0)
        dh = np.abs(((h_next - h + 180.0) % 360.0) - 180.0)
        rings_out[tag] = {
            "max_step_de00": float(r_de.max()),
            "p95_step_de00": float(np.percentile(r_de, 95)),
            "max_step_dh_deg": float(dh.max()),
        }

    return {
        "provenance": PROVENANCE_MODEL_CONSISTENCY,
        "neutral_512": {
            "luma_inversions": inversions,
            "max_step_de00": float(step_de.max()),
            "p95_step_de00": float(np.percentile(step_de, 95)),
            "max_neutral_chroma": float(c_star.max()),
            "mean_neutral_chroma": float(c_star.mean()),
            "distinct_8bit_luma": int(np.unique(y8).size),
        },
        "hue_rings": rings_out,
    }


# ---------------------------------------------------------------------------
# .bzlook Binary Loader & Hardware Health
# ---------------------------------------------------------------------------

@dataclass(frozen=True)
class CompiledTable:
    target: str
    mode: str
    version: int
    flags: int
    lut_level: int
    ec: np.ndarray          # uint32 [96]
    fc: np.ndarray          # uint16 [96]
    a0: np.ndarray          # int16 [3, 3]
    a1: np.ndarray          # int16 [3, 3]
    b2: np.ndarray          # int16 [3, 3]
    refadr: np.ndarray      # int8 [5, 9, 9, 3]
    stock_ec: np.ndarray    # uint32 [96]
    stock_fc: np.ndarray    # uint16 [96]
    stock_a0: np.ndarray    # int16 [3, 3]
    stock_a1: np.ndarray    # int16 [3, 3]
    stock_b2: np.ndarray    # int16 [3, 3]
    ec_exponents: tuple[int, ...] | None
    fit_report: dict[str, Any] | None


@dataclass(frozen=True)
class BzlookTables:
    slug: str
    path: Path
    name: str
    waivers: tuple[str, ...]
    recipe: dict[str, Any]
    photo: CompiledTable | None
    movie: CompiledTable | None


def _decode_bzlk(blob: bytes, target: str, mode: str, fit_report: dict[str, Any] | None) -> CompiledTable:
    import zlib

    if len(blob) < 2555 or blob[:4] != look_lint.BZLK_MAGIC:
        raise ValueError(f"{target} {mode}: not a valid BZLK table")
    crc_stored = int.from_bytes(blob[-4:], "little")
    crc_calc = zlib.crc32(blob[:-4]) & 0xFFFFFFFF
    if crc_stored != crc_calc:
        raise ValueError(f"{target} {mode}: BZLK CRC mismatch ({crc_stored:#x} != {crc_calc:#x})")

    ver = int.from_bytes(blob[4:6], "little")
    flags = int.from_bytes(blob[70:74], "little")
    lut_level = int.from_bytes(blob[74:76], "little")
    off = 76
    ec = np.array(struct.unpack_from("<96I", blob, off), dtype=np.uint32); off += 384
    fc = np.array(struct.unpack_from("<96H", blob, off), dtype=np.uint16); off += 192
    a0 = np.array(struct.unpack_from("<9h", blob, off), dtype=np.int16).reshape(3, 3); off += 18
    a1 = np.array(struct.unpack_from("<9h", blob, off), dtype=np.int16).reshape(3, 3); off += 18
    b2 = np.array(struct.unpack_from("<9h", blob, off), dtype=np.int16).reshape(3, 3); off += 18
    refadr = np.frombuffer(blob[off : off + 1215], dtype=np.int8).reshape(3, 5, 9, 9).transpose(1, 2, 3, 0).copy()
    off += 1215
    stock_ec = np.array(struct.unpack_from("<96I", blob, off), dtype=np.uint32); off += 384
    stock_fc = np.array(struct.unpack_from("<96H", blob, off), dtype=np.uint16); off += 192
    stock_a0 = np.array(struct.unpack_from("<9h", blob, off), dtype=np.int16).reshape(3, 3); off += 18
    stock_a1 = np.array(struct.unpack_from("<9h", blob, off), dtype=np.int16).reshape(3, 3); off += 18
    stock_b2 = np.array(struct.unpack_from("<9h", blob, off), dtype=np.int16).reshape(3, 3); off += 18

    ec_exponents = None
    if ver >= 2 and blob[off : off + 4] == look_lint.BZX2_MAGIC:
        mask = int.from_bytes(blob[off + 4 : off + 8], "little")
        cursor = off + 8
        if mask & look_lint.EXT_BASE:
            cursor += 18
        if mask & look_lint.EXT_STOCK_BASE:
            cursor += 18
        if mask & look_lint.EXT_EC_EXP:
            ec_exponents = tuple(blob[cursor : cursor + 9])

    return CompiledTable(
        target=target,
        mode=mode,
        version=ver,
        flags=flags,
        lut_level=lut_level,
        ec=ec,
        fc=fc,
        a0=a0,
        a1=a1,
        b2=b2,
        refadr=refadr,
        stock_ec=stock_ec,
        stock_fc=stock_fc,
        stock_a0=stock_a0,
        stock_a1=stock_a1,
        stock_b2=stock_b2,
        ec_exponents=ec_exponents,
        fit_report=fit_report,
    )


def load_bzlook_tables(path: Path, target: str = "a6400") -> BzlookTables:
    """Load a `.bzlook` container and verify CRC + decoded photo/movie tables."""
    import tomllib

    path = Path(path)
    data = path.read_bytes()
    with zipfile.ZipFile(io.BytesIO(data)) as zf:
        names = set(zf.namelist())
        meta = tomllib.loads(zf.read("look.toml").decode("utf-8"))
        recipe = tomllib.loads(zf.read("intent/recipe.toml").decode("utf-8")) if "intent/recipe.toml" in names else {}

        def read_table(mode: str) -> CompiledTable | None:
            suffix = "_movie" if mode == "movie" else ""
            bname = f"compiled/{target}{suffix}.bin"
            if bname not in names:
                return None
            jname = f"compiled/{target}{suffix}.json"
            fit_rep = json.loads(zf.read(jname).decode("utf-8")) if jname in names else None
            return _decode_bzlk(zf.read(bname), target, mode, fit_rep)

        return BzlookTables(
            slug=path.stem,
            path=path,
            name=str(meta.get("name", path.stem)),
            waivers=look_lint.parse_waivers_from_meta(meta),
            recipe=recipe,
            photo=read_table("photo"),
            movie=read_table("movie"),
        )


def _relative_q10_matrix(sim: np.ndarray, stock: np.ndarray) -> np.ndarray:
    """Mirror `bionz-preset::relative_q10_matrix` (row-sum-1024 Q10 int16)."""
    ms = np.asarray(sim, dtype=np.float64) / 1024.0
    mk = np.asarray(stock, dtype=np.float64) / 1024.0
    rel = ms @ np.linalg.inv(mk)
    out = np.rint(rel * 1024.0).astype(np.int16)
    for r in range(3):
        out[r, r] -= int(out[r].sum()) - 1024
    return out


def _compose_relative_fc(base_10bit: np.ndarray, sim_fc: np.ndarray, stock_fc: np.ndarray) -> np.ndarray:
    """Mirror `bionz-preset::compose_relative_fc` (monotone 10-bit curve)."""
    x = np.clip(np.asarray(base_10bit, dtype=np.float64), 0.0, 1023.0)
    y = np.interp(x, np.asarray(stock_fc, dtype=np.float64), np.asarray(sim_fc, dtype=np.float64))
    out = np.clip(np.rint(y), 0.0, 1023.0).astype(np.int64)
    return np.maximum.accumulate(out)


def _compiled_to_preset(table: CompiledTable) -> tuple[Preset, Any]:
    """Convert a compiled Photo or Movie table into `(Preset, Profile)` for `lut_core.model`."""
    if table.mode == "movie":
        ec_10bit = np.right_shift(table.ec, 6).astype(np.uint16)
        return Preset(gamma=ec_10bit, matrix=table.a0.astype(np.int16), delta=table.refadr), movie_profile(a6400_profile)
    # Photo: map stock_fc -> fc onto a uniform 12-bit ramp for display-domain evaluation.
    ramp_10 = np.linspace(0.0, 1023.0, 96, dtype=np.float64)
    rel_fc_10 = _compose_relative_fc(ramp_10, table.fc, table.stock_fc)
    rel_fc_12 = np.rint(rel_fc_10 * 4095.0 / 1023.0).astype(np.uint16)
    rel_m = _relative_q10_matrix(table.a0, table.stock_a0)
    return Preset(gamma=rel_fc_12, matrix=rel_m, delta=table.refadr), a6400_profile


def measure_hardware_health(table: CompiledTable, waivers: Sequence[str]) -> dict[str, Any]:
    """Inspect int8 rail/clamp counts and run look_lint in both 8-bit full and legal ranges."""
    lo, hi = a6400_profile.delta_range
    at_rail = int(np.count_nonzero(((table.refadr == lo) | (table.refadr == hi)).any(axis=-1)))
    clamped = None
    if table.fit_report and "clamped_nodes" in table.fit_report:
        clamped = int(table.fit_report["clamped_nodes"])

    preset, render_profile = _compiled_to_preset(table)
    base_preset = look_lint.identity_preset(render_profile)
    pixels = np.asarray(look_lint.chart(), dtype=np.float64)

    def _lint_range(video_range: str) -> dict[str, Any]:
        if table.mode == "movie":
            # Movie EC is baked at srgb_encode(knot/8191); feed linear srgb_eotf(pixels) into EC.
            lin = srgb_eotf(pixels)
            knots = np.asarray(POSITIONS, dtype=np.float64) / 8191.0
            ec_out = np.interp(lin, knots, np.right_shift(table.ec, 6).astype(np.float64) / 1023.0)
            id_gamma = np.rint(np.linspace(0.0, 4095.0, 96)).astype(np.uint16)
            m_preset = Preset(gamma=id_gamma, matrix=table.a0.astype(np.int16), delta=table.refadr)
            if video_range == "full":
                base_rgb = pixels
                look_rgb = np.clip(apply_preset(m_preset, a6400_profile, ec_out, "trilinear"), 0.0, 1.0)
            else:
                s = a6400_profile.y_scale
                look_ycc = apply_ycc(m_preset, a6400_profile, ec_out, "trilinear")
                look_ycc[..., 0] = np.clip(look_ycc[..., 0], 0.0, s)
                look_ycc[..., 1:] = np.clip(look_ycc[..., 1:], -0.5 * s, 0.5 * s)
                base_rgb = pixels
                look_rgb = np.clip(ycc_to_rgb(look_ycc, a6400_profile), 0.0, 1.0)
        elif video_range == "full":
            base_rgb = np.clip(apply_preset(base_preset, render_profile, pixels, "trilinear"), 0.0, 1.0)
            look_rgb = np.clip(apply_preset(preset, render_profile, pixels, "trilinear"), 0.0, 1.0)
        else:
            # Legal-range YCbCr bounds without 8-bit stairstepping
            s = render_profile.y_scale
            base_ycc = apply_ycc(base_preset, render_profile, pixels, "trilinear")
            look_ycc = apply_ycc(preset, render_profile, pixels, "trilinear")
            for arr in (base_ycc, look_ycc):
                arr[..., 0] = np.clip(arr[..., 0], 0.0, s)
                arr[..., 1:] = np.clip(arr[..., 1:], -0.5 * s, 0.5 * s)
            base_rgb = np.clip(ycc_to_rgb(base_ycc, render_profile), 0.0, 1.0)
            look_rgb = np.clip(ycc_to_rgb(look_ycc, render_profile), 0.0, 1.0)
        rep = look_lint.lint(
            [tuple(float(v) for v in row) for row in base_rgb],
            [tuple(float(v) for v in row) for row in look_rgb],
            waivers,
        )
        d = rep.as_dict()
        return {
            "verdict": d["verdict"],
            "gates": {r["gate"]: {"status": r["status"], "value": round(float(r["value"]), 5)} for r in d["results"]},
        }

    return {
        "provenance": PROVENANCE_MODEL_CONSISTENCY,
        "lut_level": int(table.lut_level),
        "int8_at_rail_nodes": at_rail,
        "int8_clamped_nodes": clamped,
        "look_lint_full": _lint_range("full"),
        "look_lint_legal": _lint_range("legal"),
    }


# ---------------------------------------------------------------------------
# Layer 2: End-to-End Pipeline Evaluators
# ---------------------------------------------------------------------------

def _to_gamut(linear_rgb: np.ndarray, src_gamut: str, dst_gamut: str) -> np.ndarray:
    arr = np.asarray(linear_rgb, dtype=np.float64)
    if src_gamut == dst_gamut:
        return arr
    if src_gamut == "Rec.709":
        return arr @ lin709_to_gamut_matrix(dst_gamut).T
    if dst_gamut == "Rec.709":
        return arr @ np.linalg.inv(lin709_to_gamut_matrix(src_gamut)).T
    return arr @ gamut_matrix(src_gamut, dst_gamut).T


def eval_official_lut_linear(
    cube: Cube,
    linear_rgb: np.ndarray,
    *,
    src_gamut: str = "Rec.709",
    space_key: str = "flog2-rec2020",
) -> np.ndarray:
    """Reference: linear scene -> F-Log2 -> Official 65^3 Fuji LUT -> display RGB."""
    space = FUJI_SPACES[space_key]
    lin_dst = _to_gamut(linear_rgb, src_gamut, space.gamut)
    encoded = space.encode(lin_dst)
    return np.clip(cube.sample(encoded), 0.0, 1.0)


def eval_photo_bzlook(
    table: CompiledTable,
    linear_rgb: np.ndarray,
    *,
    src_gamut: str = "Rec.709",
    video_range: str = "full",
) -> np.ndarray:
    """Ours (Photo Standard): linear scene -> Sony Standard FC + relative look -> 8-bit."""
    lin_709 = _to_gamut(linear_rgb, src_gamut, "Rec.709")
    u = np.clip(lin_709 / STILL_STANDARD_WHITE_SCALE, 0.0, 1.0)
    rel_fc_10 = _compose_relative_fc(np.asarray(STILL_STANDARD_FC, dtype=np.float64), table.fc, table.stock_fc)
    rel_fc_12 = np.rint(rel_fc_10 * 4095.0 / 1023.0).astype(np.uint16)
    rel_m = _relative_q10_matrix(table.a0, table.stock_a0)
    preset = Preset(gamma=rel_fc_12, matrix=rel_m, delta=table.refadr)
    return simulate_8bit(apply_ycc(preset, a6400_profile, u, "trilinear"), a6400_profile, video_range)


def eval_movie_bzlook(
    table: CompiledTable,
    linear_rgb: np.ndarray,
    *,
    src_gamut: str = "Rec.709",
    video_range: str = "legal",
) -> np.ndarray:
    """Ours (Movie compiled a6400_movie.bin): Record-31 EC knots -> A0 -> 5x9x9 -> 8-bit."""
    lin_709 = np.clip(_to_gamut(linear_rgb, src_gamut, "Rec.709"), 0.0, 1.0)
    knots = np.asarray(POSITIONS, dtype=np.float64) / 8191.0
    ec_codes = np.right_shift(table.ec, 6).astype(np.float64) / 1023.0
    ec_out = np.interp(lin_709, knots, ec_codes)
    # EC stage already ran above; pass identity gamma into apply_ycc for A0 + RefAdr + 8-bit encode.
    id_gamma = np.rint(np.linspace(0.0, 4095.0, 96)).astype(np.uint16)
    preset = Preset(gamma=id_gamma, matrix=table.a0.astype(np.int16), delta=table.refadr)
    return simulate_8bit(apply_ycc(preset, a6400_profile, ec_out, "trilinear"), a6400_profile, video_range)


def eval_movie_slog3_ceiling(
    table: CompiledTable,
    provia_bridged: Cube,
    linear_rgb: np.ndarray,
    *,
    src_gamut: str = "Rec.709",
    use_slog3_ext: bool = False,
    video_range: str = "legal",
) -> np.ndarray:
    """True S-Log3 Movie path incorporating PR #865's code-803 ceiling vs SLog3Ext.

    Encodes ``linear_rgb`` to ``S-Log3 / S-Gamut3.Cine``, quantizes/clamps through
    Sony Record-31 ``STOCK_CODES`` (ceiling code ``803`` = ``+4.94 EV``) or
    ``SLOG3_EXT_STOCK_CODES`` (PR #865 knots ``816..882`` = ``+5.94 EV``),
    renders the ``Official_PROVIA`` S-Log3 base, then applies the compiled
    ``.bzlook`` relative look (tone + matrix + 5x9x9) -> 8-bit.
    """
    lin_cine = _to_gamut(linear_rgb, src_gamut, "S-Gamut3.Cine")
    u_slog3 = np.clip(slog3_encode(np.maximum(lin_cine, -0.01)), 0.0, 1.0)

    # Apply Sony Record-31 EC ceiling: stock flattens at 803/1023 (+4.94 EV); SLog3Ext reaches 882/1023 (+5.94 EV).
    ceiling_norm = SLOG3_EXT_CEILING_NORM if use_slog3_ext else SLOG3_STOCK_CEILING_NORM
    u_capped = np.minimum(u_slog3, ceiling_norm)
    # 10-bit Record-31 quantization
    u_q = np.rint(u_capped * 1023.0) / 1023.0

    base_srgb = np.clip(provia_bridged.sample(u_q), 0.0, 1.0)
    preset, render_profile = _compiled_to_preset(table)
    if table.mode == "movie":
        # Convert compiled Movie table relative to its own stock_a0 / display-curve
        ramp_10 = np.linspace(0.0, 1023.0, 96, dtype=np.float64)
        rel_fc_10 = _compose_relative_fc(ramp_10, table.fc, table.stock_fc)
        rel_fc_12 = np.rint(rel_fc_10 * 4095.0 / 1023.0).astype(np.uint16)
        rel_m = _relative_q10_matrix(table.a0, table.stock_a0)
        preset = Preset(gamma=rel_fc_12, matrix=rel_m, delta=table.refadr)
        render_profile = a6400_profile
    return simulate_8bit(apply_ycc(preset, render_profile, base_srgb, "trilinear"), render_profile, video_range)


# ---------------------------------------------------------------------------
# Per-Preset & All-Preset Evaluation
# ---------------------------------------------------------------------------

def _eval_banks_photo(
    photo_table: CompiledTable,
    official_cube: Cube,
    banks: dict[str, Any],
    space_key: str,
    *,
    continuity: dict[str, Any] | None = None,
) -> dict[str, Any]:
    exp_out: dict[str, Any] = {}
    skin_ev_pairs: dict[int, tuple[np.ndarray, np.ndarray]] = {}
    for ev, slices in banks["exposure_sweep"].items():
        cc_ref = eval_official_lut_linear(official_cube, slices["colorchecker"], space_key=space_key)
        cc_our = eval_photo_bzlook(photo_table, slices["colorchecker"])
        sk_ref = eval_official_lut_linear(official_cube, slices["skin"], space_key=space_key)
        sk_our = eval_photo_bzlook(photo_table, slices["skin"])
        skin_ev_pairs[ev] = (sk_ref, sk_our)
        exp_out[f"{ev:+d}EV"] = {
            "colorchecker": score_rgb_pair(cc_ref, cc_our),
            "skin": score_rgb_pair(sk_ref, sk_our),
        }

    hs = banks["highlight_shoulder"]
    n_ref = eval_official_lut_linear(official_cube, hs["neutral_ramp"], space_key=space_key)
    n_our = eval_photo_bzlook(photo_table, hs["neutral_ramp"])
    s_ref = eval_official_lut_linear(official_cube, hs["saturated_highlights"], space_key=space_key)
    s_our = eval_photo_bzlook(photo_table, hs["saturated_highlights"])

    wb_bank = banks["wb_and_wide_gamut"]
    wb_out: dict[str, Any] = {}
    skin_wb_pairs: dict[str, tuple[np.ndarray, np.ndarray]] = {}
    for label, slices in wb_bank["wb"].items():
        cc_ref = eval_official_lut_linear(official_cube, slices["colorchecker"], space_key=space_key)
        cc_our = eval_photo_bzlook(photo_table, slices["colorchecker"])
        sk_ref = eval_official_lut_linear(official_cube, slices["skin"], space_key=space_key)
        sk_our = eval_photo_bzlook(photo_table, slices["skin"])
        skin_wb_pairs[label] = (sk_ref, sk_our)
        wb_out[label] = score_rgb_pair(cc_ref, cc_our)

    r2020_ref = eval_official_lut_linear(official_cube, wb_bank["rec2020_out_of_709"], src_gamut="Rec.2020", space_key=space_key)
    r2020_our = eval_photo_bzlook(photo_table, wb_bank["rec2020_out_of_709"], src_gamut="Rec.2020")
    fg_ref = eval_official_lut_linear(official_cube, wb_bank["fgamutc_out_of_709"], src_gamut="F-Gamut C", space_key=space_key)
    fg_our = eval_photo_bzlook(photo_table, wb_bank["fgamutc_out_of_709"], src_gamut="F-Gamut C")

    if continuity is None:
        cont_bank = banks["continuity_ramps"]
        continuity = score_continuity(
            eval_photo_bzlook(photo_table, cont_bank["neutral_512"]),
            {tag: eval_photo_bzlook(photo_table, ring) for tag, ring in cont_bank["hue_rings"].items()},
        )

    return {
        "provenance": PROVENANCE_LUT_GROUND_TRUTH,
        "exposure_sweep": exp_out,
        "highlight_shoulder": {
            "neutral_all": score_rgb_pair(n_ref, n_our),
            "neutral_in_slog3_headroom": score_rgb_pair(n_ref[hs["neutral_in_slog3_headroom"]], n_our[hs["neutral_in_slog3_headroom"]]),
            "neutral_above_slog3_ceiling": score_rgb_pair(n_ref[hs["neutral_above_slog3_ceiling"]], n_our[hs["neutral_above_slog3_ceiling"]]),
            "saturated_all": score_rgb_pair(s_ref, s_our),
        },
        "wb_sweep": wb_out,
        "wide_gamut": {
            "rec2020_out_of_709": score_rgb_pair(r2020_ref, r2020_our),
            "fgamutc_out_of_709": score_rgb_pair(fg_ref, fg_our),
        },
        "skin_guardrail": score_skin_guardrail(skin_ev_pairs, skin_wb_pairs),
        "continuity": continuity,
    }


def _eval_banks_movie(
    movie_table: CompiledTable,
    official_cube: Cube,
    provia_bridged: Cube | None,
    banks: dict[str, Any],
    space_key: str,
    *,
    continuity: dict[str, Any] | None = None,
) -> dict[str, Any]:
    exp_direct: dict[str, Any] = {}
    for ev in (-2, -1, 0):
        slices = banks["exposure_sweep"][ev]
        cc_ref = eval_official_lut_linear(official_cube, slices["colorchecker"], space_key=space_key)
        cc_dir = eval_movie_bzlook(movie_table, slices["colorchecker"], video_range="legal")
        exp_direct[f"{ev:+d}EV"] = score_rgb_pair(cc_ref, cc_dir)

    if continuity is None:
        cont_bank = banks["continuity_ramps"]
        continuity = score_continuity(
            eval_movie_bzlook(movie_table, cont_bank["neutral_512"], video_range="legal"),
            {tag: eval_movie_bzlook(movie_table, ring, video_range="legal") for tag, ring in cont_bank["hue_rings"].items()},
        )

    out: dict[str, Any] = {
        "provenance": PROVENANCE_LUT_GROUND_TRUTH,
        "movie_bzlook": {
            "exposure_sweep_0_to_neg2": exp_direct,
            "continuity": continuity,
        },
    }

    if provia_bridged is not None:
        exp_slog3: dict[str, Any] = {}
        skin_ev_pairs: dict[int, tuple[np.ndarray, np.ndarray]] = {}
        for ev, slices in banks["exposure_sweep"].items():
            cc_ref = eval_official_lut_linear(official_cube, slices["colorchecker"], space_key=space_key)
            cc_stk = eval_movie_slog3_ceiling(movie_table, provia_bridged, slices["colorchecker"], use_slog3_ext=False)
            cc_ext = eval_movie_slog3_ceiling(movie_table, provia_bridged, slices["colorchecker"], use_slog3_ext=True)
            sk_ref = eval_official_lut_linear(official_cube, slices["skin"], space_key=space_key)
            sk_stk = eval_movie_slog3_ceiling(movie_table, provia_bridged, slices["skin"], use_slog3_ext=False)
            skin_ev_pairs[ev] = (sk_ref, sk_stk)
            exp_slog3[f"{ev:+d}EV"] = {
                "stock_803": score_rgb_pair(cc_ref, cc_stk),
                "slog3_ext_882": score_rgb_pair(cc_ref, cc_ext),
            }

        hs = banks["highlight_shoulder"]
        n_ref = eval_official_lut_linear(official_cube, hs["neutral_ramp"], space_key=space_key)
        n_stk = eval_movie_slog3_ceiling(movie_table, provia_bridged, hs["neutral_ramp"], use_slog3_ext=False)
        n_ext = eval_movie_slog3_ceiling(movie_table, provia_bridged, hs["neutral_ramp"], use_slog3_ext=True)

        s_ref = eval_official_lut_linear(official_cube, hs["saturated_highlights"], space_key=space_key)
        s_stk = eval_movie_slog3_ceiling(movie_table, provia_bridged, hs["saturated_highlights"], use_slog3_ext=False)
        s_ext = eval_movie_slog3_ceiling(movie_table, provia_bridged, hs["saturated_highlights"], use_slog3_ext=True)

        m_in = hs["neutral_in_slog3_headroom"]
        m_hi = hs["neutral_above_slog3_ceiling"]
        sm_in = hs["sat_in_slog3_headroom"]
        sm_hi = hs["sat_above_slog3_ceiling"]

        wb_bank = banks["wb_and_wide_gamut"]
        skin_wb_pairs: dict[str, tuple[np.ndarray, np.ndarray]] = {}
        wb_slog3: dict[str, Any] = {}
        for label, slices in wb_bank["wb"].items():
            cc_ref = eval_official_lut_linear(official_cube, slices["colorchecker"], space_key=space_key)
            cc_stk = eval_movie_slog3_ceiling(movie_table, provia_bridged, slices["colorchecker"], use_slog3_ext=False)
            sk_ref = eval_official_lut_linear(official_cube, slices["skin"], space_key=space_key)
            sk_stk = eval_movie_slog3_ceiling(movie_table, provia_bridged, slices["skin"], use_slog3_ext=False)
            skin_wb_pairs[label] = (sk_ref, sk_stk)
            wb_slog3[label] = score_rgb_pair(cc_ref, cc_stk)

        out["movie_slog3_ceiling"] = {
            "stock_ceiling_ev": SLOG3_STOCK_CEILING_EV,
            "slog3_ext_ceiling_ev": SLOG3_EXT_CEILING_EV,
            "exposure_sweep": exp_slog3,
            "highlight_shoulder": {
                "neutral_le_494ev_stock": score_rgb_pair(n_ref[m_in], n_stk[m_in]),
                "neutral_gt_494ev_stock_803": score_rgb_pair(n_ref[m_hi], n_stk[m_hi]),
                "neutral_gt_494ev_slog3_ext": score_rgb_pair(n_ref[m_hi], n_ext[m_hi]),
                "sat_le_494ev_stock": score_rgb_pair(s_ref[sm_in], s_stk[sm_in]),
                "sat_gt_494ev_stock_803": score_rgb_pair(s_ref[sm_hi], s_stk[sm_hi]),
                "sat_gt_494ev_slog3_ext": score_rgb_pair(s_ref[sm_hi], s_ext[sm_hi]),
            },
            "wb_sweep": wb_slog3,
            "skin_guardrail": score_skin_guardrail(skin_ev_pairs, skin_wb_pairs),
        }

    return out


def _check_preset_budget(slug: str, entry: dict[str, Any]) -> dict[str, Any]:
    budget = DYNAMIC_REGRESSION_BUDGETS.get(slug)
    if not budget:
        return {"checked": False, "passed": True, "violations": []}
    violations: list[str] = []

    photo = entry.get("photo") or {}
    if photo:
        p0 = (photo.get("exposure_sweep") or {}).get("+0EV", {}).get("colorchecker", {}).get("de00", {}).get("mean")
        if "photo_0ev_de00_max" in budget:
            if p0 is None:
                violations.append("photo +0EV dE00 missing")
            elif p0 > budget["photo_0ev_de00_max"]:
                violations.append(f"photo +0EV dE00 {p0:.3f} > {budget['photo_0ev_de00_max']}")
        p2 = (photo.get("exposure_sweep") or {}).get("+2EV", {}).get("colorchecker", {}).get("de00", {}).get("mean")
        if "photo_2ev_de00_max" in budget:
            if p2 is None:
                violations.append("photo +2EV dE00 missing")
            elif p2 > budget["photo_2ev_de00_max"]:
                violations.append(f"photo +2EV dE00 {p2:.3f} > {budget['photo_2ev_de00_max']}")
        skin_dh = (photo.get("skin_guardrail") or {}).get("max_abs_dh_deg")
        if "photo_skin_max_dh_max" in budget:
            if skin_dh is None:
                violations.append("photo skin max |dh| missing")
            elif skin_dh > budget["photo_skin_max_dh_max"]:
                violations.append(f"photo skin max |dh| {skin_dh:.2f} > {budget['photo_skin_max_dh_max']}")
    elif any(k in budget for k in ("photo_0ev_de00_max", "photo_2ev_de00_max", "photo_skin_max_dh_max")):
        violations.append("photo official LUT evaluation missing")

    movie_sl = (entry.get("movie") or {}).get("movie_slog3_ceiling") or {}
    if movie_sl:
        m0 = (movie_sl.get("exposure_sweep") or {}).get("+0EV", {}).get("stock_803", {}).get("de00", {}).get("mean")
        if "movie_0ev_de00_max" in budget:
            if m0 is None:
                violations.append("movie +0EV dE00 missing")
            elif m0 > budget["movie_0ev_de00_max"]:
                violations.append(f"movie +0EV dE00 {m0:.3f} > {budget['movie_0ev_de00_max']}")
    elif "movie_0ev_de00_max" in budget:
        violations.append("movie S-Log3 official LUT evaluation missing")

    hw = entry.get("hardware_health") or {}
    for dom in ("photo", "movie"):
        dhw = hw.get(dom) or {}
        for rng in ("look_lint_full", "look_lint_legal"):
            verdict = (dhw.get(rng) or {}).get("verdict")
            if verdict == look_lint.FAIL:
                violations.append(f"{dom} {rng} verdict=fail")

    return {"checked": True, "passed": not violations, "violations": violations}


def evaluate_preset_dynamic(
    slug: str,
    *,
    preset_path: Path | None = None,
    official_cube: Cube | None = None,
    official_cube_name: str | None = None,
    provia_bridged: Cube | None = None,
    space_key: str = "flog2-rec2020",
    target: str = "a6400",
    banks: dict[str, Any] | None = None,
) -> dict[str, Any]:
    """Evaluate one compiled `.bzlook` preset across Layers 1-2."""
    path = preset_path or (PRESETS_DIR / f"{slug}.bzlook")
    tables = load_bzlook_tables(path, target=target)
    banks = banks if banks is not None else build_probe_banks()

    hw: dict[str, Any] = {"provenance": PROVENANCE_MODEL_CONSISTENCY}
    if tables.photo is not None:
        hw["photo"] = measure_hardware_health(tables.photo, tables.waivers)
    if tables.movie is not None:
        hw["movie"] = measure_hardware_health(tables.movie, tables.waivers)

    cont_bank = banks["continuity_ramps"]
    self_continuity: dict[str, Any] = {"provenance": PROVENANCE_MODEL_CONSISTENCY}
    if tables.photo is not None:
        self_continuity["photo"] = score_continuity(
            eval_photo_bzlook(tables.photo, cont_bank["neutral_512"]),
            {tag: eval_photo_bzlook(tables.photo, ring) for tag, ring in cont_bank["hue_rings"].items()},
        )
    if tables.movie is not None:
        self_continuity["movie"] = score_continuity(
            eval_movie_bzlook(tables.movie, cont_bank["neutral_512"], video_range="legal"),
            {tag: eval_movie_bzlook(tables.movie, ring, video_range="legal") for tag, ring in cont_bank["hue_rings"].items()},
        )

    entry: dict[str, Any] = {
        "slug": slug,
        "name": tables.name,
        "bzlook_path": str(path),
        "target": target,
        "waivers": list(tables.waivers),
        "official_cube": official_cube_name,
        "hardware_health": hw,
        "self_continuity": self_continuity,
        "photo": None,
        "movie": None,
    }

    if official_cube is not None and tables.photo is not None:
        entry["photo"] = _eval_banks_photo(
            tables.photo, official_cube, banks, space_key, continuity=self_continuity.get("photo")
        )
    if official_cube is not None and tables.movie is not None:
        entry["movie"] = _eval_banks_movie(
            tables.movie, official_cube, provia_bridged, banks, space_key, continuity=self_continuity.get("movie")
        )

    entry["budget"] = _check_preset_budget(slug, entry)
    return entry


def evaluate_all_presets(
    cubes: Sequence[Any],
    *,
    target: str = "a6400",
    presets_dir: Path = PRESETS_DIR,
) -> dict[str, Any]:
    """Run Layer 1-2 dynamic evaluation across all 10 Fujifilm `.bzlook` presets."""
    from mods.film_sims import verify_official_luts as vol

    banks = build_probe_banks()
    provia_task = vol._pick_reference_cube(cubes, "provia", require_bridged=False)
    if provia_task is not None and provia_task.bridged is None:
        vol.run_bridge(provia_task)
    provia_bridged = provia_task.bridged if provia_task is not None else None

    results: list[dict[str, Any]] = []
    budget_failures: list[dict[str, Any]] = []
    for slug, token in PRESET_TO_OFFICIAL_TOKEN:
        bz_path = presets_dir / f"{slug}.bzlook"
        if not bz_path.is_file():
            continue
        off_task = vol._pick_reference_cube(cubes, token, require_bridged=False) if token else None
        off_cube = off_task.cube if off_task is not None else None
        off_name = off_task.path.name if off_task is not None else None
        space_key = off_task.space.key if (off_task is not None and off_task.space is not None) else "flog2-rec2020"

        row = evaluate_preset_dynamic(
            slug,
            preset_path=bz_path,
            official_cube=off_cube,
            official_cube_name=off_name,
            provia_bridged=provia_bridged,
            space_key=space_key,
            target=target,
            banks=banks,
        )
        results.append(row)
        if not row["budget"]["passed"]:
            budget_failures.append({"slug": slug, "violations": row["budget"]["violations"]})

    return {
        "schema": SCHEMA,
        "provenance": PROVENANCE_LUT_GROUND_TRUTH if provia_bridged is not None else PROVENANCE_MODEL_CONSISTENCY,
        "target": target,
        "slog3_ceiling_note": (
            f"Sony Record-31 stock_ec plateaus at code {SLOG3_STOCK_CEILING_CODE} (+{SLOG3_STOCK_CEILING_EV:.2f} EV); "
            f"PR #865 SLog3Ext extends knots 88..95 to code {SLOG3_EXT_CEILING_CODE} (+{SLOG3_EXT_CEILING_EV:.2f} EV)."
        ),
        "presets": results,
        "budget_summary": {
            "checked": sum(1 for r in results if r["budget"]["checked"]),
            "passed": all(r["budget"]["passed"] for r in results),
            "failures": budget_failures,
        },
    }


def render_dynamic_markdown(report: dict[str, Any]) -> str:
    """Render a human-readable Markdown summary of the Layer 1-2 dynamic evaluation."""
    lines = ["# Dynamic Scene-Referred Evaluation (Layers 1-2)", ""]
    lines.append(f"- Schema: `{report.get('schema', SCHEMA)}`")
    lines.append(f"- Provenance: `{report.get('provenance')}` | Target: `{report.get('target')}`")
    if report.get("slog3_ceiling_note"):
        lines.append(f"- S-Log3 Ceiling: {report['slog3_ceiling_note']}")
    lines.append("")
    lines.append(
        "| preset | Photo -2EV | Photo 0EV | Photo +2EV | Photo +3EV | "
        "Movie 0EV | Movie >4.94EV (803 -> Ext) | Skin max |dh| | HW Rail | Lint (F/L) |"
    )
    lines.append("| :--- | ---: | ---: | ---: | ---: | ---: | :--- | ---: | ---: | :--- |")

    def _f(v: Any, d: int = 2) -> str:
        return "-" if v is None else f"{float(v):.{d}f}"

    for row in report.get("presets") or []:
        ph = row.get("photo") or {}
        ph_exp = ph.get("exposure_sweep") or {}
        p_m2 = ((ph_exp.get("-2EV") or {}).get("colorchecker") or {}).get("de00", {}).get("mean")
        p_0 = ((ph_exp.get("+0EV") or {}).get("colorchecker") or {}).get("de00", {}).get("mean")
        p_2 = ((ph_exp.get("+2EV") or {}).get("colorchecker") or {}).get("de00", {}).get("mean")
        p_3 = ((ph_exp.get("+3EV") or {}).get("colorchecker") or {}).get("de00", {}).get("mean")
        skin_dh = (ph.get("skin_guardrail") or {}).get("max_abs_dh_deg")

        mv = (row.get("movie") or {}).get("movie_slog3_ceiling") or {}
        m_0 = (((mv.get("exposure_sweep") or {}).get("+0EV") or {}).get("stock_803") or {}).get("de00", {}).get("mean")
        m_hs = mv.get("highlight_shoulder") or {}
        m_803 = (m_hs.get("neutral_gt_494ev_stock_803") or {}).get("de00", {}).get("mean")
        m_ext = (m_hs.get("neutral_gt_494ev_slog3_ext") or {}).get("de00", {}).get("mean")
        ceil_str = f"{_f(m_803)} -> {_f(m_ext)}" if m_803 is not None else "-"

        hw_p = (row.get("hardware_health") or {}).get("photo") or {}
        rail = hw_p.get("int8_at_rail_nodes", "-")
        vf = (hw_p.get("look_lint_full") or {}).get("verdict", "-")
        vl = (hw_p.get("look_lint_legal") or {}).get("verdict", "-")
        lines.append(
            f"| `{row['slug']}` | {_f(p_m2)} | {_f(p_0)} | {_f(p_2)} | {_f(p_3)} | "
            f"{_f(m_0)} | {ceil_str} | {_f(skin_dh, 1)} | {rail} | {vf}/{vl} |"
        )
    lines.append("")
    bs = report.get("budget_summary") or {}
    lines.append(f"- Regression budgets: checked={bs.get('checked', 0)}, passed={bs.get('passed', True)}")
    for fail in bs.get("failures") or []:
        lines.append(f"  - FAIL `{fail['slug']}`: {', '.join(fail['violations'])}")
    lines.append("")
    return "\n".join(lines)


LIVE_MOD_DEFAULT = ROOT / "mods/film_sims/FilmSimulations.mod"
LIVE_TEMPLATE_JSON = ROOT / "apps/isp-studio/crates/bionz-preset/assets/film_sim_live_template.json"

_MOD_NAME_TO_SLUG = {
    "Acros": "acros",
    "Astia": "astia",
    "Classic Chrome": "classic-chrome",
    "Classic Neg": "classic-neg",
    "ETERNA": "eterna",
    "Eterna Bleach B": "eterna-bleach-bypass",
    "Gold 200": "gold-200",
    "Nostalgic Neg": "nostalgic-neg",
    "Portra 400": "portra-400",
    "Pro Negative": "pro-negative",
    "Reala Ace": "reala-ace",
    "Velvia": "velvia",
    "Vision3 800T": "vision3-800t",
}

MOVIE_PP8_REGRESSION_BUDGETS: dict[str, dict[str, float]] = {
    "acros": {"max_chroma": 0.05, "de00_0ev": 4.2, "de00_neg2ev": 2.5, "de00_pos2ev": 3.0, "vs_stills": 3.5},
    "astia": {"de00_0ev": 3.5, "sat_ratio_min": 0.88, "sat_ratio_max": 1.08, "skin_hue_mean_deg": 6.5, "skin_hue_max_deg": 10.0, "vs_stills": 3.0},
    "classic-chrome": {"de00_0ev": 3.5, "sat_ratio_min": 0.88, "sat_ratio_max": 1.08, "skin_hue_mean_deg": 6.5, "skin_hue_max_deg": 10.0, "vs_stills": 3.0},
    "classic-neg": {"de00_0ev": 4.3, "sat_ratio_min": 0.88, "sat_ratio_max": 1.08, "skin_hue_mean_deg": 6.5, "skin_hue_max_deg": 10.0, "vs_stills": 3.0},
    "eterna": {"de00_0ev": 3.5, "sat_ratio_min": 0.88, "sat_ratio_max": 1.08, "skin_hue_mean_deg": 6.5, "skin_hue_max_deg": 10.0, "vs_stills": 3.0},
    "eterna-bleach-bypass": {"de00_0ev": 4.3, "sat_ratio_min": 0.88, "sat_ratio_max": 1.08, "skin_hue_mean_deg": 6.5, "skin_hue_max_deg": 10.0, "vs_stills": 3.0},
    "pro-negative": {"de00_0ev": 3.5, "sat_ratio_min": 0.88, "sat_ratio_max": 1.08, "skin_hue_mean_deg": 6.5, "skin_hue_max_deg": 10.0, "vs_stills": 3.0},
    "reala-ace": {"de00_0ev": 3.5, "sat_ratio_min": 0.88, "sat_ratio_max": 1.08, "skin_hue_mean_deg": 6.5, "skin_hue_max_deg": 10.0, "vs_stills": 3.0},
    "velvia": {"de00_0ev": 3.5, "sat_ratio_min": 0.88, "sat_ratio_max": 1.08, "skin_hue_mean_deg": 6.5, "skin_hue_max_deg": 10.0, "vs_stills": 3.0},
    "gold-200": {"vs_stills": 3.0},
    "nostalgic-neg": {"vs_stills": 3.0},
    "portra-400": {"vs_stills": 3.0},
    "vision3-800t": {"vs_stills": 3.0},
}


def _sg3c_matrices() -> tuple[np.ndarray, np.ndarray]:
    """Return `(M_SG3C_TO_709, M_709_TO_SG3C)` from SMPTE RP 177 primaries (D65)."""
    from lut_core import aces_fuji as af

    def _rgb_to_xyz(prim: Any, wp: tuple[float, float] = (0.3127, 0.3290)) -> np.ndarray:
        (rx, ry), (gx, gy), (bx, by) = prim
        wx, wy = wp
        m = np.array(
            [
                [rx / ry, gx / gy, bx / by],
                [1.0, 1.0, 1.0],
                [(1.0 - rx - ry) / ry, (1.0 - gx - gy) / gy, (1.0 - bx - by) / by],
            ],
            dtype=np.float64,
        )
        w = np.array([wx / wy, 1.0, (1.0 - wx - wy) / wy], dtype=np.float64)
        return m * np.linalg.solve(m, w)

    m_sg3c_to_709 = np.linalg.inv(_rgb_to_xyz(af.PRIMARIES["Rec.709"])) @ _rgb_to_xyz(
        af.PRIMARIES["S-Gamut3.Cine"]
    )
    return m_sg3c_to_709, np.linalg.inv(m_sg3c_to_709)


def parse_film_simulations_mod_pp8(
    mod_path: Path = LIVE_MOD_DEFAULT,
    template_json_path: Path = LIVE_TEMPLATE_JSON,
) -> dict[str, Any]:
    """Parse packed `LVM2` PP8 tables (`b8`, `slog3_ec`, `slog3_refadr`, `slog3_lut_enabled`)."""
    meta = json.loads(Path(template_json_path).read_text(encoding="utf-8"))
    mod = Path(mod_path).read_bytes()
    code_size, _csum, _bss, _on, _off, num_hooks = struct.unpack_from("<6I", mod, 44)
    code_off = 68 + num_hooks * 40
    code = mod[code_off : code_off + code_size]

    pl_off = meta["payload"]["offset"]
    flds = meta["payload"]["fields"]
    n_presets = struct.unpack_from("<I", code, pl_off + flds["n_presets"])[0]
    names = [
        code[pl_off + flds["names"] + i * 16 : pl_off + flds["names"] + (i + 1) * 16]
        .split(b"\0", 1)[0]
        .decode("ascii")
        for i in range(n_presets)
    ]
    b8_stock = np.array(struct.unpack_from("<9h", code, pl_off + flds["b8_stock"]), dtype=np.int16).reshape(3, 3)
    slog3_ec_stock = np.array(struct.unpack_from("<96I", code, pl_off + flds["slog3_ec_stock"]), dtype=np.uint32)
    lut_en = struct.unpack_from(f"<{n_presets - 1}B", code, pl_off + flds["slog3_lut_enabled"])

    slots: list[dict[str, Any]] = []
    for p in range(n_presets - 1):
        b8 = np.array(struct.unpack_from("<9h", code, pl_off + flds["b8"] + p * 18), dtype=np.int16).reshape(3, 3)
        ec = np.array(struct.unpack_from("<96I", code, pl_off + flds["slog3_ec"] + p * 384), dtype=np.uint32)
        raw_ref = np.frombuffer(
            code[pl_off + flds["slog3_refadr"] + p * 1215 : pl_off + flds["slog3_refadr"] + (p + 1) * 1215],
            dtype=np.int8,
        )
        ref_tbl = raw_ref.reshape(3, 5, 9, 9).transpose(1, 2, 3, 0).copy()
        slots.append(
            {
                "name": names[p + 1],
                "slug": _MOD_NAME_TO_SLUG.get(names[p + 1]),
                "b8": b8,
                "ec": ec,
                "refadr": ref_tbl,
                "lut_enabled": bool(lut_en[p]),
            }
        )
    return {"b8_stock": b8_stock, "slog3_ec_stock": slog3_ec_stock, "slots": slots}


def eval_movie_pp8_hw(
    lin_rgb: np.ndarray,
    b8_q10: np.ndarray,
    ec96: np.ndarray,
    refadr_5x9x9x3: np.ndarray,
    stock_b8_q10: np.ndarray,
    stock_ec96: np.ndarray,
    lut_enabled: bool = True,
    *,
    src_gamut: str = "Rec.709",
) -> np.ndarray:
    """Evaluate Sony `PP8` (`Linear -> B8 -> Record-31 EC -> RefAdr`) with S-Gamut3.Cine input."""
    from lut_core.color import slog3_decode
    from lut_core.interp import trilinear
    from lut_core.model import lut_indices, rgb_to_ycc

    lin_709 = _to_gamut(lin_rgb, src_gamut, "Rec.709")
    _, m_709_to_sg3c = _sg3c_matrices()
    stock_b8 = np.asarray(stock_b8_q10, dtype=np.float64).reshape(3, 3) / 1024.0
    cam_lin = (lin_709 @ m_709_to_sg3c.T) @ np.linalg.inv(stock_b8).T
    m_b8 = np.asarray(b8_q10, dtype=np.float64).reshape(3, 3) / 1024.0
    post_b8 = np.clip(cam_lin @ m_b8.T, 0.0, None)

    stock_codes = np.right_shift(np.asarray(stock_ec96[:88], dtype=np.int64), 6).astype(np.float64)
    stock_x = np.maximum(slog3_decode(stock_codes / 1023.0), 0.0)
    ec_norm = np.right_shift(np.asarray(ec96[:88], dtype=np.int64), 6).astype(np.float64) / 1023.0
    rgb_ec = np.clip(np.interp(post_b8, stock_x, ec_norm), 0.0, 1.0)
    if not lut_enabled:
        return rgb_ec
    ycc = rgb_to_ycc(rgb_ec, a6400_profile)
    delta = trilinear(np.asarray(refadr_5x9x9x3, dtype=np.float64), lut_indices(ycc, a6400_profile))
    return np.clip(ycc_to_rgb(ycc + delta, a6400_profile), 0.0, 1.0)


def evaluate_mod_pp8(
    cubes: Sequence[Any],
    *,
    mod_path: Path = LIVE_MOD_DEFAULT,
    template_json_path: Path = LIVE_TEMPLATE_JSON,
    presets_dir: Path = PRESETS_DIR,
) -> dict[str, Any]:
    """Evaluate all packed `PP8` slots in `FilmSimulations.mod` vs official Fuji LUTs & Stills."""
    from mods.film_sims import verify_official_luts as vol

    parsed = parse_film_simulations_mod_pp8(mod_path, template_json_path)
    banks = build_probe_banks()
    cc_lin = banks["exposure_sweep"][0]["colorchecker"]
    skin_lin = banks["exposure_sweep"][0]["skin"]
    slug_to_tok = dict(PRESET_TO_OFFICIAL_TOKEN)

    rows: list[dict[str, Any]] = []
    failures: list[dict[str, Any]] = []
    for slot in parsed["slots"]:
        slug = slot["slug"]
        b8, ec, ref, lut_on = slot["b8"], slot["ec"], slot["refadr"], slot["lut_enabled"]
        sb8, sec = parsed["b8_stock"], parsed["slog3_ec_stock"]
        pp8_0 = eval_movie_pp8_hw(cc_lin, b8, ec, ref, sb8, sec, lut_on)
        lab_pp8 = display_rgb_to_lab(pp8_0)
        c_pp8 = float(np.mean(np.hypot(lab_pp8[:, 1], lab_pp8[:, 2])))

        vs_stills = None
        if slug and (presets_dir / f"{slug}.bzlook").is_file():
            tables = load_bzlook_tables(presets_dir / f"{slug}.bzlook")
            if tables.photo is not None:
                st_0 = eval_photo_bzlook(tables.photo, cc_lin)
                vs_stills = round(float(score_rgb_pair(st_0, pp8_0)["de00"]["mean"]), 3)

        tok = slug_to_tok.get(slug) if slug else None
        de_0 = de_m2 = de_p2 = skin_h_mean = skin_h_max = sat_ratio = None
        if tok:
            task = vol._pick_reference_cube(cubes, tok, require_bridged=False)
            if task is not None:
                r0 = eval_official_lut_linear(task.cube, cc_lin, space_key=task.space.key)
                rm2 = eval_official_lut_linear(task.cube, cc_lin * 0.25, space_key=task.space.key)
                rp2 = eval_official_lut_linear(task.cube, cc_lin * 4.0, space_key=task.space.key)
                rsk = eval_official_lut_linear(task.cube, skin_lin, space_key=task.space.key)
                p_m2 = eval_movie_pp8_hw(cc_lin * 0.25, b8, ec, ref, sb8, sec, lut_on)
                p_p2 = eval_movie_pp8_hw(cc_lin * 4.0, b8, ec, ref, sb8, sec, lut_on)
                p_sk = eval_movie_pp8_hw(skin_lin, b8, ec, ref, sb8, sec, lut_on)
                de_0 = round(float(score_rgb_pair(r0, pp8_0)["de00"]["mean"]), 3)
                de_m2 = round(float(score_rgb_pair(rm2, p_m2)["de00"]["mean"]), 3)
                de_p2 = round(float(score_rgb_pair(rp2, p_p2)["de00"]["mean"]), 3)
                sk_dh = score_rgb_pair(rsk, p_sk)["delta_h_deg"]
                skin_h_mean = round(float(sk_dh.get("abs_mean", 0.0)), 3)
                skin_h_max = round(float(sk_dh.get("max", 0.0)), 3)
                lab_ref = display_rgb_to_lab(r0)
                c_ref = float(np.mean(np.hypot(lab_ref[:, 1], lab_ref[:, 2])))
                sat_ratio = round(c_pp8 / c_ref, 4) if c_ref > 0.5 else None

        violations: list[str] = []
        bud = MOVIE_PP8_REGRESSION_BUDGETS.get(slug or "")
        if bud:
            if "max_chroma" in bud and c_pp8 > bud["max_chroma"]:
                violations.append(f"max_chroma {c_pp8:.3f} > {bud['max_chroma']:.3f}")
            if "de00_0ev" in bud and (de_0 is None or de_0 > bud["de00_0ev"]):
                violations.append(f"0EV dE00 {de_0} > {bud['de00_0ev']}")
            if "de00_neg2ev" in bud and (de_m2 is None or de_m2 > bud["de00_neg2ev"]):
                violations.append(f"-2EV dE00 {de_m2} > {bud['de00_neg2ev']}")
            if "de00_pos2ev" in bud and (de_p2 is None or de_p2 > bud["de00_pos2ev"]):
                violations.append(f"+2EV dE00 {de_p2} > {bud['de00_pos2ev']}")
            if "sat_ratio_min" in bud and (sat_ratio is None or sat_ratio < bud["sat_ratio_min"]):
                violations.append(f"sat_ratio {sat_ratio} < {bud['sat_ratio_min']}")
            if "sat_ratio_max" in bud and (sat_ratio is None or sat_ratio > bud["sat_ratio_max"]):
                violations.append(f"sat_ratio {sat_ratio} > {bud['sat_ratio_max']}")
            if "skin_hue_mean_deg" in bud and (skin_h_mean is None or skin_h_mean > bud["skin_hue_mean_deg"]):
                violations.append(f"skin_hue_mean {skin_h_mean} > {bud['skin_hue_mean_deg']}")
            if "skin_hue_max_deg" in bud and (skin_h_max is None or skin_h_max > bud["skin_hue_max_deg"]):
                violations.append(f"skin_hue_max {skin_h_max} > {bud['skin_hue_max_deg']}")
            if "vs_stills" in bud and (vs_stills is None or vs_stills > bud["vs_stills"]):
                violations.append(f"vs_stills {vs_stills} > {bud['vs_stills']}")
        if violations:
            failures.append({"slug": slug or slot["name"], "violations": violations})

        rows.append(
            {
                "name": slot["name"],
                "slug": slug,
                "lut_enabled": lut_on,
                "chroma": round(c_pp8, 3),
                "de00_0ev": de_0,
                "de00_neg2ev": de_m2,
                "de00_pos2ev": de_p2,
                "skin_hue_mean_deg": skin_h_mean,
                "skin_hue_max_deg": skin_h_max,
                "sat_ratio": sat_ratio,
                "vs_stills": vs_stills,
                "passed": not violations,
                "violations": violations,
            }
        )
    return {"checked": len(rows), "passed": not failures, "failures": failures, "slots": rows}


def main(argv: Sequence[str] | None = None) -> int:
    from mods.film_sims import verify_official_luts as vol

    parser = argparse.ArgumentParser(
        prog="python3 -m mods.film_sims.dynamic_eval",
        description="Run Layers 1-2 dynamic scene-referred evaluation on compiled .bzlook presets.",
    )
    parser.add_argument("--drop", type=Path, default=vol.DROP_DIR, help="Official Fujifilm LUT drop folder")
    parser.add_argument("--out-dir", type=Path, default=vol.REPORT_DIR, help="Output directory under artifacts/")
    parser.add_argument("--json", type=Path, default=None, help="Explicit JSON report path under artifacts/")
    parser.add_argument("--markdown", type=Path, default=None, help="Explicit Markdown report path under artifacts/")
    parser.add_argument("--target", default="a6400", help="Target compiled table key (default: a6400)")
    parser.add_argument("--check-budgets", action="store_true", help="Exit 1 if any pinned regression budget fails")
    parser.add_argument("--check-pp8-mod", type=Path, default=None, help="Evaluate packed PP8 tables in a live .mod")
    args = parser.parse_args(argv)

    try:
        drop = vol.confine_write(args.drop, "--drop folder")
        out_dir = vol.confine_write(args.out_dir, "--out-dir")
        json_path = vol.confine_write(args.json, "--json path") if args.json else None
        md_path = vol.confine_write(args.markdown, "--markdown path") if args.markdown else None
    except vol.WriteConfinementError as exc:
        print(f"refusing write path: {exc}", file=sys.stderr)
        return 2

    if not drop.is_dir():
        print(f"no drop folder at {drop}", file=sys.stderr)
        return 2
    sources = vol.scan_inputs(drop)
    if not sources:
        print(f"no .zip or .cube input under {drop}", file=sys.stderr)
        return 2

    cubes = vol.load_official_cubes(drop, bridge_tokens=("provia",))

    report = evaluate_all_presets(cubes, target=args.target)
    pp8_mod = args.check_pp8_mod or (LIVE_MOD_DEFAULT if (args.check_budgets and LIVE_MOD_DEFAULT.is_file()) else None)
    if pp8_mod is not None:
        report["movie_pp8_mod"] = evaluate_mod_pp8(cubes, mod_path=pp8_mod)
    stamp = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%SZ")
    j_target = json_path or (out_dir / f"dynamic-{stamp}.json")
    m_target = md_path or (out_dir / f"dynamic-{stamp}.md")
    vol.mkdir_confined(j_target.parent, "report path")
    vol.mkdir_confined(m_target.parent, "report path")
    vol.write_text_confined(j_target, json.dumps(report, indent=2) + "\n", "report path")
    vol.write_text_confined(m_target, render_dynamic_markdown(report), "report path")
    print(f"dynamic_json: {j_target}")
    print(f"dynamic_md: {m_target}")
    print(f"budgets: checked={report['budget_summary']['checked']} passed={report['budget_summary']['passed']}")
    if "movie_pp8_mod" in report:
        pp8 = report["movie_pp8_mod"]
        print(f"pp8_mod_budgets: checked={pp8['checked']} passed={pp8['passed']}")

    if args.check_budgets:
        if not report["budget_summary"]["passed"]:
            return 1
        if "movie_pp8_mod" in report and not report["movie_pp8_mod"]["passed"]:
            return 1
    return 0


if __name__ == "__main__":  # pragma: no cover
    raise SystemExit(main())
