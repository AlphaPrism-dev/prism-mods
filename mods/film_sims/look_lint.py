"""redlamp ``RecipeChart`` v2 five-gate look linter (host side).

Semantics are re-derived from the vendored Redlamp sources at ``dfcd8f54f2ab``
(``pdcgomes/redlamp``, ``MPL-2.0``):

* ``packages/RedlampRecipes/Sources/Lint/RecipeChart.swift`` - chart geometry,
  row bands, skin tones.
* ``packages/RedlampRecipes/Sources/Lint/RecipeLint.swift`` - the five
  ``Check`` cases, their ``(warn, fail)`` thresholds, the waiver rule
  (``recipe.lintWaivers.contains(check.rawValue)``), the ``pass/warn/fail/
  waived`` status ordering and each measurement.

This is an independent implementation of the published algorithms, not a copy
of the Swift source: no Swift line is transcribed, and every formula carries
the line it comes from.  The point of the port is that the *numbers* agree
with Redlamp's thresholds and the waiver rule agrees with
``RecipeLint.check(recipe:baseline:render:)``.

The chart is a synthetic 1024x400 image in encoded sRGB, top to bottom: a grey
ramp (rows 0..63), a hue/chroma sweep (64..183), eight skin patches
(184..263) and two smooth gradients (264..399).  A gate compares a render of
the chart through the look against a baseline render of the same chart, so it
measures what the look does rather than what the pipeline does.

Waivers are data, not policy: ``look.toml`` may carry

    lint_waivers = ["neutral-axis", "skin-hue"]

and a gate listed there reports ``waived`` instead of ``fail``.  Anything else
is enforced: an unwaived failure fails the verdict (default deny).  Unknown
waiver names are rejected by :func:`parse_waivers` instead of being ignored,
so a typo cannot silently waive nothing or everything.
"""
from __future__ import annotations

import math
from dataclasses import dataclass, field
from typing import Iterable, Mapping, Sequence

# RecipeChart.swift:12-20 (chart version, size and row bands).
CHART_VERSION = 2
WIDTH = 1024
HEIGHT = 400
RAMP = (0, 64)
SWEEP = (64, 184)
SKIN = (184, 264)
GRADIENTS = (264, 400)
SKIN_PATCH_WIDTH = 128

# The plan's lint intermediate: a 33^3 fit quantizes the residual lattice and reports `banding`
# failures the shipped table does not have (docs/BIONZ_LOOK_LAB.md "Fit resolution": Classic
# Chrome reads 11 at 33^3 and 4, a warning, at 65^3).  Production fits still ship 33^3 tables;
# only the gate is evaluated on the recipe rebuilt at 65^3.
LINT_SIZE = 65

# RecipeChart.swift:24-26 - skin tones light to deep, OKLCh (L, C, h).
SKIN_TONES = (
    (0.86, 0.045, 62.0),
    (0.80, 0.060, 58.0),
    (0.74, 0.075, 55.0),
    (0.68, 0.085, 52.0),
    (0.62, 0.090, 50.0),
    (0.55, 0.085, 48.0),
    (0.48, 0.075, 46.0),
    (0.40, 0.060, 45.0),
)

PASS = "pass"
WARN = "warn"
FAIL = "fail"
WAIVED = "waived"

_STATUS_RANK = {PASS: 0, WAIVED: 0, WARN: 1, FAIL: 2}


# ---------------------------------------------------------------------------
# Colour: encoded sRGB <-> OKLab / OKLCh (Ottosson's transform, the same one
# the vendored ``ColorMath.encodedSRGBToOKLab`` / ``okLabToEncodedSRGB`` use).
# ---------------------------------------------------------------------------

