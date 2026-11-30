"""Clean-room Fujifilm Film Simulation recipe parser, validator, and stage composer.

Supports four input formats:
  1. FR1.<base64url JSON delta> share codes (including inside URLs)
  2. Normalized recipe JSON / dict (both snake_case and sadziu camelCase)
  3. Fujifilm X RAW Studio .FP1 / .FP2 / .FP3 XML conversion profiles
  4. Free-text / Fuji X Weekly / multi-line & two-column OCR recipe cards

All adjustments are validated against Fujifilm hardware constraints and composed
in FirmwareFilmModel linear-light order (or Fritsch-Carlson post-LUT spline for
opaque display-referred .cube inputs) via FujiRecipeOverlay.
"""
from __future__ import annotations

import base64
import json
import re
import sys
import xml.etree.ElementTree as ET
from dataclasses import dataclass, field, replace
from pathlib import Path
from typing import Any

import numpy as np

_CONVERTER_ROOT = Path(__file__).resolve().parents[2] / "apps/lut-converter"
if str(_CONVERTER_ROOT) not in sys.path:
    sys.path.insert(0, str(_CONVERTER_ROOT))

from lut_core.cube import Cube, cube_to_text  # noqa: E402
from mods.film_sims.film_recipes_3d import (  # noqa: E402
    RECIPES_3D,
    FilmRecipe3D,
    evaluate_recipe_3d,
)

# ---------------------------------------------------------------------------
# Constants & Canonical Tables
# ---------------------------------------------------------------------------

CANONICAL_SIMS: dict[str, str] = {
    "provia": "PROVIA",
    "provia/standard": "PROVIA",
    "provia standard": "PROVIA",
    "standard": "PROVIA",
    "velvia": "Velvia",
    "velvia/vivid": "Velvia",
    "velvia vivid": "Velvia",
    "vivid": "Velvia",
    "astia": "Astia",
    "astia/soft": "Astia",
    "astia soft": "Astia",
    "soft": "Astia",
    "classic chrome": "Classic Chrome",
    "classicchrome": "Classic Chrome",
    "classic-chrome": "Classic Chrome",
    "classic neg": "Classic Neg",
    "classic neg.": "Classic Neg",
    "classic negative": "Classic Neg",
    "classicneg": "Classic Neg",
    "classic-neg": "Classic Neg",
    "classicnega": "Classic Neg",
    "pro neg. hi": "PRO Neg. Hi",
    "pro neg hi": "PRO Neg. Hi",
    "pro neg high": "PRO Neg. Hi",
    "pro-neg-hi": "PRO Neg. Hi",
    "proneghi": "PRO Neg. Hi",
    "negahi": "PRO Neg. Hi",
    "pro neg. std": "Pro Negative",
    "pro neg std": "Pro Negative",
    "pro neg standard": "Pro Negative",
    "pro-neg-std": "Pro Negative",
    "pro negative": "Pro Negative",
    "pronegstd": "Pro Negative",
    "negastd": "Pro Negative",
    "eterna": "ETERNA",
    "eterna/cinema": "ETERNA",
    "eterna cinema": "ETERNA",
    "eterna bleach bypass": "Eterna Bleach Bypass",
    "eterna-bleach-bypass": "Eterna Bleach Bypass",
    "bleach bypass": "Eterna Bleach Bypass",
    "bleach-bypass": "Eterna Bleach Bypass",
    "bleachbypass": "Eterna Bleach Bypass",
    "nostalgic neg": "Nostalgic Neg",
    "nostalgic neg.": "Nostalgic Neg",
    "nostalgic negative": "Nostalgic Neg",
    "nostalgicneg": "Nostalgic Neg",
    "nostalgic-neg": "Nostalgic Neg",
    "nostalgicnega": "Nostalgic Neg",
    "reala ace": "Reala Ace",
    "realaace": "Reala Ace",
    "reala-ace": "Reala Ace",
    "acros": "Acros",
    "acros+ye": "Acros+Ye",
    "acros ye": "Acros+Ye",
    "acros+y": "Acros+Ye",
    "acros-ye": "Acros+Ye",
    "acros yellow": "Acros+Ye",
    "acros+yellow": "Acros+Ye",
    "acros+ye filter": "Acros+Ye",
    "acros+yellow filter": "Acros+Ye",
    "acros yellow filter": "Acros+Ye",
    "acros+r": "Acros+R",
    "acros r": "Acros+R",
    "acros-r": "Acros+R",
    "acros red": "Acros+R",
    "acros+red": "Acros+R",
    "acros+r filter": "Acros+R",
    "acros+red filter": "Acros+R",
    "acros red filter": "Acros+R",
    "acros+g": "Acros+G",
    "acros g": "Acros+G",
    "acros-g": "Acros+G",
    "acros green": "Acros+G",
    "acros+green": "Acros+G",
    "acros+g filter": "Acros+G",
    "acros+green filter": "Acros+G",
    "acros green filter": "Acros+G",
    "monochrome": "Monochrome",
    "black & white": "Monochrome",
    "black and white": "Monochrome",
    "b&w": "Monochrome",
    "bw": "Monochrome",
    "monochrome+ye": "Monochrome+Ye",
    "monochrome ye": "Monochrome+Ye",
    "monochrome+y": "Monochrome+Ye",
    "monochrome-ye": "Monochrome+Ye",
    "monochrome yellow": "Monochrome+Ye",
    "monochrome+yellow": "Monochrome+Ye",
    "monochrome+ye filter": "Monochrome+Ye",
    "monochrome+yellow filter": "Monochrome+Ye",
    "monochrome yellow filter": "Monochrome+Ye",
    "mono ye": "Monochrome+Ye",
    "mono yellow": "Monochrome+Ye",
    "monochrome+r": "Monochrome+R",
    "monochrome r": "Monochrome+R",
    "monochrome-r": "Monochrome+R",
    "monochrome red": "Monochrome+R",
    "monochrome+red": "Monochrome+R",
    "monochrome+r filter": "Monochrome+R",
    "monochrome+red filter": "Monochrome+R",
    "monochrome red filter": "Monochrome+R",
    "mono r": "Monochrome+R",
    "mono red": "Monochrome+R",
    "monochrome+g": "Monochrome+G",
    "monochrome g": "Monochrome+G",
    "monochrome-g": "Monochrome+G",
    "monochrome green": "Monochrome+G",
    "monochrome+green": "Monochrome+G",
    "monochrome+g filter": "Monochrome+G",
    "monochrome+green filter": "Monochrome+G",
    "monochrome green filter": "Monochrome+G",
    "mono g": "Monochrome+G",
    "mono green": "Monochrome+G",
    "sepia": "Sepia",
}

MONOCHROME_SIMS: frozenset[str] = frozenset({
    "Monochrome",
    "Monochrome+Ye",
    "Monochrome+R",
    "Monochrome+G",
    "Acros",
    "Acros+Ye",
    "Acros+R",
    "Acros+G",
})

OPTICAL_BW_FILTERS: dict[str, tuple[float, float, float]] = {
    "None": (0.30, 0.59, 0.11),
    "Ye": (0.42, 0.55, 0.03),
    "R": (0.80, 0.20, 0.00),
    "G": (0.18, 0.78, 0.04),
}

PUBLIC_SAFE_SIM_NAMES: dict[str, str] = {
    "PROVIA": "Fuji Standard",
    "Velvia": "Fuji Vivid",
    "Astia": "Fuji Soft",
    "Classic Chrome": "Classic Documentary",
    "Classic Neg": "Classic Print Negative",
    "PRO Neg. Hi": "Studio Portrait Hi",
    "Pro Negative": "Studio Portrait Std",
    "ETERNA": "Cinema Neutral",
    "Eterna Bleach Bypass": "Cinema Silver",
    "Nostalgic Neg": "Amber Negative",
    "Reala Ace": "True Print Ace",
    "Acros": "Fine B&W",
    "Acros+Ye": "Fine B&W Yellow",
    "Acros+R": "Fine B&W Red",
    "Acros+G": "Fine B&W Green",
    "Monochrome": "Mono Standard",
    "Monochrome+Ye": "Mono Yellow",
    "Monochrome+R": "Mono Red",
    "Monochrome+G": "Mono Green",
    "Sepia": "Warm Sepia",
}

