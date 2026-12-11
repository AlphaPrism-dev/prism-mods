# Arrivederci — Live-View Cinema Preset Selector & ARRI ISP Look Mod

| | |
| :--- | :--- |
| **Status** | **Verified on camera:** `ILCE-6400` 2.00, Mod Loader v2 (2026-12-10; Live-View 8-preset selector + universal ESRAM/DRAM OSD + live CC/3D LUT commit; earlier v2/v3 history in [E0555](../../../docs/evidence/0555-arrivederci-menu-exit-recompute-and-cc8-refill.md), [E0556](../../../docs/evidence/0556-arrivederci-classic-fitted-matrix.md)). **Emulator only:** `ILCE-6400A` 1.01 ([`mods/ilce_6400a/`](../../ilce_6400a/README.md)) |
| **Current binary** | `mods/arri_isp/arrivederci/Arrivederci.mod` (`23,552 B`, SMOD v2 `ACTION`, 2 hooks, `--name "Arrivederci"`). Previous single-toggle v5 binary archived as `Arrivederci_v5_baseline.mod` (`129,444 B`, SHA-256 `46c41981…`) |
| **Presets (8)** | `0: STOCK (OFF)`, `1: NEUTRAL G4`, `2: ICEBLUE G4`, `3: JAMAICA G4`, `4: TUNGSTEN G4`, `5: UTOPIA G4` (Phantom A7sIII G4 LUTs; IceBlue/Tungsten/Utopia use luma-preserving linear RGB/WB matrix shift), `6: ARRI CLASSIC` (v5 baseline), `7: S-CINETONE` |
| **Live-View UI** | Opens directly into Live View (even from Gallery via in-place `MENU -> S1_PRESS+S1_REL` rewrite), suppresses Sony's stock HUD via `GraphicsEngine::renderFrame` hook (`0x0630B400`), renders a responsive bottom carousel dock on the active `RenderTargetOGL -> BMP[0..1]` OSD plane (ESRAM `/dev/mem`, DRAM `/dev/stream`, LCD & EVF) with strict fail-safe, and restores stock HUD in 1 frame on `OK` / `S1` / `MENU` / `REC` / `PLAY` |
| **Live ISP commit** | Writes 96-knot EC gamma (`0x03E5363C`), B8 3×3 matrix (`0x0444B1D4`) + both non-backed-up live CC copies (`0x043CC4B0`, `0x043CCA0A`), and `5×9×9` YCbCr 3D LUT (`0x04490025`, `CC_TUNING_PA 0x0442D8B8`) + 1620-B eSRAM bank pack & `CC+0xb0` / stage `+0x18` upload trigger |
| **How to revert** | Select **`0: STOCK (OFF)`** before power-off (B8 is saved by Sony's `/setting/Backup.bin` at power-off; see [persistence](#color-matrix-persistence-reversible-by-design)) |

### Building & Verifying Main `Arrivederci.mod`

```powershell
# Fit 8 presets (Phantom G4 + v5 ARRI Classic + S-Cinetone, --no-sabin)
python mods/arri_isp/arrivederci/fit_presets.py --phantom-dir "<phantom-luts-dir>" --no-sabin --out artifacts/tests/arrivederci-live-presets-v3
# Build SMOD v2 ACTION binary in WSL
wsl.exe --exec bash mods/arri_isp/arrivederci/build_live_wsl.sh artifacts/tests/arrivederci-live-build-v10 artifacts/tests/arrivederci-live-presets-v3
# Verify in Cortex-A5 Unicorn + 3-scenario full-system sony-a6400 QEMU
python mods/arri_isp/arrivederci/test_live_unicorn.py artifacts/tests/arrivederci-live-build-v10
wsl.exe --exec bash mods/arri_isp/arrivederci/test_live_qemu.sh artifacts/tests/arrivederci-live-build-v10
```

---

## Porting Live-View UI (`arrivederci_live.c`) to Other BIONZ X Bodies (`ILCE-7M3`, `ILCE-7C`, `ZV-E10`)

Earlier single-toggle `Arrivederci` presets are already mapped in [`mods/ilce_7m3/`](../../ilce_7m3/README.md), [`mods/ilce_7c_203/`](../../ilce_7c_203/), and [`mods/zv_e10_202/`](../../zv_e10_202/README.md). To port the full **8-preset Live-View carousel UI** (`arrivederci_live.c`) to a new body:

1. **Hook addresses (`build_live_wsl.sh`):** Update the two `im.elf` / `lib` hooks (`GraphicsEngine::renderFrame` and the `MENU -> S1_PRESS+S1_REL` rewrite) using the target body's `--reloc-layout`.
2. **OSD framebuffer target:** Update the `RenderTargetOGL -> BMP[0..1]` / ESRAM vs DRAM plane pointers for the body's `im.elf` UI layout.
3. **`av-cam.bin` ISP targets:** Replace the `ORIL` header pins (`AVCAM_PHYS_BASE`, `ORIL_DATA_VA_EXP`, `ORIL_DATA_SZ_EXP`) and the per-body PAs for EC record 31 gamma, B8 color matrix + both live CC copies, `5×9×9` 3D LUT + `CC_TUNING_PA`, and eSRAM upload trigger.
4. **Verify offline first:** Run `test_live_unicorn.py` against the target libraries before testing on hardware.

---

## Historical Notes (v1–v5 Single-Toggle Architecture)

**Status: usable as part of modset v2 (2026-11-17; Mod Loader v2, fitted Classic matrix, E0556).** Earlier status: functional (verified on the camera, 2026-11-16). With PP Gamma S-Log3 and Color
Mode S-Gamut3.Cine:

| Mode | Tone curve | Color matrix |
| --- | --- | --- |
| Movie | Yes | Yes (selector index 23 → entry B8). Toggled from the Mods tab under Mod Loader v2, it applies when you leave the menu; no Color Mode round trip ([E0555](../../../docs/evidence/0555-arrivederci-menu-exit-recompute-and-cc8-refill.md)) |
| Photo | Yes | No: photo mode keeps index 0 (entry A0) for every Color Mode, so A0 is not patched |

A copy is on the SD card as `E:\mods\Arrivederci.mod` (hash verified), with a status note
`E:\mods\Arrivederci.txt`. The current SD boot package does not load it automatically (see
Requirements in the note); install it with the lifecycle loader.

`Arrivederci.mod` (1404 bytes, SHA-256 `6b3d383a4dc59c1b017f0ae5b6350c8434f1ae96bf13c418971af1f1cd6bcf36`)
combines the two tested ARRI layers in one Mods-tab entry for the ILCE-6400 firmware image
identified in [E0505](../../../docs/evidence/0505-av-cam-cc-3dlut-and-ec-gamma-pipeline.md):

| Layer | Target (LIRO RAM) | Effect | Survives a restart? |
| --- | --- | --- | --- |
| Tone curve | EC record 31 (S-Log3), 96 words at PA `0x03e5363c` | ARRI Classic Rec.709 tone instead of S-Log3 | **No.** Reloaded from the read-only image at boot. |
| Color matrix | Matrix table entry B8 (S-Gamut3.Cine, index 23), 9 int16 at PA `0x0444b1d4` | ARRI Rec.709-primary matrix | **Yes, until turned OFF.** Sony's backup saves the table at power-off. |

ON writes the ARRI data only where Sony's stock data is present; OFF restores stock only where
the ARRI data is present. Anything else is left untouched. Because both checks compare content,
OFF also works in a later boot. Each toggle appends `arrivederci on=N gamma=C color=C` to
`/tmp_bt/mods/arrivederci.log` (`w` written, `a` already in place, `x` unknown content left
alone, `v` verify failed).

## Mod Loader v2 (2026-11-17)

The SMOD v2 build (`build_v2_wsl.sh`, `Arrivederci.mod` 1424 B, SHA-256 `90dc6290…eaf3`) was
staged in `/tmp_bt/mods` beside a RAM-resident v2 core. ON and OFF from the Mods tab, followed by
leaving the menu, switched tone and color in both directions without a Color Mode change. B8,
both CC live copies and record 31 read back as expected (E0555). The color matrix is still
backup-backed, so turn Arrivederci **OFF before power-off**. The SD package does not ship it.

## Fitted Classic matrix (2026-11-17)

`fit_matrix.py` refits B8 against the official ARRI LogC3 Classic LUT. It models the camera order: matrix, then the tested record-31 curve, then 8 bits. `build_v3_wsl.sh` builds it, and ON/OFF also recognize the previous matrix (`color=l`). Fitted Q10 matrix `[[1698,-670,-4],[-105,1408,-279],[90,-478,1412]]`. In the model, skin ΔE00 goes from 1.20 to 0.58 and saturated highlights from 11.5 to 4.7. Build `artifacts/tests/arrivederci-v3-build-1` (`Arrivederci.mod` 1516 B, SHA-256 `c09693b8…a88a`) ran on the camera; see [E0556](../../../docs/evidence/0556-arrivederci-classic-fitted-matrix.md).

## Color matrix persistence (reversible, by design)

The matrix table is part of Sony's persistent backup data (`/setting/Backup.bin` / `Backup.bak`,
file offset 207840). The camera saves the RAM table at power-off and restores it at boot. With
Arrivederci ON at power-off, the ARRI matrix is therefore saved and comes back in the next boot,
while the tone curve returns to stock.

