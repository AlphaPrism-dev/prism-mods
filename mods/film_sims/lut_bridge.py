"""Bridge between a6400-lut-converter (3D LUT fitter) and mods/film_sims.

Fits any 3D .cube LUT or nonlinear 33^3 FilmRecipe3D onto the three-stage
BIONZ X color pipeline (96-knot EC/FC gamma, row-normalized Q10 3x3 matrix,
and full 5x9x9 RefAdr[0] 3-plane dY/dCb/dCr residual LUT).
"""
from __future__ import annotations

import sys
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Sequence

import numpy as np

_CONVERTER_ROOT = Path(__file__).resolve().parents[2] / "apps/lut-converter"
if str(_CONVERTER_ROOT) not in sys.path:
    sys.path.insert(0, str(_CONVERTER_ROOT))

from lut_core.aces_fuji import (  # noqa: E402
    FujiLogSpace,
    FujiSpaceError,
    bridge_cube,
    detect_fuji_space,
    gamut_matrix,
    load_fuji_cube,
    kelvin_map_gains,
)
from lut_core.color import delta_e76, display_rgb_to_lab  # noqa: E402
from lut_core.cube import Cube, load_cube  # noqa: E402
from lut_core.decompose import decompose  # noqa: E402
from lut_core.interp import trilinear  # noqa: E402
from lut_core.model import apply_ycc, simulate_8bit  # noqa: E402
from lut_core.pack import pack_refadr  # noqa: E402
from lut_profiles.a6400 import a6400_profile  # noqa: E402


@dataclass(frozen=True)
class FittedISPTables:
    name: str
    ec_sim: list[int]
    fc_sim: list[int]
    a0_sim: list[int]
    a1_sim: list[int]
    b2_sim: list[int]
    refadr_bytes: bytes
    report: dict[str, Any]


def _compose_stock_matrix(stock9: list[int], fit_matrix_3x3: np.ndarray) -> list[int]:
    """Compose fitted relative Q10 matrix onto stock 3x3 while preserving exact row sums."""
    s = np.asarray(stock9, dtype=np.float64).reshape(3, 3)
    m_rel = np.asarray(fit_matrix_3x3, dtype=np.float64) / float(a6400_profile.matrix_q)
    composed = m_rel @ s
    out9: list[int] = []
    for r in range(3):
        target_sum = int(sum(stock9[r * 3 : r * 3 + 3]))
        row = [int(round(float(v))) for v in composed[r]]
        row[r] -= sum(row) - target_sum
        out9.extend(row)
    return out9


def _apply_fitted_gamma_to_stock(
    stock: dict[str, list[int]], fitted_gamma_u16: np.ndarray
) -> tuple[list[int], list[int]]:
    """Map stock EC_REC28_V1 (10-bit << 6) and FC_TBL0 (10-bit) through fitted 96-knot curve."""
    g_norm = np.asarray(fitted_gamma_u16, dtype=np.float64) / float(a6400_profile.gamma_max_val)
    x_grid = np.linspace(0.0, 1.0, len(g_norm), dtype=np.float64)

    fc_in = np.asarray(stock["fc_stock"], dtype=np.float64) / 1023.0
    fc_mapped = np.clip(np.rint(np.interp(fc_in, x_grid, g_norm) * 1023.0), 0, 1023).astype(np.int64)
    fc_mono = np.maximum.accumulate(fc_mapped).tolist()

    ec_in = np.asarray([v >> 6 for v in stock["ec_stock"]], dtype=np.float64) / 1023.0
    ec_mapped = np.clip(np.rint(np.interp(ec_in, x_grid, g_norm) * 1023.0), 0, 1023).astype(np.int64)
    ec_mono = [(int(v) << 6) for v in np.maximum.accumulate(ec_mapped)]
    return ec_mono, fc_mono


def apply_movie_gamma(fitted_gamma_u16: np.ndarray, exponents: tuple[int, ...] | None = None) -> list[int]:
    """Evaluate a fitted 96-knot display-referred curve directly at linear_to_srgb(knot / 8191)."""
    g_norm = np.asarray(fitted_gamma_u16, dtype=np.float64) / float(a6400_profile.gamma_max_val)
    x_grid = np.linspace(0.0, 1.0, len(g_norm), dtype=np.float64)
    knots = _ec_knot_positions(exponents or RECORD31_EXPONENTS)
    srgb_in = np.array([_linear_to_srgb(k / 8191.0) for k in knots], dtype=np.float64)
    ec_mapped = np.clip(np.rint(np.interp(srgb_in, x_grid, g_norm) * 1023.0), 0, 1023).astype(np.int64)
    return [(int(v) << 6) for v in np.maximum.accumulate(ec_mapped)]