VALID_DR: frozenset[str] = frozenset({"DR100", "DR200", "DR400", "Auto"})
VALID_DR_PRIORITY: frozenset[str] = frozenset({"Off", "Auto", "Weak", "Strong"})
VALID_LEVEL3: frozenset[str] = frozenset({"Off", "Weak", "Strong"})
VALID_GRAIN_SIZE: frozenset[str] = frozenset({"Small", "Large"})

WB_MODE_ALIASES: dict[str, str] = {
    "auto": "Auto",
    "awb": "Auto",
    "auto wb": "Auto",
    "auto white balance": "Auto",
    "auto-white": "Auto (White Priority)",
    "auto white priority": "Auto (White Priority)",
    "auto (white priority)": "Auto (White Priority)",
    "white priority": "Auto (White Priority)",
    "auto-ambience": "Auto (Ambience Priority)",
    "auto ambience priority": "Auto (Ambience Priority)",
    "auto (ambience priority)": "Auto (Ambience Priority)",
    "auto ambiance priority": "Auto (Ambience Priority)",
    "ambience priority": "Auto (Ambience Priority)",
    "daylight": "Daylight",
    "fine": "Daylight",
    "sunny": "Daylight",
    "shade": "Shade",
    "cloudy": "Shade",
    "fluorescent 1": "Fluorescent 1",
    "fluorescent-1": "Fluorescent 1",
    "fluorescent1": "Fluorescent 1",
    "fluorescent light 1": "Fluorescent 1",
    "fl light 1": "Fluorescent 1",
    "flight1": "Fluorescent 1",
    "fluorescent 2": "Fluorescent 2",
    "fluorescent-2": "Fluorescent 2",
    "fluorescent2": "Fluorescent 2",
    "fluorescent light 2": "Fluorescent 2",
    "fl light 2": "Fluorescent 2",
    "flight2": "Fluorescent 2",
    "fluorescent 3": "Fluorescent 3",
    "fluorescent-3": "Fluorescent 3",
    "fluorescent3": "Fluorescent 3",
    "fluorescent light 3": "Fluorescent 3",
    "fl light 3": "Fluorescent 3",
    "flight3": "Fluorescent 3",
    "incandescent": "Incandescent",
    "incand": "Incandescent",
    "tungsten": "Incandescent",
    "underwater": "Underwater",
    "uwater": "Underwater",
    "color temp": "Color Temp",
    "color temperature": "Color Temp",
    "colour temperature": "Color Temp",
    "temperature": "Color Temp",
    "kelvin": "Color Temp",
    "k": "Color Temp",
    "custom": "Custom",
    "custom 1": "Custom",
    "custom 2": "Custom",
    "custom 3": "Custom",
    "as shot": "As Shot",
}

_FP_SIM_CODES: dict[str, str] = {
    "PROVIA": "PROVIA",
    "STD": "PROVIA",
    "VIVID": "Velvia",
    "VELVIA": "Velvia",
    "SOFT": "Astia",
    "ASTIA": "Astia",
    "CLASSIC": "Classic Chrome",
    "CLASSICCHROME": "Classic Chrome",
    "CLASSIC_CHROME": "Classic Chrome",
    "CLASSICNEG": "Classic Neg",
    "CLASSIC_NEG": "Classic Neg",
    "CLASSICNEGA": "Classic Neg",
    "PRONEGHI": "PRO Neg. Hi",
    "PRO_NEG_HI": "PRO Neg. Hi",
    "NEGAHI": "PRO Neg. Hi",
    "PRONEGSTD": "Pro Negative",
    "PRO_NEG_STD": "Pro Negative",
    "NEGASTD": "Pro Negative",
    "ETERNA": "ETERNA",
    "BLEACHBYPASS": "Eterna Bleach Bypass",
    "ETERNA_BLEACH_BYPASS": "Eterna Bleach Bypass",
    "NOSTALGICNEG": "Nostalgic Neg",
    "NOSTALGIC_NEG": "Nostalgic Neg",
    "NOSTALGICNEGA": "Nostalgic Neg",
    "REALAACE": "Reala Ace",
    "REALA_ACE": "Reala Ace",
    "ACROS": "Acros",
    "ACROSYE": "Acros+Ye",
    "ACROS_YE": "Acros+Ye",
    "ACROSR": "Acros+R",
    "ACROS_R": "Acros+R",
    "ACROSG": "Acros+G",
    "ACROS_G": "Acros+G",
    "MONOCHROME": "Monochrome",
    "BW": "Monochrome",
    "BYE": "Monochrome+Ye",
    "MONOCHROME_YE": "Monochrome+Ye",
    "BR": "Monochrome+R",
    "MONOCHROME_R": "Monochrome+R",
    "BG": "Monochrome+G",
    "MONOCHROME_G": "Monochrome+G",
    "SEPIA": "Sepia",
}


class RecipeValidationError(ValueError):
    """Raised when a recipe violates Fujifilm hardware constraints."""


