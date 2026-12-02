"""Offline verification harness for user-downloaded official Fujifilm LUTs.

The official Fujifilm ``.cube`` packs are *measurement ground truth*, not shipped
assets: they are downloaded by the user from the terms-gated portal
(https://fujifilm-x.com/global/support/download/lut/, personal noncommercial
use), dropped into the gitignored ``artifacts/external/fujifilm-official-luts/``
and never committed or redistributed (decision D-013).  This module never
downloads anything and never writes inside the source archives.

Scope of one run, per selected cube, each stage recorded independently:

``classify``   ``lut_core.aces_fuji.detect_fuji_space`` on the ``#FUJIFILM`` /
               ``#Gamma:`` / ``#Gamut:`` header evidence only.  A missing,
               contradictory or content-only header is an error, never a guess.
``bridge``     ``lut_core.aces_fuji.bridge_cube`` to S-Gamut3.Cine (ev 0.0,
               no Kelvin map) so the file is re-based onto the Sony S-Log3
               input domain.  Runs fully offline; no asset is needed.
``fit+lint``   ``mods.film_sims.lut_bridge.convert_fuji_look`` with
               ``waivers=()``, which fits the ISP tables and enforces the M2
               five-gate look lint.  This needs the stock tables from an
               ``av-cam.bin`` whose SHA-256 verifies, whose identity maps to an
               evidence-pinned EC/FC offset profile, and whose tables pass the
               offset sanity gate; otherwise the stage is recorded
               ``unavailable`` with the exact path, identity and failed numbers.
               An unwaived gate failure is recorded with its full gate report:
               it is a finding, never suppressed or auto-waived.
``metrics``    Only computed where the fit stage returned exactly ``ok`` and
               the gate measured the same preset the metrics would measure:
               33^3 lattice comparison of the bridged cube (reference) against
               the fitted pipeline (``simulate_8bit(apply_ycc(...))``, the same
               comparison path ``_fit_cube_python`` uses) plus skin-patch hue
               error and neutral-axis chroma over the grey ramp.  Otherwise the
               stage is recorded ``unavailable`` with the fit status and reason.

Stage statuses are not interchangeable.  ``unavailable`` is input driven (no
verified ``av-cam.bin``, an unbridgeable header, a declined live-matrix
override); ``error`` means a stage ran and failed, including an unexpected
internal exception, which is flagged ``internal: true`` and counted in the
report's ``errors_summary``; ``lint-fail`` is a finding, not an error.  A run
with recorded errors still exits ``0`` (the report is the receipt) and shouts
on stderr.  Writes are confined to :data:`WRITE_ROOT` (``artifacts/``): a drop
folder, report path or ``--init`` target outside it is refused with exit ``2``
and an honest message, never silently written.

Preset matching is report-only: candidate names among the ten shipped Fujifilm
``.bzlook`` presets and ``film_recipes_3d.RECIPES_3D`` are matched by
normalised name substring.  No preset-vs-LUT delta E is computed here because
the input-domain equivalence of a photographic recipe and an official log LUT
is unproven (that is a later checkpoint).

Stock tables are read only from a byte-identical image: this module hashes the
candidate itself (``load_stock_tables`` skips its assertion on explicit paths),
accepts it only when the digest matches a pinned identity, then reads the 96
entry EC/FC curves at that release's own offsets and refuses them unless the
curves are monotone, in range and the stock matrices compose at Q10 unity.

Usage (from the repository root)::

    python3 -m mods.film_sims.verify_official_luts --init
    python3 -m mods.film_sims.verify_official_luts
    python3 -m mods.film_sims.verify_official_luts --avcam PATH [--avcam-sha256 HEX]

Exit codes: ``0`` report written (per-file errors live inside it), ``2`` drop
folder missing or holding no ``.zip`` / ``.cube`` input, or a requested write
path outside ``WRITE_ROOT`` (no report fabricated in either case).
"""
from __future__ import annotations

import argparse
import hashlib
import importlib.util
import json
import platform
import shutil
import struct
import subprocess
import sys
import zipfile
from dataclasses import dataclass
from datetime import datetime, timezone
from pathlib import Path, PurePosixPath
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
)
from lut_core.color import (  # noqa: E402
    COLORCHECKER_SRGB,
    delta_e00,
    delta_e76,
    display_rgb_to_lab,
    srgb_eotf,
    typical_mask,
)
from lut_core.cube import Cube, parse_cube  # noqa: E402
from lut_core.decompose import decompose  # noqa: E402
from lut_core.metrics import validation_samples  # noqa: E402
from lut_core.model import apply_ycc, simulate_8bit  # noqa: E402
from lut_profiles.a6400 import a6400_profile  # noqa: E402

from mods.film_sims.film_recipes_3d import (  # noqa: E402
    build_recipe_cube,
    list_recipes_3d,
)
from mods.film_sims.look_lint import (  # noqa: E402
    LookLintError,
    lint_log_preset,
    read_container,
)
# ``_compose_stock_matrix`` is the fit's own Q10 composition helper, so the
# sanity gate reuses identical arithmetic instead of re-deriving fixed point.
from mods.film_sims.lut_bridge import (  # noqa: E402
    _compose_stock_matrix,
    convert_fuji_look,
)
_DEFAULT_CONVERT_FUJI_LOOK = convert_fuji_look
from mods.film_sims.studio_core import (  # noqa: E402
    STOCK_A0,
    STOCK_A1,
    STOCK_B2,
    TARGETS,
    get_target,
    load_stock_tables,
)

ROOT = Path(__file__).resolve().parents[2]
# Every write this harness performs - the drop folder, the extracted members,
# the reports and the ``--init`` target - must resolve inside this root (the
# documented boundary is "no writes outside ``artifacts/``").  Tests monkeypatch
# the module attribute to a temporary directory.
WRITE_ROOT = ROOT / "artifacts"
DROP_DIR = ROOT / "artifacts/external/fujifilm-official-luts"
REPORT_DIR = ROOT / "artifacts/analysis/fuji-official-luts"
EXTRACTED_DIRNAME = "extracted"
DROP_README = "README.md"
SCHEMA = "fuji-official-luts-report/v1"

# The ten Japanese Fujifilm simulation presets shipped in ``presets/``; the
# Kodak/Vision 3 stocks in the same folder are not Fujifilm simulations.
FUJI_PRESETS = (
    "acros",
    "astia",
    "classic-chrome",
    "classic-neg",
    "eterna",
    "eterna-bleach-bypass",
    "nostalgic-neg",
    "pro-negative",
    "reala-ace",
    "velvia",
)

# ``metrics`` input domain: the bridged cube is an S-Log3 / S-Gamut3.Cine cube,
# so the validation sample sets are encoded with that source curve.
PROFILE_SOURCE = "S-Log3 / S-Gamut3.Cine"
METRICS_GRID = 33
# Bridge parameters, shared by the recorded ``bridge`` stage and the fit stage so
# both describe the same S-Log3 domain (spec: default ev 0.0, no Kelvin map).
BRIDGE_TARGET = "S-Gamut3.Cine"
BRIDGE_EV = 0.0

# ``lut_bridge.fit_cube_to_isp`` fits and lints a Rust ``bionz_isp`` preset when
# that module is importable, while this harness measures with the Python
# ``lut_core.decompose`` preset.  The two fits are not the same object, so the
# M2 gate and the metrics could describe different looks; when the Rust path is
# active the harness records both sources and withholds metrics.
GATE_PRESET_RUST = "bionz_isp"
MEASURED_PRESET_SOURCE = "lut_core.decompose"
GATE_PARITY_REASON = (
    f"the M2 gate linted the {GATE_PRESET_RUST} preset while the metrics would "
    f"measure the {MEASURED_PRESET_SOURCE} preset; different fits, so no delta E "
    "is reported (metrics_parity)")

# Expected input-domain failures.  Anything else raised inside a stage is an
# internal regression: it is recorded as ``status: "error"`` with
# ``internal: True`` and counted in ``errors_summary`` instead of masquerading
# as an input problem.
INPUT_ERRORS: tuple[type[BaseException], ...] = (
    ValueError, TypeError, KeyError, IndexError, OSError,
)


class WriteConfinementError(ValueError):
    """A requested write path resolves outside :data:`WRITE_ROOT`."""


def write_root() -> Path:
    """The resolved root every harness write must stay inside."""
    return Path(WRITE_ROOT).resolve()


def confine_write(path: Path, label: str) -> Path:
    """Resolve ``path`` and refuse it unless it stays inside ``WRITE_ROOT``.

    ``resolve()`` follows symlinks, so a link pointing out of the root is
    refused as well.  A refusal never creates the directory or file.
    """
    root = write_root()
    target = Path(path).resolve()
    if target != root and not target.is_relative_to(root):
        raise WriteConfinementError(
            f"{label} {target} is outside the write root {root}: the harness "
            "writes only below artifacts/")
    return target


def mkdir_confined(path: Path, label: str) -> Path:
    """Create ``path`` and its parents, but only below :data:`WRITE_ROOT`.

    The directory is created on the *resolved* path :func:`confine_write`
    returns, so nothing is created before the confinement check passes and the
    caller writes into exactly the location that was checked.  The resolved path
    is returned.
    """
    target = confine_write(path, label)
    target.mkdir(parents=True, exist_ok=True)
    return target


def write_text_confined(path: Path, text: str, label: str, *,
                        encoding: str = "utf-8") -> Path:
    """Write ``text`` to ``path`` only when confinement allows it.

    A path that *is* a symlink is refused outright, even when the link resolves
    inside :data:`WRITE_ROOT`: the harness never writes through a link, because
    resolving first and writing second gives a retargetable file a window in
    which the checked target and the written target differ.  Otherwise
    :func:`confine_write` decides and its resolved target is the one written.
    """
    candidate = Path(path)
    if candidate.is_symlink():
        raise WriteConfinementError(
            f"{label} {candidate} is a symlink: the harness never writes through "
            "a link, even one that resolves inside the write root; remove it and "
            "re-run")
    target = confine_write(candidate, label)
    target.write_text(text, encoding=encoding)
    return target


def gate_preset_source() -> str:
    """Which preset ``lut_bridge`` lints: the Rust module when it is importable."""
    try:
        available = importlib.util.find_spec(GATE_PRESET_RUST) is not None
    except (ImportError, ValueError):  # pragma: no cover - broken finder only
        available = False
    return GATE_PRESET_RUST if available else MEASURED_PRESET_SOURCE


_MEMBER_SKIP_REASONS = {
    "non-cube-member": "not a .cube file",
    "directory-entry": "ZIP directory entry, not a file",
    "path-traversal": "member path escapes the drop folder",
    "17grid": "17^3 grid: too coarse for accuracy measurement",
    "hlg": "HLG variant: not a BT.709 display transform",
    "wdr": "WDR variant: not a BT.709 display transform",
    "no-grid-marker": "filename carries no 33grid/65grid marker",
    "no-709-marker": "filename carries no BT.709 marker",
}

# Decision D-015.  The official packs name their simulation looks without a
# BT.709 marker (``FLog2_to_ETERNA_33grid_V.1.00.cube``), so a ladder that only
# accepts ``709`` skips exactly the members the preset cross-check needs.
#
# These tokens are ENUMERATED from the retained inventory of the five packs the
# user downloaded, not guessed from the decision text: every ``no-709-marker``
# member of ``artifacts/tests/fuji-cp2/inventory.txt`` reduces to one of the ten
# names below once separators and case are folded away --
#
#   ACROS         inventory.txt:14,28,49,63    REALA-ACE   inventory.txt:23,37,58,72
#   ASTIA         inventory.txt:15,29,50,64    Velvia      inventory.txt:24,38,59,73
#   CLASSIC-CHROME  inventory.txt:16,30,51,65  ETERNA-BB   inventory.txt:18,32,53,67
#   CLASSIC-Neg.  inventory.txt:17,31,52,66    ETERNA      inventory.txt:19,33,54,68
#   PRO-Neg.Std   inventory.txt:21,35,56,70    PROVIA      inventory.txt:22,36,57,71
#
# ``NOSTALGIC-NEG``, ``MONOCHROME`` and ``SEPIA`` are named in D-015's example
# list but no pack ships such a cube (``body_coverage.md``), so they are
# deliberately absent: the enumeration follows the receipt, not the example.
# Order is by descending normalized length so the most specific token names the
# match (``eterna-bb`` before ``eterna``); a test asserts both the tuple and
# that order.
SIMULATION_TOKENS = (
    "classic-chrome",
    "classic-neg",
    "eterna-bb",
    "reala-ace",
    "eterna",
    "pro-neg",
    "provia",
    "velvia",
    "acros",
    "astia",
)