RECORD31_EXPONENTS = (3, 3, 4, 4, 3, 3, 3, 4, 3)
_EC_STARTS = (0, 32, 64, 128, 256, 512, 1024, 2048, 4096)
_EC_EXTENTS = (32, 32, 64, 128, 256, 512, 1024, 2048, 4096)


def _ec_knot_positions(exponents: tuple[int, ...]) -> list[int]:
    """Right endpoints of the 96 EC knots, mirroring bionz_core::ec_knot_positions."""
    out: list[int] = []
    for seg, e in enumerate(exponents):
        step = _EC_EXTENTS[seg] >> e
        for k in range(1 << e):
            out.append(min(8191, _EC_STARTS[seg] + step * (k + 1)))
    if len(out) != 96:
        raise ValueError(f"EC exponents give {len(out)} knots")
    return out


def _linear_to_srgb(x: float) -> float:
    x = min(1.0, max(0.0, x))
    if x <= 0.0031308:
        return 12.92 * x
    return 1.055 * (x ** (1.0 / 2.4)) - 0.055


def movie_domain_cube(cube: Cube, stock_ec: list[int]) -> Cube:
    """Resample a display sRGB cube into the uniform EC-index domain for Movie record-31.

    The Movie chain looks the EC table up at record-31 knot positions (`linear` scene input).
    Invert `stock_ec` back to linear `x`, convert `linear_to_srgb(x)` for the display-referred
    cube, and sample the cube there so midtones are not crushed into shadow codes.
    """
    knots = _ec_knot_positions(RECORD31_EXPONENTS)
    value = [min(1.0, max(0.0, (int(v) >> 6) / 1023.0)) for v in stock_ec[:96]]
    for i in range(1, 96):
        value[i] = max(value[i], value[i - 1])
    xpos = [k / 8191.0 for k in knots]

    def to_input(u: float) -> float:
        u = min(1.0, max(0.0, u))
        if u <= value[0]:
            return xpos[0]
        if u >= value[95]:
            return xpos[95]
        i = 0
        while i + 2 < 96 and value[i + 1] <= u:
            i += 1
        j = i + 1
        while j < 96 and value[j] == value[i]:
            j += 1
        if j >= 96:
            return xpos[95]
        t = (u - value[i]) / (value[j] - value[i])
        return xpos[i] + t * (xpos[j] - xpos[i])

    n = cube.size
    ax = np.linspace(0.0, 1.0, n)
    grid = np.stack(np.meshgrid(ax, ax, ax, indexing="ij"), -1).reshape(-1, 3)
    mapped_input = np.array([[_linear_to_srgb(to_input(v)) for v in row] for row in grid], dtype=np.float64)
    table = np.clip(cube.sample(mapped_input), 0.0, 1.0).reshape(n, n, n, 3)
    return Cube(size=n, domain_min=cube.domain_min.copy(), domain_max=cube.domain_max.copy(), table=table, title=f"{cube.title} (movie)")


def fit_cube_to_isp(
    cube: Cube,
    stock: dict[str, list[int]],
    name: str | None = None,
    edge_compression: float = 0.0,
    movie_ec: bool = False,
    lint_waivers: Sequence[str] | None = None,
    lint_domain: str = "photo",
    source: str | None = None,
    *,
    prefit=None,
) -> FittedISPTables:
    """Fit a Cube into EC/FC gamma, A0/A1/B2 matrices, and 1215-byte RefAdr[0]."""
    preset = None if (prefit is not None or edge_compression != 0.0 or source is not None) else _rust_preset(cube)
    return _fit_cube_python(
        cube,
        stock,
        name=name,
        edge_compression=edge_compression,
        preset=preset,
        movie_ec=movie_ec,
        lint_waivers=lint_waivers,
        lint_domain=lint_domain,
        source=source,
        prefit=prefit,
    )