@dataclass(frozen=True)
class FujiRecipe:
    """Validated Fujifilm recipe with explicit WB serialization and shooting hints."""

    name: str = "Untitled Recipe"
    film_simulation: str = "PROVIA"
    dynamic_range: str = "DR100"
    d_range_priority: str = "Off"
    highlight_tone: float = 0.0
    shadow_tone: float = 0.0
    color: int = 0
    color_chrome_effect: str = "Off"
    color_chrome_fx_blue: str = "Off"
    wb_mode: str = "Auto"
    wb_kelvin: int | None = None
    wb_shift_red: int = 0
    wb_shift_blue: int = 0
    mono_wc: int = 0
    mono_mg: int = 0
    grain_effect: str = "Off"
    grain_size: str = "Small"
    sharpness: int = 0
    noise_reduction: int = 0
    clarity: int = 0
    smooth_skin: str = "Off"
    exposure_compensation: str | None = None
    iso_hint: str | None = None
    author: str | None = None
    camera_hint: str | None = None
    legacy_tone_scale: bool = False
    warnings: tuple[str, ...] = field(default_factory=tuple)

    @property
    def is_monochrome(self) -> bool:
        return self.film_simulation in MONOCHROME_SIMS

    @property
    def is_sepia(self) -> bool:
        return self.film_simulation == "Sepia"

    @property
    def optical_filter(self) -> str:
        if "+Ye" in self.film_simulation:
            return "Ye"
        if "+R" in self.film_simulation:
            return "R"
        if "+G" in self.film_simulation:
            return "G"
        return "None"

    @property
    def effective_dynamic_range(self) -> str:
        if self.d_range_priority == "Weak":
            return "DR200"
        if self.d_range_priority == "Strong":
            return "DR400"
        if self.d_range_priority == "Auto":
            return "DR200"
        return self.dynamic_range

    @property
    def effective_highlight_tone(self) -> float:
        if self.d_range_priority == "Weak":
            return -1.0
        if self.d_range_priority == "Strong":
            return -2.0
        if self.d_range_priority == "Auto":
            return -1.0
        return self.highlight_tone

    @property
    def effective_shadow_tone(self) -> float:
        if self.d_range_priority == "Weak":
            return -1.0
        if self.d_range_priority == "Strong":
            return -2.0
        if self.d_range_priority == "Auto":
            return -1.0
        return self.shadow_tone

    def shooting_hints(self) -> dict[str, Any]:
        """Return OSD/shooting metadata (EV compensation is never baked into LUTs)."""
        dr = self.effective_dynamic_range
        dr_headroom = None
        if dr in ("DR200", "DR400"):
            stops = "+1 EV" if dr == "DR200" else "+2 EV"
            dr_headroom = (
                f"{dr} ({stops} highlight compression; Sony Standard has ~1.33 stops "
                "less highlight headroom than Log — consider -1 EV ETTR on bright scenes)"
            )
        return {
            "wb_mode": self.wb_mode,
            "wb_kelvin": self.wb_kelvin,
            "exposure_compensation": self.exposure_compensation,
            "iso_hint": self.iso_hint,
            "dr_headroom_hint": dr_headroom,
            "camera_hint": self.camera_hint,
        }

    def public_safe_name(self) -> str:
        """Return a trademark-safe display name replacing Fujifilm simulation marks."""
        sim_safe = PUBLIC_SAFE_SIM_NAMES.get(self.film_simulation, self.film_simulation)
        if not self.name or self.name == "Untitled Recipe":
            return sim_safe
        out = self.name
        for mark, replacement in sorted(PUBLIC_SAFE_SIM_NAMES.items(), key=lambda kv: -len(kv[0])):
            out = re.sub(re.escape(mark), replacement, out, flags=re.IGNORECASE)
        return out

    def public_display_name(self, *, sanitize_trademarks: bool = False) -> str:
        """Return display name, optionally replacing Fujifilm trademarks."""
        if sanitize_trademarks:
            return self.public_safe_name()
        sim_safe = PUBLIC_SAFE_SIM_NAMES.get(self.film_simulation, self.film_simulation)
        if self.name and self.name != "Untitled Recipe":
            return self.name
        return sim_safe

    def to_dict(self) -> dict[str, Any]:
        """Serialize explicitly, always keeping wb_mode and wb_kelvin (even at 5500 K)."""
        return {
            "name": self.name,
            "film_simulation": self.film_simulation,
            "dynamic_range": self.dynamic_range,
            "d_range_priority": self.d_range_priority,
            "highlight_tone": self.highlight_tone,
            "shadow_tone": self.shadow_tone,
            "color": self.color,
            "color_chrome_effect": self.color_chrome_effect,
            "color_chrome_fx_blue": self.color_chrome_fx_blue,
            "wb_mode": self.wb_mode,
            "wb_kelvin": self.wb_kelvin,
            "wb_shift_red": self.wb_shift_red,
            "wb_shift_blue": self.wb_shift_blue,
            "mono_wc": self.mono_wc,
            "mono_mg": self.mono_mg,
            "grain_effect": self.grain_effect,
            "grain_size": self.grain_size,
            "sharpness": self.sharpness,
            "noise_reduction": self.noise_reduction,
            "clarity": self.clarity,
            "smooth_skin": self.smooth_skin,
            "exposure_compensation": self.exposure_compensation,
            "iso_hint": self.iso_hint,
            "author": self.author,
            "camera_hint": self.camera_hint,
            "legacy_tone_scale": self.legacy_tone_scale,
            "warnings": list(self.warnings),
        }

    def to_json(self) -> str:
        return json.dumps(self.to_dict(), indent=2)


# ---------------------------------------------------------------------------
# Normalization & Validation
# ---------------------------------------------------------------------------

def normalize_film_simulation(raw: str) -> str:
    key = re.sub(r"\s+", " ", raw.strip().lower()).replace("–", "-").replace("—", "-")
    key = key.replace(" + ", "+").replace("+ ", "+").replace(" +", "+")
    if key in CANONICAL_SIMS:
        return CANONICAL_SIMS[key]
    upper_key = re.sub(r"[^A-Z0-9_]", "", raw.strip().upper())
    if upper_key in _FP_SIM_CODES:
        return _FP_SIM_CODES[upper_key]
    raise RecipeValidationError(f"Unknown Film Simulation: {raw!r}")


def _clean_num_str(s: str) -> str:
    return (
        s.strip()
        .replace("\u2212", "-")
        .replace("\u2013", "-")
        .replace("\u2014", "-")
        .replace("~", "-")
        .replace("+", "")
    )


def _is_half_step(val: float) -> bool:
    return abs(val * 2.0 - round(val * 2.0)) < 1e-6


def validate_recipe(
    recipe: FujiRecipe,
    *,
    allow_legacy_tone: bool = True,
) -> FujiRecipe:
    """Validate Fujifilm hardware bounds and mutual-exclusion rules."""
    warnings = list(recipe.warnings)
    sim = normalize_film_simulation(recipe.film_simulation)

    if recipe.dynamic_range not in VALID_DR:
        raise RecipeValidationError(f"Invalid dynamic_range {recipe.dynamic_range!r}")
    if recipe.d_range_priority not in VALID_DR_PRIORITY:
        raise RecipeValidationError(f"Invalid d_range_priority {recipe.d_range_priority!r}")
    for label, val in (
        ("color_chrome_effect", recipe.color_chrome_effect),
        ("color_chrome_fx_blue", recipe.color_chrome_fx_blue),
        ("grain_effect", recipe.grain_effect),
        ("smooth_skin", recipe.smooth_skin),
    ):
        if val not in VALID_LEVEL3:
            raise RecipeValidationError(f"Invalid {label} {val!r}")
    if recipe.grain_size not in VALID_GRAIN_SIZE:
        raise RecipeValidationError(f"Invalid grain_size {recipe.grain_size!r}")

    legacy_tone = recipe.legacy_tone_scale
    for label, tone in (("highlight_tone", recipe.highlight_tone), ("shadow_tone", recipe.shadow_tone)):
        if not _is_half_step(tone):
            raise RecipeValidationError(f"{label}={tone} must be in 0.5-step increments")
        if -2.0 <= tone <= 4.0:
            continue
        if allow_legacy_tone and -4.0 <= tone < -2.0:
            legacy_tone = True
            msg = f"{label}={tone:+.1f} uses legacy -4..+4 scale (X-Processor <= 3)"
            if msg not in warnings:
                warnings.append(msg)
        else:
            raise RecipeValidationError(f"{label}={tone} out of range [-2, +4]")

    if not (-4 <= recipe.color <= 4):
        raise RecipeValidationError(f"color={recipe.color} out of range [-4, +4]")
    if recipe.color != 0 and (sim in MONOCHROME_SIMS or sim == "Sepia"):
        raise RecipeValidationError(f"color={recipe.color} is not valid on monochrome/Sepia simulation {sim!r}")

    if not (-9 <= recipe.wb_shift_red <= 9):
        raise RecipeValidationError(f"wb_shift_red={recipe.wb_shift_red} out of range [-9, +9]")
    if not (-9 <= recipe.wb_shift_blue <= 9):
        raise RecipeValidationError(f"wb_shift_blue={recipe.wb_shift_blue} out of range [-9, +9]")
    if recipe.wb_kelvin is not None and not (2500 <= recipe.wb_kelvin <= 10000):
        raise RecipeValidationError(f"wb_kelvin={recipe.wb_kelvin} out of range [2500, 10000]")

    if not (-18 <= recipe.mono_wc <= 18) or not (-18 <= recipe.mono_mg <= 18):
        raise RecipeValidationError(
            f"mono_wc/mono_mg ({recipe.mono_wc}, {recipe.mono_mg}) out of range [-18, +18]"
        )
    if (recipe.mono_wc != 0 or recipe.mono_mg != 0) and sim not in MONOCHROME_SIMS:
        raise RecipeValidationError(
            f"mono_wc/mono_mg is only valid on Monochrome/Acros simulations, not {sim!r}"
        )

    if not (-4 <= recipe.sharpness <= 4):
        raise RecipeValidationError(f"sharpness={recipe.sharpness} out of range [-4, +4]")
    if not (-4 <= recipe.noise_reduction <= 4):
        raise RecipeValidationError(f"noise_reduction={recipe.noise_reduction} out of range [-4, +4]")
    if not (-5 <= recipe.clarity <= 5):
        raise RecipeValidationError(f"clarity={recipe.clarity} out of range [-5, +5]")

    if recipe.d_range_priority != "Off":
        msg = (
            f"D-Range Priority={recipe.d_range_priority} overrides manual "
            "dynamic_range, highlight_tone, and shadow_tone"
        )
        if msg not in warnings:
            warnings.append(msg)

    if recipe.wb_mode == "Color Temp" and recipe.wb_kelvin is None:
        raise RecipeValidationError("wb_mode='Color Temp' requires explicit wb_kelvin")

    return replace(
        recipe,
        film_simulation=sim,
        legacy_tone_scale=legacy_tone,
        warnings=tuple(warnings),
    )


