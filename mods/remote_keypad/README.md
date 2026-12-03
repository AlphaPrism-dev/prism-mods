# Remote Keypad (`kpguard`): ILCE-6400 FW 2.00 (`8.2.5.7`), PC Remote

> [!WARNING]
> **Emulator only.** This has run only in the QEMU `sony-a6400` machine on the packaged
> ILCE-6400 2.00 inputs ([E0820](../../docs/evidence/0820-qemu-pc-remote-0x9207-controls-and-remote-keypad.md)).
> It has **never been run on a camera**. No lens, no SD card and no real body were involved.

A RAM-only patch that lets a PTP host press body keys over Sony's PC Remote connection. Stock
PC Remote has no control code for MENU, Fn, C1, Enter, Play or the body arrows (its arrow codes
`0xD2CD`–`0xD2D0` send separate remote events that only move the magnifier frame). The patch adds
nine `SetControlDeviceB` (`0x9207`) codes:

| Code | Key | Body physical code it sends |
| :--- | :--- | :--- |
| `0xD2F1` | MENU | `0x1AB` |
| `0xD2F2` | Fn | `0x7095` |
| `0xD2F3` | C1 | `0x66` |
| `0xD2F5` | Enter (center) | `0x1AC` |
| `0xD2F6` | Play | `0x1F7` |
| `0xD2F7` · `0xD2F8` · `0xD2F9` · `0xD2FA` | Up · Down · Left · Right | `0x3` · `0x30` · `0x15` · `0x1AF` |