# ---------------------------------------------------------------------------
# Selection rules
# ---------------------------------------------------------------------------

@dataclass(frozen=True)
class Selection:
    """Keep/skip decision for one candidate ``.cube``, with its reason."""

    keep: bool
    reason: str
    detail: str

    def as_dict(self) -> dict[str, Any]:
        return {"decision": "keep" if self.keep else "skip",
                "reason": self.reason, "detail": self.detail}


def grid_marker(name: str) -> str | None:
    """The ``33grid``/``65grid`` marker in ``name``'s basename (65grid wins)."""
    lower = PurePosixPath(str(name).replace("\\", "/")).name.lower()
    return "65grid" if "65grid" in lower else ("33grid" if "33grid" in lower else None)


def simulation_token(name: str) -> str | None:
    """The Fujifilm simulation token in ``name``'s basename, or ``None``.

    Case and separators (``-``, ``_``, space, ``.``) are folded away before the
    substring test, so ``CLASSIC-Neg.``, ``CLASSIC_NEG`` and ``ClassicNeg`` all
    match the same token.  Only the basename is inspected, so a pack's directory
    name never decides a look.
    """
    key = normalize_name(PurePosixPath(str(name).replace("\\", "/")).name)
    for token in SIMULATION_TOKENS:
        if normalize_name(token) in key:
            return token
    return None


def select_member(name: str) -> Selection:
    """Classify a candidate file name against the documented selection rules.

    The rules are filename based on purpose: the official packs name their
    variants explicitly (``33grid``/``65grid``, ``BT.709``, ``HLG``, ``WDR``,
    ``17grid``) and the cube content cannot tell a 33-grid BT.709 build from a
    17-grid one.  Only the member **basename** is matched, so a parent
    directory called ``65grid/`` can never decide a ``33grid`` file (and vice
    versa); order matters and is reported in ``SELECTION_RULES``.
    """
    posix = PurePosixPath(name.replace("\\", "/"))
    parts = posix.parts
    if posix.is_absolute() or ".." in parts:
        return Selection(False, "path-traversal", _MEMBER_SKIP_REASONS["path-traversal"])
    if name.endswith("/"):
        return Selection(False, "directory-entry", _MEMBER_SKIP_REASONS["directory-entry"])
    lower = posix.name.lower()
    if not lower.endswith(".cube"):
        return Selection(False, "non-cube-member", _MEMBER_SKIP_REASONS["non-cube-member"])
    for token in ("17grid", "hlg", "wdr"):
        if token in lower:
            return Selection(False, token, _MEMBER_SKIP_REASONS[token])
    grid = grid_marker(posix.name)
    if grid is None:
        return Selection(False, "no-grid-marker", _MEMBER_SKIP_REASONS["no-grid-marker"])
    if "709" not in lower:
        token = simulation_token(posix.name)
        if token is not None:
            return Selection(
                True, "simulation-look",
                f"{grid} cube for the Fujifilm simulation look {token!r}")
        return Selection(False, "no-709-marker", _MEMBER_SKIP_REASONS["no-709-marker"])
    return Selection(True, f"{grid}-bt709", f"{grid} BT.709 cube")


SELECTION_RULES = (
    "path-traversal members are rejected before anything is written",
    "ZIP directory entries are skipped",
    "only .cube members are considered",
    "every marker is matched against the member basename only, never the "
    "parent directory path",
    "17grid members are skipped (too coarse for accuracy measurement)",
    "HLG members are skipped (not a BT.709 display transform)",
    "WDR members are skipped (not a BT.709 display transform)",
    "members whose basename carries no 33grid/65grid marker are skipped",
    "members whose basename carries no BT.709 marker are skipped",
    "after the BT.709 skip, a basename carrying a known Fujifilm simulation "
    "token (SIMULATION_TOKENS) is kept with reason simulation-look: the packs "
    "name simulation looks without a BT.709 marker",
    "a basename with 65grid wins over 33grid; 33grid/65grid BT.709 members are kept",
)


# ---------------------------------------------------------------------------
# Input scan
# ---------------------------------------------------------------------------

@dataclass(frozen=True)
class MemberCandidate:
    name: str
    selection: Selection


@dataclass(frozen=True)
class InputSource:
    kind: str  # "zip" | "cube"
    path: Path
    members: tuple[MemberCandidate, ...]


class ExtractionPathError(ValueError):
    """A ZIP member would be written outside the extraction root."""


def is_own_output(drop: Path, path: Path) -> bool:
    """True when ``path`` lives under ``<drop>/extracted`` (harness output)."""
    try:
        rel = path.relative_to(drop)
    except ValueError:
        return True
    return bool(rel.parts) and rel.parts[0] == EXTRACTED_DIRNAME


def scan_inputs(drop: Path) -> list[InputSource]:
    """List ``.zip`` and loose ``.cube`` inputs under the drop folder.

    Everything below ``<drop>/extracted`` is harness output from an earlier run
    and is deliberately excluded so a re-run cannot count it twice.
    """
    drop = Path(drop)
    sources: list[InputSource] = []
    for path in sorted(drop.rglob("*.zip")):
        if not path.is_file() or is_own_output(drop, path):
            continue
        sources.append(InputSource("zip", path, tuple(_zip_members(path))))
    for path in sorted(drop.rglob("*")):
        if not path.is_file() or path.suffix.lower() != ".cube":
            continue
        if is_own_output(drop, path):
            continue
        rel = path.relative_to(drop).as_posix()
        sources.append(InputSource("cube", path, (MemberCandidate(rel, select_member(rel)),)))
    return sources


def _zip_members(path: Path) -> list[MemberCandidate]:
    try:
        with zipfile.ZipFile(path) as archive:
            infos = archive.infolist()
    except (OSError, zipfile.BadZipFile) as exc:
        return [MemberCandidate("<archive>", Selection(False, "unreadable-zip",
                                                       f"{type(exc).__name__}: {exc}"))]
    return [MemberCandidate(info.filename, select_member(info.filename)) for info in infos]


# ---------------------------------------------------------------------------
# Extraction
# ---------------------------------------------------------------------------

def _inside(root: Path, candidate: Path) -> Path:
    root = Path(root).resolve()
    target = candidate.resolve()
    if target != root and not target.is_relative_to(root):
        raise ExtractionPathError(
            f"refusing to write {target} outside {root}")
    return target


def extract_member(archive: zipfile.ZipFile, member: str, dest_root: Path) -> Path:
    """Copy one archive member below ``dest_root``; never follow archive paths.

    Three independent gates: the member name is rejected when it is absolute or
    holds a ``..`` component, ``dest_root`` itself must be inside
    :data:`WRITE_ROOT`, and the resolved destination is verified to stay inside
    ``dest_root``.  The archive itself is only opened for reading.
    """
    posix = PurePosixPath(member.replace("\\", "/"))
    parts = [part for part in posix.parts if part not in ("", ".")]
    if posix.is_absolute() or not parts or ".." in parts or member.endswith("/"):
        raise ExtractionPathError(f"member {member!r} does not name a safe relative file")
    dest_root = confine_write(dest_root, "extraction root")
    dest = _inside(dest_root, dest_root.joinpath(*parts))
    dest.parent.mkdir(parents=True, exist_ok=True)
    with archive.open(member) as src, dest.open("wb") as out:
        shutil.copyfileobj(src, out)
    return dest


# ---------------------------------------------------------------------------
# Stock tables: identity-verified av-cam.bin and offset sanity gate
# ---------------------------------------------------------------------------
#
# ``studio_core.load_stock_tables`` skips its hash assertion when a path is
# passed explicitly, so this module verifies identity itself, every time, and
# maps the verified SHA-256 to an evidence-pinned offset profile.  The offsets
# are NOT interchangeable between Sony CE Linux releases: the packaged retail
# 8.2.5.7 image (``90d515cf...``) stores the photo EC/FC stock tables at
# PA 0x03E3E6CC / 0x03E784F0 (``tools/research/emit_stock_rs_8257.py``, live
# 8.2.5.7 tables E0802), while the 8.2.6.0 captures store them at the
# ``TargetProfile`` offsets.  Reading one image at the other's offsets yields
# non-monotone garbage, which the sanity gate below refuses.

IMAGE_BASE_PA = 0x035C6000
PACKAGED_AVCAM = ROOT / "emulators/qemu-a6400/data/av-cam.bin"
PACKAGED_MANIFEST = ROOT / "emulators/qemu-a6400/data/manifest.json"
PACKAGED_AVCAM_SHA256 = "90d515cfec8b936f1ba9a69dcac462816b880297752a652474d67c4bba39125e"

# Only the exact byte strings below are read, and only at their own offsets.
STOCK_MATRIX_EVIDENCE = "mods/film_sims/studio_core.py STOCK_A0/A1/B2 (E0505)"


def matrix_provenance(stock: dict[str, list[int]] | None, target: str) -> dict[str, Any]:
    """Where the A0/A1/B2 stock matrices in ``stock`` actually came from.

    ``studio_core.load_stock_tables`` silently replaces those three matrices with
    ``data["live"]`` / ``matrix_table`` rows when the target's
    ``live_json_path`` exists (``studio_core.py:388-392``), so a live file can
    outvote the verified image.  This compares the returned rows with the
    pinned constants: any difference marks the override as active, which the
    fit stage refuses unless ``--allow-live-matrices`` is explicit.
    """
    profile = get_target(target)
    bases = {"a0": STOCK_A0, "a1": STOCK_A1, "b2": STOCK_B2}
    replaced: list[str] = []
    for key, base in bases.items():
        rows = (stock or {}).get(f"{key}_stock")
        if rows is not None and list(rows) != list(base):
            replaced.append(key)
    active = bool(replaced)
    return {
        "source": "live-json-override" if active else "av-cam-stock-constants",
        "active": active,
        "replaced": replaced,
        "live_json_path": _rel(profile.live_json_path),
        "live_json_present": profile.live_json_path.is_file(),
        "override_code": "mods/film_sims/studio_core.py:388-392 "
                         "`if prof.live_json_path.is_file(): ... "
                         "_load_matrix_row(live, \"A0\", STOCK_A0)`",
        "evidence": STOCK_MATRIX_EVIDENCE,
    }


@dataclass(frozen=True)
class OffsetProfile:
    """Evidence-pinned EC/FC table addresses for one verified av-cam.bin."""

    key: str
    image_sha256: str
    target: str
    ec_pa: int
    fc_pa: int
    evidence: str

    def as_dict(self) -> dict[str, Any]:
        return {"key": self.key, "image_sha256": self.image_sha256, "target": self.target,
                "image_base_pa": f"0x{IMAGE_BASE_PA:08x}",
                "ec_pa": f"0x{self.ec_pa:08x}", "fc_pa": f"0x{self.fc_pa:08x}",
                "evidence": self.evidence}


OFFSET_PROFILES = (
    OffsetProfile(
        "a6400-8257", PACKAGED_AVCAM_SHA256, "a6400", 0x03E3E6CC, 0x03E784F0,
        "tools/research/emit_stock_rs_8257.py (ILCE-6400 public updater 8.2.5.7 "
        "stock tables, live-verified E0802)"),
    OffsetProfile(
        "a6400-8260", "dd8f8d0cc74ad4b70100e5728cf8b159b5155e7fb50eaf1147b99c9054740209",
        "a6400", 0x03E55330, 0x03E8F154,
        "mods/film_sims/studio_core.py TARGETS['a6400'] (8.2.6.0 capture)"),
    OffsetProfile(
        "a6100-8260", "58b2118db858f3eb1594ae6cef3f628b7fa3cc6db9173b094565535d48e6ff9e",
        "a6100", 0x03E553B0, 0x03E8F1D4,
        "mods/film_sims/studio_core.py TARGETS['a6100'] (8.2.6.0 capture)"),
)
PROFILE_BY_SHA = {profile.image_sha256: profile for profile in OFFSET_PROFILES}