# ---------------------------------------------------------------------------
# Format Parsers: FR1, JSON, FP1 XML, Free-Text / OCR
# ---------------------------------------------------------------------------

def encode_fr1(recipe: FujiRecipe) -> str:
    """Encode a FujiRecipe delta from defaults into an FR1.<base64url> share code."""
    defaults = FujiRecipe().to_dict()
    cur = recipe.to_dict()
    delta = {
        k: v for k, v in cur.items()
        if k not in ("warnings", "legacy_tone_scale")
        and (v != defaults[k] or k in ("wb_mode", "wb_kelvin", "film_simulation", "name"))
    }
    raw = json.dumps(delta, separators=(",", ":"), sort_keys=True).encode("utf-8")
    b64 = base64.urlsafe_b64encode(raw).decode("ascii").rstrip("=")
    return f"FR1.{b64}"


def parse_fr1(code: str, *, allow_legacy_tone: bool = True) -> FujiRecipe:
    m = re.search(r"FR1\.([A-Za-z0-9_-]+)", code.strip())
    if not m:
        raise RecipeValidationError("FR1 share code not found (expected 'FR1.<payload>')")
    payload = m.group(1)
    pad = "=" * (-len(payload) % 4)
    try:
        raw = base64.urlsafe_b64decode(payload + pad)
        data = json.loads(raw.decode("utf-8"))
    except Exception as exc:
        raise RecipeValidationError(f"Invalid FR1 share code: {exc}") from exc
    if not isinstance(data, dict):
        raise RecipeValidationError("FR1 payload must decode to a JSON object")
    return parse_recipe_dict(data, allow_legacy_tone=allow_legacy_tone)


def parse_recipe_dict(data: dict[str, Any], *, allow_legacy_tone: bool = True) -> FujiRecipe:
    """Parse normalized dict (accepts both snake_case and sadziu camelCase schemas)."""
    if "recipe" in data and isinstance(data["recipe"], dict):
        data = data["recipe"]

    def _get(*keys: str, default: Any = None) -> Any:
        for k in keys:
            if k in data and data[k] is not None:
                return data[k]
        return default

    def _level3(v: Any, default: str = "Off") -> str:
        if v is None:
            return default
        s = str(v).strip().capitalize()
        return s if s in VALID_LEVEL3 else default

    dr_raw = str(_get("dynamic_range", "dynamicRange", default="DR100")).strip().upper()
    if dr_raw == "AUTO":
        dr = "Auto"
    elif dr_raw.isdigit():
        dr = f"DR{dr_raw}"
    else:
        dr = dr_raw

    wb_kelvin = _get("wb_kelvin", "kelvin", default=None)
    if wb_kelvin is not None and wb_kelvin != "":
        wb_kelvin = int(wb_kelvin)
    else:
        wb_kelvin = None

    wb_raw = _get("wb_mode", "whiteBalance", default=None)
    if wb_raw is not None:
        wb_mode, parsed_k = _parse_wb_string(str(wb_raw))
        if wb_kelvin is None:
            wb_kelvin = parsed_k
    else:
        wb_mode = "Color Temp" if wb_kelvin is not None else "Auto"

    recipe = FujiRecipe(
        name=str(_get("name", default="Untitled Recipe")),
        film_simulation=str(_get("film_simulation", "filmSim", default="PROVIA")),
        dynamic_range=dr,
        d_range_priority=str(_get("d_range_priority", "dRangePriority", default="Off")).strip().capitalize(),
        highlight_tone=float(_get("highlight_tone", "highlight", default=0.0)),
        shadow_tone=float(_get("shadow_tone", "shadow", default=0.0)),
        color=int(round(float(_get("color", default=0)))),
        color_chrome_effect=_level3(_get("color_chrome_effect", "colorChromeEffect")),
        color_chrome_fx_blue=_level3(_get("color_chrome_fx_blue", "colorChromeFxBlue")),
        wb_mode=wb_mode,
        wb_kelvin=wb_kelvin,
        wb_shift_red=int(round(float(_get("wb_shift_red", "wbShiftRed", default=0)))),
        wb_shift_blue=int(round(float(_get("wb_shift_blue", "wbShiftBlue", default=0)))),
        mono_wc=int(round(float(_get("mono_wc", "monoWC", default=0)))),
        mono_mg=int(round(float(_get("mono_mg", "monoMG", default=0)))),
        grain_effect=_level3(_get("grain_effect", "grainEffect")),
        grain_size=str(_get("grain_size", "grainSize", default="Small")).strip().capitalize(),
        sharpness=int(round(float(_get("sharpness", default=0)))),
        noise_reduction=int(round(float(_get("noise_reduction", "noiseReduction", default=0)))),
        clarity=int(round(float(_get("clarity", default=0)))),
        smooth_skin=_level3(_get("smooth_skin", "smoothSkin")),
        exposure_compensation=_get("exposure_compensation", "exposureComp", default=None) or None,
        iso_hint=_get("iso_hint", "iso", default=None) or None,
        author=_get("author", default=None) or None,
        camera_hint=_get("camera_hint", "camera", default=None) or None,
    )
    return validate_recipe(recipe, allow_legacy_tone=allow_legacy_tone)


