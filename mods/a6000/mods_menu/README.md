# Mods menu with Look and PhotonBin rows — ILCE-6000 FW 3.21

| | |
| :--- | :--- |
| **Status** | **Verified on camera:** `ILCE-6000` 3.21, RAM-only, 2026-12-01 (rows appear; Look > LogC3 changes the live view and writes the expected matrix). Emulator: every option and transition ([receipt](../../../docs/evidence/external-a6000-mods/README.md)) |
| **Target** | `ILCE-6000` 3.21 (`CXD90014`), libraries and `av-cam.bin` hashes in the receipt |
| **Tested on** | `ILCE-6000` 3.21 (one body), `sony-a6000` QEMU (`emulators/a6000`) |
| **Not tested yet** | S-Log2, Black & White and Classic Chrome in JPEGs on a camera; movie recording with a look on |
| **How to revert** | Look > Off, then `mm_install.py revert`, or any power cycle (nothing is written to flash) |
| **What to send back** | `mm_install.py status` with each Look option, and a JPEG of the same scene per option, via a [physical test report](../../../.github/ISSUE_TEMPLATE/physical-test-report.yml) |

Adds On/Off and option rows to Sony's own MENU, on **Setup tab page 6**, without changing any file:

| Row | Options | What it does |
| :--- | :--- | :--- |
| **Look** | Off / LogC3 / S-Log2 / Black & White / Classic Chrome | Writes a tone curve and/or a colour matrix into the ISP, the two registers [`../look`](../look/README.md) verified on a real ILCE-6000 |
| **PhotonBin 6MP** | On / Off | Switches the RAW binning hook of [`../photon_bin_6mp`](../photon_bin_6mp/README.md); grayed out until that is installed |
| **PerfFix** | On / Off | **Test row.** It only keeps its own state, unless an a6000 PerfFix port is linked with `--link-pf`. That port is not part of this directory; in the emulator it hooked correctly but made no visible difference to the a6000 UI. On the camera the row toggled On/Off without problems; no PerfFix hooks were installed |

## Look options

All options use only these ISP parts and writers (from [`../look`](../look/README.md) and
[`docs/a6000/ISP_REGISTER_MAP.md`](../../../docs/a6000/ISP_REGISTER_MAP.md)):

| Part | Address | Writer frozen while active (`bx lr` patch, restored on Off) |
| :--- | :--- | :--- |
| gamma SRAM, 96 x u32 | PA `0xF3215300` | av-cam PA `0x83b67414` (`00 f5 a8 30` → `70 47 a8 30`) |
| colour matrix, 9 x s16 Q10 | PA `0xF321550C` | av-cam PA `0x83b675e0` (`70 b5 0c 46` → `70 47 0c 46`) |

| Option | Tone curve | Matrix |
| :--- | :--- | :--- |
| LogC3 | ARRI LogC3 table (`make_hwgamma.py logc3`) | AWG3 x live (`make_hwmatrix.py awg3`), rows sum to 1024 |
| S-Log2 | S-Log2 table (`make_hwgamma.py slog2`) | unchanged |
| Black & White | unchanged | Rec.709 luma x live in every row, one shared correction column |
| Classic Chrome | upstream [`film_sims/classic_chrome`](../../film_sims/classic_chrome) v2 S-curve applied relative to the live curve (65-knot table) | `M_CHROME_V2` x live, each row keeps its stock sum |

An option freezes and writes only what it changes. Switching options first restores the camera's own
values, then applies the new one. Off writes back the saved values and restores both writers. An
all-zero live matrix is left untouched. While a look is active, WB and Creative Style changes do not
reach the frozen parts.

## How it works

- The live MENU calls viewUnified2's `CmnViewProcessDataMgr` through its vtable (address point
  `viewUnified2+0x452e80`). The installer points five slots (`+0xC` getValue, `+0x20` isGrayedOut,
  `+0x24` isValueGrayedOut, `+0x30` isCurrentValueInvalid, `+0x38` setValue) at handlers for the private
  ProcIds `0xF0`–`0xF2`. Every other ProcId goes to the original method.