def _rust_preset(cube: Cube):
    """Return a Preset from bionz_isp when that module is installed."""
    try:
        import bionz_isp
        from lut_core.cube import cube_to_text
        from lut_core.model import Preset
    except (ImportError, ModuleNotFoundError):
        return None
    data = bionz_isp.fit_cube(cube_to_text(cube))
    if not isinstance(data, dict):
        return None
    grid = tuple(a6400_profile.grid)
    delta = np.asarray(data["delta"], dtype=np.int8)
    if delta.size != int(np.prod(grid) * 3):
        return None
    return Preset(
        np.asarray(data["gamma"], dtype=np.uint16),
        np.asarray(data["matrix"], dtype=np.int16).reshape(3, 3),
        delta.reshape(*grid, 3),
    )


def _fit_cube_python(
    cube: Cube,
    stock: dict[str, list[int]],
    name: str | None = None,
    edge_compression: float = 0.0,
    preset=None,
    movie_ec: bool = False,
    lint_waivers: Sequence[str] | None = None,
    lint_domain: str = "photo",
    source: str | None = None,
    *,
    prefit=None,
) -> FittedISPTables:
    label = name or cube.title or "Custom LUT"
    if prefit is not None:
        preset, decomp_report = prefit
        fit_source = "python"
    elif preset is None:
        preset, decomp_report = decompose(
            cube,
            a6400_profile,
            source=source,
            edge_compression=edge_compression,
            interpolation="trilinear",
        )
        fit_source = "python"
    else:
        lo, hi = a6400_profile.delta_range
        shaped = np.asarray(preset.delta)
        decomp_report = {
            "clamped_nodes": 0,
            "at_rail_nodes": int(((shaped == lo) | (shaped == hi)).any(axis=-1).sum()),
        }
        fit_source = "bionz_isp"
    lint = None
    if lint_waivers is not None:
        from mods.film_sims.look_lint import check_log_look, check_look

        if source:
            lint = check_log_look(preset, a6400_profile, source, lint_waivers)
        else:
            lint = check_look(preset, a6400_profile, lint_waivers, lint_domain)
    ec_sim, fc_sim = _apply_fitted_gamma_to_stock(stock, preset.gamma)
    if movie_ec:
        ec_sim = apply_movie_gamma(preset.gamma)
    a0_sim = _compose_stock_matrix(stock["a0_stock"], preset.matrix)
    a1_sim = _compose_stock_matrix(stock["a1_stock"], preset.matrix)
    b2_sim = _compose_stock_matrix(stock["b2_stock"], preset.matrix)
    refadr_bytes = pack_refadr(preset)

    ax = np.linspace(0.0, 1.0, 17, dtype=np.float64)
    u = np.stack(np.meshgrid(ax, ax, ax, indexing="ij"), -1).reshape(-1, 3)
    ref = np.clip(cube.sample(u), 0.0, 1.0)
    app = simulate_8bit(apply_ycc(preset, a6400_profile, u, "trilinear"), a6400_profile, "full")
    de = delta_e76(
        display_rgb_to_lab(ref, a6400_profile.output_space),
        display_rgb_to_lab(app, a6400_profile.output_space),
    )
    delta = np.asarray(preset.delta, dtype=np.int8).reshape(-1, 3)
    report: dict[str, Any] = {
        "name": label,
        "mean_de76": float(de.mean()),
        "p95_de76": float(np.percentile(de, 95)),
        "max_de76": float(de.max()),
        "nonzero_dy_nodes": int(np.count_nonzero(delta[:, 0])),
        "nonzero_chroma_nodes": int(np.count_nonzero((delta[:, 1] != 0) | (delta[:, 2] != 0))),
        "clamped_nodes": int(decomp_report["clamped_nodes"]),
        "at_rail_nodes": int(decomp_report["at_rail_nodes"]),
        "source": fit_source,
        "lint": lint.as_dict() if lint is not None else None,
    }
    return FittedISPTables(
        name=label,
        ec_sim=ec_sim,
        fc_sim=fc_sim,
        a0_sim=a0_sim,
        a1_sim=a1_sim,
        b2_sim=b2_sim,
        refadr_bytes=refadr_bytes,
        report=report,
    )


def fit_cube_file_to_isp(
    cube_path: Path,
    stock: dict[str, list[int]],
    name: str | None = None,
    edge_compression: float = 0.0,
) -> FittedISPTables:
    """Load a .cube file and fit it onto the BIONZ X ISP tables."""
    cube = load_cube(cube_path)
    return fit_cube_to_isp(
        cube,
        stock,
        name=name or cube.title or cube_path.stem,
        edge_compression=edge_compression,
    )