def parse_fp1_xml(xml_text: str, *, allow_legacy_tone: bool = True, name: str = "FP1 Recipe") -> FujiRecipe:
    """Parse Fujifilm X RAW Studio .FP1/.FP2/.FP3 XML conversion profile."""
    cleaned = xml_text.lstrip("\ufeff").strip()
    try:
        root = ET.fromstring(cleaned)
    except ET.ParseError as exc:
        raise RecipeValidationError(f"Invalid FP1 XML: {exc}") from exc

    group = root.find(".//PropertyGroup")
    if group is None:
        group = root

    label_attr = (group.attrib.get("label") or "").strip()
    device_attr = (group.attrib.get("device") or "").strip() or None
    parsed_name = name
    parsed_author: str | None = None
    if label_attr:
        m_by = re.match(r"^(.*?)\s+by\s+(.+)$", label_attr, flags=re.IGNORECASE)
        if m_by:
            parsed_name = m_by.group(1).strip()
            parsed_author = m_by.group(2).strip()
        else:
            parsed_name = label_attr

    tags: dict[str, str] = {}
    for elem in group.iter():
        if elem.text and elem.text.strip():
            tags[elem.tag] = elem.text.strip()

    if parsed_name == name and "RecipeName" in tags:
        parsed_name = tags["RecipeName"]

    sim_raw = tags.get("FilmSimulation", "PROVIA")
    dr_raw = tags.get("DynamicRange", "100")
    m_dr = re.search(r"(100|200|400)", dr_raw)
    if m_dr:
        dr = f"DR{m_dr.group(1)}"
    elif "auto" in dr_raw.lower():
        dr = "Auto"
    else:
        dr = dr_raw.upper()

    wb_raw = tags.get("WhiteBalance", "Auto")
    if wb_raw.strip().lower() == "invalid":
        wb_raw = "Auto"
    wb_mode, wb_kelvin = _parse_wb_string(wb_raw)
    k_str = tags.get("WBColorTemp") or tags.get("ColorTemperature")
    if k_str:
        k_val = int(float(k_str))
        if k_val > 0:
            wb_kelvin = k_val
            if wb_raw.strip().lower() in ("temperature", "invalid", "auto", ""):
                wb_mode = "Color Temp"

    def _fp_num(keys: tuple[str, ...], *, tenths: bool = False) -> float:
        for key in keys:
            if key in tags:
                v = float(_clean_num_str(tags[key]))
                if tenths and abs(v) > 4.0:
                    v /= 10.0
                return v
        return 0.0

    grain_raw = tags.get("GrainEffect", "Off").capitalize()
    grain_size = (tags.get("GrainEffectSize") or tags.get("GrainSize") or "Small").capitalize()
    if grain_raw == "Off":
        grain_size = "Small"

    cce_raw = (tags.get("ChromeEffect") or tags.get("ColorChromeEffect") or "Off").capitalize()
    ccb_raw = (tags.get("ColorChromeBlue") or tags.get("ColorChromeFXBlue") or "Off").capitalize()

    ev_comp: str | None = None
    if "ExposureBias" in tags:
        m_ev = re.match(r"^([PM])(\d)P(\d\d)$", tags["ExposureBias"].strip())
        if m_ev:
            sign = "-" if m_ev.group(1) == "M" else "+"
            ev_comp = f"{sign}{m_ev.group(2)}.{m_ev.group(3)} EV"

    recipe = FujiRecipe(
        name=parsed_name,
        film_simulation=sim_raw,
        dynamic_range=dr,
        d_range_priority=tags.get("DRangePriority", "Off").capitalize(),
        highlight_tone=_fp_num(("HighlightTone",), tenths=True),
        shadow_tone=_fp_num(("ShadowTone",), tenths=True),
        color=int(round(_fp_num(("Color",)))),
        color_chrome_effect=cce_raw if cce_raw in VALID_LEVEL3 else "Off",
        color_chrome_fx_blue=ccb_raw if ccb_raw in VALID_LEVEL3 else "Off",
        wb_mode=wb_mode,
        wb_kelvin=wb_kelvin,
        wb_shift_red=int(round(_fp_num(("WBShiftR", "WBShiftRed")))),
        wb_shift_blue=int(round(_fp_num(("WBShiftB", "WBShiftBlue")))),
        mono_wc=int(round(_fp_num(("BlackImageTone", "MonochromeWC", "WC")))),
        mono_mg=int(round(_fp_num(("MonochromaticColor_RG", "MonochromeMG", "MG")))),
        grain_effect=grain_raw if grain_raw in VALID_LEVEL3 else "Off",
        grain_size=grain_size if grain_size in VALID_GRAIN_SIZE else "Small",
        sharpness=int(round(_fp_num(("Sharpness",)))),
        noise_reduction=int(round(_fp_num(("NoisReduction", "NoiseReduction", "HighISONR")))),
        clarity=int(round(_fp_num(("Clarity",)))),
        smooth_skin=tags.get("SmoothSkin", "Off").capitalize(),
        exposure_compensation=ev_comp,
        author=parsed_author,
        camera_hint=device_attr,
    )
    return validate_recipe(recipe, allow_legacy_tone=allow_legacy_tone)


def _parse_wb_string(raw: str) -> tuple[str, int | None]:
    s = raw.strip()
    m_k = re.search(r"(\d{4,5})\s*K\b", s, flags=re.IGNORECASE)
    kelvin = int(m_k.group(1)) if m_k else None
    low = re.sub(r"(\d{4,5})\s*K\b", "", s, flags=re.IGNORECASE).strip(" ,;-")
    mode = WB_MODE_ALIASES.get(low.lower())
    if mode is None:
        mode = WB_MODE_ALIASES.get(s.lower())
    if mode is None:
        if kelvin is not None:
            mode = "Color Temp"
        elif "white priority" in s.lower():
            mode = "Auto (White Priority)"
        elif "ambience priority" in s.lower() or "ambiance priority" in s.lower():
            mode = "Auto (Ambience Priority)"
        elif "daylight" in s.lower() or "sunny" in s.lower():
            mode = "Daylight"
        elif "shade" in s.lower() or "cloudy" in s.lower():
            mode = "Shade"
        elif "incandescent" in s.lower() or "tungsten" in s.lower() or "incand" in s.lower():
            mode = "Incandescent"
        elif "underwater" in s.lower() or "uwater" in s.lower():
            mode = "Underwater"
        elif "custom" in s.lower():
            mode = "Custom"
        elif "fluorescent" in s.lower() or "fl light" in s.lower() or "flight" in s.lower():
            for idx in ("1", "2", "3"):
                if idx in s:
                    mode = f"Fluorescent {idx}"
                    break
            else:
                mode = "Fluorescent 1"
        else:
            mode = "Auto"
    return mode, kelvin


_TEXT_LABELS: list[tuple[str, re.Pattern[str]]] = [
    ("color_chrome_fx_blue", re.compile(r"colou?r\s*chrome\s*(?:effect\s*)?(?:fx\s*)?blue\b", re.IGNORECASE)),
    ("color_chrome_effect", re.compile(r"colou?r\s*chrome(?:\s*effect)?\b", re.IGNORECASE)),
    ("wb_shift_red", re.compile(r"(?:wb|white\s*balance)\s*shift\s*r(?:ed)?\b", re.IGNORECASE)),
    ("wb_shift_blue", re.compile(r"(?:wb|white\s*balance)\s*shift\s*b(?:lue)?\b", re.IGNORECASE)),
    ("wb_shift_both", re.compile(r"(?:wb|white\s*balance)\s*shift\b", re.IGNORECASE)),
    ("white_balance", re.compile(r"white\s*balance|\bWB\b", re.IGNORECASE)),
    ("kelvin", re.compile(r"colou?r\s*temp(?:erature)?", re.IGNORECASE)),
    ("film_simulation", re.compile(r"film\s*sim(?:ulation)?\b", re.IGNORECASE)),
    ("d_range_priority", re.compile(r"(?:d(?:ynamic)?\s*[- ]?range\s*priority|dr\s*priority)\b", re.IGNORECASE)),
    ("dynamic_range", re.compile(r"(?:dynamic\s*range|\bDR\b)", re.IGNORECASE)),
    ("grain_size", re.compile(r"grain\s*size\b", re.IGNORECASE)),
    ("grain_effect", re.compile(r"grain(?:\s*effect)?\b", re.IGNORECASE)),
    ("mono_wc_mg", re.compile(r"(?:monochromatic\s*colou?r|mono\s*wc/mg|wc/mg)\b", re.IGNORECASE)),
    ("mono_wc", re.compile(r"mono(?:chromatic)?\s*colou?r\s*:?\s*\(?(?:warm\s*/\s*cool|WC)\)?", re.IGNORECASE)),
    ("mono_mg", re.compile(r"mono(?:chromatic)?\s*colou?r\s*:?\s*\(?(?:magenta\s*/\s*green|MG)\)?", re.IGNORECASE)),
    ("highlight_tone", re.compile(r"highlights?(?:\s*tone)?\b", re.IGNORECASE)),
    ("shadow_tone", re.compile(r"shadows?(?:\s*tone)?\b", re.IGNORECASE)),
    ("sharpness", re.compile(r"sharp(?:ness|ening)\b", re.IGNORECASE)),
    ("noise_reduction", re.compile(r"(?:high\s*iso\s*)?noise\s*reduction|high\s*iso\s*nr|\bNR\b", re.IGNORECASE)),
    ("clarity", re.compile(r"clarit[yv]?\b", re.IGNORECASE)),
    ("smooth_skin", re.compile(r"smooth\s*skin(?:\s*effect)?\b", re.IGNORECASE)),
    ("exposure_compensation", re.compile(r"exposure(?:\s*compensation)?|\bEV\b", re.IGNORECASE)),
    ("camera_hint", re.compile(r"camera(?:\s*/\s*sensor)?|\bsensor\b", re.IGNORECASE)),
    ("iso_hint", re.compile(r"\bISO\b", re.IGNORECASE)),
    ("color", re.compile(r"\bcolou?r\b", re.IGNORECASE)),
]