- **To return fully to stock:** with the lifecycle loader and Arrivederci loaded, toggle ON then
  OFF (ON reports `color=a`, OFF reports `color=w`), do a Color Mode round trip, then power off
  normally with the switch. The camera then saves stock into both backup files. This recovery
  was verified on 2026-11-16.
- A battery pull does **not** revert the matrix. It keeps whatever the last backup save held.
- The stored values are a valid, row-normalized Q10 matrix, and no tool writes flash directly.

## Historical test setup

The lifecycle loader invoked the mod while the camera was set to S-Log3 /
S-Gamut3.Cine. Gamma took effect immediately. The Color Mode round trip triggered
recomputation of the matrix. Subsequent testing showed that the B8 replacement
was copied to backup and could survive a restart. The EC gamma replacement
was volatile. See E0505 for the backup and restore receipts.

## Rebuild and test

```bash
wsl.exe --exec bash mods/arri_isp/arrivederci/build_wsl.sh artifacts/tests/arrivederci-new
python mods/arri_isp/arrivederci/test_mod_unicorn.py artifacts/tests/arrivederci-new/Arrivederci.mod
```

Not included yet: the 5×9×9 YCbCr 3D LUT layer (no Movie target located). Encoder range and
scale are unmeasured. A fully restart-reversible color layer would need a non-backed matrix
source at recompute time; see E0505, "GOT-redirect feasibility".