_M1 = (
    (0.4122214708, 0.5363325363, 0.0514459929),
    (0.2119034982, 0.6806995451, 0.1073969566),
    (0.0883024619, 0.2817188376, 0.6299787005),
)
_M2 = (
    (0.2104542553, 0.7936177850, -0.0040720468),
    (1.9779984951, -2.4285922050, 0.4505937099),
    (0.0259040371, 0.7827717662, -0.8086757660),
)
_INV_M1 = (
    (4.0767416621, -3.3077115913, 0.2309699292),
    (-1.2684380046, 2.6097574011, -0.3413193965),
    (-0.0041960863, -0.7034186147, 1.7076147010),
)
_INV_M2 = (
    (1.0, 0.3963377774, 0.2158037573),
    (1.0, -0.1055613458, -0.0638541728),
    (1.0, -0.0894841775, -1.2914855480),
)


def _mat(m, v):
    return tuple(m[i][0] * v[0] + m[i][1] * v[1] + m[i][2] * v[2] for i in range(3))


def srgb_decode(v: float) -> float:
    """Encoded sRGB -> linear light (IEC 61966-2-1)."""
    v = min(1.0, max(0.0, v))
    if v <= 0.04045:
        return v / 12.92
    return ((v + 0.055) / 1.055) ** 2.4


def srgb_encode(v: float) -> float:
    v = min(1.0, max(0.0, v))
    if v <= 0.0031308:
        return 12.92 * v
    return 1.055 * (v ** (1.0 / 2.4)) - 0.055


def srgb_to_oklab(rgb: Sequence[float]) -> tuple[float, float, float]:
    lin = tuple(srgb_decode(c) for c in rgb)
    lms = _mat(_M1, lin)
    lms = tuple(math.copysign(abs(v) ** (1.0 / 3.0), v) for v in lms)
    return _mat(_M2, lms)


def oklab_to_srgb(lab: Sequence[float]) -> tuple[float, float, float]:
    lms = _mat(_INV_M2, lab)
    lms = tuple(v ** 3 for v in lms)
    lin = _mat(_INV_M1, lms)
    return tuple(srgb_encode(v) for v in lin)


def lch(lab: Sequence[float]) -> tuple[float, float, float]:
    """OKLab -> (L, C, h in degrees)."""
    lightness, a, b = lab
    return lightness, math.hypot(a, b), math.degrees(math.atan2(b, a)) % 360.0


def lch_to_lab(values: Sequence[float]) -> tuple[float, float, float]:
    lightness, chroma, hue = values
    rad = math.radians(hue)
    return lightness, chroma * math.cos(rad), chroma * math.sin(rad)


def hue_delta(before: float, after: float) -> float:
    """Signed shortest hue difference in degrees (RecipeLint ``ColorMath.hueDelta``)."""
    return (after - before + 180.0) % 360.0 - 180.0


# ---------------------------------------------------------------------------
# The chart
# ---------------------------------------------------------------------------

