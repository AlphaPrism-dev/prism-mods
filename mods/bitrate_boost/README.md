# Bitrate Boost (`BitrateBoost.mod`): ILCE-6400 FW 2.00 public updater (`8.2.5.7`)

RAM-only SMOD v2 mod with an SMNU submenu that raises the XAVC S bitrate by patching Sony's encoder
start-parameter table `config_start_param_avc` (av-cam VA `0x63E24648`, PA `0x03E24648`, stride
`0x64`, 148 rows). Sony's row lookup (`0x639C8AF8`) picks one row at every record start and copies
it into the encoder start message (`0x639C8258..`) and into the open-complete message that tells
the recorder the bitrate (`0x639C9544`). Nothing is written to flash or settings.

The package is [`mods/ilce_6400_8257/BitrateBoost.mod`](../ilce_6400_8257/README.md). It targets only
the public-updater build `8.2.5.7` (`av-cam.bin` `90d515cf…`) and refuses any other build.

## Menu (`MENU` → Mods → `Bitrate Boost >`)

| Item | Options (default first) | Rows |
| :--- | :--- | :--- |
| HD 24-60p | `100 Mbps` · `Stock 50 Mbps` | 1080p 59.94/50/29.97/25/23.98 "50M" rows 10–14: 50 → 97.0 target / 99.999 peak / 104 Mbit CPB, level 4.1/4.2 → 5.1 (Sony's own 4K 100M words) |
| 4K 24-30p | `Stock 100 Mbps` · `150 Mbps` · `200 Mbps` · `240 Mbps` | 4K 29.97/25/23.98 "100M" rows 0, 1, 4: peak 150/200/240, target 0.97×, CPB 1.04× (Sony's 4K ratios) |
| HD Slices | `Stock (4)` · `8 (as 120p)` | rows 10–14 slices 4 → 8 (only together with HD 100 Mbps) |
| GOP | `Stock` · `Short` · `Short no-B` | all 8 rows above: M/N/Nd at `+0x1C/+0x1E/+0x20`. Stock: M 3, N = 0.5 s, Nd = 2N. Short: N = largest multiple of M ≤ N/2 (6 at 24–30p, 12 at 50p, 15 at 59.94p), Nd = 2N. Short no-B: the same N and Nd with M 1 (no B-frames, as Sony's own proxy and MP4 rows) |

The 60M 4K rows, the 1080p 100/120p rows, S&Q, proxy and AVCHD rows are not touched.
GOP is independent of the bitrate items. A shorter GOP spends more bits on I/P pictures, so use it
together with HD 100 or a raised 4K tier; at a stock bitrate it costs detail. All-Intra (N = 1) is
not offered: Sony's host code passes it unchecked, but whether the encoder firmware accepts it is
unknown and the emulator cannot show it.
H.264 High@L5.1 limits: VCL MaxBR 300 Mbit/s, VCL CPB 300 Mbit; every tier stays inside.
Card need at the peak rate plus LPCM audio (0.192 MB/s): HD 100 ≈ 12.7 MB/s, 4K 150 ≈ 18.9,
200 ≈ 25.2, 240 ≈ 30.2 MB/s. 240 exceeds the V30 minimum (30 MB/s; SD Video Speed Class, context,
not a limit): use V60/V90 cards for 200 and 240, and test 150 before 200 or 240.

## Safety

- Checks the ORIL build header (`0x644D3380` / `0x000CEE64`); any other build: `err=oril_hdr`, nothing written.
- Read-only preflight of 104 words before any write: every row's identity (stream type, size, frame-rate enum, quality enum, scale words) and every target and GOP word must be stock or a known patched value; otherwise `err=preflight idx=..`, nothing written.
- Write with readback; on a write error every word is restored to stock independently (one failed
  restore write does not stop the others) and all 55 words are read back: `st=write_err rb=ok`, or
  `rb=fail` with `rbf=` failed restore writes, `rbat=` the first, `bad=` words not stock afterwards.
- OFF writes all 55 words back to stock; a power cycle reloads `av-cam.bin` from flash.
- Log: `/tmp_bt/mods/bitrate_boost.log`, one line per ON/OFF/option change, e.g.
  `BB_ON rsn=2 cfg=0001 hd=100 4k=100 sl=4 gop=1 st=ok w=16 u=39 r10=00172068/00002fae/01336401 r0=00172068/00002fae/00060003`

## Build and test

```bash
bash mods/bitrate_boost/build_wsl.sh artifacts/tests/bitrate-boost
bash mods/bitrate_boost/build_wsl.sh artifacts/tests/bitrate-boost-mut -DBB_ROW_BASE_PA=0x03E2464Cu   # wrong-address mutant
python -m unittest tests.test_bitrate_boost_mod -v
```

The real-firmware tests run only when the retail `av-cam.bin` is unpacked under
`firmware/extracted_a6400/firmware.tar_unpacked/0700_part_image/dev/nflasha3_unpacked/`; the
mutation test needs `arm-linux-gnueabi-gcc`.

## Known limits

- Verified in Unicorn, and in the E0786 emulator through Mod Loader v2 and the real Mods menu
  (with the opt-in `nfc-rfdet-idle` machine option, which removes the NFC kernel BUG): Sony's
  encoder start message carried the patched rates, level and GOP, and the clip closed. That
  emulator's video encoder is a stub: it cannot show encoder behaviour, real bitrate, the GOP the
  encoder really uses, or card throughput.
- The QoS update can cap the target at the row's trace bitrate after a `SET_QOS_PARAM` message;
  no such message occurred in the emulated recordings.
- File metadata keeps Sony's names (`AVC_1920_1080_HP@L42`, quality enum 50M/100M); the camera's
  remaining-time estimate and card admission still assume the stock bitrate.
- Not tested on a camera.

Details: [external receipt](../../docs/evidence/external-bitrate-boost-retail-200/README.md) (Unicorn, GOP option, Mod Loader runs, persistence check).
