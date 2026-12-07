# Sony a6100 (`ILCE-6100`) FW 1.00 — RAM-Only Mod Pack

**Target:** Sony **a6100 (`ILCE-6100`)** on **Firmware 1.00** (`MENU -> Setup -> Version`). Do **not** run on `ILCE-6100A` (FW `1.01`) or any other camera model.

## Included Modules (`SMOD v2`)

| Module | Purpose | Status |
| --- | --- | --- |
| `Arrivederci.mod` | ARRI Classic S-Log3 tone curve (RAM-only EC record 31) | Built & verified |
| `BitrateBoost.mod` | 100M HD, 150/200/240M 4K, 8-slice HD, Short/no-B GOP | Built & verified |
| `Cine422.mod` | 4K 10b 4:2:0 / 10b 4:2:2 All-I / 8b 4:2:2 + 100M HD + DCV Soft | Built & verified |
| `DcvSoft.mod` | 50% Debayer PSF softening (`/usr/sabin/dcv_psf_table_movie*.bin`) | Hash-verified |
| `MenuTouchFull.mod` | Full touch navigation in `MENU` | Built & verified |
| `ModsTabLook.mod` | Auto-ON teal `MODS` tab icon | Built & verified |
| `PhotonBin6MP.mod` | 6 MP 16-bit uncompressed `.ARW` + Force HCG | Hardware-verified (`E9104`) |
| `PictureProfileUnlock.mod` | RAM-only Picture Profile unlock (`setPictureProfileValidInfo`) | Built & Unicorn-verified |
| `RearLcd60fps.mod` | 60 fps rear LCD live-view | Built & verified |
| `SLog3Ext.mod` | Extended S-Log3 highlight knots (`816..882`) | Built & verified |
| `SilentShutterUnlock.mod` | Silent Shooting + PP/DRO/MFNR/Flash unlock | Built & verified |

## 100% Reversible by Battery Pull

- All modules are RAM-only `SMOD v2` plugins loaded by `MLV2` (`tools/native_camera/mlv2/build_wsl.sh --target a6100`).
- Nothing is written to `/etc/ld.so.preload`, `/setting`, `/usr/lib/CautionConfig.so`, or `Backup.bin`.
- Pulling the battery returns the camera 100% to stock firmware.

## Build & Verify

```bash
bash tools/native_camera/mlv2/build_wsl.sh artifacts/tests/mlv2-a6100 --target a6100
python3 -m unittest mods.pp_unlock.test_mod_v2_unicorn tests.test_mlv2_a6100_layout tests.test_mods_ilce6100_ports -v
```
