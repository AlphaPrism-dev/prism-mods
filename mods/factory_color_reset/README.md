# Factory Color Reset (`FactoryColorReset.mod`, display name `"Reset Stock Color"`)

Freestanding `SMOD v2` ON/OFF recovery mod for **Sony ILCE-7RM4 FW 1.20** (`39110_04.2020071501`,
`av-cam.bin` ORIL `0x6458D180 / 0x000C7228`).

**Offline / ARMv7 Unicorn-verified only. Not yet verified on physical hardware.**

## Why This Mod Exists (E0505 Hazard H01)

On Sony BIONZ X cameras, normal power-off runs `CamShadowWriteBackupAll`, which persists
`CamShadow[0..7]` RAM (`BK4 0x00030000..0x00030007`) into `/setting/Backup.bin` and
`/setting/Backup.bak`. If the camera is switched off normally while a CamShadow-modifying mod
(such as a film-simulation color look or AWB mod) is left ON, those modified CamShadow
tables can survive a subsequent cold boot or battery pull, causing later look mods to refuse
with `a0=x` / `lut3d=x` because RAM no longer matches factory stock.

Toggling **Reset Stock Color** `ON` unconditionally restores exact ILCE-7RM4 FW 1.20 factory
stock bytes (verified identical across all 28/28 BK4 factory presets) to every CamShadow ISP
color and AWB table any mod touches.

## Tables Restored on ON

Every target fits inside a single 4 KiB page (zero page-straddling):

| Order | Log Key | Table | Phys Addr | Size | Factory Stock |
| :---: | :---: | :--- | :---: | :---: | :--- |
| 1 | `lm` | `CamShadow[1]` `LutMode` (`+0x150..+0x155`) | `0x044E6D2A` | 6 B | `02 02 01 01 00 00` |
| 2 | `a0` | `CamShadow[1]` CC matrix `A0` (`+0x200..+0x211`) | `0x044E6DDA` | 18 B | `s16[9] = {1141,-205,88, -52,1229,-154, 70,-225,1179}` |
| 3 | `a1` | `CamShadow[1]` CC matrix `A1` (`+0x212..+0x223`) | `0x044E6DEC` | 18 B | `s16[9] = {1078,-154,100, 15,1214,-205, -69,-236,1328}` |
| 4 | `b2` | `CamShadow[1]` CC matrix `B2` (`+0x1124..+0x1135`) | `0x044E7CFE` | 18 B | `s16[9] = {762,304,-41, -46,1163,-93, -57,-317,1399}` |
| 5 | `ycc` | `CamShadow[1]` YCbCr Chroma (`+0x900..+0x92F`) | `0x044E74DA` | 48 B | 24 x `s16` stock 3-CT 4-quadrant table |
| 6 | `l3` | `CamShadow[7]` `RefAdr[3]` 3D LUT (`+0x000..+0x4BE`) | `0x0454B286` | 1,215 B | all `0x00` |
| 7 | `awb` | `CamShadow[0]` low-CT AWB (`+0x903..+0x931`) | `0x043F706F..9D` | 6 B | `80 80 80 80 58 D0` |
| 8 | `ct` | `CamShadow[0]` CT knots (`+0x400..+0x40D`) | `0x043F6B6C` | 14 B | `u16[7] = {0x5000,0x4000,0x6900,0x3800,0x6400,0x4000,0x5000}` |

Note: `EC` (`0x03E9A3F0`) and `FC` (`0x03ED85F8`) tone curves live in volatile `av-cam.bin`
RAM (not in `CamShadow`) and are automatically reloaded fresh from flash on every reboot.

## Safety Protocol

1. **ORIL guard (`PA 0x035C6000`, `PROT_READ`)**: verifies all 5 words of the ILCE-7RM4 FW 1.20
   ORIL header (`0xEA00000A`, `"ORIL"`, `4`, `0x6458D180`, `0x000C7228`). Refuses (`rc=x`,
   return `-1`, 0 CamShadow maps, 0 writes) on any other camera or firmware.
2. **Structural sentinel guard (`PROT_READ`)**: verifies unmodified `CamShadow[1]` bytes
   (`+0x156..+0x159 == 0xFF` x 4, `+0x162 == 0x01`, `+0x3F8 == 0x01`) and `CamShadow[0]` bytes
   (`+0x900..+0x902 == 71 7B 00`, `+0x905..+0x909 == 00 4A FF FF 31`) so writes never hit
   uninitialized or shifted memory.
3. **`LutMode`-before-`RefAdr[3]` interlock**: `lm` is restored and readback-verified FIRST.
   If `lm` cannot be confirmed stock (`lm != 'w' && lm != 'a'`), `l3` is skipped (`l3=x`) so
   Live View and still JPEG capture never sample a zeroed 3D LUT while `LutMode == 0x03`.
4. **Read-only preflight per table**: already-stock tables return `'a'` with zero `PROT_WRITE`
   mappings and zero writes. Dirty tables map RW, write exact stock values, execute `dsb`, and
   verify readback (`'w'` on match, `'v'` on mismatch, `'e'` on `/dev/mem` or `mmap2` error).
5. **Harmless `OFF` no-op**: toggling OFF logs `factory_color_reset on=0 rc=a`, opens nothing,
   writes nothing, and returns `0`.

## Recovery Workflow (Clearing Persisted `/setting/Backup.{bin,bak}`)

1. Turn OFF any active film-simulation, color-look, or AWB mod in the Mods menu.
2. Toggle **Reset Stock Color** `ON` (verify `/tmp_bt/mods/factory_color_reset.log` shows all
   8 tables `w` or `a`, then toggle it back `OFF` if desired).
3. Perform two normal power-switch cycles (**OFF -> ON -> OFF**) with all CamShadow mods OFF
   so Sony's `CamShadowWriteBackupAll` flushes the restored stock tables into both
   `/setting/Backup.bin` and `/setting/Backup.bak`.

## Build & Offline Verification

```bash
# Build reproducible SMOD v2 binary (requires arm-linux-gnueabi-gcc and PRISM_RESEARCH_ROOT)
PRISM_RESEARCH_ROOT=../prism-research bash mods/factory_color_reset/build_wsl.sh /tmp/out_fcr

# Run ARMv7 Unicorn test suite (add --avcam and --bk4-dir for full 28/28 BK4 parity check)
python3 mods/factory_color_reset/test_mod_unicorn.py \
  --mod /tmp/out_fcr/FactoryColorReset.mod \
  --avcam /path/to/ILCE7RM4V120/av-cam.bin \
  --bk4-dir /path/to/ILCE7RM4V120/0110_backup/SYSASTRA-DSLR
```