def _find_line_labels(line: str) -> list[tuple[str, int, int]]:
    taken: list[tuple[int, int]] = []
    found: list[tuple[str, int, int]] = []
    for key, pat in _TEXT_LABELS:
        for m in pat.finditer(line):
            a, b = m.span()
            if any(a < tb and b > ta for ta, tb in taken):
                continue
            taken.append((a, b))
            found.append((key, a, b))
    found.sort(key=lambda x: x[1])
    deduped: list[tuple[str, int, int]] = []
    for item in found:
        if not deduped or deduped[-1][0] != item[0]:
            deduped.append(item)
    return deduped


def _parse_wb_shifts(seg: str) -> tuple[int | None, int | None]:
    m_r = re.search(
        r"([+~\u2212\u2013\u2014-]?\d+)\s*R(?:ed)?\b|\bR\s*[:=]\s*([+~\u2212\u2013\u2014-]?\d+)",
        seg,
        flags=re.IGNORECASE,
    )
    m_b = re.search(
        r"([+~\u2212\u2013\u2014-]?\d+)\s*B(?:lue)?\b|\bB\s*[:=]\s*([+~\u2212\u2013\u2014-]?\d+)",
        seg,
        flags=re.IGNORECASE,
    )
    r_val = int(_clean_num_str(m_r.group(1) or m_r.group(2))) if m_r else None
    b_val = int(_clean_num_str(m_b.group(1) or m_b.group(2))) if m_b else None
    return r_val, b_val


def _parse_text_segment(key: str, seg: str, fields: dict[str, Any]) -> bool:
    v = re.sub(r"^[\s:=|]+", "", seg).strip()
    if not v:
        return False

    if key == "film_simulation":
        try:
            fields["film_simulation"] = normalize_film_simulation(v)
            return True
        except RecipeValidationError:
            for cand in sorted(CANONICAL_SIMS.keys(), key=len, reverse=True):
                if re.search(r"(?<![a-z0-9])" + re.escape(cand) + r"(?![a-z0-9])", v.lower()):
                    fields["film_simulation"] = CANONICAL_SIMS[cand]
                    return True
            return False
    if key == "dynamic_range":
        m_dr = re.search(r"(?:DR\s*[-]?\s*(100|200|400)|\b(100|200|400)\s*%?|\b(Auto)\b)", v, flags=re.IGNORECASE)
        if m_dr:
            if m_dr.group(3):
                fields["dynamic_range"] = "Auto"
            else:
                fields["dynamic_range"] = f"DR{m_dr.group(1) or m_dr.group(2)}"
            return True
        return False
    if key == "d_range_priority":
        word = v.split()[0].capitalize()
        if word in VALID_DR_PRIORITY:
            fields["d_range_priority"] = word
            return True
        return False
    if key in ("highlight_tone", "shadow_tone", "color", "sharpness", "noise_reduction", "clarity", "mono_wc", "mono_mg"):
        m_num = re.search(r"([+~\u2212\u2013\u2014-]?\s*\d+(?:[.,]\d+)?)", v)
        if not m_num:
            return False
        num = float(_clean_num_str(m_num.group(1).replace(" ", "").replace(",", ".")))
        fields[key] = num if key in ("highlight_tone", "shadow_tone") else int(round(num))
        return True
    if key in ("color_chrome_effect", "color_chrome_fx_blue", "smooth_skin"):
        m_l3 = re.search(r"\b(off|weak|strong)\b", v, flags=re.IGNORECASE)
        if m_l3:
            fields[key] = m_l3.group(1).capitalize()
            return True
        return False
    if key == "grain_size":
        m_gs = re.search(r"\b(small|large)\b", v, flags=re.IGNORECASE)
        if m_gs:
            fields["grain_size"] = m_gs.group(1).capitalize()
            return True
        return False
    if key == "grain_effect":
        m_ge = re.search(r"\b(off|weak|strong)\b", v, flags=re.IGNORECASE)
        if not m_ge:
            return False
        fields["grain_effect"] = m_ge.group(1).capitalize()
        m_gs = re.search(r"\b(small|large)\b", v, flags=re.IGNORECASE)
        if m_gs:
            fields["grain_size"] = m_gs.group(1).capitalize()
        return True
    if key == "kelvin":
        m_k = re.search(r"(\d{4,5})\s*K?\b", v, flags=re.IGNORECASE)
        if m_k:
            fields["wb_kelvin"] = int(m_k.group(1))
            fields.setdefault("wb_mode", "Color Temp")
            return True
        return False
    if key == "white_balance":
        r_val, b_val = _parse_wb_shifts(v)
        if r_val is not None:
            fields["wb_shift_red"] = r_val
        if b_val is not None:
            fields["wb_shift_blue"] = b_val
        wb_head = re.split(r"[,;]", v, maxsplit=1)[0]
        wb_mode, wb_kelvin = _parse_wb_string(wb_head)
        fields["wb_mode"] = wb_mode
        if wb_kelvin is not None:
            fields["wb_kelvin"] = wb_kelvin
        return True
    if key == "wb_shift_red":
        m_num = re.search(r"([+~\u2212\u2013\u2014-]?\s*\d+)", v)
        if m_num:
            fields["wb_shift_red"] = int(_clean_num_str(m_num.group(1).replace(" ", "")))
            return True
        return False
    if key == "wb_shift_blue":
        m_num = re.search(r"([+~\u2212\u2013\u2014-]?\s*\d+)", v)
        if m_num:
            fields["wb_shift_blue"] = int(_clean_num_str(m_num.group(1).replace(" ", "")))
            return True
        return False
    if key == "wb_shift_both":
        r_val, b_val = _parse_wb_shifts(v)
        if r_val is not None:
            fields["wb_shift_red"] = r_val
        if b_val is not None:
            fields["wb_shift_blue"] = b_val
        return r_val is not None or b_val is not None
    if key == "mono_wc_mg":
        m_wc = re.search(r"WC\s*[:=]?\s*([+~\u2212\u2013\u2014-]?\d+)", v, flags=re.IGNORECASE)
        m_mg = re.search(r"MG\s*[:=]?\s*([+~\u2212\u2013\u2014-]?\d+)", v, flags=re.IGNORECASE)
        if m_wc:
            fields["mono_wc"] = int(_clean_num_str(m_wc.group(1)))
        if m_mg:
            fields["mono_mg"] = int(_clean_num_str(m_mg.group(1)))
        return bool(m_wc or m_mg)
    if key in ("exposure_compensation", "iso_hint", "camera_hint"):
        fields[key] = v
        return True
    return False