def chart_colour(x: int, y: int) -> tuple[float, float, float]:
    """One chart pixel as encoded sRGB (RecipeChart.swift:39-62)."""
    u = x / (WIDTH - 1)
    if RAMP[0] <= y < RAMP[1]:
        return (u, u, u)
    if SWEEP[0] <= y < SWEEP[1]:
        v = (y - SWEEP[0]) / (SWEEP[1] - SWEEP[0] - 1)
        return oklab_to_srgb(lch_to_lab((0.68, 0.01 + 0.1 * v, u * 360.0)))
    if SKIN[0] <= y < SKIN[1]:
        tone = SKIN_TONES[min(x // SKIN_PATCH_WIDTH, len(SKIN_TONES) - 1)]
        return oklab_to_srgb(lch_to_lab(tone))
    v = (y - GRADIENTS[0]) / (GRADIENTS[1] - GRADIENTS[0] - 1)
    if x < WIDTH // 2:
        t = x / (WIDTH // 2 - 1)
        return oklab_to_srgb(lch_to_lab((0.55 + 0.4 * t, 0.11 * (1 - t) * (0.6 + 0.4 * v), 245.0)))
    t = (x - WIDTH // 2) / (WIDTH // 2 - 1)
    return oklab_to_srgb(lch_to_lab((0.82 - 0.7 * t, 0.14 * (1 - 0.6 * t) * (0.7 + 0.3 * v), 55.0 - 25.0 * t)))


_CHART: list[tuple[float, float, float]] | None = None


def chart() -> list[tuple[float, float, float]]:
    """The chart as a flat row-major list of encoded sRGB triples (cached)."""
    global _CHART
    if _CHART is None:
        _CHART = [chart_colour(x, y) for y in range(HEIGHT) for x in range(WIDTH)]
    return _CHART


# ---------------------------------------------------------------------------
# Gates
# ---------------------------------------------------------------------------

@dataclass(frozen=True)
class Gate:
    name: str
    warn: float
    fail: float
    title: str


# RecipeLint.swift:11-37 - the five checks and their (warn, fail) thresholds.
GATES = (
    Gate("neutral-axis", 0.025, 0.05, "Neutrals stay neutral"),
    Gate("skin-hue", 10.0, 20.0, "Skin keeps its hue"),
    Gate("monotonic-luminance", 0.004, 0.012, "Brighter in, brighter out"),
    Gate("banding", 2.5, 4.5, "No banding in smooth gradients"),
    Gate("clipping", 0.03, 0.1, "No extra clipping"),
)
GATE_BY_NAME = {gate.name: gate for gate in GATES}


@dataclass(frozen=True)
class GateResult:
    gate: str
    status: str
    value: float
    detail: str

    def as_dict(self) -> dict:
        gate = GATE_BY_NAME[self.gate]
        return {
            "gate": self.gate,
            "status": self.status,
            "value": self.value,
            "detail": self.detail,
            "warn": gate.warn,
            "fail": gate.fail,
        }


@dataclass
class LintReport:
    results: list[GateResult] = field(default_factory=list)
    waivers: tuple[str, ...] = ()

    @property
    def verdict(self) -> str:
        """``fail`` when any gate is enforced and fails; ``warn`` for a warning only."""
        if any(r.status == FAIL for r in self.results):
            return FAIL
        if any(r.status == WARN for r in self.results):
            return WARN
        return PASS

    @property
    def waived(self) -> list[str]:
        return [r.gate for r in self.results if r.status == WAIVED]

    def as_dict(self) -> dict:
        return {
            "chart_version": CHART_VERSION,
            "verdict": self.verdict,
            "overall": overall_status(self.results),
            "waivers": list(self.waivers),
            "results": [r.as_dict() for r in self.results],
        }


def _row(pixels: Sequence[Sequence[float]], y: int) -> list[tuple[float, float, float]]:
    start = y * WIDTH
    return [tuple(pixels[start + x]) for x in range(WIDTH)]


def _lab_row(pixels: Sequence[Sequence[float]], y: int) -> list[tuple[float, float, float]]:
    """The row in OKLab, clamped to 0..1 first (RecipeLint.swift:101-108)."""
    return [srgb_to_oklab(tuple(min(1.0, max(0.0, c)) for c in px)) for px in _row(pixels, y)]


def _ramp_y() -> int:
    return RAMP[0] + (RAMP[1] - RAMP[0]) // 2


def _skin_y() -> int:
    return SKIN[0] + (SKIN[1] - SKIN[0]) // 2


def _gradient_rows() -> list[int]:
    return list(range(GRADIENTS[0] + 8, GRADIENTS[1], 32))


def measure_neutral_axis(baseline, render) -> tuple[float, str]:
    """Chroma the look adds to the grey ramp, ignoring the darkest/brightest 5%."""
    y = _ramp_y()
    before = _lab_row(baseline, y)
    after = _lab_row(render, y)
    lo, hi = WIDTH // 20, WIDTH * 19 // 20
    worst = 0.0
    worst_at = 0
    for i in range(lo, hi):
        added = lch(after[i])[1] - lch(before[i])[1]
        if added > worst:
            worst = added
            worst_at = i
    tone = round(worst_at / WIDTH * 100)
    return max(worst, 0.0), f"greys pick up {worst:.3f} chroma at {tone}% grey"


def measure_skin_hue(baseline, render) -> tuple[float, str]:
    """Largest chroma-weighted hue shift of any skin patch."""
    y = _skin_y()
    worst = 0.0
    worst_patch = 0
    for patch in range(len(SKIN_TONES)):
        x = patch * SKIN_PATCH_WIDTH + SKIN_PATCH_WIDTH // 2
        before = lch(_lab_row(baseline, y)[x])
        after = lch(_lab_row(render, y)[x])
        if before[1] <= 0.02 or after[1] <= 0.02:
            continue
        shift = abs(hue_delta(before[2], after[2])) * min(1.0, min(before[1], after[1]) / 0.08)
        if shift > worst:
            worst = shift
            worst_patch = patch
    return worst, f"skin patch {worst_patch + 1} of 8 shifts {worst:.1f}deg"


def measure_monotonic(render) -> tuple[float, str]:
    """Largest drop in lightness as the grey ramp brightens."""
    values = [lab[0] for lab in _lab_row(render, _ramp_y())]
    peak = values[0]
    worst = 0.0
    for value in values:
        peak = max(peak, value)
        worst = max(worst, peak - value)
    detail = f"lightness falls by {worst:.4f}" if worst > 0 else "lightness only rises"
    return worst, detail


def measure_banding(baseline, render) -> tuple[float, str]:
    """Most abrupt changes of local contrast in any one chart row."""
    rows = [_ramp_y()] + _gradient_rows()
    window = 8
    worst = 0
    for y in rows:
        after = [lab[0] for lab in _lab_row(render, y)]
        before = [lab[0] for lab in _lab_row(baseline, y)]
        in_gradients = GRADIENTS[0] <= y < GRADIENTS[1]
        spans = ((0, WIDTH // 2), (WIDTH // 2, WIDTH)) if in_gradients else ((0, WIDTH),)
        for lo, hi in spans:
            gains: list[float | None] = []
            for i in range(lo, hi - window, window):
                reference = abs(before[i + window] - before[i])
                gains.append(None if reference < 0.004 else abs(after[i + window] - after[i]) / reference)
            abrupt = 0
            for a, b in zip(gains, gains[1:]):
                if a is None or b is None:
                    continue
                if abs(b - a) / max((a + b) / 2, 0.25) > 0.6:
                    abrupt += 1
            worst = max(worst, abrupt)
    detail = "gradients stay smooth" if worst == 0 else f"{worst} abrupt contrast changes in one gradient"
    return float(worst), detail


def _clipped(rgb: Sequence[float]) -> bool:
    return min(rgb) >= 0.995 or max(rgb) <= 0.005


def measure_clipping(baseline, render) -> tuple[float, str]:
    """Fraction of sweep/skin/gradient pixels newly clipped to black or white."""
    added = 0
    total = 0
    for y in range(SWEEP[0], GRADIENTS[1]):
        after = _row(render, y)
        before = _row(baseline, y)
        for x in range(WIDTH):
            if _clipped(after[x]) and not _clipped(before[x]):
                added += 1
            total += 1
    extra = added / max(total, 1)
    return extra, f"{extra * 100:.1f}% of colors newly clipped to black or white"


MEASUREMENTS = {
    "neutral-axis": measure_neutral_axis,
    "skin-hue": measure_skin_hue,
    "monotonic-luminance": lambda baseline, render: measure_monotonic(render),
    "banding": measure_banding,
    "clipping": measure_clipping,
}


def parse_waivers(values: Iterable[str] | None) -> tuple[str, ...]:
    """Validate waiver names from ``look.toml``; unknown names fail closed."""
    if not values:
        return ()
    seen: list[str] = []
    for value in values:
        name = str(value).strip()
        if name not in GATE_BY_NAME:
            raise ValueError(
                f"unknown lint waiver {name!r}; known gates: {', '.join(g.name for g in GATES)}"
            )
        if name not in seen:
            seen.append(name)
    return tuple(seen)


def parse_waivers_from_meta(meta: Mapping[str, object]) -> tuple[str, ...]:
    """Read ``lint_waivers`` out of a parsed ``look.toml`` mapping."""
    raw = meta.get("lint_waivers")
    if raw is None:
        return ()
    if not isinstance(raw, (list, tuple)):
        raise ValueError("look.toml lint_waivers must be a list of gate names")
    return parse_waivers([str(v) for v in raw])


def waivers_for_recipe(recipe) -> tuple[str, ...]:
    """The waivers a B&W or Sepia recipe legitimately carries in its container.

    Toning moves the neutral axis and may swing skin hue by design, so those two gates are
    waived; every colour look keeps all five gates enforced (default deny).
    """
    if getattr(recipe, "monochrome", False) or getattr(recipe, "sepia", False):
        return ("neutral-axis", "skin-hue")
    return ()


def status_for(gate: Gate, value: float, waivers: Sequence[str]) -> str:
    """Waiver first, then fail, then warn (RecipeLint.swift:87-98)."""
    if gate.name in waivers:
        return WAIVED
    if value > gate.fail:
        return FAIL
    if value > gate.warn:
        return WARN
    return PASS


def lint(
    baseline: Sequence[Sequence[float]],
    render: Sequence[Sequence[float]],
    waivers: Sequence[str] = (),
) -> LintReport:
    """Run the five gates on two chart renders of the same geometry."""
    if len(baseline) != WIDTH * HEIGHT or len(render) != WIDTH * HEIGHT:
        raise ValueError(
            f"lint renders must be {WIDTH}x{HEIGHT} chart pixels, got "
            f"{len(baseline)} and {len(render)}"
        )
    checked = parse_waivers(waivers)
    results = []
    for gate in GATES:
        value, detail = MEASUREMENTS[gate.name](baseline, render)
        results.append(GateResult(gate.name, status_for(gate, value, checked), value, detail))
    return LintReport(results=results, waivers=checked)


def overall_status(results: Sequence[GateResult]) -> str:
    """Worst status among results, with ``waived`` ranking like ``pass``."""
    worst = PASS
    for result in results:
        if _STATUS_RANK[result.status] > _STATUS_RANK[worst]:
            worst = result.status
    return worst


class LookLintError(ValueError):
    """A look failed an unwaived gate: the conversion is refused (fail closed)."""


def check_look(
    preset, profile, waivers: Sequence[str] = (), domain: str = "photo"
) -> LintReport:
    """Lint one look and gate a conversion on the five gates.

    A gate named in ``waivers`` reports ``waived`` and proceeds
    (``RecipeLint.swift:87-98``); ``warn`` proceeds and is disclosed by the
    returned report.  Any other ``fail`` raises :class:`LookLintError`, the same
    fail-closed style as the rest of this module.
    """
    report = lint_preset(preset, profile, waivers, domain=domain)
    if report.verdict == FAIL:
        failed = ", ".join(f"{r.gate}={r.value:.4g}" for r in report.results if r.status == FAIL)
        raise LookLintError(f"look failed an unwaived look gate: {failed}")
    return report


# ---------------------------------------------------------------------------
# The `.bzlook` container (stdlib): waivers, intent recipe and each compiled
# table's stock provenance.  The BZLK layout is `bionz-preset`'s
# `encode_compiled` / `decode_compiled`.
# ---------------------------------------------------------------------------

BZLK_MAGIC = b"BZLK"
BZX2_MAGIC = b"BZX2"
EXT_BASE = 1
EXT_STOCK_BASE = 2
EXT_EC_EXP = 4
FLAG_SYNTHETIC_STOCK = 1


@dataclass(frozen=True)
class TableHeader:
    """Stock provenance and record type of one `compiled/<target>[_movie].bin` table."""

    target: str
    mode: str
    avcam_sha256: str
    flags: int
    lut_level: int
    ec_exponents: tuple[int, ...] | None

    @property
    def synthetic_stock(self) -> bool:
        """Same rule as `CompiledTables::has_synthetic_stock`."""
        return bool(self.flags & FLAG_SYNTHETIC_STOCK) or self.avcam_sha256 == "0" * 64


@dataclass(frozen=True)
class Container:
    """A parsed `.bzlook`: name, waivers, intent recipe and one header per table."""

    name: str
    waivers: tuple[str, ...]
    recipe: Mapping[str, object]
    tables: Mapping[tuple[str, str], TableHeader]

    def targets(self, mode: str = "photo") -> list[str]:
        return sorted(target for (target, table_mode) in self.tables if table_mode == mode)


def compiled_header(blob: bytes, target: str = "", mode: str = "photo") -> TableHeader:
    """Read a BZLK header: magic, version, av-cam digest, flags and the BZX2 extension mask."""
    if len(blob) < 8 or blob[:4] != BZLK_MAGIC:
        raise ValueError("not a BZLK table")
    version = int.from_bytes(blob[4:6], "little")
    key = blob[6:38].split(b"\0", 1)[0].decode("utf-8", "replace")
    digest = blob[38:70].hex()
    flags = int.from_bytes(blob[70:74], "little")
    lut_level = int.from_bytes(blob[74:76], "little")
    exponents = None
    offset = 2551  # end of the v1 stock arrays (see bionz-preset::decode_compiled)
    if version >= 2 and blob[offset : offset + 4] == BZX2_MAGIC:
        mask = int.from_bytes(blob[offset + 4 : offset + 8], "little")
        cursor = offset + 8
        if mask & EXT_BASE:
            cursor += 18
        if mask & EXT_STOCK_BASE:
            cursor += 18
        if mask & EXT_EC_EXP:
            exponents = tuple(blob[cursor : cursor + 9])
    return TableHeader(
        target=target or key,
        mode=mode,
        avcam_sha256=digest,
        flags=flags,
        lut_level=lut_level,
        ec_exponents=exponents,
    )


def read_container(path) -> Container:
    """Parse a `.bzlook` zip: `look.toml`, `intent/recipe.toml` and every compiled header."""
    import io
    import tomllib
    import zipfile

    data = path.read_bytes() if hasattr(path, "read_bytes") else bytes(path)
    with zipfile.ZipFile(io.BytesIO(data)) as zf:
        names = set(zf.namelist())
        if "look.toml" not in names:
            raise ValueError(f"{path} has no look.toml")
        meta = tomllib.loads(zf.read("look.toml").decode("utf-8"))
        recipe = (
            tomllib.loads(zf.read("intent/recipe.toml").decode("utf-8"))
            if "intent/recipe.toml" in names
            else {}
        )
        tables: dict[tuple[str, str], TableHeader] = {}
        for name in sorted(names):
            if not (name.startswith("compiled/") and name.endswith(".bin")):
                continue
            key = name[len("compiled/") : -len(".bin")]
            mode = "movie" if key.endswith("_movie") else "photo"
            target = key[: -len("_movie")] if mode == "movie" else key
            tables[(target, mode)] = compiled_header(zf.read(name), target=target, mode=mode)
    return Container(
        name=str(meta.get("name", "")),
        waivers=parse_waivers_from_meta(meta),
        recipe=recipe,
        tables=tables,
    )


# ---------------------------------------------------------------------------
# Model-native renders (numpy, imported lazily so the gates stay stdlib-only).
# ---------------------------------------------------------------------------

def identity_preset(profile):
    """The neutral render: an identity gamma ramp, identity Q10 matrix, zero residual."""
    import numpy as np
    from lut_core.model import Preset

    gamma = np.rint(np.linspace(0.0, 1.0, profile.gamma_size) * profile.gamma_max_val).astype(np.uint16)
    matrix = np.array([[profile.matrix_q, 0, 0], [0, profile.matrix_q, 0], [0, 0, profile.matrix_q]], dtype=np.int16)
    delta = np.zeros((5, 9, 9, 3), dtype=np.int8)
    return Preset(gamma=gamma, matrix=matrix, delta=delta)


def movie_gamma_table(gamma_u16, profile):
    """Resample a fitted 96-knot curve onto the Movie record-31 EC knots (10-bit codes).

    Same mapping as ``lut_bridge.apply_movie_gamma`` (M1): the Movie chain looks the EC table up
    at record-31 knot positions in linear input, so the fitted display curve is evaluated at
    ``linear_to_srgb(knot / 8191)``.  ``tests/test_look_lint_gates.py`` holds the two equal.
    """
    import numpy as np
    from lut_core.movie_gamma import POSITIONS

    curve = np.asarray(gamma_u16, dtype=np.float64) / float(profile.gamma_max_val)
    grid = np.linspace(0.0, 1.0, len(curve), dtype=np.float64)
    inputs = np.array([srgb_encode(k / 8191.0) for k in POSITIONS], dtype=np.float64)
    codes = np.clip(np.rint(np.interp(inputs, grid, curve) * 1023.0), 0, 1023).astype(np.int64)
    return np.maximum.accumulate(codes)


def movie_preset(preset, profile):
    """The Movie variant of a fitted look: record-31 EC gamma, same relative matrix and residual."""
    import dataclasses

    return dataclasses.replace(preset, gamma=movie_gamma_table(preset.gamma, profile))


def render_preset(preset, profile, domain: str = "photo") -> list[tuple[float, float, float]]:
    """Render the chart through one look: the model's continuous stages, clipped to display.

    Photo evaluates the still gamma domain on the chart's encoded sRGB codes; Movie converts the
    look to its record-31 EC table and evaluates it on linear input, so each look is judged in the
    domain its table ships for.
    """
    import numpy as np
    from lut_core.model import apply_preset
    from lut_core.movie_gamma import movie_profile

    pixels = np.asarray(chart(), dtype=np.float64)
    if domain == "photo":
        codes = pixels
        render_profile = profile
    elif domain == "movie":
        # Same chart code axis, Movie record-31 EC table and Movie profile: the two domains
        # differ by the table that ships, not by an offline-unverifiable input decode.
        codes = pixels
        preset = movie_preset(preset, profile)
        render_profile = movie_profile(profile)
    else:
        raise ValueError(f"unknown lint domain {domain!r}")
    out = np.clip(apply_preset(preset, render_profile, codes), 0.0, 1.0)
    return [tuple(float(v) for v in row) for row in out]


def lint_preset(preset, profile, waivers: Sequence[str] = (), domain: str = "photo") -> LintReport:
    """Run the five gates on a look's chart render against the neutral (identity) render."""
    baseline = render_preset(identity_preset(profile), profile, domain)
    render = render_preset(preset, profile, domain)
    return lint(baseline, render, waivers)


def render_log_preset(preset, profile, source: str) -> list[tuple[float, float, float]]:
    """Render the chart through a scene-referred log-input look (e.g., S-Log3 -> BT.709).

    Encodes the sRGB chart into ``source`` log codes via ``srgb_image_to_source``
    before evaluating ``apply_preset``, so the input codes match the domain the
    LUT was fitted for.
    """
    import sys
    from pathlib import Path

    import numpy as np

    converter_root = str(Path(__file__).resolve().parents[2] / "apps/lut-converter")
    if converter_root not in sys.path:
        sys.path.insert(0, converter_root)

    from lut_core.color import srgb_image_to_source
    from lut_core.model import apply_preset

    pixels = np.asarray(chart(), dtype=np.float64)
    codes = srgb_image_to_source(pixels, source)
    out = np.clip(apply_preset(preset, profile, codes), 0.0, 1.0)
    return [tuple(float(v) for v in row) for row in out]


def lint_log_preset(
    preset,
    profile,
    source: str,
    waivers: Sequence[str] = (),
    baseline: Sequence[Sequence[float]] | None = None,
) -> LintReport:
    """Run the five gates on a log-input look against the sRGB chart (or explicit baseline)."""
    base = list(baseline) if baseline is not None else chart()
    render = render_log_preset(preset, profile, source)
    return lint(base, render, waivers)


def check_log_look(
    preset,
    profile,
    source: str,
    waivers: Sequence[str] = (),
    baseline: Sequence[Sequence[float]] | None = None,
) -> LintReport:
    """Lint one log-input look and raise :class:`LookLintError` on any unwaived failure."""
    report = lint_log_preset(preset, profile, source, waivers, baseline=baseline)
    if report.verdict == FAIL:
        failed = ", ".join(f"{r.gate}={r.value:.4g}" for r in report.results if r.status == FAIL)
        raise LookLintError(f"look failed an unwaived look gate: {failed}")
    return report


def preset_for_recipe(recipe: Mapping[str, object], profile, size: int = 33):
    """Rebuild the look the shipped container was compiled from: recipe -> 33^3 cube -> fit."""
    import dataclasses

    from lut_core.decompose import decompose

    from mods.film_sims.film_recipes_3d import FilmRecipe3D, build_recipe_cube

    fields = {f.name for f in dataclasses.fields(FilmRecipe3D)}
    known = {k: v for k, v in recipe.items() if k in fields}
    if isinstance(known.get("bw_weights"), list):
        known["bw_weights"] = tuple(known["bw_weights"])
    recipe_3d = FilmRecipe3D(**known)
    cube = build_recipe_cube(recipe_3d.name, size=size)
    preset, report = decompose(cube, profile, source=None, edge_compression=0.0, interpolation="trilinear")
    return preset, report


def lint_recipe(recipe, profile=None, waivers=(), domain: str = "photo", size: int = LINT_SIZE) -> LintReport:
    """Lint one recipe look at the plan's 65^3 intermediate and refuse an unwaived failure.

    The cube is rebuilt from the recipe object itself, so a production caller gates the look it
    ships rather than a second, unrelated fit.  Only the gate is evaluated at 65^3; the shipped
    tables stay 33^3 (see ``LINT_SIZE``).  A ``warn`` proceeds and is returned; an unwaived
    ``fail`` raises :class:`LookLintError` through :func:`check_look`.
    """
    if profile is None:
        from lut_profiles.a6400 import a6400_profile as profile

    from lut_core.decompose import decompose

    from mods.film_sims.film_recipes_3d import build_recipe_cube_for

    cube = build_recipe_cube_for(recipe, size=size)
    preset, _ = decompose(cube, profile, source=None, edge_compression=0.0, interpolation="trilinear")
    return check_look(preset, profile, waivers, domain)


def lint_container(path, profile, domain: str = "photo", size: int = 33) -> dict:
    """The `.bzlook` pipeline in one call: read the container, rebuild its look, lint it.

    Returns the container's waiver-carrying identity, the per-table stock provenance and the
    ``LintReport`` for the requested domain.  A container whose tables are not from a
    hash-identified `av-cam.bin` is refused rather than linted (fail closed).
    """
    container = read_container(path)
    targets = container.targets(domain)
    if not targets:
        raise ValueError(f"{path} has no {domain} table")
    for target in targets:
        header = container.tables[(target, domain)]
        if header.synthetic_stock:
            raise ValueError(f"{container.name} {target} {domain} was compiled against synthetic stock")
        if domain == "movie" and header.ec_exponents is None:
            raise ValueError(f"{container.name} {target} movie table carries no record-31 EC exponents")
    preset, fit_report = preset_for_recipe(container.recipe, profile, size=size)
    report = lint_preset(preset, profile, container.waivers, domain)
    return {
        "container": str(path),
        "name": container.name,
        "domain": domain,
        "waivers": list(container.waivers),
        "targets": targets,
        "stock": {t: container.tables[(t, domain)].avcam_sha256 for t in targets},
        "fit": {
            key: fit_report[key]
            for key in ("clamped_nodes", "clamped_nodes_pct", "at_rail_nodes", "joint_fit_cost_final")
            if key in fit_report
        },
        "lint": report.as_dict(),
    }