@dataclass(frozen=True)
class StockCandidate:
    label: str
    path: Path
    expected_sha256: str | None
    expected_source: str


@dataclass(frozen=True)
class StockState:
    target: str
    path: Path
    stock: dict[str, list[int]] | None
    reason: str | None
    candidates: list[dict[str, Any]]
    identity: dict[str, Any] | None = None
    sanity: dict[str, Any] | None = None
    matrix_source: dict[str, Any] | None = None

    @property
    def available(self) -> bool:
        return self.stock is not None

    def as_dict(self) -> dict[str, Any]:
        return {
            "status": "available" if self.available else "unavailable",
            "target": self.target,
            "checked_path": str(self.path),
            "reason": self.reason,
            "candidates": self.candidates,
            "identity": self.identity,
            "sanity": self.sanity,
            "matrix_source": self.matrix_source,
        }


def packaged_avcam_sha256(manifest: Path = PACKAGED_MANIFEST) -> tuple[str, str]:
    """The manifest-recorded identity of the packaged image, with its source."""
    try:
        data = json.loads(Path(manifest).read_text(encoding="utf-8"))
        for entry in data.get("outputs", []):
            if entry.get("path") == "av-cam.bin" and entry.get("sha256"):
                return str(entry["sha256"]), _rel(Path(manifest))
    except (OSError, ValueError):
        pass
    return PACKAGED_AVCAM_SHA256, "hard-coded packaged-image identity (manifest unreadable)"


def _sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def _read_u32(image: bytes, pa: int, count: int) -> list[int] | None:
    offset = pa - IMAGE_BASE_PA
    if offset < 0 or offset + count * 4 > len(image):
        return None
    return list(struct.unpack_from(f"<{count}I", image, offset))


def _read_u16(image: bytes, pa: int, count: int) -> list[int] | None:
    offset = pa - IMAGE_BASE_PA
    if offset < 0 or offset + count * 2 > len(image):
        return None
    return list(struct.unpack_from(f"<{count}H", image, offset))


def curve_checks(image: bytes, ec_pa: int, fc_pa: int) -> tuple[dict[str, bool], dict[str, Any]]:
    """Offline shape checks for the 96-entry EC and FC stock curves.

    A table read at the wrong address is not a plausible tone curve: the gates
    are range (10-bit code domain), monotonicity, idempotent cumulative maximum
    (the pipeline's own monotone repair) and a non-zero span.
    """
    ec = _read_u32(image, ec_pa, 96)
    fc = _read_u16(image, fc_pa, 96)
    checks: dict[str, bool] = {"tables_readable": ec is not None and fc is not None}
    numbers: dict[str, Any] = {"ec_pa": f"0x{ec_pa:08x}", "fc_pa": f"0x{fc_pa:08x}"}
    if ec is None or fc is None:
        if ec is None:
            numbers["ec_pa_unreadable"] = True
        if fc is None:
            numbers["fc_pa_unreadable"] = True
        return checks, numbers
    e = np.asarray(ec, dtype=np.float64)
    f = np.asarray(fc, dtype=np.float64)
    for label, values, limit in (("ec", e, 1023 << 6), ("fc", f, 1023)):
        decreases = np.flatnonzero(np.diff(values) < 0)
        checks[f"{label}_in_range"] = bool(((values >= 0) & (values <= limit)).all())
        checks[f"{label}_monotone"] = bool(decreases.size == 0)
        checks[f"{label}_accumulate_identity"] = bool(
            np.array_equal(np.maximum.accumulate(values), values))
        checks[f"{label}_span"] = bool(values[-1] > values[0])
        numbers[label] = {
            "first": float(values[0]), "last": float(values[-1]),
            "min": float(values.min()), "max": float(values.max()),
            "limit": limit,
            "first_decrease_index": int(decreases[0]) if decreases.size else -1,
        }
    return checks, numbers


def matrix_checks(stock: dict[str, list[int]]) -> tuple[dict[str, bool], dict[str, Any]]:
    """Q10 row-sum and composition checks on the stock 3x3 matrices."""
    checks: dict[str, bool] = {}
    row_sums: dict[str, list[int]] = {}
    # Q10 unity: ``_compose_stock_matrix`` divides the relative matrix by matrix_q.
    identity = np.eye(3) * 1024.0
    for name in ("a0", "a1", "b2"):
        rows = list(stock[f"{name}_stock"])
        sums = [int(sum(rows[row * 3:row * 3 + 3])) for row in range(3)]
        row_sums[name] = sums
        checks[f"{name}_row_sums_q10"] = all(abs(total - 1024) <= 1 for total in sums)
        checks[f"{name}_identity_composition"] = (
            _compose_stock_matrix(rows, identity) == rows)
    return checks, {"row_sums": row_sums, "matrix_q": 1024,
                    "evidence": STOCK_MATRIX_EVIDENCE}


def check_offsets(image: bytes, profile: OffsetProfile,
                  stock: dict[str, list[int]]) -> dict[str, Any]:
    """The deciding gate: curve and matrix sanity for one offset profile.

    The other profiles are evaluated on the same bytes and recorded as
    non-applicable cross-checks, so the report shows why this profile was used
    and what the rejected ones would have produced.
    """
    checks, numbers = curve_checks(image, profile.ec_pa, profile.fc_pa)
    matrix, matrix_numbers = matrix_checks(stock)
    checks.update(matrix)
    cross: list[dict[str, Any]] = []
    for other in OFFSET_PROFILES:
        if other.key == profile.key:
            continue
        other_checks, other_numbers = curve_checks(image, other.ec_pa, other.fc_pa)
        cross.append({"profile": other.key, "applies": False,
                      "checks": other_checks, "numbers": other_numbers})
    return {
        "ok": all(checks.values()),
        "profile": profile.as_dict(),
        "checks": checks,
        "numbers": numbers,
        "matrices": matrix_numbers,
        "cross_checks": cross,
    }


def stock_candidates(preferred: str = "a6400", avcam_path: Path | None = None,
                     avcam_sha256: str | None = None) -> list[StockCandidate]:
    """Explicit path, else the TargetProfile paths, else the packaged image."""
    if avcam_path is not None:
        path = Path(avcam_path)
        expected, source = avcam_sha256, "--avcam-sha256"
        if expected is None:
            for key, profile in TARGETS.items():
                if path.resolve() == profile.avcam_default_path.resolve():
                    expected, source = profile.avcam_sha256, f"TARGETS[{key!r}] pin"
                    break
            else:
                if path.resolve() == PACKAGED_AVCAM.resolve():
                    expected, source = packaged_avcam_sha256()
                else:
                    source = "no evidenced identity for this path"
        return [StockCandidate("explicit", path, expected, source)]
    ordered = [preferred] + [key for key in TARGETS if key != preferred]
    out = [StockCandidate(f"TARGETS[{key!r}]", get_target(key).avcam_default_path,
                          get_target(key).avcam_sha256, f"TARGETS[{key!r}] pin")
           for key in ordered]
    manifest_sha, manifest_source = packaged_avcam_sha256()
    out.append(StockCandidate("packaged-image", PACKAGED_AVCAM, manifest_sha,
                              f"manifest {manifest_source}"))
    return out


def resolve_stock(preferred: str = "a6400", avcam_path: Path | None = None,
                  avcam_sha256: str | None = None) -> StockState:
    """Verify identity, then offsets; fail closed with the exact numbers."""
    candidates = stock_candidates(preferred, avcam_path, avcam_sha256)
    rows: list[dict[str, Any]] = []
    last = candidates[-1] if candidates else None
    for candidate in candidates:
        row: dict[str, Any] = {"label": candidate.label, "path": str(candidate.path),
                               "expected_sha256": candidate.expected_sha256,
                               "expected_source": candidate.expected_source}
        rows.append(row)
        if not candidate.path.is_file():
            row["status"] = "missing"
            row["reason"] = f"av-cam.bin missing at {candidate.path}"
            continue
        try:
            image = candidate.path.read_bytes()
        except OSError as exc:
            row["status"] = "read-error"
            row["reason"] = f"{type(exc).__name__}: {exc}"
            continue
        actual = _sha256_bytes(image)
        row["sha256"] = actual
        row["bytes"] = len(image)
        if not candidate.expected_sha256:
            row["status"] = "unverified"
            row["reason"] = "no evidenced sha256 for this image; pass --avcam-sha256"
            continue
        if actual != candidate.expected_sha256.lower():
            row["status"] = "hash-mismatch"
            row["reason"] = (f"sha256 {actual} does not match the expected "
                             f"{candidate.expected_sha256}")
            continue
        profile = PROFILE_BY_SHA.get(actual)
        if profile is None:
            row["status"] = "unknown-identity"
            row["reason"] = ("verified sha256 has no evidenced EC/FC offset profile; "
                             "refusing to reuse another release's addresses")
            continue
        try:
            reference = load_stock_tables(profile.target, avcam_path=candidate.path)
        except Exception as exc:  # noqa: BLE001 - recorded, never hidden
            row["status"] = "load-error"
            row["reason"] = f"load_stock_tables failed: {type(exc).__name__}: {exc}"
            continue
        ec = _read_u32(image, profile.ec_pa, 96)
        fc = _read_u16(image, profile.fc_pa, 96)
        if ec is None or fc is None:
            row["status"] = "offset-out-of-range"
            row["reason"] = "profile offsets fall outside the image"
            continue
        stock = {**reference, "ec_stock": ec, "fc_stock": fc}
        sanity = check_offsets(image, profile, stock)
        row["offset_profile"] = profile.key
        row["sanity"] = {"ok": sanity["ok"],
                         "checks": sanity["checks"],
                         "numbers": sanity["numbers"],
                         "matrices": sanity["matrices"],
                         "cross_checks": sanity["cross_checks"]}
        if not sanity["ok"]:
            row["status"] = "sanity-fail"
            failed = ", ".join(name for name, ok in sanity["checks"].items() if not ok)
            row["reason"] = f"offset sanity failed at {profile.key}: {failed}"
            continue
        row["status"] = "verified"
        identity = {"sha256": actual, "bytes": len(image),
                    "path": str(candidate.path), "source": candidate.expected_source,
                    "offset_profile": profile.key}
        return StockState(profile.target, candidate.path, stock, None, rows,
                          identity, sanity, matrix_provenance(stock, profile.target))
    reason = rows[-1].get("reason") if rows else "no av-cam.bin candidate resolved"
    return StockState(preferred, last.path if last else PACKAGED_AVCAM, None,
                      f"{reason} (checked {len(rows)} candidate(s))", rows)


# ---------------------------------------------------------------------------
# Per-cube stages
# ---------------------------------------------------------------------------

@dataclass
class CubeWork:
    path: Path
    source: dict[str, Any]
    stage_classify: dict[str, Any]
    cube: Cube | None = None
    text: str | None = None
    space: FujiLogSpace | None = None
    bridged: Cube | None = None
    bridge_report: dict[str, Any] | None = None
    bridge_obj: Any = None
    preset: Any = None
    fit_report: dict[str, Any] | None = None
    metrics: dict[str, Any] | None = None
    metrics_allowed: bool = True
    metrics_reason: str | None = None


def _error(stage: str, exc: BaseException) -> dict[str, Any]:
    """A stage failure, flagged when it is not an expected input-domain error."""
    return {"status": "error", "stage": stage,
            "error": f"{type(exc).__name__}: {exc}",
            "internal": not isinstance(exc, INPUT_ERRORS)}