`0xD2F4` is not mapped. Send the payload as a 2-byte UINT16, nothing longer ([why](../../docs/evidence/0820-qemu-pc-remote-0x9207-controls-and-remote-keypad.md#payload-size)).
**Value 1** is one click: press and release inside the same call, so no key can stay held.
Value 2 does nothing, so a host that sends `2` then `1` (libgphoto2's order) also gets one click.
The camera answers `0x2001` to every `0x9207` call, also on stock, so the response proves nothing;
watch the screen or the properties.

Target: `libInfraRemote.so` SHA-256 `5e4685fb86497a25eaa13e4427a81a1de6c2bd4c5c3088c33166db641ff1662b`
(ILCE-6400 2.00 public updater, `8.2.5.7`). The guard refuses any other bytes.

![LCD screendumps: the nine keys, stock controls with the mod loaded, the VBUS cycle, re-arm and remove](contact-sheet.png)

*QEMU LCD screendumps, run k04. Rows 1–5: MENU opens Setup4, Down/Up/Right (Setup5)/Left move the
cursor, Enter opens HDMI Settings, MENU goes back and closes; Fn opens the panel, Right selects
Focus Mode, Fn closes it; C1 shows the "Lens" dialog (no lens in the emulator); Play is refused by
the firmware ("not available: PC Remote On"); stock AEL (✱, ISO 6400), magnifier ×1.0, its frame
moved by stock arrow value 1, cancel. Rows 6–7: after a VBUS cycle MENU and Right do nothing
(stale), `install` re-arms (MENU opens Setup4), `remove` makes MENU inert again, and stock movie
`0xD2C8` still answers ("No memory card").*

## How it works

A `0x9207` code becomes a key in three steps inside `libInfraRemote.so` (static map in E0820):
`CtrlCode2InputKey` turns the code into a remote index, `actionControlDevice` dispatches the index
through a `tbh` jump table, and `SendEvtToInput` looks the index up in the camera's heap copy of
the PhyKeyConfig(`0x1A`) table to get the physical key code it posts. The guard changes each step:

1. **`CtrlCode2InputKey`** (file `0xb522`, 274 B): 158 B are rewritten in place as a table lookup
   ([`ctrl2key.S`](ctrl2key.S)) with every stock row plus the nine new ones. Unicorn runs the
   original and the replacement for all 65,536 codes × 6 values: only the nine new codes differ,
   and stock returns 0 (no key) for each of them ([`verify_c2k.py`](verify_c2k.py)).
2. **The `tbh` table** (file `0xb8f6`): 9 halfwords change from the no-op handler `0xbc76` to
   `0xbbfc`, the stock arrows' handler, which presses and releases on value 1 and does nothing on value 2.
3. **The heap copy of PhyKeyConfig(`0x1A`)** (46 `{index, physical code}` entries): 9 entries get
   a new `{index, body key}`. Indices `0x1A`–`0x1F` do not exist in the stock table; they take the
   slots of indices `0x2F`–`0x34`, which no code path of `libInfraRemote.so` sends. Down, Left and
   Right reuse the slots of `0x13`, `0x15` and `0x26` and change only the physical code; their
   stock remote events have no subscriber in `viewUnified2` (other subscribers not checked). The slots of the indices stock sends (and
   `KEY_REMOTE_FORMAT` `0x2E`) are never touched ([`gen_patch.py`](gen_patch.py) asserts it).

The guard finds the heap table by scanning only present pages of the private read-write mappings
of `im.elf` for the exact 46-entry layout, and requires exactly one `InfraRemoteUsb` object whose
`{table, 46}` fields point at it; no owner or two owners means refusal.

## Excluded

- **Power and format.** No code is mapped to the power switch, and `KEY_REMOTE_FORMAT` (`0x2E`)
  and its heap slot are left as they are.
- **The wheel and DISP.** The wheel's payload format is unknown; neither is mapped.
- **C2 (`0xD2F4`).** Not mapped in this version.

## Install, status, remove

The guard is a freestanding static ARM binary (8,664 B, no libc) with three commands. It works on
the one process whose `comm` is `im.elf`, and only while USB is connected in PC Remote mode
(`libInfraRemote.so` is mapped from the first plug-in). It follows the Mod Loader v2 guard protocol.

1. **Build** (Linux or WSL with `arm-linux-gnueabi` gcc/binutils and a Python with `unicorn`),
   from your own copy of `/usr/lib/libInfraRemote.so`:
   ```bash
   PYTHON=venv/bin/python bash mods/remote_keypad/build_wsl.sh \
       firmware/extracted_a6400/firmware.tar_unpacked/0700_part_image/dev/nflasha15_unpacked/lib/libInfraRemote.so \
       artifacts/tests/remote-keypad
   ```
   The build runs the Unicorn proof first, then generates `kp_patch.h` (it holds the original
   bytes the guard checks and restores, so neither it nor the binary is committed). The reference
   build (GCC 15.2.0, binutils 2.46, Ubuntu) gives `kpguard` SHA-256
   `7ec475404b5bc5d02f0d97478ff2510bdcaae2e05f36f2f366a735e0d5c68b67` and `kp_patch.h`
   `dde0736500b00e148f3ae51229cb2cceebb704fa4f0130a0954d6f969a6fd601`.
2. **Stage** `kpguard` in the RAM tmpfs `/tmp_bt` (in the emulator guest: `mount -t tmpfs -o size=256k tmpfs /tmp_bt`
   first if it is not mounted). Never in `/tmp`: on this body `/tmp` is persistent vfat.
3. **Connect** USB in PC Remote mode and open the PTP session (E0818).
4. **Run** `/tmp_bt/kpguard status | install | remove`:
   - `status` writes nothing. It prints `TEXT ctrl2key=… tbh=…`, the nine heap slots, `HEAP stock|keypad`
     and `STATE stock|keypad|mixed/unknown`.
   - `install` prints `INSTALLED keypad`; `remove` prints `REMOVED keypad` (text and heap restored
     byte for byte). `ALREADY keypad|stock` means nothing was needed.
   - Refusals write nothing: `NO_TARGET` (exit 3), `NOT_MAPPED` (4), `REFUSE unknown bytes` (6),
     `REFUSE no unique key table` (7). `FAIL n` (8) follows a rollback (`ROLLBACK ok`).

Each `install` or `remove`:

1. attaches to the main thread only and scans read-only (about 8 s in the emulator, where the
   guest runs at about 0.05× real time; the main thread is stopped meanwhile);
2. stops every `im.elf` thread (178 in the runs) for the writes;
3. refuses, and retries up to 5 times, while any thread's PC is inside the rewritten function;
4. checks the original bytes, writes heap, then `tbh`, then the function, reads each back, and
   writes the saved bytes back on any error.

### VBUS cycle and re-arm

At a USB disconnect the camera frees the heap copy of the key table and builds a fresh stock copy
at the next connection. The text patch (function and `tbh`) stays, because `libInfraRemote.so`
stays mapped. In that state the new codes are **inert**: `0x1A`–`0x1F` are not in the fresh table,
so nothing is sent, and `0x13`/`0x15`/`0x26` send their stock remote events, which have no
subscriber in `viewUnified2`. `status` then reports `TEXT … keypad`, `HEAP stock`, `STATE mixed/unknown`.
**Run `install` again after every reconnect** to re-arm the keys. `remove` in that state restores
the text; the heap is already stock. This was seen once in the emulator (run k04); there is no
automatic re-arm.

## Safety record

| What it writes | Where | How long |
| :--- | :--- | :--- |
| 158 B of code + 18 B of `tbh` | one private copy-on-write page of `im.elf`'s `libInfraRemote.so` text mapping; the file on read-only `/usr` is untouched | until `remove` or a reboot (survives VBUS cycles) |
| 9 × 8 B key-table entries (the 368 B table is written back with those 9 changed) | the heap copy of PhyKeyConfig(`0x1A`) | until `remove` or a USB disconnect |
| `kpguard`, 8,664 B | tmpfs `/tmp_bt` | until deleted or a reboot |

- Nothing is written to Backup, NAND, `/setting`, any file, or `/tmp`.
- Fail closed: any unexpected byte at the three sites, or an ambiguous table, means no write.
- Reboot = stock. `remove` = stock (checked in the emulator, and a fresh boot was stock).

## Why not an SMOD v2 mod

Mod Loader v2 applies code hooks (target, original bytes, entry) when a mod is switched ON in the
Mods tab, and keeps them until OFF. Half of this patch is data in a heap object that the camera
frees and rebuilds at every USB connection, which no Mods-tab toggle sees; an SMOD v2 port would
need a hook on the connection path to re-apply it, and a way to find the new heap copy from
inside `im.elf`. That is not a small change, so this mod keeps a standalone guard, built on the
same protocol as `mlv2_guard` (ptrace freeze, verified original bytes, read-back, rollback).

## Files

| File | What |
| :--- | :--- |
| [`ctrl2key.S`](ctrl2key.S) | position-independent table-driven `CtrlCode2InputKey` (158 B) |
| [`kpguard.c`](kpguard.c), [`start.S`](start.S), [`libc_min.c`](libc_min.c) | the guard (raw EABI syscalls) |
| [`gen_patch.py`](gen_patch.py) | checks the library and writes `kp_patch.h` |
| [`verify_c2k.py`](verify_c2k.py) | the exhaustive Unicorn comparison |
| [`build_wsl.sh`](build_wsl.sh) | build script |
| [`contact-sheet.png`](contact-sheet.png) | QEMU LCD screendumps of run k04 |

Offline tests: `python -m unittest tests.test_remote_keypad_mod` (the real-library cases run when
the retail `libInfraRemote.so` is unpacked under `firmware/extracted_a6400/`).