def parse_text_recipe(text: str, *, allow_legacy_tone: bool = True, name: str | None = None) -> FujiRecipe:
    """Parse free-text / Fuji X Weekly / multi-line & two-column OCR recipe cards."""
    normalized = (
        text.replace("\xa0", " ")
        .replace("\u2212", "-")
        .replace("\u2013", "-")
        .replace("\u2014", "-")
        .replace("\r\n", "\n")
    )
    fields: dict[str, Any] = {}
    lines = [ln.strip() for ln in normalized.splitlines() if ln.strip()]
    labelled = [_find_line_labels(ln) for ln in lines]

    if name:
        fields["name"] = name
    elif lines and not labelled[0] and len(lines[0]) <= 80:
        first = lines[0]
        try:
            normalize_film_simulation(first)
        except RecipeValidationError:
            m_by = re.match(r"^(.*?)\s*(?:-+\s*)?\bby\s+(.+)$", first, flags=re.IGNORECASE)
            if m_by and m_by.group(1).strip():
                fields["name"] = m_by.group(1).strip()
                fields["author"] = m_by.group(2).strip()
            else:
                fields["name"] = first

    for i, ln in enumerate(lines):
        labs = labelled[i]
        if not labs:
            continue
        inline_hit = False
        for j, (key, _a, b) in enumerate(labs):
            end = labs[j + 1][1] if j + 1 < len(labs) else len(ln)
            seg = ln[b:end]
            if _parse_text_segment(key, seg, fields):
                inline_hit = True
        if inline_hit:
            continue

        # Multi-line / two-column OCR: label-only line followed within 3 lines by values
        tried = 0
        for k in range(i + 1, len(lines)):
            if tried >= 3:
                break
            if labelled[k]:
                break
            tried += 1
            tokens = re.split(r"\s{2,}|\t", lines[k])
            if len(tokens) == len(labs):
                for (key, _a, _b), tok in zip(labs, tokens):
                    _parse_text_segment(key, tok, fields)
                break
            if len(labs) == 1:
                if _parse_text_segment(labs[0][0], lines[k], fields):
                    break

    # Fallback: unlabeled Film Simulation anywhere in text
    if "film_simulation" not in fields:
        for cand in sorted(CANONICAL_SIMS.keys(), key=len, reverse=True):
            if cand in ("standard", "vivid", "soft", "bw"):
                continue
            if re.search(r"(?<![a-z0-9])" + re.escape(cand) + r"(?![a-z0-9])", normalized.lower()):
                fields["film_simulation"] = CANONICAL_SIMS[cand]
                break

    return parse_recipe_dict(fields, allow_legacy_tone=allow_legacy_tone)


def parse_fuji_recipe(
    source: str | dict[str, Any] | Path,
    *,
    allow_legacy_tone: bool = True,
    name: str | None = None,
) -> FujiRecipe:
    """Auto-detect and parse FR1, JSON, FP1/FP2/FP3 XML, or text/OCR recipe."""
    if isinstance(source, Path):
        text = source.read_text(encoding="utf-8-sig")
        return parse_fuji_recipe(text, allow_legacy_tone=allow_legacy_tone, name=name or source.stem)
    if isinstance(source, dict):
        return parse_recipe_dict(source, allow_legacy_tone=allow_legacy_tone)
    s = source.lstrip("\ufeff").strip()
    if re.search(r"FR1\.[A-Za-z0-9_-]+", s):
        return parse_fr1(s, allow_legacy_tone=allow_legacy_tone)
    if s.startswith("{"):
        return parse_recipe_dict(json.loads(s), allow_legacy_tone=allow_legacy_tone)
    if s.startswith("<"):
        return parse_fp1_xml(s, allow_legacy_tone=allow_legacy_tone, name=name or "FP1 Recipe")
    return parse_text_recipe(s, allow_legacy_tone=allow_legacy_tone, name=name)


# ---------------------------------------------------------------------------
# Color Math & FirmwareFilmModel Stage Composer (FujiRecipeOverlay)
# ---------------------------------------------------------------------------

def _srgb_to_linear(c: np.ndarray) -> np.ndarray:
    c = np.clip(c, 0.0, 1.0)
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)


def _linear_to_srgb(c: np.ndarray) -> np.ndarray:
    c = np.clip(c, 0.0, 1.0)
    return np.where(c <= 0.0031308, 12.92 * c, 1.055 * (c ** (1.0 / 2.4)) - 0.055)


