# ILCE-6400 retail FW 2.00 (`8.2.5.7`) packages

This directory holds the packages built for the **public updater** build of
`ILCE-6400` firmware `2.00` (`Update_ILCE6400V200.exe`, Sony CE Linux `8.2.5.7`). Sony shows this
build as firmware 2.00, like the captured `8.2.6.0` build that `mods/open_gate/` targets, but its
`av-cam.bin` and `libmpr.so` differ, so every hard-coded address moved. On this build the
`ilce_6400` packages fail closed with `err=oril_hdr` and write nothing.

| File | Menu name | Size (B) | SHA-256 |
| :--- | :--- | ---: | :--- |
| `OpenGate32.mod` | `Open Gate 3:2` | `9,772` | `94ef719833cf21e34e38ffc9898ef33055aa234fa586cd703f1408d938f151a9` |
| `OpenGateSensor.mod` | `Open Gate Sensor` | `6,656` | `faafa6d4f8808a9268a8559575048f851023dd0c2be1b1e970f15fcd96d1d068` |
| `BitrateBoost.mod` | `Bitrate Boost` | `4,488` | `04813cd26ed7a47d0accc7cf33eebdc0f3aa94f84514aa7982723cbacb5573a8` |
| `MovieNR.mod` | `Movie NR` | `4,564` | `bbb0f391a3e147fd64d645087e163b4c317429cab3f8c5ee4524d465c0936f92` |
| `DcvSoft.mod` | `DCV Soft 50%` | `2,344` | `481713ef0cf26278024125bd6a6a093a398564972813caed7a6595a55dca49c0` |
| `SLog3Ext.mod` | `S-Log3 Ext` | `1,624` | `d7df39d4d9482d9d091527b3ccb6a1d788e08903222f4bf4ee0d70b073ba1f8b` |
| `ModsTabLook.mod` | `Mods Tab Look` | `2,000` | `72c981e1b1749b9364166278f919c2a81c96cc26fe7b2d45de0b3af397894f34` |
| `ModsUI.mod` | `Mods UI` | `30,856` | `54da1513288111d73bf71b45d0d1298754cde9fb52641da6befc1e0b0cf2836e` |
| `Cine422.mod` | `Cine422` | `8,160` | `89d94cbdf56bd9957b9ff33887ce0cc7d9c37b9bbf8b6757826fcf2fa5931ff2` |
| `SilentShutterUnlock.mod` | `Silent Unlock` | `2,092` | `f7be17059c3e6cc0cacd7a13393d2fec9d0fd19113c8073e269ba486fcc61fd3` |
| `Arrivederci.mod` | `Arrivederci` (tone curve only) | `1,692` | `a34256b880d2d798d33e3c2765c665149490764e85bb62ee996091a9d2b0ca13` |
| [`WiFiSync.mod`](../wifisync/WiFiSync.mod) (in `mods/wifisync/`, one package for every body) | `WiFiSync` | `85,936` | `306b36dfc022e591464d4d751886fc02034307d0ac2a3330c17e40876b2d6c33` |

