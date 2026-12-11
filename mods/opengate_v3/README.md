# OpenGate v3 (`OpenGate.mod`)

Unified `SMOD v2` + `SMNU` + `RLC1` Path A (Anamorphic 3:2 + Live `tkhd` DAR) Open Gate mod for Sony `ILCE-6400` FW 2.00 (`8.2.6.0` captured and `8.2.5.7` retail/QEMU).

- **Release binary (camera `8.2.6.0`):** `mods/opengate_v3/OpenGate.mod` (`8,408 B`, SHA-256 `d75325fd856d03377e1e06f4c33ad138a4aa8953a4ed710583b3834d8846acdd`, published under GitHub Releases)
- **Porting guide (`ILCE-7M3` / `ILCE-7C` / `ZV-E10`):** See **[`PORTING.md`](PORTING.md)** for the 4-step recipe and exact Thumb-2 byte signatures.
- **Hardware verified:**
  - **4K `5.1K OpenGate` (`5063×3376 → 3840×2160` + `tkhd 3840×2560` 3:2 DAR):** `C0335.MP4` (`48/48` unique frames @ `23.976 fps`, zero `S-Ele Refresh` stutter, `0.000000 px` L/R seam, zero bottom wrap) & `C0336.MP4` (`72` frames, `DAR = 3:2`).
  - **HD `1080p M10` (`1920×1080` + `tkhd 1920×1280` 3:2 DAR):** `C0295.MP4` & `C0298.MP4` (zero tear, taller 3:2 vertical FOV).

## Architecture

- **100% Path A (Stock Encoder Canvas):** Keeps `DMM`, `VPI`, `ZIMA DVENC`, `rec_fmt_tbl`, dual-pipe alignment, and `libmpr.so` `AviSeqCommon` Gate B completely stock (`3840x2160` for 4K, `1920x1080` for HD).
- **Zero `fe_rec` / `RSZ6K` Edits in 4K `5.1K OpenGate`:** Uses a single 2-byte `SyncRCCalc` `tbb[0]` site (`U16 0x0392F5AA: 0x1612 -> 0x160C` on `8.2.6.0` / `0x0392085A` on `8.2.5.7`), keeping `fe_rec_0a`/`fe_rec_19` (`in_w = 3096`) 100% stock so `S-Ele Refresh` never triggers and `RC0_H`/`RC1_H` compute an exact `0.000000 px` L/R seam.
- **Two-Phase Fail-Closed `/dev/mem` Commit:** Verifies the `ORIL` header (`ORIL_DATA_VA_EXP`, `ORIL_DATA_SZ_EXP`) and every touched site (`width` 1/2/4, `optional` `.bss`) before writing a single byte via `O_RDWR | O_SYNC` single-page `mmap2` + `dsb` + readback.
- **Clean Live Tier Switching (`ogv3_cfg`):** Restores every previously applied site back to stock (verifying `nx == 0`) before applying the newly selected tier mask. Whenever `4K Gate == 5.1K OpenGate` (`OG_GRP_4K_5K1`), `compute_want_mask()` automatically masks `OG_GRP_HD_SYNCRCCALC` OFF so `0x0392F93E` does not overwrite `SyncRCCalc`'s 4K 3:2 crop; `1080p M10` stays 100% uncropped with `OG_GRP_4K_5K1` alone.
- **Live `libmpr.so` `tkhd` 3:2 DAR Hook (`RLC1`, 1 relocation):** Hooks `tkhd` payload serialization (`+0x827B24` on `8.2.6.0` / `+0x836FA4` on `8.2.5.7`) and rewrites `3840x2160 -> 3840x2560` when `4K Gate == 5.1K OpenGate` and `1920x1080 -> 1920x1280` when `HD Gate == 1080p M10` (while `3/2 DAR == Auto (3/2)`). Restores `desc+0x60` immediately after `orig()` and leaves `0x0` tracks untouched.

## `SMNU` Submenu (`MENU -> Mods -> Open Gate >`, single `1/1` page)

| Row | Label | Options | Default |
| :--- | :--- | :--- | :--- |
| 0 | `< Back` | *(automatic)* | — |
| 1 | `Mod Status` | `OFF` \| `ON` *(automatic)* | `OFF` |
| 2 | `4K Gate` | `5.1K OpenGate` \| `OFF` | `5.1K OpenGate` |
| 3 | `HD Gate` | `1080p M10` \| `OFF` | `1080p M10` |
| 4 | `M10 Timing` | `24p (23.98)` \| `25p (PAL)` \| `30p (29.97)` \| `Stock` | `24p (23.98)` |
| 5 | `3/2 DAR` | `Auto (3/2)` \| `OFF (16/9)` | `Auto (3/2)` |

## Compatibility with `Cine422.mod` and `Arrivederci.mod`

- **Zero Address / Hook Overlaps:** Verified `0` PA overlaps and `0` hook overlaps across all 277 `OpenGate.mod` entries, `Cine422.mod`, and `Arrivederci.mod` (each hooks a distinct library/function: `OpenGate.mod` -> `libmpr.so +0x827B24`, `Arrivederci.mod` -> `GraphicsEngine::renderFrame` + `0x0630B400`, `Cine422.mod` -> 0 hooks).
- **Combining with `Cine422.mod` (10-bit / 4:2:2 / Bitrate Boost):** Set `Cine422` `Video Mode` to `4K 10b 420` (up to `240 Mbps`), `4K 10b 422 I` (All-Intra up to `200 Mbps`), or `4K 8b 422` (`100M`) alongside `OpenGate.mod` (`5.1K OpenGate` + `1080p M10`). Use `Cine422`'s `6K-1080 10b` mode only when `OpenGate HD Gate` is `OFF` (both target 1080p sensor readout differently).
- **Combining with `Arrivederci.mod`:** Fully compatible in Movie mode; remember to set `Arrivederci` back to `0: STOCK (OFF)` before power-off so `/setting/Backup.bin` does not persist the B8 matrix across restarts.

## Build (WSL2)

Regenerate headers (if `src/a6400/avcam/og_patch_specs.py` changed):

```powershell
$env:PYTHONPATH = ".\venv\Lib\site-packages"
C:\Python314\python.exe -m src.a6400.avcam.og_patch_specs export-c-header --target ilce_6400 --out mods\opengate_v3\generated_tables_ilce_6400.h
C:\Python314\python.exe -m src.a6400.avcam.og_patch_specs export-c-header --target ilce_6400_8257 --out mods\opengate_v3\generated_tables_ilce_6400_8257.h
```

Build both targets in WSL2:

```powershell
wsl.exe --exec bash mods/opengate_v3/build_v2_wsl.sh artifacts/tests/og-v3-8260 --target ilce_6400
wsl.exe --exec bash mods/opengate_v3/build_v2_wsl.sh artifacts/tests/og-v3-8257 --target ilce_6400_8257
```

## Runtime Log (`/tmp_bt/mods/opengate_v3.log`)

- `OGV3_ON w=... a=... x=... mask=... dar4k=... darhd=... act=...`
- `OGV3_CFG rw=... w=... a=... x=... mask=... dar4k=... darhd=... act=...`
- `OGV3_OFF w=... a=... x=... mask=00000000 dar4k=0 darhd=0 act=0`
- `HOOK k act=... w=... h_in=... h_out=... r=...`
