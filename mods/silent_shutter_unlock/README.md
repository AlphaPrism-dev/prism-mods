# SilentShutterUnlock (`SMOD v2`)

| | |
| :--- | :--- |
| **Status** | **Verified on camera:** `ILCE-6400` 2.00 captured layout, RAM-only; Unicorn: 24 unlocked / 4 stock-preserved cases |
| **Tested on** | `ILCE-6400` 2.00 |
| **Known issues** | BULB, Long Exposure NR and Flickerless stay stock; flash sync in Silent Shooting is physically limited to `1/20 s` or slower (~30–35 ms IMX284 rolling readout); do not load together with `SilentFlashUnlock` (same hook) |
| **Not tested yet** | `ILCE-6400A` and `ILCE-6100` |
| **How to revert** | Turn it OFF in `MENU → Mods` (restores the 461 `DefInh` bits and `libObj.so +0xabcdf6`), or power off |
| **What to send back** | Which unlocked items worked with Silent Shooting, via a [physical test report](../../.github/ISSUE_TEMPLATE/physical-test-report.yml) |

RAM-only **Mod Loader v2** (`SMOD v2`) module for **Sony ILCE-6400 (`2.00` captured layout)** that lifts software mutual-exclusion locks in `libObj.so` **and** clears the menu grey-out inhibition bits in `libSysDef.so` (`DefInh::sm_refTbl`) when **Silent Shooting** is enabled or when **Auto / Superior Auto / SCN / Panorama** inhibits Silent Shooting:

- **Picture Profile** (`PP1`–`PP10`, Gamma, Color Mode, Knee, Detail, Color Depth/Phase, WB Shift)
- **Picture Effect** (main item + effect sub-modes)
- **Auto HDR / DRO** (main item + DRO/HDR levels)
- **Multi Frame NR** (Multi-Shot NR / ISO MFNR selection)
- **P / A / S / M Exposure Mode Lock** (`ExcMgr` exclusion bypass in `libObj.so` for `0x95c8`, `0x95bd`, `0x963f`, `0x9813`, `0x9b7f`, `0xc00d`, `0xc0f1` + clearing the 80 Auto/SCN/Panorama `FactorId` bits on Silent Shooting `FeatureId 0x0832`)
- **Flash / Strobe** (`ExcMgr` exclusion bypass for user-settable strobe parameters, clearing the 36 Silent Shooting `FactorId` bits across the 9 flash `FeatureId`s `0x0180..0x0182`, `0x0184..0x0187`, `0x0769`, `0x076b`, and patching the non-`ExcMgr` strobe-OFF gate at `libObj.so +0xabcdf6` `0xd003 -> 0xe00a` via `mprotect` + `__ARM_NR_cacheflush`, restored on `OFF`; verified on live `ILCE-6400` up to `1/20 s` full-frame sync)

Clears all 5 Silent Shooting `FactorId`s (`0x0a83`, `0x0de2`, `0x114f`, `0x1296`, `0x13bb`) across the 78 verified target `FeatureId`s plus 80 exposure-mode bits (`461` total `DefInh` bits cleared, `0x000001cd`) while keeping BULB, Long Exposure NR, and Flickerless stock (both in `ExcMgr` and in `DefInh::sm_refTbl`). Toggling the mod `OFF` restores all cleared `DefInh::sm_refTbl` bits and `libObj.so +0xabcdf6` back to stock values.

**Verification:**
- **Physical `ILCE-6400` (`2.00` captured layout, RAM-only):** Earlier v5 (`1916` B, SHA-256 `951e7417197bcd609fdd7515e1eb8fb14e23f5d5919c4e974d150be8bc540d0e`) verified Picture Profile (+ sub-items, main menu & C1), Picture Effect, Auto HDR/DRO, Multi Frame NR, and Auto mode; the integrated `libObj.so +0xabcdf6` silent-flash gate was verified live in `SilentFlashUnlock` v12 (`1/20 s` max full-frame sync).
- **Offline Unicorn (v6):** `SilentShutterUnlock.mod` (`2312` B, SHA-256 `511b154fb7ba558efc8e47fea1a45f3652bdca814fb25f82cd5a3dce416cbc5d`), `24` unlocked pairs / `4` stock-preserved pairs pass, `461` `DefInh::sm_refTbl` bits cleared on `ON` and restored byte-for-byte on `OFF`, `libObj.so +0xabcdf6` gate `w`/`x`/`a`/`p` checks pass.

See [docs/plans/silent-shutter-mod-ideas.md](../../docs/plans/silent-shutter-mod-ideas.md) for the full analysis of stock limitations and potential follow-up mods.

---

## Installation & RAM-Only Test

1. **Stage onto SD card:** Copy [`SilentShutterUnlock.mod`](SilentShutterUnlock.mod) into `E:\mods\SilentShutterUnlock.mod` on your SD card (or push to `/tmp_bt/mods/SilentShutterUnlock.mod` via the USB Mass Storage debugger).
2. **Load Mod Loader v2 (RAM-only):** Connect the camera in Mass Storage (MSC) mode after a fresh boot and install `Mod Loader v2` using `tools/research/install_mlv2.py` (never writes to flash; power-cycling restores stock firmware).
3. **Toggle in camera menu:** Open `MENU` → tab 7 (`Mods`) → select **`Silent Unlock`** and press the center button to toggle `ON` / `OFF`.
4. **Diagnostics:** Toggling `ON`/`OFF` appends a line (`silent_unlock on=1|0 bypass=0x... total=0x... inh=0x...`) to `/tmp_bt/mods/silent_shutter_unlock.log`.

---

## Rebuild & Offline Verification

```powershell
wsl.exe --exec bash mods/silent_shutter_unlock/build_v2_wsl.sh artifacts/tests/silent-shutter-unlock-v5 --target ilce_6400
wsl.exe --exec bash mods/silent_shutter_unlock/build_v2_wsl.sh artifacts/tests/silent-shutter-unlock-8257 --target ilce_6400_8257
C:\Python314\python.exe mods/silent_shutter_unlock/test_mod_v2_unicorn.py artifacts/tests/silent-shutter-unlock-v5 artifacts/tests/silent-shutter-unlock-8257
```

On macOS (`llvm@22` + `lld@22`):

```bash
bash mods/silent_shutter_unlock/build_v2_macos.sh artifacts/tests/silent-unlock-8260 --target ilce_6400
bash mods/silent_shutter_unlock/build_v2_macos.sh artifacts/tests/silent-unlock-8257 --target ilce_6400_8257
./venv/bin/python mods/silent_shutter_unlock/test_mod_v2_unicorn.py artifacts/tests/silent-unlock-8260 artifacts/tests/silent-unlock-8257
```

The retail `ILCE-6400` 2.00 (`8.2.5.7`) build is packaged at [`mods/ilce_6400_8257/SilentShutterUnlock.mod`](../ilce_6400_8257/SilentShutterUnlock.mod) (`ExcMgr` `libObj.so + 0x00c70920`, strobe gate `libObj.so + 0x00abce76`, `DefInh::sm_refTbl` `libSysDef.so + 0x000208b8`).
