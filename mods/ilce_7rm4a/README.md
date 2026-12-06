# Sony ILCE-7RM4A FW 1.13 (`39103_07.2026013101`): ILCE-6400 mods

The 1.13 `viewUnified2.so` carries the ILCE-6400 menu code (E0828), so these ILCE-6400 `SMOD v2`
mods build for `--target ilce_7rm4a`. They load under Mod Loader v2 target `ilce_7rm4a`
([E0828](../../docs/evidence/0828-ilce-7rm4a-one-switch-recipe-and-mod-loader-v2.md)). The site
list, checks and QEMU runs are in
[E0829](../../docs/evidence/0829-ilce-7rm4a-ilce-6400-mods-port-in-qemu.md).

**Emulator and Unicorn only. None of these mods has run on an ILCE-7RM4A.** No packages are
committed here: build them from the sources (commands below).

| Mod | Build | Size (B) | SHA-256 (prefix) | What QEMU showed |
| :--- | :--- | ---: | :--- | :--- |
| `ModsTabLook` | `bash mods/mods_tab_look/build_mtl_v2_wsl.sh OUT --target ilce_7rm4a` | 1,996 | `827984d4…` | MODS tab artwork instead of the ★ icon |
| `MenuTouchFull` | `bash mods/menu_touch_full/build_mtf_v2_wsl.sh OUT --target ilce_7rm4a` | 3,688 | `e7157718…` | Tab, row, popup option, outside-tap close, page swipe (needs Sony's `Touch Operation` On) |
| `RearLcd60fps` | `bash mods/rear_lcd_60fps/build_v2_wsl.sh OUT --target ilce_7rm4a` | 768 | `71a4616d…` | Hook and live apply ON/OFF; the `0x01071489` override never fired in the emulator |
| `DcvSoft` | the ILCE-6400 package [`mods/ilce_6400_8257/DcvSoft.mod`](../ilce_6400_8257/DcvSoft.mod) | 2,344 | `481713ef…` | Three halved tables bind-mounted on `/usr/sabin` (the 1.13 tables are byte-identical) |

Check the 1.13 sites against your own copy of the firmware (it is never committed):

```bash
ILCE7RM4A_LIB_DIR=<1.13 /usr/lib> python -m unittest tests.test_mods_ilce7rm4a_ports tests.test_mlv2_ilce7rm4a_layout
```

## Not ported

- `SilentShutterUnlock`: the 1.13 firmware has no hook site for it.
- `BitrateBoost`, `MovieNR`, `SLog3Ext`: they patch fixed `av-cam` RAM addresses of the ILCE-6400 8.2.5.7.

## What to send back from a camera

For each mod:
- whether ON and OFF worked;
- for `RearLcd60fps`, `/tmp_bt/mods/rear_lcd_60fps.log` with Display Quality High (`hits` and `ovr` above 0 mean the override ran);
- for `MenuTouchFull`, which gestures worked.

Use the [physical test report](../../.github/ISSUE_TEMPLATE/physical-test-report.yml).