# ---------------------------------------------------------------------------
# Fujifilm 3-space -> ACES -> Sony S-Log3 bridge (M1)
# ---------------------------------------------------------------------------

def fit_fuji_cube_to_isp(
    cube: Cube,
    stock: dict[str, list[int]],
    target: str = "S-Gamut3.Cine",
    ev: float = 0.0,
    source: FujiLogSpace | None = None,
    kelvin_body: str | None = None,
    text: str | None = None,
    name: str | None = None,
    lint_waivers: Sequence[str] | None = None,
    lint_domain: str = "photo",
    *,
    prebridged=None,
    prefit=None,
) -> FittedISPTables:
    """Detect a Fujifilm .cube, re-base it onto S-Log3, then fit the ISP tables.

    Detection and the bridge live in ``lut_core.aces_fuji``; this function is
    the film-sims entry point.  The returned report keeps the detected space,
    EV variant and the exact stage matrices so a packed look is auditable.
    ``lint_waivers`` enables the M2 five-gate lint on the converted look; an
    unwaived failure raises before any table is returned.
    """
    bridged = prebridged if prebridged is not None else bridge_cube(
        cube, target=target, ev=ev, source=source, kelvin_body=kelvin_body, text=text
    )
    source_label = f"S-Log3 / {target}"
    fitted = fit_cube_to_isp(
        bridged.cube,
        stock,
        name=name or cube.title or "Fujifilm LUT",
        lint_waivers=lint_waivers,
        lint_domain=lint_domain,
        source=source_label,
        prefit=prefit,
    )
    report = dict(fitted.report)
    report["fit_source"] = source_label
    report["fuji_bridge"] = bridged.report
    report["fuji_bridge"]["effective_matrix"] = bridged.bridge.matrix().tolist()
    report["fuji_bridge"]["source_report"] = "scene-referred; no cam_to_srgb (E0682)"
    return FittedISPTables(
        name=fitted.name,
        ec_sim=fitted.ec_sim,
        fc_sim=fitted.fc_sim,
        a0_sim=fitted.a0_sim,
        a1_sim=fitted.a1_sim,
        b2_sim=fitted.b2_sim,
        refadr_bytes=fitted.refadr_bytes,
        report=report,
    )


def fit_fuji_cube_file_to_isp(
    cube_path: Path,
    stock: dict[str, list[int]],
    target: str = "S-Gamut3.Cine",
    ev: float = 0.0,
    source_key: str | None = None,
    kelvin_body: str | None = None,
    lint_waivers: Sequence[str] | None = None,
    lint_domain: str = "photo",
) -> FittedISPTables:
    """Load a Fujifilm .cube from disk and fit the bridged Sony S-Log3 look."""
    cube, space = load_fuji_cube(cube_path, override=source_key)
    return fit_fuji_cube_to_isp(
        cube,
        stock,
        target=target,
        ev=ev,
        source=space,
        kelvin_body=kelvin_body,
        name=cube.title or cube_path.stem,
        lint_waivers=lint_waivers,
        lint_domain=lint_domain,
    )


def convert_fuji_look(
    cube: Cube,
    stock: dict[str, list[int]],
    *,
    waivers: Sequence[str] = (),
    domain: str = "photo",
    **bridge: Any,
) -> FittedISPTables:
    """M1 ``aces_fuji`` conversion gated by the M2 five-gate lint.

    Every gate is enforced unless ``waivers`` names it, so an unwaived ``fail``
    raises :class:`mods.film_sims.look_lint.LookLintError` (fail closed); a
    ``warn`` proceeds and is disclosed in ``report["lint"]``.
    """
    return fit_fuji_cube_to_isp(
        cube, stock, lint_waivers=waivers, lint_domain=domain, **bridge
    )


