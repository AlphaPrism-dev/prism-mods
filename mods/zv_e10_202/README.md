# Sony ZV-E10 FW 2.02 / 2.03 (`30110_05.2025031501`) packages

This directory holds the SMOD v2 packages built for Sony **ZV-E10** firmware `2.02` / `2.03` (`30110_05.2025031501`, retail `av-cam.bin` SHA-256 `bc6cba98c1ce5ef9c7692b9701ed855c25958d285a646ef90dc3fdf398f5c4fa`, `Backup.bin` `1,235,740` B). They load under Mod Loader v2 (`#1110`, target `zv_e10`); `WiFiSync.mod` (`#1113`) already carries its `zve10-fw202-8276` profile separately.

| File | Menu name | Size (B) | SHA-256 | Verification |
| :--- | :--- | ---: | :--- | :--- |
| `BitrateBoost.mod` | `Bitrate Boost` | `4,500` | `69417d15e637e4038a4977bd60a111bce248192227fac3b2c01eb63252e7a839` | Offline Unicorn (16/16 pass) + live ZV-E10 (`C1875.MP4` probed via `ffprobe`: `230.30 Mbps` 4K H.264, `Short no-B` IPPP GOP `M=1, N=6`) |
| `MovieNR.mod` | `Movie NR` | `4,496` | `7d028783aab6e87c89804822671e0ddda7cb1a40be60c8edd611fff266657e83` | Offline Unicorn against retail `av-cam.bin` + `Backup.bin` (36/36 pass) |
| `PhotonBin6MP.mod` | `PhotonBin 6MP` | `6,612` | `d2eaa3bf54a9b64c84d85d6d5509216fff4acc81ddbb978eef8f0d2e3fd1e87b` | Offline Unicorn against retail `av-cam.bin` (`ALL PHOTONBIN 6MP UNICORN TESTS PASSED`) |
| `SLog3Ext.mod` | `S-Log3 Ext` | `1,656` | `1e5acadc33056c8b836e98f5d5d687134ec5a6e3a66cf4a5c5b995dff019d74d` | Offline Unicorn against retail `av-cam.bin` (11/11 pass) |
| `Arrivederci.mod` | `Arrivederci` | `129,728` | `c495480b008583bab7ff036c7851aca2a4b4ff77c856d3d4ea4e3d721652cbc7` | Offline Unicorn (`ALL ARRIVEDERCI v5 CHECKS PASSED`, 10/10) |
| `DcvSoft.mod` | `DCV Soft 50%` | `2,340` | `c02662e2d3ebcf2fd5e5a6fc3addb71537956a71ebab096a9e963bd8c07a963b` | Offline Unicorn against extracted ZV-E10 `/usr/sabin/dcv_psf_table_movie*.bin` (21/21 pass) |
| `Cine422.mod` | `Cine422` | `7,772` | `4a75da25d45b9a368f9943825629d2c2b047d433799e133f53f220f499a8ec18` | Offline Unicorn against retail `av-cam.bin`, `Backup.bin`, and `/usr/sabin/dcv_psf_table_movie*.bin` (all 4 Video Modes, Bitrate, GOP, DCV Soft 50%, Movie NR, 100% stock restore on OFF) |

## Target Addresses (`ORIL` base `0x635C6000`, `DATA VA 0x64560700`, `DATA SZ 0x000D7A20`)

- **`BitrateBoost` (`-DTARGET_ZVE10=1`):** `BB_ROW_BASE_PA = 0x03E8A620u` (`config_start_param_avc` row 0)
- **`MovieNR` (`-DTARGET_ZVE10=1`):** `NR_GOT_SLOT_PA = 0x0463CB48u`, `NR_WORK_VA = 0x643C4540u` (`0x3100` B), `CS_PTR_NR_PA = 0x045D1338u` (CamShadow index 131), `CS_ID_NTSC_PA = 0x045D0DC4u`, `CS_ID_PAL_PA = 0x045D1078u`, `CS_IS_PAL_PA = 0x043BD430u`, live `Backup.bin` offsets `0x03CB88u` (NTSC) / `0x051554u` (PAL)
- **`PhotonBin6MP` (`-DTARGET_ZVE10=1`):** `MakeRawInfoArea = 0x07318a48` (`libObj.so + 0x00d86a48`), `PA_MAIN_MCONV = 0x037AC786u`, `PA_ZAF_MCONV = 0x037AC83Cu`, `PA_1H2H_SILENT = 0x0390706Cu`, `PA_1H2H_BULB = 0x0390707Au`
- **`SLog3Ext` (`-DTARGET_ZVE10=1`):** `REC31_VA = 0x63EA7A18u`, `SLOT63_PA = 0x045F5D24u`, `REC_FNV_EXP = 0x0F64E280u`
- **`Arrivederci` (`-DTARGET_ZVE10=1`, `make_data.py --from-v5-mod --zve10`):** `GAMMA_PA = 0x03ea7a18u`, `COLOR_PA = 0x044b6f96u` (`+0x1190`), `COLOR_WB_PA = 0x044b6138u` (`+0x332`, 27 `int16`s), `CC_TUNING_PA = 0x044b5f5eu`, `REFADR0_PA = 0x0451c6d1u`
- **`DcvSoft`:** Identical `/usr/sabin/dcv_psf_table_movie{,_4k,_bayer}.bin` payloads & FNV-1a (`0xc895f1e0`, `0xf7a5de6e`, `0x3075f916`) extracted from ZV-E10 `nflasha15`
- **`Cine422` (`-DTARGET_ZVE10=1`):** `CINE_ROW_BASE_PA = 0x03E8A620u`, `CINE_CH_4K_BASE_PA = 0x03E8EFC0u`, `CINE_CH_HD_BASE_PA = 0x03E8F150u`, `HD1080_SITES` (`0x043bb698`/`0x043bb6e0`/`0x043bb704`, `0x039253ac`, `0x0368c976`, `0x039fa568`), plus full `MovieNR` (`0x0463CB48u` / `0x643C4540u` / `0x045D1338u` / `0x043BD430u`, Backup `0x03CB88u` / `0x051554u`) and `DCV Soft 50%`

## Notes & Caveats

- All 6 `.mod` packages are verified offline against extracted ZV-E10 firmware dumps under ARM Thumb-2 Unicorn emulation; only `BitrateBoost` (with `mlv2` PR #1110) has live ZV-E10 capture verification so far.
- **`Arrivederci`:** ZV-E10 `Matrix calc` (`0x63b01a28`) routes S-Gamut3.Cine through 3-WB interpolation (`COLOR_WB_PA`) when `[CC_STRUCT + 0x3f8] == 0x01`, so both `COLOR_PA` and `COLOR_WB_PA` are swapped against ZV-E10's stock coefficients and restored cleanly on `OFF`; `COLOR_ARRI` still uses upstream's a6400-fitted coefficients, and the mod must be turned `OFF` before power-off if CC/3DLUT Backup sync occurs.
- **`MovieNR`:** Block-2 `q >= t` gates close queries up to `0xFFFE` (`0xFFFF` boundary preserved). On ZV-E10 `CAMNRSTL` (`0x639AAC80`) uses 5 threshold gates (`+0x1B00..+0x1B40`) with `bank` at `par + 0x54` / `query` at `par + 0x56`, and `NR::CalcOnOff` (`0x639ADA3C`) takes `(out, ctx)` with `ApiIdx` at `ctx + 0x5C`.
