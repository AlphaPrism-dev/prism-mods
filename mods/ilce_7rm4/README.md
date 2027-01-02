# Sony ILCE-7RM4 FW 1.20 (`39110_04.2020071501`): Ported Mods

The 1.20 `viewUnified2.so` (`62a1c219...`) carries the ILCE-6400 menu code at 1.20 offsets, so these
`SMOD v2` mods build for `--target ilce_7rm4` (and universal TGT1 builds include the `ilce_7rm4`
ORIL `0x6458D180 / 0x000C7228`). They load under Mod Loader v2 target `ilce_7rm4`.

**Offline / Unicorn-verified only. None of these mods has run on a physical ILCE-7RM4 yet.**
No compiled `.mod` packages are committed here; build them from source using the commands below.

| Mod | Build | Size (B) | SHA-256 (prefix) | Limits / Status |
| :--- | :--- | ---: | :--- | :--- |
| `ModsTabLook` | `bash mods/mods_tab_look/build_mtl_v2_wsl.sh OUT --target ilce_7rm4` | 2,000 | `167c8679...` | RLC1 2 relocs (`libObj.so +0x7f2d86`); MLV2 Unicorn PASS |
| `MenuTouchFull` | `bash mods/menu_touch_full/build_mtf_v2_wsl.sh OUT --target ilce_7rm4` | 3,856 | `11737082...` | RLC1 37 relocs across `libObj.so` / `viewUnified2.so` / `CautionConfig.so` (all 26 sites verified) |
| `RearLcd60fps` | `bash mods/rear_lcd_60fps/build_v2_wsl.sh OUT --target ilce_7rm4` | 768 | `63ac9f63...` | RLC1 4 relocs (`libbackup.so +0x1204` + 3 `viewUnified2.so` helpers verified) |
| `SilentShutterUnlock` | `bash mods/silent_shutter_unlock/build_v2_wsl.sh OUT --target ilce_7rm4` | 1,304 | `67336fe0...` | Unicorn PASS at ref & slid bases; no DefInh (`SILENT_NO_DEFINH` + `SILENT_NO_EXC_C0`) |
| `FilmPost` | `bash mods/film_sims/film_post_mod/build_wsl.sh OUT --target ilce_7rm4` | 43,444 | `35c825bf...` | Unicorn PASS (`libmpr.so` +0x8c89a2 / +0x8c8924) |
| `SLog3Ext` | `bash mods/slog3_ext/build_wsl.sh OUT -DTARGET_ILCE7RM4_120=1` | 1,760 | `08d31cc5...` | Unicorn PASS against real 1.20 `av-cam.bin` (`REC31_VA 0x63E986FC`) |
| `BitrateBoost` | `bash mods/bitrate_boost/build_wsl.sh OUT -DTARGET_ILCE7RM4_120=1` | 4,932 | `49679e7c...` | Unicorn PASS (all 48 configs against real 1.20 `av-cam.bin`) |
| `Arrivederci` | `bash mods/arri_isp/arrivederci/build_v3_wsl.sh OUT --from-v5-mod --target ilce_7rm4` | 1,704 | `64e0ce68...` | Unicorn PASS (curve only, `GAMMA_PA 0x03E986FC`) |
| `MovieNR` | `bash mods/movie_nr/build_wsl.sh OUT -DTARGET_ILCE7RM4_120=1` | 4,780 | `7e5859c3...` | Unicorn PASS (all NTSC/PAL x block 1/2 configs against real 1.20 `av-cam.bin` + BK4) |
| `Cine422` | `bash mods/cine422/build_wsl.sh OUT --target ilce_7rm4` | 7,220 | `19eee721...` | Unicorn PASS (all 96 configs; 4K only, no 1080p bypass; handles page-straddling `CH_HD[0]` at `0x03E82FFC`) |
| `DcvSoft` | Reuse `mods/ilce_6400_8257/DcvSoft.mod` | 2,344 | `481713ef...` | All three 1.20 `/usr/sabin/dcv_psf_table_movie*.bin` tables are byte-identical |

## Pending live QEMU / hardware dump

- `FilmSimulations` (`a7rm4_120`) and `ModsUI`: static ISP/hook tables are verified in
  `prism-research`, while runtime OSD (`/dev/stream`) and `PP_Mode` `.bss` addresses remain
  fail-closed until observed in QEMU or on physical hardware.