def _smoothstep(edge0: float, edge1: float, x: np.ndarray) -> np.ndarray:
    t = np.clip((x - edge0) / (edge1 - edge0), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def _fritsch_carlson_eval(pts: list[tuple[float, float]], x: np.ndarray) -> np.ndarray:
    """Monotone cubic Hermite spline matching sadziu/Fuji-Recipe-Converter FR.makeCurve."""
    n = len(pts)
    xs = [p[0] for p in pts]
    ys = [p[1] for p in pts]
    d = [(ys[i + 1] - ys[i]) / (xs[i + 1] - xs[i]) for i in range(n - 1)]
    m = [d[0]]
    for i in range(1, n - 1):
        m.append(0.0 if d[i - 1] * d[i] <= 0.0 else 0.5 * (d[i - 1] + d[i]))
    m.append(d[-1])
    for i in range(n - 1):
        if d[i] == 0.0:
            m[i] = 0.0
            m[i + 1] = 0.0
            continue
        a = m[i] / d[i]
        b = m[i + 1] / d[i]
        s = a * a + b * b
        if s > 9.0:
            t = 3.0 / np.sqrt(s)
            m[i] = t * a * d[i]
            m[i + 1] = t * b * d[i]

    xv = np.clip(x, xs[0], xs[-1])
    out = np.empty_like(xv)
    for k in range(n - 1):
        mask = (xv >= xs[k]) & (xv <= xs[k + 1] if k == n - 2 else xv < xs[k + 1])
        h = xs[k + 1] - xs[k]
        u = (xv[mask] - xs[k]) / h
        u2 = u * u
        u3 = u2 * u
        out[mask] = (
            (2.0 * u3 - 3.0 * u2 + 1.0) * ys[k]
            + (u3 - 2.0 * u2 + u) * h * m[k]
            + (-2.0 * u3 + 3.0 * u2) * ys[k + 1]
            + (u3 - u2) * h * m[k + 1]
        )
    return np.clip(out, 0.0, 1.0)


def _linear_rec709_to_oklab(rgb: np.ndarray) -> np.ndarray:
    r, g, b = rgb[..., 0], rgb[..., 1], rgb[..., 2]
    l = 0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b
    m = 0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b
    s = 0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b
    l_ = np.cbrt(np.maximum(l, 0.0))
    m_ = np.cbrt(np.maximum(m, 0.0))
    s_ = np.cbrt(np.maximum(s, 0.0))
    L = 0.2104542553 * l_ + 0.7936177850 * m_ - 0.0040720468 * s_
    a = 1.9779984951 * l_ - 2.4285922050 * m_ + 0.4505937099 * s_
    bb = 0.0259040371 * l_ + 0.7827717662 * m_ - 0.8086757660 * s_
    return np.stack([L, a, bb], axis=-1)


def _oklab_to_linear_rec709(lab: np.ndarray) -> np.ndarray:
    L, a, bb = lab[..., 0], lab[..., 1], lab[..., 2]
    l_ = L + 0.3963377774 * a + 0.2158037573 * bb
    m_ = L - 0.1055613458 * a - 0.0638541728 * bb
    s_ = L - 0.0894841775 * a - 1.2914855480 * bb
    l = l_ * l_ * l_
    m = m_ * m_ * m_
    s = s_ * s_ * s_
    r = +4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s
    g = -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s
    b = -0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s
    return np.clip(np.stack([r, g, b], axis=-1), 0.0, 1.0)


@dataclass(frozen=True)
class FujiRecipeOverlay:
    """Composable stage overlay applied onto any base look.

    mode="auto" uses FirmwareFilmModel linear-light pre-look DR/H/S for
    RECIPES_3D / FilmRecipe3D bases, and sadziu's Fritsch-Carlson post-LUT
    sRGB spline for opaque display-referred Cube bases.
    """

    recipe: FujiRecipe
    base_look: str | FilmRecipe3D | Cube | None = None
    mode: str = "auto"

    def evaluate(self, rgb_srgb: np.ndarray) -> np.ndarray:
        """Apply recipe stages over sRGB [0, 1] input."""
        r = self.recipe
        base = self.base_look if self.base_look is not None else r.film_simulation
        use_display_spline = (
            self.mode == "display_spline"
            or (self.mode == "auto" and isinstance(base, Cube))
        )

        lin = _srgb_to_linear(np.asarray(rgb_srgb, dtype=np.float64))

        # 1. Relative WB Shift in linear RGB (0.3 / 9 = 0.0333 EV/step -> +/-0.30 EV at +/-9)
        if r.wb_shift_red != 0 or r.wb_shift_blue != 0:
            ev_per_step = 0.3 / 9.0
            gr = 2.0 ** (ev_per_step * r.wb_shift_red)
            gb = 2.0 ** (ev_per_step * r.wb_shift_blue)
            norm = 0.2126 * gr + 0.7152 + 0.0722 * gb
            gains = np.array([gr / norm, 1.0 / norm, gb / norm], dtype=np.float64)
            lin = np.clip(lin * gains, 0.0, 1.0)

        # 2. Linear-light scalar luminance toneGain (FirmwareFilmModel mode)
        dr = r.effective_dynamic_range
        dr_param = {"DR100": 0.0, "DR200": 0.25, "DR400": 0.50, "Auto": 0.25}[dr]
        hi = r.effective_highlight_tone
        sh = r.effective_shadow_tone
        if not use_display_spline and (dr_param > 0.0 or abs(hi) > 1e-6 or abs(sh) > 1e-6):
            y = np.maximum(0.2126 * lin[..., 0] + 0.7152 * lin[..., 1] + 0.0722 * lin[..., 2], 1e-7)
            ev = np.log2(y / 0.18)
            adj_ev = ev.copy()
            if abs(hi) > 1e-6:
                adj_ev += (hi * 0.22) * _smoothstep(-0.5, 2.5, ev)
            if abs(sh) > 1e-6:
                shad_w = (1.0 - _smoothstep(-4.5, 0.0, ev)) * _smoothstep(-10.0, -5.5, ev)
                adj_ev -= (sh * 0.28) * shad_w
            if dr_param > 0.0:
                adj_ev -= dr_param * _smoothstep(0.5, 4.5, adj_ev) * (adj_ev - 0.5)
            scale = np.exp2(np.clip(adj_ev - ev, -4.0, 4.0))
            lin = np.clip(lin * scale[..., None], 0.0, 1.0)

        # 3. Optical B&W filter for external Cube monochrome bases + Base Look lookup
        srgb = _linear_to_srgb(lin)
        if isinstance(base, Cube):
            if r.is_monochrome and r.optical_filter != "None":
                wr, wg, wb = OPTICAL_BW_FILTERS[r.optical_filter]
                luma = wr * srgb[..., 0] + wg * srgb[..., 1] + wb * srgb[..., 2]
                srgb = np.repeat(np.clip(luma, 0.0, 1.0)[..., None], 3, axis=-1)
            srgb = np.clip(base.sample_unit(srgb), 0.0, 1.0)
        elif isinstance(base, FilmRecipe3D):
            srgb = evaluate_recipe_3d(srgb, base)
        elif isinstance(base, str):
            if base not in RECIPES_3D:
                raise KeyError(f"Base look {base!r} not in RECIPES_3D")
            srgb = evaluate_recipe_3d(srgb, RECIPES_3D[base])
        else:
            raise TypeError(f"Unsupported base_look type: {type(base)!r}")

        # 3b. Post-LUT Fritsch-Carlson spline for opaque display-referred .cube inputs
        if use_display_spline and (dr_param > 0.0 or abs(hi) > 1e-6 or abs(sh) > 1e-6):
            tone_step = 0.022
            dr_steps = {"DR100": 0.0, "DR200": 1.0, "DR400": 2.0, "Auto": 1.0}[dr]
            pts = [
                (0.0, 0.0),
                (0.25, float(np.clip(0.25 - sh * tone_step, 0.06, 0.40))),
                (0.50, 0.50),
                (0.75, float(np.clip(0.75 + hi * tone_step - dr_steps * tone_step, 0.60, 0.93))),
                (1.0, 1.0),
            ]
            srgb = _fritsch_carlson_eval(pts, srgb)

        # 4. OKLCh Color + Color Chrome Effect + Color Chrome FX Blue (disabled in B&W/Sepia)
        cce_map = {"Off": 0.0, "Weak": 0.45, "Strong": 0.85}
        cce = cce_map[r.color_chrome_effect]
        ccb = cce_map[r.color_chrome_fx_blue]
        if not r.is_monochrome and not r.is_sepia and (r.color != 0 or cce > 0.0 or ccb > 0.0):
            lab = _linear_rec709_to_oklab(_srgb_to_linear(srgb))
            if r.color != 0:
                sat_scale = max(0.2, 1.0 + r.color * 0.07)
                lab[..., 1] *= sat_scale
                lab[..., 2] *= sat_scale
            if cce > 0.0 or ccb > 0.0:
                chroma = np.hypot(lab[..., 1], lab[..., 2])
                hue_deg = (np.degrees(np.arctan2(lab[..., 2], lab[..., 1])) + 360.0) % 360.0
                diff = np.abs(((hue_deg - 255.0 + 180.0) % 360.0) - 180.0)
                hue_bump = 0.5 * (1.0 + np.cos(np.pi * np.clip(diff / 45.0, 0.0, 1.0)))
                depth = (cce + ccb * hue_bump) * _smoothstep(0.05, 0.20, chroma)
                lab[..., 0] *= (1.0 - 0.12 * depth)
                lab[..., 1] *= (1.0 + 0.06 * depth)
                lab[..., 2] *= (1.0 + 0.06 * depth)
            srgb = _linear_to_srgb(_oklab_to_linear_rec709(lab))

        # 5. Tapered Monochrome WC/MG (-18..+18)
        if r.is_monochrome and (r.mono_wc != 0 or r.mono_mg != 0):
            y = 0.2126 * srgb[..., 0] + 0.7152 * srgb[..., 1] + 0.0722 * srgb[..., 2]
            taper = np.clip(4.0 * y * (1.0 - y), 0.0, 1.0)
            wc = r.mono_wc / 18.0
            mg = r.mono_mg / 18.0
            dr_t = (0.045 * wc + 0.025 * mg) * taper
            dg_t = (-0.030 * mg) * taper
            db_t = (-0.045 * wc + 0.025 * mg) * taper
            srgb = np.clip(srgb + np.stack([dr_t, dg_t, db_t], axis=-1), 0.0, 1.0)

        return np.clip(srgb, 0.0, 1.0)


def build_recipe_lut(
    recipe: FujiRecipe,
    *,
    base_look: str | FilmRecipe3D | Cube | None = None,
    mode: str = "auto",
    size: int = 33,
) -> Cube:
    """Build a 33^3 or 65^3 Cube for a validated FujiRecipe."""
    ax = np.linspace(0.0, 1.0, size, dtype=np.float64)
    rr, gg, bb = np.meshgrid(ax, ax, ax, indexing="ij")
    grid_rgb = np.stack([rr, gg, bb], axis=-1)
    table = FujiRecipeOverlay(recipe=recipe, base_look=base_look, mode=mode).evaluate(grid_rgb)
    return Cube(
        size=size,
        domain_min=np.zeros(3, dtype=np.float64),
        domain_max=np.ones(3, dtype=np.float64),
        table=table,
        title=recipe.public_display_name(),
    )


def export_recipe_cube(
    recipe: FujiRecipe,
    out_path: Path,
    *,
    base_look: str | FilmRecipe3D | Cube | None = None,
    mode: str = "auto",
    size: int = 33,
) -> Cube:
    cube = build_recipe_lut(recipe, base_look=base_look, mode=mode, size=size)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(cube_to_text(cube), encoding="utf-8")
    return cube
