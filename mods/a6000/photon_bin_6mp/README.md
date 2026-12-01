# PhotonBin 6MP — ILCE-6000 FW 3.21

| | |
| :--- | :--- |
| **Status** | **Verified on camera:** `ILCE-6000` 3.21, RAM-only, 2026-12-01. 3 frames binned; `_DSC6670.ARW` checked (3008x2008 14-bit, matches the camera JPEG at r = 0.988). Emulator and host test in the [receipt](../../../docs/evidence/external-a6000-mods/README.md) |
| **Target** | `ILCE-6000` 3.21 (`CXD90014`): hook in libmpr.so `dcf_Lib::WriteRawFile` |
| **Tested on** | `ILCE-6000` 3.21 (one body, indoor scenes), `sony-a6000` QEMU |
| **Not tested yet** | High-ISO noise against a 24 MP frame downscaled to 6 MP; raw converters (Lightroom, darktable, LibRaw); time the camera stays busy after a shot; 2x2 box kernel on a camera |
| **How to revert** | Mods menu > PhotonBin 6MP > Off, then `pb_install.py revert`, or any power cycle |
| **What to send back** | A 6 MP `.ARW` with its stock 24 MP pair at the same high ISO, and the busy time, via a [physical test report](../../../.github/ISSUE_TEMPLATE/physical-test-report.yml) |

a6000 port of Option 1 of [`mods/photon_bin_6mp`](../../photon_bin_6mp/README.md). Option 3 (IMX284
analog readout) does not apply to the a6000 sensor. With it on, each RAW is written as a **6 MP
3008x2008 2x2-binned ARW**, not as the 24 MP cRAW. The JPEG is unchanged.

| | Stock | PhotonBin |
| :--- | :--- | :--- |
| RAW | 6048x4024, 12-bit ARW2 cRAW, 1 B/pixel | 3008x2008 from input (4,4), 14-bit uncompressed |
| File | about 24.6 MB | about 12.4 MB |
| Per output pixel | one photosite | upstream's [1,2,1]/[1,3,3,1] phase filter (default) or the 2x2 box |

**Gain is +0 EV (average).** Upstream's default, +2 EV with 16-bit output, relies on a WhiteLevel tag.
The a6000 RAW IFD has no BlackLevel/WhiteLevel tags: they live only in the encrypted SR2 block (512 /
15360 in 14-bit units). The average stays inside that range, so converters keep the camera's levels.

## How it works

- **Hook:** libmpr.so `dcf_Lib::WriteRawFile`, `+0x381a18`. The first 8 bytes,
  `push.w {r4-r11,lr}; sub sp,#0x4c; add r7,sp,#0x18` (`2de9f04f 93b006af`), become
  `ldr.w pc,[pc,#0]; .word pb_entry|1`. None of the replaced instructions is PC-relative, and nothing
  branches into them. `pb_entry` calls the C hook with r2, restores all registers, replays the three
  instructions and continues at `+0x381a20`.
- **StillInfo**, `SI = *(r2+4)` (0x6b0 bytes):
  - `SI+0x678` is rawMainSrcData, the SubIFD inputs: u16 width `+0`, height `+4`, bps `+8`,
    compression `+0xc`, SonyRawFileType `+0x38`, tone-curve knots `+0x40..+0x4c`, RowsPerStrip `+0x60`.
  - `SI+0x698`/`+0x69c` is the rawMain pointer and size: a read/write `MAP_SHARED` user mapping of
    `/dev/stream2` in im.elf.
  - `SI+0x69c` feeds both StripByteCounts (tag `0x117`) and the written length.
- **Binning:**
  - It only touches stock 6048x4024, bps 12, compression 32767, raw size = width x height frames.
  - It decodes and bins in place, row by row, using upstream's decoder, LUT, kernels and
    `finish_sample` (MIT, ivica00).
  - Working memory (~120 KB) is an anonymous mmap per shot.
  - It then writes width 3008, height 2008, bps 14, compression 1, SonyRawFileType 1 and RowsPerStrip
    2008 (upstream's "14-bit Uncomp" row), sets `SI+0x69c` = 12,080,128, and zeroes the writer's
    padding area.
- **Two calls per shot:** WriteRawFile runs twice per shot. A later call that sees the already-binned
  source gets the new size again (upstream's "Call 2" fix).
- **Space:** code in libHapiLib.so's zero r-x tail at `+0x146f8` (2070 of 2312 B); state at libmprdummy.so
  `+0x9d00`. Bases come from `/proc/<pid>/maps` at every boot.

## Install

```sh
# after mods/a6000/mods_menu (the menu row switches it); MENU closed
python3 -I mods/a6000/photon_bin_6mp/pb_install.py install      # hook in, disabled
python3 -I mods/a6000/photon_bin_6mp/pb_install.py status       # calls, binned, skipped (+ reason), sizes
python3 -I mods/a6000/photon_bin_6mp/pb_install.py revert       # not during a capture
# real camera: add --host <ip> --port 23 --adb (ADB=/path/to/adb); options: --kernel box, --enable
```

Install order: state, code, hook. Revert order: hook, then code and state. Every region is checked,
read back and rolled back on failure.

## Host test

```sh
python3 -I mods/a6000/photon_bin_6mp/test_pb.py
```

The test compiles the camera's `pb_bin()` for the host and runs it on a synthetic 6048x64 cRAW. An
independent Python encoder makes the input; there is no camera data. The test compares every output
pixel with an independent Python decoder and binning model written from the format description.
Result: 0 mismatches over 90,240 pixels for both kernels.