`WiFiSync.mod` is not a port for this build: the one package carries a camera profile per body
and build, this build's among them, and it ran on one ILCE-6400 `8.2.5.7` (owner's observation;
[its README](../wifisync/README.md#install-ram-only)). The inputs and rebuild lines below are
for the other files.

Inputs: `av-cam.bin` `90d515cfec8b936f1ba9a69dcac462816b880297752a652474d67c4bba39125e`,
`libmpr.so` `40a86215a4a03d30be0f12a492739898c509a5eb221586e774478c545b09bb12`.

Rebuild:

```bash
bash mods/open_gate/build_wsl.sh artifacts/tests/og32-8257 --target ilce_6400_8257
bash mods/bitrate_boost/build_wsl.sh artifacts/tests/bitrate-boost
bash mods/movie_nr/build_wsl.sh artifacts/tests/movie-nr
bash mods/dcv_soft/build_wsl.sh artifacts/tests/dcv-soft
bash mods/slog3_ext/build_wsl.sh artifacts/tests/slog3-ext
bash mods/mods_tab_look/build_mtl_v2_wsl.sh artifacts/tests/mtl-8257 --target ilce_6400_8257
bash mods/mods_ui/build_v2_wsl.sh artifacts/tests/modsui-8257 --target ilce_6400_8257
bash mods/cine422/build_wsl.sh artifacts/tests/cine422-8257 -DTARGET_ILCE6400_8257=1
bash mods/silent_shutter_unlock/build_v2_wsl.sh artifacts/tests/silent-unlock-8257 --target ilce_6400_8257
bash mods/arri_isp/arrivederci/build_v3_wsl.sh artifacts/tests/arri-8257 --from-v5-mod --target ilce_6400_8257
```

Open Gate verification, method and limits: [external receipt](../../docs/evidence/external-open-gate-retail-200/README.md).
`OpenGate32.mod` is verified in Unicorn on the retail images and in QEMU; `OpenGateSensor.mod`
only by the synthetic Unicorn checks. No physical camera was used, and a camera
must be checked for this exact build before any RAM-only trial.

`BitrateBoost.mod` (Bitrate Boost): verification, method and limits in its [external receipt](../../docs/evidence/external-bitrate-boost-retail-200/README.md).
`MovieNR.mod` (Movie NR): verification, method and limits in its [external receipt](../../docs/evidence/external-movie-nr-retail-200/README.md).
`DcvSoft.mod` (DCV Soft 50%): verification, method and limits in its [external receipt](../../docs/evidence/external-dcv-soft-retail-200/README.md).
`SLog3Ext.mod` (S-Log3 Ext): verification, method and limits in its [external receipt](../../docs/evidence/external-slog3-ext-retail-200/README.md).
Emulator and Unicorn only; not tested on a camera.

`ModsTabLook.mod` (Mods Tab Look): the MODS tab artwork. The alcor index lookup it hooks sits at
`libObj.so + 0x79d526` here, `0x70` later than on `8.2.6.0` (`mods/mods_tab_look/ModsTabLook.mod`,
`+0x79d4b6`); same 12 original bytes, and the two `libObj.so` addresses its trampoline uses are the
`bl` target and the end of those bytes at this site. Both sites resolved by
masked signature with the firmware profile tool. The Mods tab shows the artwork only with a Mod Loader
v2 core that looks for the hook at this address too (`mtl_present()` in `core.c`); the core of
release `mlv2-layout-build-5` looks only at the `8.2.6.0` address, so with it the mod switches on
and hooks the lookup, but the tab keeps the sixth tab's icon. Unicorn only; not tested on a camera.

`Arrivederci.mod` (Arrivederci, 8.2.5.7): the S-Log3 tone curve only. It swaps the 96 words of
EC record 31 at PA `0x03e3c9d8` (stock words checked against this build's `av-cam.bin` by
`make_data.py --target a6400_8257`), and nothing else: no B8 color matrix (`COLOR_PA` unset), no
`/usr/sabin` bind mounts (`ARRI_NO_SABIN`), no CC tuning or `RefAdr` write. Unlike the 8.2.6.0
package, it leaves nothing for Sony's backup to save at power-off:

- Record 31 is read-only image data. Its stock words sit once in `av-cam.bin` at PA `0x03e3c9d8`
  and are absent from the updater's factory `Backup.bin` (SHA-256 `241c8521…6154`).
- That factory `Backup.bin` does hold the color-mode block (head, the CC tuning words at `+0x150`
  and `+0x15A`, A0, and the 8.2.5.7 stock B8 at file offset `188032`), so B8 and the CC tuning
  words are backup-backed on this build too. This package writes neither.

Two reproducible builds gave the same file (Docker `wifisync-build:24.04`, `arm-linux-gnueabi-gcc`
13.3.0). Checks, all offline: `test_mod_v2_unicorn.py` (ON, OFF, legacy curve, repeated ON/OFF,
foreign content untouched; only the record-31 page is ever mapped; no mount), the Mod Loader v2
Unicorn suite with this file, and ON, OFF, ON from the Mods tab in the packaged 8.2.5.7 QEMU boot
(record 31 read back as the ARRI curve, stock, ARRI; B8 and the movie CC word unchanged; log
`gamma=w color=u sabin=n lut3d=n`). Not run on a camera.

## Same file or port

A mod built for the captured `8.2.6.0` build needs no `8.2.5.7` package when every place it
touches is the same in both builds. For a relocatable SMOD v2 file that means: each hook finds
its original bytes at the same library offset, and each relocated word (a call target, a resume
address) lands in the same code, with PLT calls and GOT reads bound to the same symbols. Mod
Loader v2 checks the first point on the camera (a mismatch shows ERR and patches nothing); it
does not check the second. `tools/research/check_mod_across_builds.py` checks both offline on
the two firmware images.

- Same file: `RearLcd60fps.mod` (`mods/rear_lcd_60fps/`, table in its README).
- Ported here: `OpenGate32.mod` and `OpenGateSensor.mod` (`av-cam.bin` and `libmpr.so` moved), `ModsTabLook.mod` (its `libObj.so` lookup moved by `+0x70`).
- Ported in the release: `MenuTouchFull.mod` (`mlv2-layout-build-5`; its `libObj.so` hooks moved by `+0x78`).