# ---------------------------------------------------------------------------
# Paired Sony Stock Standard(scene) -> Calibrated Fuji(scene) solver
#
# Algorithm after shenmintao/V-Log-Alchemy
# `Tools/fit_panasonic_forward_pairs.py` (HEAD e51ba9a23458, Apache-2.0):
# a global forward-pair matrix plus a smooth 9^3 residual lattice with the
# neutral axis pinned.  This is NOT a .dcp/.xmp exporter; desktop per-sensor
# profiles (TingfengLuo `Linear.dcp` / abpy look tables) are a separate path.
#
# E0682 constraint: every input here is scene-referred.  The solver never
# applies `cam_to_srgb` and never composes `STOCK_A0`; a future still chain
# applies `cam_to_srgb` exactly once and then consumes the relative matrix
# returned by `as_relative_still_matrix()`.  Passing display-referred data in
# would double the stock green boost, so callers must supply scene pairs.
# The Rust still chain is the intended consumer; no production caller is wired
# in this round.
# ---------------------------------------------------------------------------

PAIRED_SOLVER_LICENSE = "Apache-2.0"
PAIRED_SOLVER_SOURCE = (
    "shenmintao/V-Log-Alchemy Tools/fit_panasonic_forward_pairs.py "
    "HEAD e51ba9a23458 (Apache-2.0)"
)
PAIRED_E0682_RULE = (
    "scene-referred only: cam_to_srgb is applied once by the still chain and "
    "must never run here or in the returned relative matrix (E0682); "
    "no production still-chain caller is wired in this round"
)


@dataclass(frozen=True)
class RelativeStillMatrix:
    """Q10 relative look matrix: an interface for the E0682 still chain.

    `cam_to_srgb` is the chain's base matrix; this relative matrix is applied
    after it once.  It is deliberately a wrapper so no caller can silently
    pre-multiply `STOCK_A0` and double the stock green boost (E0682).

    No production caller exists in this round: the Rust still chain is the
    future consumer.  The solver itself only proves the scene-referred math.
    """

    q10: tuple[int, ...]
    provenance: str = PAIRED_E0682_RULE


@dataclass(frozen=True)
class PairedSolve:
    matrix: np.ndarray
    lattice: np.ndarray
    report: dict

    def matrix_q10(self) -> list[int]:
        return _row_sum_q10(self.matrix)

    def as_relative_still_matrix(self) -> RelativeStillMatrix:
        """Return the single-use relative matrix for the E0682 still path."""
        return RelativeStillMatrix(tuple(self.matrix_q10()))

    def render(self, sony_scene):
        """Apply the solved forward pair to scene-referred Sony RGB."""
        rgb = np.asarray(sony_scene, dtype=np.float64)
        base = rgb @ self.matrix.T
        n = self.lattice.shape[0]
        coords = np.clip(rgb, 0.0, 1.0) * (n - 1)
        return np.clip(base + trilinear(self.lattice, coords), 0.0, 1.0)


def _row_sum_q10(matrix: np.ndarray) -> list[int]:
    values = np.asarray(matrix, dtype=np.float64)
    if values.shape != (3, 3):
        raise ValueError(f"look matrix must be 3x3, got {values.shape}")
    if not np.isfinite(values).all():
        raise ValueError("look matrix contains a non-finite coefficient")
    out = [int(round(float(v) * 1024.0)) for v in values.reshape(-1)]
    for r in range(3):
        out[r * 3 + r] -= sum(out[r * 3:r * 3 + 3]) - 1024
    # The packed Q10 matrix stores signed 16-bit coefficients.  The lower
    # bound follows decompose.py:26, whose contract accepts -32768 (int16 min),
    # so an asymmetric check is required; anything below it still fails closed.
    if any(value < -32768 or value > 32767 for value in out):
        raise ValueError(f"look matrix does not fit signed Q10 int16: {out}")
    return out


def _fit_forward_matrix(src: np.ndarray, dst: np.ndarray, weights: np.ndarray,
                        ridge: float) -> np.ndarray:
    a = src.T @ (weights[:, None] * src) + ridge * np.eye(3)
    b = src.T @ (weights[:, None] * dst) + ridge * np.eye(3)
    matrix = np.linalg.solve(a, b).T
    for r in range(3):
        matrix[r, r] += 1.0 - float(matrix[r].sum())
    return matrix