def load_and_classify(path: Path) -> CubeWork:
    """Parse the cube and record its Fujifilm space, or the exact refusal."""
    try:
        text = path.read_text(encoding="utf-8-sig")
    except (OSError, UnicodeDecodeError) as exc:
        return CubeWork(path, {}, _error("classify", exc))
    try:
        cube = parse_cube(text)
    except (ValueError, TypeError) as exc:
        return CubeWork(path, {}, _error("classify", exc))
    stage: dict[str, Any] = {"status": "ok", "title": cube.title, "size": cube.size,
                             "domain": [cube.domain_min.tolist(), cube.domain_max.tolist()]}
    try:
        space = detect_fuji_space(cube, text)
    except FujiSpaceError as exc:
        return CubeWork(path, {}, {**stage, "status": "error",
                                   "error": f"FujiSpaceError: {exc}"}, cube, text)
    task = CubeWork(path, {}, {**stage, "space": space.key, "label": space.label},
                    cube, text, space)
    return task


def run_bridge(task: CubeWork, target: str = BRIDGE_TARGET, ev: float = BRIDGE_EV,
               kelvin_body: str | None = None) -> dict[str, Any]:
    """Re-base onto the Sony S-Log3 domain; offline, no asset required."""
    assert task.cube is not None and task.space is not None
    try:
        bridged = bridge_cube(task.cube, target=target, ev=ev, source=task.space,
                              kelvin_body=kelvin_body, text=task.text)
    except (FujiSpaceError, ValueError, LookupError) as exc:
        return _error("bridge", exc)
    task.bridged = bridged.cube
    task.bridge_report = bridged.report
    task.bridge_obj = bridged
    return {"status": "ok", "target": target, "ev": ev, "kelvin_body": kelvin_body,
            "report": bridged.report}


def _clear_fit(task: CubeWork, reason: str) -> None:
    """Drop any fitted preset and withhold metrics; every failure path calls it.

    A single helper keeps the invariant checkable: a failed ``fit+lint`` stage
    can never leave a preset for :func:`measure` to score, and it always records
    why metrics are withheld.
    """
    task.preset = None
    task.metrics_allowed = False
    task.metrics_reason = reason


def run_fit(task: CubeWork, stock: StockState, domain: str = "photo",
            target: str = BRIDGE_TARGET, ev: float = BRIDGE_EV,
            allow_live_matrices: bool = False) -> dict[str, Any]:
    """M1 fit + M2 lint gate; requires identity-verified stock tables.

    ``convert_fuji_look`` takes the *Fujifilm-input* cube and bridges it itself
    with ``target``/``ev``/``source``, so the fitted tables live in the same
    S-Log3 domain as :func:`run_bridge`.  Passing the already bridged cube
    would detect its space a second time and is refused by design.

    ``task.preset`` is cleared on **every** failure path through
    :func:`_clear_fit`, so :func:`measure` can never report delta E for a look
    the gate refused or the conversion never produced.  A failed fit always
    leaves ``metrics_allowed`` false, with ``metrics_reason`` recording why.
    """
    if not stock.available:
        _clear_fit(task, f"fit+lint status unavailable: {stock.reason}")
        return {"status": "unavailable", "stage": "fit+lint",
                "checked_path": str(stock.path), "target": stock.target,
                "reason": stock.reason, "candidates": stock.candidates,
                "matrix_source": stock.matrix_source,
                "note": "no metrics are computed without this input"}
    assert task.cube is not None and task.space is not None
    matrix = matrix_provenance(stock.stock, stock.target)
    if matrix["active"]:
        if not allow_live_matrices:
            _clear_fit(task, "fit+lint status unavailable: the stock A0/A1/B2 "
                             f"matrices came from the live JSON override "
                             f"{matrix['live_json_path']}")
            return {"status": "unavailable", "stage": "fit+lint",
                    "target": stock.target, "matrix_source": matrix,
                    "reason": "stock A0/A1/B2 matrices were replaced by the live "
                              f"JSON override {matrix['live_json_path']} "
                              f"({', '.join(matrix['replaced'])}); pass "
                              "--allow-live-matrices to fit against them",
                    "note": "no metrics are computed without the image's matrices"}
    source_label = f"S-Log3 / {target}"
    try:
        task.preset, decomp = decompose(task.bridged, a6400_profile, source=source_label,
                                        edge_compression=0.0, interpolation="trilinear")
    except INPUT_ERRORS as exc:
        _clear_fit(task, f"fit+lint status unavailable: decompose: "
                         f"{type(exc).__name__}: {exc}")
        return {"status": "unavailable", "stage": "fit+lint", "target": stock.target,
                "matrix_source": matrix, "internal": False,
                "reason": f"decompose could not convert this cube: "
                          f"{type(exc).__name__}: {exc}",
                "error": f"{type(exc).__name__}: {exc}"}
    except Exception as exc:  # noqa: BLE001 - recorded as an internal error
        _clear_fit(task, f"fit+lint status error: decompose: "
                         f"{type(exc).__name__}: {exc}")
        return {**_error("fit+lint", exc), "target": stock.target,
                "matrix_source": matrix}
    gate_source = gate_preset_source()
    metrics_allowed = gate_source == MEASURED_PRESET_SOURCE
    stage: dict[str, Any] = {
        "status": "ok", "stage": "fit+lint", "target": stock.target,
        "domain": domain, "ev": ev, "bridge_target": target,
        "fit_source": source_label, "waivers": [],
        "decompose": decomp,
        "avcam": stock.identity,
        "sanity": {"ok": (stock.sanity or {}).get("ok"),
                   "profile": (stock.sanity or {}).get("profile"),
                   "checks": (stock.sanity or {}).get("checks")},
        "gate_preset_source": gate_source,
        "measured_preset_source": MEASURED_PRESET_SOURCE,
        "metrics_allowed": metrics_allowed,
        "matrix_source": matrix,
        "preset_source": MEASURED_PRESET_SOURCE,
    }
    if not metrics_allowed:
        stage["metrics_reason"] = GATE_PARITY_REASON
        task.metrics_allowed = False
        task.metrics_reason = GATE_PARITY_REASON
    try:
        kwargs: dict[str, Any] = dict(
            waivers=(), domain=domain, target=target, ev=ev,
            source=task.space, text=task.text, name=task.path.stem,
        )
        if convert_fuji_look is _DEFAULT_CONVERT_FUJI_LOOK:
            # Reuse the bridged cube and decompose fit already computed above (C1).
            if task.bridge_obj is not None:
                kwargs["prebridged"] = task.bridge_obj
            kwargs["prefit"] = (task.preset, decomp)
        fitted = convert_fuji_look(task.cube, stock.stock, **kwargs)
    except LookLintError as exc:
        # The gate report is recomputed in the same log domain as convert_fuji_look
        # so the finding keeps its full per-gate evidence; nothing is waived or rewritten.
        gate = (lint_log_preset(task.preset, a6400_profile, source_label, ()).as_dict()
                if task.preset is not None else None)
        stage.update({"status": "lint-fail", "error": str(exc), "report": gate})
        task.fit_report = gate
        # The gate refused these tables, so there is no fitted look to measure.
        _clear_fit(task, "the M2 gate refused this look; nothing to measure")
        return stage
    except INPUT_ERRORS as exc:
        _clear_fit(task, f"fit+lint status unavailable: {type(exc).__name__}: {exc}")
        return {"status": "unavailable", "stage": "fit+lint", "target": stock.target,
                "matrix_source": matrix, "internal": False,
                "reason": f"convert_fuji_look could not convert this cube: "
                          f"{type(exc).__name__}: {exc}",
                "error": f"{type(exc).__name__}: {exc}"}
    except Exception as exc:  # noqa: BLE001 - recorded as an internal error
        _clear_fit(task, f"fit+lint status error: {type(exc).__name__}: {exc}")
        return {**_error("fit+lint", exc), "target": stock.target,
                "matrix_source": matrix}
    if fitted.report.get("source") == "python":
        # Since lut_bridge uses Python decompose() for source-labeled cubes, metrics parity holds
        # even when bionz_isp is importable in the environment.
        stage["gate_preset_source"] = MEASURED_PRESET_SOURCE
        stage["metrics_allowed"] = True
        stage.pop("metrics_reason", None)
        task.metrics_allowed = True
        task.metrics_reason = None
    task.fit_report = fitted.report
    stage["report"] = fitted.report
    return stage


def _de_summary(values: np.ndarray) -> dict[str, float]:
    return {
        "mean": float(values.mean()),
        "p95": float(np.percentile(values, 95)),
        "max": float(values.max()),
    }


