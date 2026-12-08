# ILCE-7M3 4.04 USB-to-RAM pack v4 (build recipe)

The repository ships no pack binaries. `build_pack_v4.py` derives v4 from the **USB-to-RAM Tester Pack (v3)**,
pinned as `MLV2.TAR` `82b2264d…` and `libJit.so` `87c53b4b…`. It writes only to `--out`.

What changes compared with v3:

| Change | Tool |
| --- | --- |
| Action mods read `OFF`/`ON` like switches; they used to read empty/`Active`. Three literal-pool words are retargeted in the pack `core.bin` (`3795031f…` → `e56481bf…`) and the FNV is recomputed. | `patch_core_onoff.py` |
| The launcher embedded in `libJit.so` moves Arrivederci, FilmSims3D and RecipeLab into `/tmp_bt/mods/Color`, where the core keeps one ON. Same-length edit; the MLV2 digest pin is updated. | `patch_launcher_color.py` |
| `HelloA7M3.mod` is removed. `Cine422.mod`, `FilmSims3D.mod` and `RecipeLab.mod` are added. | `build_pack_v4.py` |

```bash
python mods/ilce_7m3/color/film_sims_3d/build_film_sims_3d.py
python mods/ilce_7m3/color/recipe_lab/build_recipe_lab.py
python mods/ilce_7m3/pack_v4/build_pack_v4.py --v3 <v3 tester pack dir> --out <out dir> [--mtf MenuTouchFull.mod]
```

The script prints the manifest and the two app pins. With no `--mtf`, the expected pins are:

```
PIN_LIBJIT = "2a4ec58318e406669e436431d54e4b5178af51616e6b3a29ef53cccd79057378"
PIN_MLV2   = "cffd3500fd1dd25d0fd14438c0d820dd71c07e17f57e91a1a008f95096ea425e"
```

- `--mtf` swaps in a newer ILCE-7M3 `MenuTouchFull.mod` (see `mods/menu_touch_full/ILCE7M3_REAL_BODY.md`).
  This changes both pins.
- Core test: `python mods/ilce_7m3/pack_v4/test_core_onoff_unicorn.py <build dir> <4.04 lib dir>` needs
  `viewUnified2.so` and `libtestcmd.so` from the extracted 4.04 firmware, which are not in the repository.
- The repository's `core.c` is deliberately left unchanged. It does not build the pack core byte for byte, and
  other bodies' tests expect `Active`.
- Status: checked in Unicorn and on the host. The v4 pack ran on the owner's camera (E0867); the reported
  issues from those runs are Film Sims 3D ERR 22, now fixed in the source but not yet run on the camera, and
  movie mode.