def _pin_neutral_axis(lattice: np.ndarray) -> None:
    """Zero each neutral group's per-channel mean, as V-Log-Alchemy does.

    This keeps interpolated greys neutral while retaining the chroma
    differences of the surrounding control nodes.
    """
    n = lattice.shape[0]
    for k in range(n):
        # Every diagonal node, including the final (1,1,1) corner, is pinned
        # to zero so a neutral input interpolates to no residual tint.
        lattice[k, k, k] = 0.0
        if k == n - 1:
            continue
        groups = (
            ((k + 1, k, k), (k, k + 1, k), (k, k, k + 1)),
            ((k + 1, k + 1, k), (k + 1, k, k + 1), (k, k + 1, k + 1)),
        )
        for group in groups:
            idx = tuple(np.array(group).T)
            mean = lattice[idx].mean(axis=0)
            lattice[idx] -= mean


def solve_paired_stock_to_fuji(
    sony_scene,
    fuji_scene,
    weights=None,
    *,
    grid: int = 9,
    ridge: float = 1e-3,
    smooth_passes: int = 2,
) -> PairedSolve:
    """Fit ``Sony Stock Standard(scene) -> Calibrated Fuji(scene)``.

    The returned matrix is relative and scene-referred; see
    ``PAIRED_E0682_RULE``.  A light smoothing of the binned residual lattice
    follows V-Log-Alchemy's regularized forward-pair idea without copying its
    CG implementation.
    """
    src = np.asarray(sony_scene, dtype=np.float64)
    dst = np.asarray(fuji_scene, dtype=np.float64)
    if src.shape != dst.shape or src.ndim != 2 or src.shape[1] != 3:
        raise ValueError("paired samples must both be (N, 3) arrays")
    if len(src) < 4:
        raise ValueError("at least four paired scene samples are required")
    if grid < 3:
        raise ValueError("grid must be at least 3")
    w = np.ones(len(src)) if weights is None else np.asarray(weights, dtype=np.float64)
    if w.shape != (len(src),) or np.any(w <= 0):
        raise ValueError("weights must be positive and match the sample count")
    w = w / w.sum()

    matrix = _fit_forward_matrix(src, dst, w, ridge)
    residual = dst - src @ matrix.T
    lattice = np.zeros((grid, grid, grid, 3), dtype=np.float64)
    counts = np.zeros((grid, grid, grid, 1), dtype=np.float64)
    idx = np.clip(np.rint(np.clip(src, 0.0, 1.0) * (grid - 1)), 0, grid - 1).astype(np.int64)
    for (i, j, k), value, weight in zip(idx, residual, w):
        lattice[i, j, k] += value * weight
        counts[i, j, k] += weight
    nonzero = counts[..., 0] > 0
    lattice[nonzero] /= counts[nonzero]
    for _ in range(max(0, smooth_passes)):
        lattice = _smooth3(lattice)
    _pin_neutral_axis(lattice)

    estimate = src @ matrix.T + trilinear(lattice, np.clip(src, 0, 1) * (grid - 1))
    rmse = float(np.sqrt(np.mean((estimate - dst) ** 2)))
    neutral = np.allclose(src[:, 0], src[:, 1]) and np.allclose(src[:, 1], src[:, 2])
    neutral_rmse = float(np.sqrt(np.mean((estimate[neutral] - dst[neutral]) ** 2))) if neutral else None
    report = {
        "license": PAIRED_SOLVER_LICENSE,
        "algorithm_source": PAIRED_SOLVER_SOURCE,
        "e0682_rule": PAIRED_E0682_RULE,
        "samples": int(len(src)),
        "grid": int(grid),
        "ridge": float(ridge),
        "rmse_scene": rmse,
        "neutral_rmse": neutral_rmse,
        "matrix_rows_sum": np.asarray(matrix).sum(axis=1).tolist(),
        "matrix": np.asarray(matrix).tolist(),
        "matrix_q10": _row_sum_q10(matrix),
        "desktop_profile_export": "separate .dcp/.xmp path; not produced here",
    }
    return PairedSolve(np.asarray(matrix), lattice, report)


def _smooth3(lattice: np.ndarray) -> np.ndarray:
    kernel = np.array([1.0, 2.0, 1.0]) / 4.0
    out = lattice
    for axis in range(3):
        pad = [(0, 0)] * 4
        pad[axis] = (1, 1)
        padded = np.pad(out, pad, mode="edge")
        acc = np.zeros_like(out)
        for tap in range(3):
            sl = [slice(None)] * 4
            sl[axis] = slice(tap, tap + out.shape[axis])
            acc += kernel[tap] * padded[tuple(sl)]
        out = acc
    return out
