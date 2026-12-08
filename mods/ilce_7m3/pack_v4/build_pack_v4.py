#!/usr/bin/env python3
"""Build the ILCE-7M3 4.04 USB-to-RAM pack v4 (MLV2.TAR + libJit.so) from the v3 USB-to-RAM tester pack.

Input: the v3 tester pack directory (README "USB-to-RAM Tester Pack (v3)"), pinned by hash:
    MLV2.TAR  82b2264d9adc1a7ab8067df938d89836654e7b97ac408c509ff1d4f2d9aa48fe
    libJit.so 87c53b4b7fc1b6dc0dcf280c2b5a211ac2d1e99ebfc5ad4d86afeb254ef5e92b

Changes against v3:
  - core.bin: action mods read OFF / ON in the Mods tab like switches (patch_core_onoff.py).
  - libJit.so: the embedded launcher moves Arrivederci, FilmSims3D and RecipeLab into /tmp_bt/mods/Color, where
    core.bin keeps at most one of them ON (patch_launcher_color.py), and it pins the new MLV2.TAR digest.
  - HelloA7M3.mod removed; Cine422.mod (mods/cine422/ilce_7m3) added.
  - FilmSims3D.mod and RecipeLab.mod added from their build directories (mods/ilce_7m3/color/*/build); build them
    first with their build_*.py scripts.
  - Optional --mtf: replace MenuTouchFull.mod with a newer ILCE-7M3 build (mods/menu_touch_full).

Writes only to --out. Touches no camera, no USB. The result is what apps/android/a7m3_ram_loader loads
(copy MLV2.TAR, libJit.so and manifest.json into app/src/main/assets/ and set PIN_LIBJIT / PIN_MLV2), or what
tools/research/run_a7m3_ram_test.py-style host runners load.

    python mods/ilce_7m3/pack_v4/build_pack_v4.py --v3 <v3 pack dir> --out <output dir> [--mtf MenuTouchFull.mod]
"""
from __future__ import annotations

import argparse
import hashlib
import io
import json
import subprocess
import sys
import tarfile
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
V3_TAR_SHA = "82b2264d9adc1a7ab8067df938d89836654e7b97ac408c509ff1d4f2d9aa48fe"
V3_LJ_SHA = "87c53b4b7fc1b6dc0dcf280c2b5a211ac2d1e99ebfc5ad4d86afeb254ef5e92b"
CORE_IN_SHA = "3795031f320e1ac1e6e52dcfb5fe68f42925108f3a6582763557be8708ed6e43"
CORE_OUT_SHA = "e56481bfb69a03498883a6df0e1ffa0632c4971423e59435970987d4708ddcec"
DROP = {"HelloA7M3.mod"}
ADD = {
    "Cine422.mod": ROOT / "mods/cine422/ilce_7m3/Cine422.mod",
    "RecipeLab.mod": ROOT / "mods/ilce_7m3/color/recipe_lab/build/RecipeLab.mod",
    "FilmSims3D.mod": ROOT / "mods/ilce_7m3/color/film_sims_3d/build/FilmSims3D.mod",
}


def sha(b: bytes) -> str:
    return hashlib.sha256(b).hexdigest()


def smod(path: Path) -> bytes:
    if not path.is_file():
        raise SystemExit(f"missing {path} (build it first)")
    b = path.read_bytes()
    if b[:4] != b"SMOD":
        raise SystemExit(f"{path} is not an SMOD file")
    return b


def run_patch(script: Path, data: bytes) -> bytes:
    with tempfile.TemporaryDirectory() as td:
        src, dst = Path(td) / "in", Path(td) / "out"
        src.write_bytes(data)
        subprocess.run([sys.executable, str(script), str(src), str(dst)], check=True)
        return dst.read_bytes()


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--v3", type=Path, required=True, help="v3 USB-to-RAM tester pack directory")
    ap.add_argument("--out", type=Path, required=True, help="output directory (created)")
    ap.add_argument("--mtf", type=Path, help="optional ILCE-7M3 MenuTouchFull.mod to use instead of the v3 one")
    a = ap.parse_args()

    src_tar = (a.v3 / "MLV2.TAR").read_bytes()
    lj = (a.v3 / "libJit.so").read_bytes()
    if sha(src_tar) != V3_TAR_SHA or sha(lj) != V3_LJ_SHA:
        raise SystemExit("the --v3 pack is not the pinned v3 USB-to-RAM tester pack")

    out = io.BytesIO()
    tar = tarfile.open(fileobj=out, mode="w", format=tarfile.USTAR_FORMAT)
    members: dict[str, bytes] = {}

    def add(name: str, data: bytes, mode: int) -> None:
        ti = tarfile.TarInfo(name)
        ti.size, ti.mode, ti.uid, ti.gid, ti.uname, ti.gname, ti.mtime = len(data), mode, 0, 0, "root", "root", 0
        tar.addfile(ti, io.BytesIO(data))
        members[name] = data

    for m in tarfile.open(fileobj=io.BytesIO(src_tar)).getmembers():
        if m.name in DROP:
            continue
        data = tarfile.open(fileobj=io.BytesIO(src_tar)).extractfile(m.name).read()
        if m.name == "core.bin":
            assert sha(data) == CORE_IN_SHA, sha(data)
            data = run_patch(HERE / "patch_core_onoff.py", data)
            assert sha(data) == CORE_OUT_SHA, sha(data)
        elif m.name == "MenuTouchFull.mod" and a.mtf:
            data = smod(a.mtf)
        add(m.name, data, m.mode)
    for name, path in ADD.items():
        add(name, smod(path), 0o644)
    tar.close()
    tar_bytes = out.getvalue()
    tsha = sha(tar_bytes)

    lj2 = run_patch(HERE / "patch_launcher_color.py", lj)
    assert len(lj2) == len(lj) and lj2.count(V3_TAR_SHA.encode()) == 1
    lj2 = lj2.replace(V3_TAR_SHA.encode(), tsha.encode())

    a.out.mkdir(parents=True, exist_ok=True)
    (a.out / "MLV2.TAR").write_bytes(tar_bytes)
    (a.out / "libJit.so").write_bytes(lj2)
    manifest = {"target": "ILCE-7M3", "firmware": "4.04", "version": "v4-usb-ram",
                "files": {"MLV2.TAR": {"bytes": len(tar_bytes), "sha256": tsha},
                          "libJit.so": {"bytes": len(lj2), "sha256": sha(lj2)},
                          "core.bin": {"bytes": len(members["core.bin"]), "sha256": CORE_OUT_SHA}}}
    for k, v in members.items():
        if k.endswith(".mod"):
            manifest["files"][k] = {"bytes": len(v), "sha256": sha(v)}
    (a.out / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")

    check = tarfile.open(fileobj=io.BytesIO(tar_bytes))
    assert [m.name for m in check.getmembers()] == list(members)
    assert lj2.count(tsha.encode()) == 1 and b"/tmp_bt/mods/Color" in lj2
    print(json.dumps(manifest, indent=1))
    print(f"\nApp pins: PIN_LIBJIT = \"{sha(lj2)}\"  PIN_MLV2 = \"{tsha}\"")


if __name__ == "__main__":
    main()