def measure(task: CubeWork, source: str = PROFILE_SOURCE) -> dict[str, Any]:
    """Scene-valid (``typical_mask`` + ColorChecker + skin) and full-grid comparison."""
    if task.bridged is None or task.preset is None:
        return {"status": "unavailable", "stage": "metrics",
                "reason": "no fitted preset: fit+lint was unavailable or refused the look"}
    if not task.metrics_allowed:
        return {"status": "unavailable", "stage": "metrics",
                "reason": task.metrics_reason or
                          "metrics withheld: the gate and the metrics preset differ"}
    ax = np.linspace(0.0, 1.0, METRICS_GRID, dtype=np.float64)
    u = np.stack(np.meshgrid(ax, ax, ax, indexing="ij"), -1).reshape(-1, 3)
    ref = np.clip(task.bridged.sample(u), 0.0, 1.0)
    app = simulate_8bit(apply_ycc(task.preset, a6400_profile, u, "trilinear"),
                        a6400_profile, "full")
    lab_ref = display_rgb_to_lab(ref, a6400_profile.output_space)
    lab_app = display_rgb_to_lab(app, a6400_profile.output_space)
    de76_grid = delta_e76(lab_ref, lab_app)
    de00_grid = delta_e00(lab_ref, lab_app)

    tm = typical_mask(u, source)
    de76_typ = de76_grid[tm] if tm.any() else de76_grid
    de00_typ = de00_grid[tm] if tm.any() else de00_grid

    samples = validation_samples(source)

    def pair(values: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
        patch_ref = np.clip(task.bridged.sample(values), 0.0, 1.0)  # type: ignore[union-attr]
        patch_app = simulate_8bit(apply_ycc(task.preset, a6400_profile, values, "trilinear"),
                                  a6400_profile, "full")
        return (display_rgb_to_lab(patch_ref, a6400_profile.output_space),
                display_rgb_to_lab(patch_app, a6400_profile.output_space))

    cc_ref, cc_app = pair(samples["colorchecker"])
    cc_de76 = delta_e76(cc_ref, cc_app)
    cc_de00 = delta_e00(cc_ref, cc_app)

    skin_ref, skin_app = pair(samples["skin_tones"])
    skin_de76 = delta_e76(skin_ref, skin_app)
    skin_de00 = delta_e00(skin_ref, skin_app)
    hue_ref = np.degrees(np.arctan2(skin_ref[..., 2], skin_ref[..., 1]))
    hue_app = np.degrees(np.arctan2(skin_app[..., 2], skin_app[..., 1]))
    hue_err = np.abs((hue_app - hue_ref + 180.0) % 360.0 - 180.0)

    gray_ref, gray_app = pair(samples["gray_gradient"])
    chroma_ref = np.hypot(gray_ref[..., 1], gray_ref[..., 2])
    chroma_app = np.hypot(gray_app[..., 1], gray_app[..., 2])

    return {
        "status": "ok", "stage": "metrics", "grid": METRICS_GRID,
        "interpolation": "trilinear", "video_range": "full",
        "output_space": a6400_profile.output_space,
        "sample_source": source,
        "samples": int(de76_typ.size),
        "grid_samples": int(de76_grid.size),
        "typical_fraction": float(tm.mean()),
        "de76": _de_summary(de76_typ),
        "de00": _de_summary(de00_typ),
        "grid_de76": _de_summary(de76_grid),
        "grid_de00": _de_summary(de00_grid),
        "colorchecker": {
            "patches": int(cc_de76.size),
            "de76": _de_summary(cc_de76),
            "de00": _de_summary(cc_de00),
        },
        "skin_tones": {
            "patches": int(skin_de76.size),
            "de76": _de_summary(skin_de76),
            "de00": _de_summary(skin_de00),
        },
        "skin_hue": {"patches": int(hue_err.size),
                     "mean_abs_deg": float(hue_err.mean()),
                     "p95_abs_deg": float(np.percentile(hue_err, 95)),
                     "max_abs_deg": float(hue_err.max()),
                     "metric": "absolute Lab hue-angle difference, degrees, "
                               "lut_core.metrics.validation_samples['skin_tones']"},
        "neutral_chroma": {"ramp": int(chroma_app.size),
                           "ref_mean": float(chroma_ref.mean()),
                           "app_mean": float(chroma_app.mean()),
                           "app_max": float(chroma_app.max()),
                           "max_abs_delta": float(np.abs(chroma_app - chroma_ref).max()),
                           "metric": "C*ab on lut_core.metrics.validation_samples"
                                     "['gray_gradient']"},
    }


# ---------------------------------------------------------------------------
# Preset name mapping (report-only)
# ---------------------------------------------------------------------------

def normalize_name(value: str) -> str:
    """Lowercase, drop anything that is not a letter or digit."""
    return "".join(ch for ch in value.lower() if ch.isalnum())


def map_presets(name: str) -> dict[str, Any]:
    """Candidate preset/recipe matches by normalised name + official aliases."""
    norm = normalize_name(name)
    if "eternabb" in norm or "eternableachbypass" in norm:
        presets = ["eterna-bleach-bypass"]
        recipes = ["Eterna Bleach Bypass"]
    elif "pronegstd" in norm:
        presets = []
        recipes = []
    else:
        presets = sorted((p for p in FUJI_PRESETS if normalize_name(p) in norm),
                         key=len, reverse=True)
        recipes = sorted((r for r in list_recipes_3d() if normalize_name(r) in norm),
                         key=len, reverse=True)
    return {"normalized": norm, "presets": presets, "recipes_3d": recipes,
            "matched": bool(presets or recipes)}


# ---------------------------------------------------------------------------
# Domain-matched preset vs official Fujifilm comparison (FUJI-CP-3)
# ---------------------------------------------------------------------------

COLORCHECKER_NAMES = (
    "Dark Skin", "Light Skin", "Blue Sky", "Foliage", "Blue Flower", "Bluish Green",
    "Orange", "Purplish Blue", "Moderate Red", "Purple", "Yellow Green", "Orange Yellow",
    "Blue", "Green", "Red", "Yellow", "Magenta", "Cyan",
    "White", "Neutral 8", "Neutral 6.5", "Neutral 5", "Neutral 3.5", "Black",
)

COMPARISON_SPECS: tuple[tuple[str, str, str | None, str], ...] = (
    ("provia", "PROVIA", None, "exact"),
    ("velvia", "Velvia", "velvia", "exact"),
    ("astia", "Astia", "astia", "exact"),
    ("classic-chrome", "Classic Chrome", "classic-chrome", "exact"),
    ("classic-neg", "Classic Neg", "classic-neg", "exact"),
    ("eterna", "ETERNA", "eterna", "exact"),
    ("eterna-bb", "Eterna Bleach Bypass", "eterna-bleach-bypass", "exact"),
    ("reala-ace", "Reala Ace", "reala-ace", "exact"),
    ("acros", "Acros", "acros", "exact"),
    ("pro-neg", "Pro Negative", "pro-negative", "official PRO-Neg.Std vs our Pro Negative"),
    ("pro-neg", "PRO Neg. Hi", None, "official PRO-Neg.Std vs our PRO Neg. Hi"),
)


def _pick_reference_cube(
    cubes: Sequence[CubeWork],
    token: str,
    *,
    preferred_space: str = "flog2-rec2020",
    require_bridged: bool = True,
) -> CubeWork | None:
    """Pick the best official simulation cube for ``token`` (65grid + F-Log2 preferred)."""
    matches: list[tuple[int, CubeWork]] = []
    for task in cubes:
        if task.cube is None or task.space is None:
            continue
        if require_bridged and task.bridged is None:
            continue
        if simulation_token(task.path.name) != token:
            continue
        if "709" in task.path.name.lower() and token not in ("eterna", "eterna-bb"):
            continue
        score = 0
        if task.space.key == preferred_space:
            score += 4
        if (task.source or {}).get("grid") == "65grid":
            score += 2
        if "gfx-eterna-55" in str(task.path):
            score += 1
        matches.append((score, task))
    if not matches:
        return None
    matches.sort(key=lambda item: item[0], reverse=True)
    return matches[0][1]


def load_official_cubes(
    drop: Path = DROP_DIR,
    *,
    bridge_tokens: Sequence[str] = (),
) -> list[CubeWork]:
    """Scan, extract, load, and classify all selected official ``.cube`` files under ``drop``.

    When ``bridge_tokens`` is non-empty, only the best reference cube for each listed
    simulation token (for example ``("provia",)``) is bridged to ``S-Log3 / S-Gamut3.Cine``.
    """
    drop = Path(drop)
    extracted_root = confine_write(drop / EXTRACTED_DIRNAME, "extraction root")
    cubes: list[CubeWork] = []
    for src in scan_inputs(drop):
        if src.kind == "cube":
            if src.members[0].selection.keep:
                task = load_and_classify(src.path)
                task.source = {"kind": "cube", "grid": grid_marker(src.members[0].name)}
                cubes.append(task)
        else:
            target_dir = extracted_root / src.path.stem
            with zipfile.ZipFile(src.path) as zf:
                for cand in src.members:
                    if not cand.selection.keep:
                        continue
                    written = extract_member(zf, cand.name, target_dir)
                    task = load_and_classify(written)
                    task.source = {"kind": "zip", "grid": grid_marker(cand.name)}
                    cubes.append(task)
    for token in bridge_tokens:
        ref = _pick_reference_cube(cubes, token, require_bridged=False)
        if ref is not None and ref.bridged is None:
            run_bridge(ref)
    return cubes


def _bzlook_parity(preset_slug: str | None, recipe_name: str) -> dict[str, Any] | None:
    if not preset_slug:
        return None
    path = ROOT / "mods/film_sims/presets" / f"{preset_slug}.bzlook"
    if not path.is_file():
        return {"present": False, "path": _rel(path)}
    try:
        container = read_container(path)
    except Exception as exc:  # noqa: BLE001
        return {"present": True, "path": _rel(path), "error": f"{type(exc).__name__}: {exc}"}
    from mods.film_sims.film_recipes_3d import RECIPES_3D

    target = RECIPES_3D[recipe_name]
    diffs: dict[str, dict[str, Any]] = {}
    for key, val in container.recipe.items():
        if hasattr(target, key):
            cur = getattr(target, key)
            cur_cmp: Any = list(cur) if isinstance(cur, tuple) else cur
            if cur_cmp != val:
                diffs[key] = {"bzlook": val, "recipes_3d": cur_cmp}
    return {"present": True, "path": _rel(path), "matches_recipes_3d": not diffs,
            "diffs": diffs}


def compare_shipped_presets(cubes: Sequence[CubeWork], source: str = PROFILE_SOURCE) -> dict[str, Any]:
    """Domain-matched comparison of RECIPES_3D / .bzlook presets vs official Fuji LUTs.

    Because our display-referred recipes sit on top of a neutral rendering (PROVIA /
    Sony Standard), feeding the official ``PROVIA`` output of the ColorChecker/skin/grey
    samples into each recipe (and its BIONZ X ISP-fitted preset) isolates the creative
    film-simulation transform on the exact same scene-referred input as ``Official_Sim``.
    """
    provia = _pick_reference_cube(cubes, "provia")
    if provia is None or provia.bridged is None:
        return {
            "status": "unavailable",
            "reason": "no official PROVIA baseline LUT in drop folder",
        }

    samples = validation_samples(source)
    cc_in = samples["colorchecker"]
    skin_in = samples["skin_tones"]
    gray_in = samples["gray_gradient"]

    base_cc = np.clip(provia.bridged.sample(cc_in), 0.0, 1.0)
    base_skin = np.clip(provia.bridged.sample(skin_in), 0.0, 1.0)
    base_gray = np.clip(provia.bridged.sample(gray_in), 0.0, 1.0)
    lab_base_cc = display_rgb_to_lab(base_cc, a6400_profile.output_space)

    rows: list[dict[str, Any]] = []
    for token, recipe_name, preset_slug, note in COMPARISON_SPECS:
        off_task = _pick_reference_cube(cubes, token)
        if off_task is None or off_task.bridged is None:
            continue
        off_cc = np.clip(off_task.bridged.sample(cc_in), 0.0, 1.0)
        off_skin = np.clip(off_task.bridged.sample(skin_in), 0.0, 1.0)
        off_gray = np.clip(off_task.bridged.sample(gray_in), 0.0, 1.0)

        rcube = build_recipe_cube(recipe_name, size=33)
        isp_preset, _ = decompose(rcube, a6400_profile, source=None,
                                  edge_compression=0.0, interpolation="trilinear")

        our_cc = np.clip(rcube.sample(base_cc), 0.0, 1.0)
        our_skin = np.clip(rcube.sample(base_skin), 0.0, 1.0)
        our_gray = np.clip(rcube.sample(base_gray), 0.0, 1.0)

        isp_cc = simulate_8bit(apply_ycc(isp_preset, a6400_profile, base_cc, "trilinear"),
                               a6400_profile, "full")
        isp_skin = simulate_8bit(apply_ycc(isp_preset, a6400_profile, base_skin, "trilinear"),
                                 a6400_profile, "full")

        lab_off_cc = display_rgb_to_lab(off_cc, a6400_profile.output_space)
        lab_our_cc = display_rgb_to_lab(our_cc, a6400_profile.output_space)
        lab_isp_cc = display_rgb_to_lab(isp_cc, a6400_profile.output_space)

        cc_de00 = delta_e00(lab_off_cc, lab_our_cc)
        cc_de76 = delta_e76(lab_off_cc, lab_our_cc)
        isp_de00 = delta_e00(lab_off_cc, lab_isp_cc)
        shift_de00 = delta_e00(lab_off_cc, lab_base_cc)

        lab_off_skin = display_rgb_to_lab(off_skin, a6400_profile.output_space)
        lab_our_skin = display_rgb_to_lab(our_skin, a6400_profile.output_space)
        lab_isp_skin = display_rgb_to_lab(isp_skin, a6400_profile.output_space)
        skin_de00 = delta_e00(lab_off_skin, lab_our_skin)
        isp_skin_de00 = delta_e00(lab_off_skin, lab_isp_skin)
        hue_off = np.degrees(np.arctan2(lab_off_skin[..., 2], lab_off_skin[..., 1]))
        hue_our = np.degrees(np.arctan2(lab_our_skin[..., 2], lab_our_skin[..., 1]))
        skin_hue = np.abs((hue_our - hue_off + 180.0) % 360.0 - 180.0)

        lab_our_gray = display_rgb_to_lab(our_gray, a6400_profile.output_space)
        lab_off_gray = display_rgb_to_lab(off_gray, a6400_profile.output_space)
        gray_chroma_our = float(np.hypot(lab_our_gray[..., 1], lab_our_gray[..., 2]).mean())
        gray_chroma_off = float(np.hypot(lab_off_gray[..., 1], lab_off_gray[..., 2]).mean())

        dL = lab_our_cc[..., 0] - lab_off_cc[..., 0]
        c_our = np.hypot(lab_our_cc[..., 1], lab_our_cc[..., 2])
        c_off = np.hypot(lab_off_cc[..., 1], lab_off_cc[..., 2])
        dC = c_our - c_off

        worst_idx = np.argsort(-cc_de00)[:3]
        worst = [
            {
                "patch": int(i),
                "name": COLORCHECKER_NAMES[int(i)],
                "de00": float(cc_de00[i]),
                "dL": float(dL[i]),
                "dC": float(dC[i]),
            }
            for i in worst_idx
        ]

        rows.append({
            "official_token": token,
            "official_cube": off_task.path.name,
            "official_space": off_task.space.key if off_task.space else None,
            "recipe": recipe_name,
            "preset": preset_slug,
            "note": note,
            "bzlook_parity": _bzlook_parity(preset_slug, recipe_name),
            "official_shift_from_provia_de00": _de_summary(shift_de00),
            "recipe_colorchecker_de00": _de_summary(cc_de00),
            "recipe_colorchecker_de76": _de_summary(cc_de76),
            "isp_colorchecker_de00": _de_summary(isp_de00),
            "recipe_skin_de00": _de_summary(skin_de00),
            "isp_skin_de00": _de_summary(isp_skin_de00),
            "skin_hue_deg_mean": float(skin_hue.mean()),
            "delta_L_mean": float(dL.mean()),
            "delta_C_mean": float(dC.mean()),
            "neutral_chroma_our_mean": gray_chroma_our,
            "neutral_chroma_off_mean": gray_chroma_off,
            "top_3_worst_patches": worst,
        })

    # Cross-space consistency (F-Log2 vs F-Log2 C on GFX ETERNA 55)
    cross_space: list[dict[str, Any]] = []
    for token in SIMULATION_TOKENS:
        t2 = _pick_reference_cube(cubes, token, preferred_space="flog2-rec2020")
        t2c = _pick_reference_cube(cubes, token, preferred_space="flog2c-fgamutc")
        if (t2 is None or t2c is None or t2.bridged is None or t2c.bridged is None
                or not t2.space or not t2c.space
                or t2.space.key != "flog2-rec2020" or t2c.space.key != "flog2c-fgamutc"):
            continue
        out2 = np.clip(t2.bridged.sample(cc_in), 0.0, 1.0)
        out2c = np.clip(t2c.bridged.sample(cc_in), 0.0, 1.0)
        d00 = delta_e00(display_rgb_to_lab(out2, a6400_profile.output_space),
                        display_rgb_to_lab(out2c, a6400_profile.output_space))
        d76 = delta_e76(display_rgb_to_lab(out2, a6400_profile.output_space),
                        display_rgb_to_lab(out2c, a6400_profile.output_space))
        cross_space.append({
            "token": token,
            "flog2_cube": t2.path.name,
            "flog2c_cube": t2c.path.name,
            "colorchecker_de00": _de_summary(d00),
            "colorchecker_de76": _de_summary(d76),
        })

    # Cross-body consistency for ETERNA / ETERNA-BB in F-Log2
    cross_body: list[dict[str, Any]] = []
    for token in ("eterna", "eterna-bb"):
        ref = _pick_reference_cube(cubes, token, preferred_space="flog2-rec2020")
        if ref is None or ref.bridged is None:
            continue
        ref_cc = np.clip(ref.bridged.sample(cc_in), 0.0, 1.0)
        ref_lab = display_rgb_to_lab(ref_cc, a6400_profile.output_space)
        for task in cubes:
            if task is ref or task.bridged is None or task.space is None:
                continue
            if task.space.key != "flog2-rec2020":
                continue
            if simulation_token(task.path.name) != token:
                continue
            if (task.source or {}).get("grid") != "33grid":
                continue
            other_cc = np.clip(task.bridged.sample(cc_in), 0.0, 1.0)
            d00 = delta_e00(ref_lab, display_rgb_to_lab(other_cc, a6400_profile.output_space))
            cross_body.append({
                "token": token,
                "reference_cube": ref.path.name,
                "other_cube": task.path.name,
                "colorchecker_de00": _de_summary(d00),
            })

    return {
        "status": "ok" if rows else "unavailable",
        "method": "Recipe(Official_PROVIA(S-Log3)) vs Official_Sim(S-Log3) on ColorChecker/skin/gray",
        "baseline_cube": provia.path.name,
        "baseline_space": provia.space.key if provia.space else None,
        "presets": rows,
        "cross_space_flog2_vs_flog2c": cross_space,
        "cross_body_flog2": cross_body,
    }


# ---------------------------------------------------------------------------
# Report assembly
# ---------------------------------------------------------------------------

def _sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with Path(path).open("rb") as handle:
        for chunk in iter(lambda: handle.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def _drop_rel(path: Path, drop: Path) -> str:
    """Path relative to the drop folder, or a repo/host path when it is outside."""
    try:
        return Path(path).resolve().relative_to(Path(drop).resolve()).as_posix()
    except ValueError:
        return _rel(path)


def _rel(path: Path) -> str:
    try:
        return Path(path).resolve().relative_to(ROOT).as_posix()
    except ValueError:
        return str(path)


def _git(*args: str) -> str | None:
    try:
        done = subprocess.run(["git", *args], cwd=ROOT, capture_output=True,
                              text=True, check=True, timeout=15)
    except (OSError, subprocess.SubprocessError):
        return None
    return done.stdout.strip() or None


def interpreter_identity() -> dict[str, Any]:
    return {"executable": sys.executable,
            "python": platform.python_version(),
            "implementation": platform.python_implementation(),
            "numpy": np.__version__}


def git_identity() -> dict[str, Any]:
    return {"branch": _git("rev-parse", "--abbrev-ref", "HEAD"),
            "head": _git("rev-parse", "--short", "HEAD")}


def build_report(sources: Sequence[InputSource], *, drop: Path, preferred_target: str = "a6400",
                 avcam_path: Path | None = None, avcam_sha256: str | None = None,
                 allow_live_matrices: bool = False,
                 include_dynamic: bool = False,
                 now: datetime | None = None) -> dict[str, Any]:
    drop = Path(drop)
    # Fail before the first write: every extraction lands below this root.
    extracted_root = confine_write(drop / EXTRACTED_DIRNAME, "extraction root")
    stock = resolve_stock(preferred_target, avcam_path, avcam_sha256)
    cubes: list[CubeWork] = []
    member_rows: list[dict[str, Any]] = []
    rejects: list[dict[str, Any]] = []

    for source in sources:
        if source.kind == "cube":
            candidate = source.members[0]
            row = {"file": _drop_rel(source.path, drop),
                   "kind": "cube", "sha256": _sha256(source.path), **candidate.selection.as_dict()}
            member_rows.append(row)
            if candidate.selection.keep:
                cubes.append(load_and_classify(source.path))
                cubes[-1].source = {
                    "kind": "cube", "path": _rel(source.path),
                    "selection_reason": candidate.selection.reason,
                    "grid": grid_marker(candidate.name)}
            else:
                rejects.append({"file": row["file"], "reason": row["reason"]})
            continue

        archive_rows: list[dict[str, Any]] = []
        zip_sha = _sha256(source.path)
        target_dir = extracted_root / source.path.stem
        try:
            with zipfile.ZipFile(source.path) as archive:
                names = {info.filename for info in archive.infolist()}
                for candidate in source.members:
                    row: dict[str, Any] = {
                        "kind": "zip", "zip": _drop_rel(source.path, drop),
                        "zip_sha256": zip_sha, "member": candidate.name,
                        **candidate.selection.as_dict(),
                    }
                    if not candidate.selection.keep:
                        archive_rows.append(row)
                        rejects.append({"zip": row["zip"], "member": candidate.name,
                                        "reason": row["reason"]})
                        continue
                    if candidate.name not in names:  # pragma: no cover - defensive
                        row.update({"decision": "skip", "reason": "missing-member"})
                        archive_rows.append(row)
                        rejects.append({"zip": row["zip"], "member": candidate.name,
                                        "reason": "missing-member"})
                        continue
                    try:
                        written = extract_member(archive, candidate.name, target_dir)
                    except ExtractionPathError as exc:
                        row.update({"decision": "skip", "reason": "path-traversal",
                                    "detail": str(exc)})
                        archive_rows.append(row)
                        rejects.append({"zip": row["zip"], "member": candidate.name,
                                        "reason": "path-traversal"})
                        continue
                    row.update({
                        "file": _drop_rel(written, drop),
                        "sha256": _sha256(written),
                        "size_bytes": written.stat().st_size,
                    })
                    archive_rows.append(row)
                    task = load_and_classify(written)
                    task.source = {"kind": "zip", "zip": row["zip"],
                                   "zip_sha256": zip_sha,
                                   "member": candidate.name, "sha256": row["sha256"],
                                   "selection_reason": candidate.selection.reason,
                                   "grid": grid_marker(candidate.name)}
                    cubes.append(task)
        except (OSError, zipfile.BadZipFile) as exc:
            archive_rows.append({"kind": "zip", "zip": _drop_rel(source.path, drop),
                                 "decision": "error", "reason": "unreadable-zip",
                                 "detail": f"{type(exc).__name__}: {exc}"})
            rejects.append({"zip": _drop_rel(source.path, drop),
                            "reason": "unreadable-zip"})
        member_rows.extend(archive_rows)

    # How many members each rule kept and skipped: the D-015 report records the
    # per-rule counts, so a reader can see that the 709 rule and the new
    # simulation-look rule each kept what they claim (no silent overlap).
    selection_counts: dict[str, dict[str, int]] = {"keep": {}, "skip": {}}
    for row in member_rows:
        decision = row.get("decision")
        if decision in selection_counts:
            reason = row.get("reason") or "unknown"
            selection_counts[decision][reason] = (
                selection_counts[decision].get(reason, 0) + 1)

    entries: list[dict[str, Any]] = []
    for task in cubes:
        classify = task.stage_classify
        entry: dict[str, Any] = {
            "file": _drop_rel(task.path, drop),
            "source": task.source,
            "classify": classify,
            "bridge": None,
            "fit": None,
            "metrics": None,
            "preset_mapping": map_presets(f"{task.path.stem} {classify.get('title') or ''}"),
        }
        if task.cube is not None and task.space is not None:
            entry["bridge"] = run_bridge(task)
            if entry["bridge"]["status"] == "ok":
                entry["fit"] = run_fit(task, stock, allow_live_matrices=allow_live_matrices)
                fit_status = entry["fit"].get("status")
                if fit_status == "ok":
                    entry["metrics"] = measure(task)
                else:
                    entry["metrics"] = {
                        "status": "unavailable", "stage": "metrics",
                        "fit_status": fit_status,
                        "reason": f"fit+lint status {fit_status}: "
                                  + str(entry["fit"].get("error")
                                        or entry["fit"].get("reason")
                                        or entry["fit"].get("metrics_reason")
                                        or "no fitted look"),
                    }
            else:
                entry["fit"] = {"status": "unavailable", "stage": "fit+lint",
                                "reason": "bridge failed, nothing to fit"}
                entry["metrics"] = {"status": "unavailable", "stage": "metrics",
                                    "reason": "bridge failed"}
        else:
            entry["bridge"] = {"status": "unavailable", "stage": "bridge",
                               "reason": "classification failed"}
            entry["fit"] = {"status": "unavailable", "stage": "fit+lint",
                            "reason": "classification failed"}
            entry["metrics"] = {"status": "unavailable", "stage": "metrics",
                                "reason": "classification failed"}
        entries.append(entry)

    # Preset-mapping matrix (report only, D-015 / FUJI-CP-2): each
    # simulation-look cube against the shipped Fujifilm presets and the
    # RECIPES_3D keys, using the existing normalized-substring matcher.  No
    # cross-domain delta E is computed: the bridged-input vs display-domain
    # equivalence question is FUJI-CP-3 and stays open.
    matrix_rows: list[dict[str, Any]] = []
    matched_presets: set[str] = set()
    matched_recipes: set[str] = set()
    for entry in entries:
        source = entry.get("source") or {}
        if source.get("selection_reason") != "simulation-look":
            continue
        mapping = entry["preset_mapping"]
        matched_presets.update(mapping["presets"])
        matched_recipes.update(mapping["recipes_3d"])
        matrix_rows.append({
            "file": entry["file"],
            "member": source.get("member"),
            "zip": source.get("zip"),
            "zip_sha256": source.get("zip_sha256"),
            "cube_sha256": source.get("sha256"),
            "space": (entry.get("classify") or {}).get("space"),
            "grid": source.get("grid"),
            "normalized": mapping["normalized"],
            "presets": mapping["presets"],
            "recipes_3d": mapping["recipes_3d"],
            "matched": mapping["matched"],
        })
    preset_mapping_matrix = {
        "status": "report only",
        "reason": "normalized name-substring candidates only: the input-domain "
                  "equivalence of a photographic preset/recipe and an official "
                  "log LUT is unproven, so no cross-domain delta E is computed "
                  "(FUJI-CP-3)",
        "simulation_luts": matrix_rows,
        "luts_without_any_match": [row["file"] for row in matrix_rows
                                   if not row["matched"]],
        "luts_without_shipped_preset": [row["file"] for row in matrix_rows
                                        if not row["presets"]],
        "shipped_presets_without_official_lut": [preset for preset in FUJI_PRESETS
                                                 if preset not in matched_presets],
        "recipes_3d_without_official_lut": [recipe for recipe in list_recipes_3d()
                                            if recipe not in matched_recipes],
    }

    stage_errors: list[dict[str, Any]] = []
    for entry in entries:
        for stage_name in ("classify", "bridge", "fit", "metrics"):
            stage = entry.get(stage_name) or {}
            if stage.get("status") == "error":
                stage_errors.append({"file": entry["file"], "stage": stage_name,
                                     "internal": bool(stage.get("internal")),
                                     "error": stage.get("error")})
    member_errors = [row for row in member_rows if row.get("decision") == "error"]
    errors_summary = {
        "count": len(stage_errors) + len(member_errors),
        "internal": sum(1 for item in stage_errors if item["internal"]),
        "stage_errors": stage_errors,
        "member_errors": len(member_errors),
        "rule": "status \"error\" means a stage ran and failed (internal: true for an "
                "unexpected exception); an input-driven gap is \"unavailable\"; a "
                "lint refusal is \"lint-fail\", a finding and not an error",
    }

    preset_comparison = compare_shipped_presets(cubes)
    dynamic_eval_report = None
    if include_dynamic:
        from mods.film_sims.dynamic_eval import evaluate_all_presets

        dynamic_eval_report = evaluate_all_presets(cubes, target=preferred_target)

    out_report: dict[str, Any] = {
        "schema": SCHEMA,
        "generated_at": (now or datetime.now(timezone.utc)).astimezone(timezone.utc)
                                .strftime("%Y-%m-%dT%H:%M:%SZ"),
        "interpreter": interpreter_identity(),
        "git": git_identity(),
        "inputs": {
            "drop_folder": _rel(drop),
            "sources": len(sources),
            "kept_cubes": len(cubes),
            "members": member_rows,
            "selection_counts": selection_counts,
            "simulation_tokens": list(SIMULATION_TOKENS),
            "skipped": rejects,
        },
        "selection_rules": list(SELECTION_RULES),
        "stock_tables": stock.as_dict(),
        "cubes": entries,
        "errors_summary": errors_summary,
        "preset_mapping_matrix": preset_mapping_matrix,
        "preset_comparison": preset_comparison,
        "boundaries": [
            "selection is filename based: the archive cannot tell a 33-grid BT.709 "
            "build from a 17-grid one",
            "simulation-look members are kept on the basename token alone (D-015): "
            "the packs print their BT.709 output convention in the overview PDF, "
            "which this harness does not read",
            "classification uses only the #FUJIFILM/#Gamma:/#Gamut: header; a cube "
            "without that evidence is an error, never a guess",
            "stock tables are read only after this module verifies the image SHA-256 "
            "itself (load_stock_tables skips its assertion on explicit paths) and "
            "maps the identity to its own evidence-pinned EC/FC offsets",
            "the offset sanity gate is the deciding check: a non-monotone or "
            "out-of-range curve, or a stock matrix row that does not compose at Q10 "
            "unity, leaves fit+lint and metrics unavailable",
            "preset comparison feeds the official PROVIA output into each display-referred "
            "recipe and its ISP-fitted preset to isolate the creative look on the same scene",
            "official LUTs stay in the gitignored drop folder; never committed",
            "metrics are reported only when the fit stage returned exactly \"ok\" and "
            "the M2 gate linted the same preset the metrics measure; otherwise the "
            "stage stays \"unavailable\" with the fit status and reason",
            "writes are confined to artifacts/ (WRITE_ROOT): a drop folder, report "
            "path or --init target outside it is refused with exit 2",
        ],
        "license": "Fujifilm personal noncommercial use only; local measurement "
                   "input, never redistributed",
    }
    if dynamic_eval_report is not None:
        out_report["dynamic_eval"] = dynamic_eval_report
    return out_report


# ---------------------------------------------------------------------------
# Human-readable summary
# ---------------------------------------------------------------------------

def _fmt(value: Any, digits: int = 3) -> str:
    if value is None:
        return "-"
    if isinstance(value, float):
        return f"{value:.{digits}f}"
    return str(value)


def render_markdown(report: dict[str, Any]) -> str:
    lines = ["# Official Fujifilm LUT verification", ""]
    lines.append(f"- Generated: `{report['generated_at']}`")
    interp = report["interpreter"]
    lines.append(f"- Interpreter: `{interp['executable']}` "
                 f"(Python {interp['python']}, NumPy {interp['numpy']})")
    git = report["git"]
    lines.append(f"- Git: `{git['branch']}` at `{git['head']}`")
    lines.append(f"- Drop folder: `{report['inputs']['drop_folder']}` "
                 f"({report['inputs']['sources']} source(s), "
                 f"{report['inputs']['kept_cubes']} cube(s) selected)")
    counts = report["inputs"].get("selection_counts") or {}
    for decision, label in (("keep", "Kept by rule"), ("skip", "Skipped by rule")):
        row = counts.get(decision) or {}
        if row:
            lines.append(f"- {label}: " + ", ".join(
                f"`{reason}` {count}" for reason, count in sorted(row.items())))
    stock = report["stock_tables"]
    lines.append(f"- Stock tables: `{stock['status']}` (`{stock['checked_path']}`)"
                 + (f" - {stock['reason']}" if stock.get("reason") else ""))
    identity = stock.get("identity") or {}
    if identity:
        lines.append(f"- av-cam.bin identity: `{identity['sha256']}` "
                     f"({identity['bytes']} B) from {identity['source']}, "
                     f"offsets `{identity['offset_profile']}`")
    sanity = (stock.get("sanity") or {})
    if sanity:
        profile = sanity.get("profile") or {}
        lines.append(f"- Offset sanity: `{'pass' if sanity.get('ok') else 'fail'}` "
                     f"EC `{profile.get('ec_pa')}` FC `{profile.get('fc_pa')}` "
                     f"(base `{profile.get('image_base_pa')}`)")
    matrix = stock.get("matrix_source") or {}
    if matrix:
        detail = ("override active: " + ", ".join(matrix.get("replaced") or [])
                  if matrix.get("active") else "pinned constants")
        lines.append(f"- Stock matrices: `{matrix.get('source')}` ({detail}; "
                     f"live JSON present: `{matrix.get('live_json_present')}`)")
    errors = report.get("errors_summary") or {}
    if errors.get("count"):
        lines.append(f"- Errors: `{errors['count']}` recorded "
                     f"({errors.get('internal', 0)} internal)")
    lines.append("")
    lines.append("## Cubes")
    lines.append("")
    lines.append("| cube | space | size | bridge | fit+lint | typ dE76 | typ dE00 | CC dE00 |")
    lines.append("| :--- | :--- | ---: | :--- | :--- | ---: | ---: | ---: |")
    for entry in report["cubes"]:
        classify = entry["classify"]
        space = classify.get("space") or f"ERROR ({classify.get('error')})"
        fit = entry["fit"] or {}
        metrics = entry["metrics"] or {}
        ok_m = metrics.get("status") == "ok"
        de76 = (metrics.get("de76") or {}).get("mean") if ok_m else None
        de00 = (metrics.get("de00") or {}).get("mean") if ok_m else None
        cc00 = ((metrics.get("colorchecker") or {}).get("de00") or {}).get("mean") if ok_m else None
        lines.append(f"| `{entry['file']}` | {space} | {classify.get('size', '-')} | "
                     f"{(entry['bridge'] or {}).get('status', '-')} | "
                     f"{fit.get('status', '-')} | {_fmt(de76)} | {_fmt(de00)} | {_fmt(cc00)} |")
    if not report["cubes"]:
        lines.append("| (no cube passed selection) | - | - | - | - | - | - | - |")
    lines.append("")
    lines.append("## Per-file provenance")
    lines.append("")
    lines.append("| cube | source ZIP | ZIP sha256 | member | cube sha256 | space | rule | grid |")
    lines.append("| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- |")
    for entry in report["cubes"]:
        source = entry.get("source") or {}
        classify = entry.get("classify") or {}
        lines.append(f"| `{entry['file']}` | `{source.get('zip') or '-'}` | "
                     f"`{source.get('zip_sha256') or '-'}` | "
                     f"`{source.get('member') or source.get('path') or '-'}` | "
                     f"`{source.get('sha256') or '-'}` | "
                     f"{classify.get('space') or '-'} | "
                     f"{source.get('selection_reason') or '-'} | "
                     f"{(source.get('grid') or '-').replace('grid', '')} |")
    if not report["cubes"]:
        lines.append("| - | - | - | - | - | - | - | - |")
    lines.append("")
    lines.append("## Skipped members")
    lines.append("")
    if report["inputs"]["skipped"]:
        for item in report["inputs"]["skipped"]:
            where = item.get("zip") or item.get("file")
            member = item.get("member")
            label = f"{where}!{member}" if member else where
            lines.append(f"- `{label}`: `{item['reason']}`")
    else:
        lines.append("- none")
    lines.append("")
    lines.append("## Preset name candidates (report only)")
    lines.append("")
    matrix = report.get("preset_mapping_matrix") or {}
    rows = matrix.get("simulation_luts") or []
    if rows:
        lines.append(f"Simulation-look mapping ({matrix.get('status')}): "
                     f"{matrix.get('reason')}")
        lines.append("")
        lines.append("| simulation LUT | space | grid | shipped preset | RECIPES_3D |")
        lines.append("| :--- | :--- | :--- | :--- | :--- |")
        for row in rows:
            lines.append(f"| `{row['file']}` | {row['space'] or '-'} | "
                         f"{(row['grid'] or '-').replace('grid', '')} | "
                         f"{', '.join(row['presets']) or '(none)'} | "
                         f"{', '.join(row['recipes_3d']) or '(none)'} |")
        lines.append("")
        for label, key in (
                ("Simulation LUTs with no name match at all",
                 "luts_without_any_match"),
                ("Simulation LUTs with no shipped preset",
                 "luts_without_shipped_preset"),
                ("Shipped Fujifilm presets with no official LUT",
                 "shipped_presets_without_official_lut"),
                ("RECIPES_3D keys with no official LUT",
                 "recipes_3d_without_official_lut")):
            values = matrix.get(key) or []
            lines.append(f"- {label}: "
                         + (", ".join(f"`{value}`" for value in values) if values
                            else "none"))
        lines.append("")
    for entry in report["cubes"]:
        mapping = entry["preset_mapping"]
        lines.append(f"- `{entry['file']}`: presets {mapping['presets'] or '[]'}, "
                     f"recipes {mapping['recipes_3d'] or '[]'}")
    lines.append("")
    comp = report.get("preset_comparison") or {}
    if comp.get("status") == "ok":
        lines.append("## Preset vs Official Fujifilm Comparison")
        lines.append("")
        lines.append(f"- Baseline: `{comp['baseline_cube']}` (`{comp['baseline_space']}`)")
        lines.append(f"- Method: {comp['method']}")
        lines.append("")
        lines.append("| recipe | preset | official | recipe CC dE00 | ISP CC dE00 | skin dE00 | dL mean | dC mean | base shift | note |")
        lines.append("| :--- | :--- | :--- | ---: | ---: | ---: | ---: | ---: | ---: | :--- |")
        for row in comp.get("presets") or []:
            lines.append(
                f"| {row['recipe']} | `{row['preset'] or '-'}` | `{row['official_token']}` | "
                f"{_fmt(row['recipe_colorchecker_de00']['mean'])} | "
                f"{_fmt(row['isp_colorchecker_de00']['mean'])} | "
                f"{_fmt(row['recipe_skin_de00']['mean'])} | "
                f"{row['delta_L_mean']:+.2f} | {row['delta_C_mean']:+.2f} | "
                f"{_fmt(row['official_shift_from_provia_de00']['mean'])} | {row['note']} |"
            )
        lines.append("")
        cs = comp.get("cross_space_flog2_vs_flog2c") or []
        if cs:
            lines.append("### Cross-Space Consistency (F-Log2 vs F-Log2 C)")
            lines.append("")
            lines.append("| token | CC dE00 mean | CC dE00 max | CC dE76 mean |")
            lines.append("| :--- | ---: | ---: | ---: |")
            for item in cs:
                lines.append(
                    f"| `{item['token']}` | {_fmt(item['colorchecker_de00']['mean'])} | "
                    f"{_fmt(item['colorchecker_de00']['max'])} | {_fmt(item['colorchecker_de76']['mean'])} |"
                )
            lines.append("")
        cb = comp.get("cross_body_flog2") or []
        if cb:
            lines.append("### Cross-Body Consistency (F-Log2)")
            lines.append("")
            lines.append("| token | reference | other body | CC dE00 mean | CC dE00 max |")
            lines.append("| :--- | :--- | :--- | ---: | ---: |")
            for item in cb:
                lines.append(
                    f"| `{item['token']}` | `{item['reference_cube']}` | `{item['other_cube']}` | "
                    f"{_fmt(item['colorchecker_de00']['mean'])} | {_fmt(item['colorchecker_de00']['max'])} |"
                )
            lines.append("")

    dyn = report.get("dynamic_eval")
    if dyn is not None:
        from mods.film_sims.dynamic_eval import render_dynamic_markdown

        lines.append(render_dynamic_markdown(dyn))

    lines.append("## Boundaries")
    lines.append("")
    lines.append(f"- Preset comparison: {comp.get('status', '-')} "
                 f"({comp.get('reason') or comp.get('method') or ''})")
    for item in report["boundaries"]:
        lines.append(f"- {item}")
    lines.append("")
    lines.append(f"- License: {report['license']}")
    lines.append("")
    return "\n".join(lines)


# ---------------------------------------------------------------------------
# Output
# ---------------------------------------------------------------------------

def write_reports(report: dict[str, Any], *, out_dir: Path = REPORT_DIR,
                  json_path: Path | None = None, markdown_path: Path | None = None,
                  now: datetime | None = None) -> tuple[Path, Path]:
    stamp = (now or datetime.now(timezone.utc)).astimezone(timezone.utc).strftime("%Y%m%dT%H%M%SZ")
    out_dir = Path(out_dir)
    json_target = Path(json_path) if json_path else out_dir / f"report-{stamp}.json"
    md_target = Path(markdown_path) if markdown_path else out_dir / f"summary-{stamp}.md"
    # Resolve and refuse both targets before the first write, so a refused
    # Markdown path can never leave a JSON report behind (``_refuse_write``
    # promises nothing was written).  The writes still use the *unresolved*
    # paths: ``write_text_confined`` must see a link that ``resolve()`` would
    # have hidden, and it re-resolves the path it actually writes.
    candidates = (json_target, md_target)
    resolved = [confine_write(path, "report path") for path in candidates]
    for path in resolved:
        mkdir_confined(path.parent, "report path")
    json_target = write_text_confined(
        candidates[0], json.dumps(report, indent=2, sort_keys=False) + "\n",
        "report path")
    md_target = write_text_confined(candidates[1], render_markdown(report),
                                    "report path")
    return json_target, md_target


# ---------------------------------------------------------------------------
# Drop folder
# ---------------------------------------------------------------------------

DROP_README_TEXT = """# Official Fujifilm LUT drop folder (local only)

This folder is gitignored and holds **user-downloaded official Fujifilm LUT
packs** used as measurement ground truth by
`mods/film_sims/verify_official_luts.py`. Nothing here may be committed,
published or redistributed.

## License and provenance

- Source: <https://fujifilm-x.com/global/support/download/lut/> (official
  Fujifilm download portal, terms accepted by the user).
- License: **personal, noncommercial use only.** Fujifilm retains all rights.
- Keep the original archives untouched: the harness only opens them read-only
  and writes its copies to `extracted/`.

## What to download (2-3 packs)

1. **Primary**: the GFX ETERNA 55 or GFX100 II pack. It carries ETERNA and the
   current film simulations in F-Log2 / F-Log2 C form.
2. **Cross-check**: one X-series pack (X-H2S, X-T5 or X-M5) so the same
   simulations are measured from a second body/sensor generation.
3. **Only if F-Log (first-generation) LUTs are missing**: an X-T4 or X-T3 pack.

## Which members are used

- Keep `.cube` members whose file name carries `33grid` or `65grid` **and**
  either a BT.709 marker (`709`) or a known Fujifilm simulation token
  (`SIMULATION_TOKENS`, D-015).
- Skip (recorded with an explicit reason): `17grid` (too coarse), `HLG` and
  `WDR` variants (not BT.709 display transforms), members without a grid
  marker or without a BT.709/simulation marker, and anything that is not a `.cube`.

## Run

```sh
python3 -m mods.film_sims.verify_official_luts --init    # (re)create this folder
python3 -m mods.film_sims.verify_official_luts
```

- Reports: `artifacts/analysis/fuji-official-luts/report-<UTC>.json` and
  `summary-<UTC>.md`.
- Exit code `2` means this folder is missing or still empty; no report is
  written in that case. The same code means a requested write path resolves
  outside `artifacts/`; the harness writes nowhere else.
- The `fit+lint` and `metrics` stages need the hash-verified `av-cam.bin` stock
  tables. Without that input they are recorded as `unavailable` with the exact
  path that was checked; space classification and the M1 bridge still run.
"""


def init_drop(drop: Path = DROP_DIR) -> Path:
    """Create the drop folder with its README; keep an existing README.

    Refused (``WriteConfinementError``) when ``drop`` resolves outside
    :data:`WRITE_ROOT`, before anything is created, and when the README path is
    itself a symlink: the harness never writes through a link, even an in-root
    one, so a dangling or redirected ``README.md`` is refused rather than
    followed.
    """
    drop = mkdir_confined(drop, "drop folder")
    readme = drop / DROP_README
    if not readme.is_file():
        write_text_confined(readme, DROP_README_TEXT, "drop README")
    return readme


# ---------------------------------------------------------------------------
# Entry points
# ---------------------------------------------------------------------------

def warn_on_errors(report: dict[str, Any]) -> bool:
    """Shout on stderr when the report holds any ``status: "error"`` entry."""
    errors = report.get("errors_summary") or {}
    if not errors.get("count"):
        return False
    print(f"WARNING: {errors['count']} recorded harness error(s) "
          f"({errors.get('internal', 0)} internal) - see the report's "
          "errors_summary; the 0/2 exit contract is unchanged", file=sys.stderr)
    return True


def _refuse_write(label: str, exc: WriteConfinementError) -> int:
    print(f"refusing {label}: {exc}", file=sys.stderr)
    print(f"writes are confined to {write_root()}; nothing was written. "
          "Pass a path below it (the harness never writes into the source "
          "archives or emulators/).", file=sys.stderr)
    return 2


def run(*, drop: Path = DROP_DIR, out_dir: Path = REPORT_DIR,
        json_path: Path | None = None, markdown_path: Path | None = None,
        preferred_target: str = "a6400", avcam_path: Path | None = None,
        avcam_sha256: str | None = None, allow_live_matrices: bool = False,
        include_dynamic: bool = False,
        now: datetime | None = None) -> int:
    drop = Path(drop)
    try:
        drop = confine_write(drop, "--drop folder")
        out_dir = confine_write(out_dir, "--out-dir")
        if json_path is not None:
            json_path = confine_write(json_path, "--json path")
        if markdown_path is not None:
            markdown_path = confine_write(markdown_path, "--markdown path")
    except WriteConfinementError as exc:
        return _refuse_write("write path", exc)
    if not drop.is_dir():
        print(f"no drop folder at {_rel(drop)}", file=sys.stderr)
        print("run `--init` and add the official Fujifilm ZIPs from "
              "https://fujifilm-x.com/global/support/download/lut/", file=sys.stderr)
        return 2
    sources = scan_inputs(drop)
    if not sources:
        print(f"no .zip or .cube input under {_rel(drop)}: nothing to measure",
              file=sys.stderr)
        print("add the official Fujifilm packs (see the drop folder README); "
              "no report was written", file=sys.stderr)
        return 2
    report = build_report(sources, drop=drop, preferred_target=preferred_target,
                          avcam_path=avcam_path, avcam_sha256=avcam_sha256,
                          allow_live_matrices=allow_live_matrices,
                          include_dynamic=include_dynamic, now=now)
    json_target, md_target = write_reports(report, out_dir=out_dir, json_path=json_path,
                                           markdown_path=markdown_path, now=now)
    warn_on_errors(report)
    print(f"report: {_rel(json_target)}")
    print(f"summary: {_rel(md_target)}")
    print(f"kept cubes: {report['inputs']['kept_cubes']} of "
          f"{report['inputs']['sources']} source(s); "
          f"stock tables: {report['stock_tables']['status']}")
    identity = report["stock_tables"].get("identity") or {}
    if identity:
        print(f"av-cam.bin: {identity['sha256']} ({identity['bytes']} B), "
              f"offsets {identity['offset_profile']}, "
              f"sanity {'pass' if report['stock_tables']['sanity']['ok'] else 'fail'}")
    return 0


def main(argv: Sequence[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        prog="python3 -m mods.film_sims.verify_official_luts",
        description="Measure user-downloaded official Fujifilm LUTs offline.")
    parser.add_argument("--init", action="store_true",
                        help="create the drop folder and write its README")
    parser.add_argument("--drop", type=Path, default=DROP_DIR,
                        help="drop folder holding the official archives")
    parser.add_argument("--out-dir", type=Path, default=REPORT_DIR,
                        help="directory for the timestamped reports")
    parser.add_argument("--json", type=Path, default=None,
                        help="write the JSON report to this exact path")
    parser.add_argument("--markdown", type=Path, default=None,
                        help="write the Markdown summary to this exact path")
    parser.add_argument("--target", default="a6400",
                        help="preferred TargetProfile for the stock tables")
    parser.add_argument("--avcam", type=Path, default=None,
                        help="explicit av-cam.bin; identity is verified before use")
    parser.add_argument("--avcam-sha256", default=None,
                        help="expected SHA-256 for --avcam (defaults to the "
                             "TargetProfile pin or the packaged-image manifest)")
    parser.add_argument("--allow-live-matrices", action="store_true",
                        help="fit against stock A0/A1/B2 matrices that a live JSON "
                             "override replaced; refused by default")
    parser.add_argument("--dynamic", action="store_true",
                        help="run Layer 1-2 dynamic scene-referred evaluation on "
                             "compiled .bzlook presets")
    args = parser.parse_args(argv)

    try:
        if args.init:
            readme = init_drop(args.drop)
            print(f"drop folder: {_rel(args.drop)}")
            print(f"readme: {_rel(readme)}")
            print("next: download the official packs into the drop folder, then "
                  "re-run without --init")
            return 0

        return run(drop=args.drop, out_dir=args.out_dir, json_path=args.json,
                   markdown_path=args.markdown, preferred_target=args.target,
                   avcam_path=args.avcam, avcam_sha256=args.avcam_sha256,
                   allow_live_matrices=args.allow_live_matrices,
                   include_dynamic=args.dynamic)
    except WriteConfinementError as exc:
        return _refuse_write("write path", exc)


if __name__ == "__main__":  # pragma: no cover
    raise SystemExit(main())
