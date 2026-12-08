# ILCE-7M3 4.04 colour mods: Film Sims 3D and Recipe Lab

RAM-only colour mods for the Sony a7 III on firmware **4.04 only**. They are loaded by the USB-to-RAM pack
(`../pack_v4/`). The evidence record is `docs/evidence/0867-…`. For licences, see [NOTICE.md](NOTICE.md)
(GPL-3.0 ports).

## One colour mod at a time

Arrivederci, Film Sims 3D and Recipe Lab all change the same colour pipeline. Mixing them is undefined.

- The launcher (`tools/native_camera/mlv2/ram_launch_ilce7m3*.sh`) moves those three `.mod` files into
  `/tmp_bt/mods/Color/`.
- The Mods tab shows them under a **Color** folder.
- The core's existing folder rule keeps at most one mod of a folder ON: enabling one switches the others OFF.
- The folder is chosen by file name, so a renamed colour mod lands in the root and is not exclusive.

## Build

Requirements: Python 3 with `ziglang` (clang and ld.lld), `pyelftools`, `unicorn` and `capstone`.

```bash
python mods/ilce_7m3/color/film_sims_3d/build_film_sims_3d.py   # -> film_sims_3d/build/FilmSims3D.mod
python mods/ilce_7m3/color/recipe_lab/build_recipe_lab.py       # -> recipe_lab/build/RecipeLab.mod
```

The builds are reproducible. Expected SHA-256 (E0867):

- `FilmSims3D.mod`: `03ec024baea0e319b97e0841100d02a75dfbb0347a662587c212419a407d59e6` (177,068 B)
- `RecipeLab.mod`: `bb079c72ca31267194077a6622e99a462b5582f2033b0e36bd50ce1b72274bc2` (25,780 B)

## Test (Unicorn, no camera)

```bash
(cd mods/ilce_7m3/color/film_sims_3d && MOD_PATH=build/FilmSims3D.mod python test_film_sims_3d_unicorn.py)
(cd mods/ilce_7m3/color/recipe_lab  && MOD_PATH=build/RecipeLab.mod  python test_recipe_lab_unicorn.py)
```

## Banner

`banner/a7_banner.h` is shared by both pickers. It draws a 460×74 translucent rounded card at Y 336 on the
640×480 RGBA4444 OSD plane:

- a caption with the brand and position;
- the look name in Inter SemiBold 24 px, with chevrons;
- a position bar.

The code has no divide and no pointer tables, because each mod's relocation count is asserted. To regenerate
the atlas, run `python banner/gen_banner_font.py` with `INTER_DIR` pointing at Inter's static TTFs. To preview
on the host, use `banner/preview_compose.py`.

## Film Sims 3D ERR 22

- ERR 22 means:
  - the SHM magic is present;
  - the colour vtables are stock;
  - the CODE window is neither this build's hook blob nor the previous kit.
- After a power cycle, or after another Film Sims 3D build, the tail RAM can keep a dead kit of ours.
- The installer now reinstalls when both headers are still ours, each within the fill tolerance of 10 bits:
  - SHM `proto_ver` is 1;
  - the CODE header is `ZPCH`, protocol 1.
- Anything else still refuses and logs `foreign_kit`, `kit_proto`, `kit_diff_words` and `kit_diff_maxbits`.
- The owner saw ERR 22 in v3 and v4. With this recovery build it is gone on the camera (owner observation,
  E0867); it is also covered in Unicorn (I4b).

## Known gap: movie mode

The owner reports that photo mode works, but in movie mode neither mod changes the picture and no banner
appears. Likely causes (inference):

- Film Sims 3D hooks only `CC_Cap` and `CC_MonLV`;
- Creative Style is ignored under a Picture Profile;
- the movie OSD may use other planes.

Both mods log read-only diagnostics (`map …`, `hits_live`/`hits_cap`, `apply_rc`). A `film_sims_3d.log` and
`recipe_lab.log` from movie mode, with the Picture Profile OFF, is the next input.
