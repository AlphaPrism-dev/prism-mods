"""Layer 4A: Real `.ARW` visual regression, contact sheets, and CIEDE2000 heatmaps.

Compares ``Sony BIONZ X ISP + .bzlook`` (via ``bionz-cli render --mode photo``)
against ``linear-srgb -> F-Log2 -> Official 65^3 Fujifilm LUT`` on real Sony
``.ARW`` captures.  All outputs are tagged ``real-camera-capture`` and confined
to ``artifacts/``.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import subprocess
import sys
import zipfile
from datetime import datetime, timezone
from pathlib import Path
from typing import Any, Sequence

import numpy as np
from PIL import Image, ImageDraw

_CONVERTER_ROOT = Path(__file__).resolve().parents[2] / "apps/lut-converter"
if str(_CONVERTER_ROOT) not in sys.path:
    sys.path.insert(0, str(_CONVERTER_ROOT))

from lut_core.color import delta_e00, display_rgb_to_lab  # noqa: E402
from lut_core.cube import Cube  # noqa: E402

from mods.film_sims import dynamic_eval as de  # noqa: E402
from mods.film_sims import verify_official_luts as vol  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
DEFAULT_OUT_DIR = ROOT / "artifacts/analysis/layer4"
PROVENANCE = de.PROVENANCE_REAL_CAMERA_CAPTURE
SCHEMA = "fuji-raw-visual-eval/v1"

DEFAULT_PRESETS: tuple[str, ...] = tuple(
    slug for slug, tok in de.PRESET_TO_OFFICIAL_TOKEN if tok is not None
)


def find_bionz_cli() -> Path:
    """Return the compiled ``bionz-cli`` binary, preferring release."""
    for rel in (
        "apps/isp-studio/target/release/bionz-cli",
        "apps/isp-studio/target/debug/bionz-cli",
    ):
        cand = ROOT / rel
        if cand.is_file():
            return cand
    raise FileNotFoundError(
        "bionz-cli binary not found; build with "
        "`cargo build --manifest-path apps/isp-studio/Cargo.toml --bin bionz-cli --release`"
    )


def _arw_cache_key(arw_path: Path) -> str:
    """Stable short key distinguishing files with identical stems or modified bytes."""
    p = Path(arw_path)
    try:
        st = p.stat()
        token = f"{p.resolve()}|{st.st_size}|{st.st_mtime_ns}"
    except OSError:
        token = str(p)
    return hashlib.sha256(token.encode("utf-8")).hexdigest()[:10]


def decode_arw_linear(
    arw_path: Path,
    cache_dir: Path,
    *,
    max_side: int = 900,
    ev: float = 0.0,
    cli: Path | None = None,
) -> np.ndarray:
    """Decode an ``.ARW`` to float32 linear sRGB ``[H, W, 3]`` via ``bionz-cli render``."""
    cache_dir = vol.mkdir_confined(cache_dir, "linear cache dir")
    key = _arw_cache_key(arw_path)
    npy_path = vol.confine_write(cache_dir / f"{arw_path.stem}_{key}_ms{max_side}_ev{ev:+.2f}.npy", "linear npy")
    if not npy_path.is_file():
        exe = cli or find_bionz_cli()
        subprocess.run(
            [
                str(exe),
                "render",
                "--gamma-path",
                "linear-srgb",
                "--max-side",
                str(max_side),
                "--ev",
                str(ev),
                "-o",
                str(npy_path),
                str(arw_path),
            ],
            cwd=ROOT,
            check=True,
            capture_output=True,
            text=True,
        )
    return np.load(npy_path).astype(np.float64)


def render_bzlook_photo(
    arw_path: Path,
    preset_path: Path,
    out_png: Path,
    *,
    target: str = "a6400",
    max_side: int = 900,
    ev: float = 0.0,
    cli: Path | None = None,
) -> np.ndarray:
    """Develop an ``.ARW`` through a compiled ``.bzlook`` Photo preset via ``bionz-cli``."""
    out_png = vol.confine_write(out_png, "rendered png")
    vol.mkdir_confined(out_png.parent, "rendered png dir")
    exe = cli or find_bionz_cli()
    subprocess.run(
        [
            str(exe),
            "render",
            "--preset",
            str(preset_path),
            "--target",
            target,
            "--mode",
            "photo",
            "--max-side",
            str(max_side),
            "--ev",
            str(ev),
            "-o",
            str(out_png),
            str(arw_path),
        ],
        cwd=ROOT,
        check=True,
        capture_output=True,
        text=True,
    )
    with Image.open(out_png) as im:
        return np.asarray(im.convert("RGB"), dtype=np.float64) / 255.0


def render_official_fuji_lut(
    linear_rgb: np.ndarray,
    official_cube: Cube,
    *,
    white_scale: float = de.STILL_STANDARD_WHITE_SCALE,
    space_key: str = "flog2-rec2020",
) -> np.ndarray:
    """Scale camera linear-sRGB to ISO 18%-grey scene light and apply Official Fuji LUT."""
    scene_lin = np.asarray(linear_rgb, dtype=np.float64) * white_scale
    flat = scene_lin.reshape(-1, 3)
    out = de.eval_official_lut_linear(official_cube, flat, src_gamut="Rec.709", space_key=space_key)
    return out.reshape(scene_lin.shape)


def compute_pixel_de_map(ref_rgb: np.ndarray, test_rgb: np.ndarray) -> tuple[np.ndarray, dict[str, Any]]:
    """Compute per-pixel CIEDE2000 map ``[H, W]`` plus regional tonal/chroma stats."""
    ref = np.clip(np.asarray(ref_rgb, dtype=np.float64), 0.0, 1.0)
    test = np.clip(np.asarray(test_rgb, dtype=np.float64), 0.0, 1.0)
    if ref.shape != test.shape:
        raise ValueError(f"shape mismatch: ref {ref.shape} vs test {test.shape}")

    lab_ref = display_rgb_to_lab(ref, "srgb")
    lab_test = display_rgb_to_lab(test, "srgb")
    de_map = delta_e00(lab_ref, lab_test)

    l_ref = lab_ref[..., 0]
    c_ref = np.hypot(lab_ref[..., 1], lab_ref[..., 2])
    c_test = np.hypot(lab_test[..., 1], lab_test[..., 2])
    dl = lab_test[..., 0] - l_ref
    dc = c_test - c_ref

    def _mask_mean(mask: np.ndarray) -> float | None:
        return float(de_map[mask].mean()) if np.any(mask) else None

    diff = test - ref
    stats: dict[str, Any] = {
        "mean": float(de_map.mean()),
        "p50": float(np.percentile(de_map, 50)),
        "p95": float(np.percentile(de_map, 95)),
        "p99": float(np.percentile(de_map, 99)),
        "max": float(de_map.max()),
        "rgb_mae_pct": float(np.mean(np.abs(diff)) * 100.0),
        "delta_L_mean": float(dl.mean()),
        "delta_C_mean": float(dc.mean()),
        "highlights_mean": _mask_mean(l_ref > 75.0),
        "midtones_mean": _mask_mean((l_ref >= 25.0) & (l_ref <= 75.0)),
        "shadows_mean": _mask_mean(l_ref < 25.0),
        "saturated_mean": _mask_mean(c_ref > 35.0),
        "pct_gt_5_de00": float(np.mean(de_map > 5.0) * 100.0),
        "pct_gt_10_de00": float(np.mean(de_map > 10.0) * 100.0),
    }
    return de_map, stats


# Perceptual 5-stop colormap: navy (0) -> teal (0.25) -> green-yellow (0.55) -> orange-red (0.8) -> white (1.0).
_HEATMAP_STOPS = np.array(
    [
        [16, 24, 64],
        [24, 130, 175],
        [235, 220, 65],
        [225, 65, 30],
        [255, 245, 240],
    ],
    dtype=np.float64,
)
_HEATMAP_POS = np.array([0.0, 0.25, 0.55, 0.80, 1.0], dtype=np.float64)


def render_de_heatmap(de_map: np.ndarray, *, vmax: float = 15.0) -> np.ndarray:
    """Map a ``[H, W]`` CIEDE2000 array to a ``[H, W, 3]`` uint8 perceptual heatmap."""
    t = np.clip(np.asarray(de_map, dtype=np.float64) / max(vmax, 1e-6), 0.0, 1.0)
    rgb = np.empty((*t.shape, 3), dtype=np.uint8)
    for ch in range(3):
        rgb[..., ch] = np.clip(np.rint(np.interp(t, _HEATMAP_POS, _HEATMAP_STOPS[:, ch])), 0, 255).astype(np.uint8)
    return rgb


def build_contact_sheet(
    ref_rgb: np.ndarray,
    ours_rgb: np.ndarray,
    de_map: np.ndarray,
    *,
    title: str,
    stats: dict[str, Any],
    out_path: Path,
    vmax: float = 15.0,
) -> Path:
    """Compose a labeled 3-panel PNG: Official Fuji LUT | Sony ISP + .bzlook | dE2000 Heatmap."""
    out_path = vol.confine_write(out_path, "contact sheet")
    vol.mkdir_confined(out_path.parent, "contact sheet dir")

    h, w, _ = ref_rgb.shape
    gap = 6
    header_h = 46
    footer_h = 24
    total_w = w * 3 + gap * 2
    total_h = header_h + h + footer_h

    canvas = Image.new("RGB", (total_w, total_h), (18, 20, 24))
    ref_img = Image.fromarray(np.clip(np.rint(ref_rgb * 255.0), 0, 255).astype(np.uint8))
    our_img = Image.fromarray(np.clip(np.rint(ours_rgb * 255.0), 0, 255).astype(np.uint8))
    heat_img = Image.fromarray(render_de_heatmap(de_map, vmax=vmax))

    canvas.paste(ref_img, (0, header_h))
    canvas.paste(our_img, (w + gap, header_h))
    canvas.paste(heat_img, ((w + gap) * 2, header_h))

    draw = ImageDraw.Draw(canvas)
    hi = f"{stats['highlights_mean']:.1f}" if stats.get("highlights_mean") is not None else "-"
    mid = f"{stats['midtones_mean']:.1f}" if stats.get("midtones_mean") is not None else "-"
    shd = f"{stats['shadows_mean']:.1f}" if stats.get("shadows_mean") is not None else "-"
    summary = (
        f"{title}  |  mean dE00 {stats['mean']:.2f}  p95 {stats['p95']:.2f}  max {stats['max']:.1f}  "
        f"|  Hi/Mid/Shad {hi}/{mid}/{shd}  |  dL* {stats['delta_L_mean']:+.1f}  dC* {stats['delta_C_mean']:+.1f}"
    )
    draw.text((10, 8), summary, fill=(238, 240, 244))
    draw.text((10, 27), "1. Official 65^3 Fuji LUT (F-Log2)", fill=(165, 195, 235))
    draw.text((w + gap + 10, 27), "2. Sony BIONZ X ISP + .bzlook", fill=(235, 195, 130))
    draw.text(((w + gap) * 2 + 10, 27), f"3. CIEDE2000 Heatmap (0..{vmax:.0f})", fill=(240, 145, 125))

    # Colorbar at bottom right
    bar_x0 = (w + gap) * 2 + 10
    bar_w = min(220, w - 20)
    bar_y0 = header_h + h + 6
    if bar_w > 20:
        grad = np.linspace(0.0, vmax, bar_w)[None, :]
        bar_rgb = render_de_heatmap(grad, vmax=vmax)
        bar_img = Image.fromarray(np.repeat(bar_rgb, 10, axis=0))
        canvas.paste(bar_img, (bar_x0, bar_y0))
        draw.text((bar_x0 + bar_w + 8, bar_y0 - 2), f"0 .. {vmax:.0f} dE00 (>5: {stats['pct_gt_5_de00']:.1f}%)", fill=(190, 194, 200))

    canvas.save(out_path, format="PNG")
    return out_path


def build_overview_grid(sheet_paths: Sequence[Path], out_path: Path, *, cols: int = 1) -> Path:
    """Stack contact sheets into one multi-scene overview PNG."""
    if not sheet_paths:
        raise ValueError("sheet_paths must be non-empty")
    out_path = vol.confine_write(out_path, "overview grid")
    vol.mkdir_confined(out_path.parent, "overview grid dir")

    imgs: list[Image.Image] = []
    for p in sheet_paths:
        with Image.open(p) as im:
            imgs.append(im.convert("RGB"))
    cell_w = max(im.width for im in imgs)
    cell_h = max(im.height for im in imgs)
    rows = (len(imgs) + cols - 1) // cols
    pad = 8
    grid = Image.new("RGB", (cols * cell_w + (cols - 1) * pad, rows * cell_h + (rows - 1) * pad), (12, 14, 18))
    for idx, im in enumerate(imgs):
        r, c = divmod(idx, cols)
        grid.paste(im, (c * (cell_w + pad), r * (cell_h + pad)))
    grid.save(out_path, format="PNG")
    return out_path


def _load_official_cubes(drop: Path) -> list[Any]:
    extracted_root = vol.confine_write(drop / vol.EXTRACTED_DIRNAME, "extraction root")
    cubes = []
    for src in vol.scan_inputs(drop):
        if src.kind == "cube":
            if src.members[0].selection.keep:
                task = vol.load_and_classify(src.path)
                task.source = {"kind": "cube", "grid": vol.grid_marker(src.members[0].name)}
                cubes.append(task)
        else:
            target_dir = extracted_root / src.path.stem
            with zipfile.ZipFile(src.path) as zf:
                for cand in src.members:
                    if not cand.selection.keep:
                        continue
                    written = vol.extract_member(zf, cand.name, target_dir)
                    task = vol.load_and_classify(written)
                    task.source = {"kind": "zip", "grid": vol.grid_marker(cand.name)}
                    cubes.append(task)
    return cubes


def evaluate_raw_scenes(
    arw_paths: Sequence[Path],
    *,
    presets: Sequence[str] = DEFAULT_PRESETS,
    drop: Path = vol.DROP_DIR,
    out_dir: Path = DEFAULT_OUT_DIR,
    target: str = "a6400",
    max_side: int = 900,
    ev: float = 0.0,
) -> dict[str, Any]:
    """Run Layer 4A across ``arw_paths`` x ``presets`` and write sheets + reports."""
    out_dir = vol.mkdir_confined(out_dir, "layer4 out_dir")
    cache_dir = vol.mkdir_confined(out_dir / "cache", "layer4 cache")
    sheets_dir = vol.mkdir_confined(out_dir / "sheets", "layer4 sheets")
    renders_dir = vol.mkdir_confined(out_dir / "renders", "layer4 renders")

    cubes = _load_official_cubes(drop)
    tok_by_slug = dict(de.PRESET_TO_OFFICIAL_TOKEN)
    cli = find_bionz_cli()

    stem_counts: dict[str, int] = {}
    for arw in arw_paths:
        stem_counts[arw.stem] = stem_counts.get(arw.stem, 0) + 1
    scene_ids = [
        f"{arw.stem}_{_arw_cache_key(arw)[:6]}" if stem_counts[arw.stem] > 1 else arw.stem
        for arw in arw_paths
    ]

    linear_by_scene: dict[str, np.ndarray] = {}
    for arw, scene_id in zip(arw_paths, scene_ids):
        linear_by_scene[scene_id] = decode_arw_linear(arw, cache_dir, max_side=max_side, ev=ev, cli=cli)

    results: list[dict[str, Any]] = []
    overview_paths: dict[str, str] = {}

    for slug in presets:
        token = tok_by_slug.get(slug)
        if not token:
            continue
        off_task = vol._pick_reference_cube(cubes, token)
        if off_task is None or off_task.cube is None or off_task.space is None:
            continue
        preset_path = de.PRESETS_DIR / f"{slug}.bzlook"
        if not preset_path.is_file():
            continue

        preset_sheets: list[Path] = []
        for arw, scene_id in zip(arw_paths, scene_ids):
            lin = linear_by_scene[scene_id]
            ref_rgb = render_official_fuji_lut(lin, off_task.cube, space_key=off_task.space.key)
            our_rgb = render_bzlook_photo(
                arw,
                preset_path,
                renders_dir / f"{scene_id}_{slug}.png",
                target=target,
                max_side=max_side,
                ev=ev,
                cli=cli,
            )
            de_map, stats = compute_pixel_de_map(ref_rgb, our_rgb)
            sheet_path = build_contact_sheet(
                ref_rgb,
                our_rgb,
                de_map,
                title=f"{scene_id} | {slug}",
                stats=stats,
                out_path=sheets_dir / f"{scene_id}_{slug}.png",
            )
            preset_sheets.append(sheet_path)
            results.append(
                {
                    "scene": scene_id,
                    "arw_path": str(arw),
                    "preset": slug,
                    "official_cube": off_task.path.name,
                    "stats": stats,
                    "sheet_png": str(sheet_path),
                }
            )
        if preset_sheets:
            ov_path = build_overview_grid(preset_sheets, sheets_dir / f"overview_{slug}.png", cols=1)
            overview_paths[slug] = str(ov_path)

    # Per-preset aggregate
    by_preset: dict[str, dict[str, Any]] = {}
    for slug in presets:
        rows = [r for r in results if r["preset"] == slug]
        if not rows:
            continue
        by_preset[slug] = {
            "scenes": len(rows),
            "mean_de00": float(np.mean([r["stats"]["mean"] for r in rows])),
            "p95_de00": float(np.mean([r["stats"]["p95"] for r in rows])),
            "highlights_mean": float(np.mean([r["stats"]["highlights_mean"] for r in rows if r["stats"]["highlights_mean"] is not None]))
            if any(r["stats"]["highlights_mean"] is not None for r in rows)
            else None,
            "midtones_mean": float(np.mean([r["stats"]["midtones_mean"] for r in rows if r["stats"]["midtones_mean"] is not None]))
            if any(r["stats"]["midtones_mean"] is not None for r in rows)
            else None,
            "shadows_mean": float(np.mean([r["stats"]["shadows_mean"] for r in rows if r["stats"]["shadows_mean"] is not None]))
            if any(r["stats"]["shadows_mean"] is not None for r in rows)
            else None,
            "overview_png": overview_paths.get(slug),
        }

    report = {
        "schema": SCHEMA,
        "provenance": PROVENANCE,
        "generated_at": datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "target": target,
        "max_side": max_side,
        "scenes": [p.stem for p in arw_paths],
        "by_preset": by_preset,
        "pairs": results,
    }
    return report


def render_markdown(report: dict[str, Any]) -> str:
    lines = ["# Layer 4A: Real `.ARW` Visual Regression", ""]
    lines.append(f"- Schema: `{report['schema']}` | Provenance: `{report['provenance']}` | Target: `{report['target']}`")
    lines.append(f"- Scenes ({len(report['scenes'])}): " + ", ".join(f"`{s}`" for s in report["scenes"]))
    lines.append("")
    lines.append("| Preset | Scenes | Mean dE00 | p95 dE00 | Highlights | Midtones | Shadows |")
    lines.append("| :--- | ---: | ---: | ---: | ---: | ---: | ---: |")

    def _f(v: Any) -> str:
        return "-" if v is None else f"{float(v):.2f}"

    for slug, row in sorted(report["by_preset"].items()):
        lines.append(
            f"| `{slug}` | {row['scenes']} | {_f(row['mean_de00'])} | {_f(row['p95_de00'])} | "
            f"{_f(row['highlights_mean'])} | {_f(row['midtones_mean'])} | {_f(row['shadows_mean'])} |"
        )
    lines.append("")
    return "\n".join(lines)


def main(argv: Sequence[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        prog="python3 -m mods.film_sims.raw_visual_eval",
        description="Layer 4A: Real .ARW side-by-side contact sheets + CIEDE2000 heatmaps.",
    )
    parser.add_argument("--arw", nargs="+", type=Path, required=True, help="Input .ARW files (read-only)")
    parser.add_argument("--presets", default=",".join(DEFAULT_PRESETS), help="Comma-separated preset slugs")
    parser.add_argument("--drop", type=Path, default=vol.DROP_DIR, help="Official Fujifilm LUT drop folder")
    parser.add_argument("--out-dir", type=Path, default=DEFAULT_OUT_DIR, help="Output folder under artifacts/")
    parser.add_argument("--target", default="a6400", help="Compiled preset target")
    parser.add_argument("--max-side", type=int, default=900, help="Long side in pixels")
    parser.add_argument("--ev", type=float, default=0.0, help="Exposure offset in EV")
    args = parser.parse_args(argv)

    try:
        out_dir = vol.confine_write(args.out_dir, "--out-dir")
    except vol.WriteConfinementError as exc:
        print(f"refusing write path: {exc}", file=sys.stderr)
        return 2

    presets = [s.strip() for s in args.presets.split(",") if s.strip()]
    report = evaluate_raw_scenes(
        args.arw,
        presets=presets,
        drop=args.drop,
        out_dir=out_dir,
        target=args.target,
        max_side=args.max_side,
        ev=args.ev,
    )
    stamp = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%SZ")
    j_path = out_dir / f"raw-visual-{stamp}.json"
    m_path = out_dir / f"raw-visual-{stamp}.md"
    vol.write_text_confined(j_path, json.dumps(report, indent=2) + "\n", "report path")
    vol.write_text_confined(m_path, render_markdown(report), "report path")
    print(f"raw_visual_json: {j_path}")
    print(f"raw_visual_md: {m_path}")
    return 0


if __name__ == "__main__":  # pragma: no cover
    raise SystemExit(main())