- **New rows:** `CmnViewSettingNode` objects (0x28 bytes; vptr `CautionConfig+0x18f2d8`) appended to the
  page node of menu tree 29, Setup page 6 (`viewUnified2+0x4c63b0`). The page keeps its live entries.
  The On/Off children reuse CautionConfig's stock On/Off property objects (`+0x1bc9ac`/`+0x1c755c`).
  The Look options use their own property lists (label, `0xB`=0, `0xC`=2, `0xF`/`0x10` value).
- **Labels:** stock strings ("Off", "S-Log2", "Black & White"), plus five unreferenced
  `string_english.uxc` entries relabelled in im.elf's private mapping: "Silent Shutter Mode" → "PerfFix",
  "Silent Control Dial" → "Look", "Silent Multi Controller" → "LogC3", "Picture Profile" → "Classic Chrome",
  and "Dual Video REC" → "PhotonBin 6MP". No library holds a 32-bit reference to these resids.
- **Look handler:** runs in im.elf. It uses raw syscalls: `/dev/mem` read/write for the av-cam writer
  words (the path `gammamod write` uses) and an `O_SYNC` mmap of the ISP page.
- **Space** (resolved from `/proc/<pid>/maps` at every boot):
  - code: libptp.so's zero r-x tail at `+0x1e300` (2804 of 3328 B);
  - Look state at libmprdummy.so `+0x9800` and the LogC3/S-Log2 tables at `+0x9a00` (that rw page is
    zero from `+0x963c`; the loader leaves file bytes before it);
  - menu state and nodes in libObj.so's `.bss` tail (`+0x10e2c20`).

## Install

Needs the unpacked official 3.21 updater (`A6K_FW`, as in [`emulators/a6000`](../../../emulators/a6000/README.md)),
clang, `ld.lld` and LLVM binutils (`LLVM_BIN`, `LD_LLD`, `CLANG` if not on `PATH`).
The installer builds the payload for each boot's addresses.

```sh
# emulator (sony-a6000 booted with A6K_SHELL=46310), MENU closed
python3 -I mods/a6000/mods_menu/mm_install.py probe        # read-only
python3 -I mods/a6000/mods_menu/mm_install.py install
python3 -I mods/a6000/mods_menu/mm_install.py status
python3 -I mods/a6000/mods_menu/mm_install.py revert       # Look must be Off

# real camera: OpenMemories-Tweak with Wi-Fi, Telnet and ADB on; Android platform-tools adb
ADB=/path/to/adb python3 -I mods/a6000/mods_menu/mm_install.py probe --host <ip> --port 23 --adb
```

Each region is checked against its expected original bytes, written, read back and rolled back on any
failure. On a camera, root commands go over telnet: each ends with `exit`, because the camera's telnetd
keeps one shell per connection otherwise. Files go over adb, because raw telnet mangles binary bytes.

## Host test

```sh
cd mods/a6000/mods_menu
clang -I. -o /tmp/test_look test_look.c && /tmp/test_look > /tmp/test_look.txt
python3 -I test_look.py /tmp/test_look.txt
```

`test_look.py` compares the handler's preset math with upstream's own:
- Classic Chrome's `transform_fc_curve`/`transform_cc_matrix`;
- the AWG3 matrix the look kit applied on a real a6000 (`ISP_REGISTER_MAP.md` §3.2);
- the Black & White row identity.

`test_stock_gamma.inc` holds the 96 stock gamma words the emulated 3.21 av-cam loaded (read from the ISP SRAM with `gammamod`).

Credits: the ISP addresses, writers, generators and presets come from the a6000 look kit by voxivoid
([`../look`](../look/README.md)). Classic Chrome math is from [`film_sims/classic_chrome`](../../film_sims/classic_chrome).
