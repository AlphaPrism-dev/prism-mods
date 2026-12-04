# LVQ+ live-view quality (`lvqguard`): ILCE-6400 FW 2.00 (`8.2.5.7`), PC Remote

> [!WARNING]
> **Emulator only.** This has run only in the QEMU `sony-a6400` machine on the packaged
> ILCE-6400 2.00 inputs ([E0826](../../docs/evidence/0826-qemu-pc-remote-live-view-jpeg-producer-and-lvq-plus.md)).
> It has **never been run on a camera**. No lens, no SD card and no real body were involved.
> **Never run it on a camera.**

A RAM-only, data-only tweak that raises the quality of the PC Remote live-view JPEG
(GetObject `0xFFFFC002`) at its stock size, 1024 × 680. It writes two words of av-cam's live-view
JPEG object through `/dev/mem`: the size ratio 5 → 6 and the quality-index cap 40 → 80. It is the
same route as [BitrateBoost](../bitrate_boost/README.md): no code is loaded into `im.elf` and
nothing uses ptrace.

## Results (emulator)

| Setting | Frame size (1024 × 680, 4:2:2) | Luma / chroma quant sum (IJG fit) | Frames decoded |
| :--- | :--- | :--- | :--- |
| Stock, cap 40 | 164,986 B | 825 / 1727 (≈ 90 / 81) | 20 / 20 |
| **LVQ+**, index settles at 58 | **192,628 – 200,500 B** | **556 / 1174 (≈ 93 / 87)** | 26 / 26 |
| After `remove` | 164,986 B (as stock) | 825 / 1727 | 19 / 19 |

The test chart (`med1.5`, made by [`mkfixture_med.py`](mkfixture_med.py)) is the luma detail chart
blurred toward a real-scene frame size. Stock frames of that size already sit at the index cap of 40; above 40 the encoder keeps producing valid JPEGs up to at least about 83.
Frames grow by about 20 %, and every frame stays below the encoder's 256,000-byte output extent.

**Not possible from this source: 1280 × 720 or 1920 × 1080.** The PC Remote JPEG is encoded from the
1024 × 684 monitor plane. With a width of 1280 or 1920 the firmware builds the request but never
programs the AIF copy, so no frame is produced (setting 1024 again restores the frames). Even if it
worked, it would only be an upscale.

## How it works

Linux sends SET_PATH (`0x2009`) to av-cam through IPC shared memory. JPEG open (av-cam `0x63A8293C`)
copies it into a static JPEG object at PA `0x043A6C8C`. For every frame the rate controller
(`0x63A834A8`) moves the quality index (`+0x1D4`) toward a target size
`T = width × height × 2 / ratio`, clamped to [min `+0x246`, max `+0x244`]. Stock: ratio 5, max 40,
min 5.

| Word | Field | Stock | LVQ+ |
| :--- | :--- | :--- | :--- |
| `+0x28` | byte `+0x2B`: the ratio (the SET_PATH "compression" field) | 5 | 6 |
| `+0x244` | halfword: the maximum quality index | 40 | 80 |

With ratio 6 at 1024 × 680, the index stops climbing at 108/128 T (about 196 KB, stock about 235 KB)
and steps down from 121/128 T (about 219 KB, stock about 263 KB). Frames stay further below the
256,000-byte extent, and the higher cap lets the index reach finer quantisation tables.

## Install, status, remove

The guard is a freestanding static ARM binary (2,656 B, no libc) with three commands. It needs root
(`/dev/mem`), PC Remote connected, and live view running (the object is filled at JPEG open).

1. **Build** (Linux or WSL with `arm-linux-gnueabi` gcc/binutils):
   ```bash
   bash mods/liveview_quality/build_wsl.sh artifacts/tests/liveview-quality
   ```
   The reference build (GCC 15.2.0, binutils 2.46, Ubuntu) gives `lvqguard` SHA-256
   `c69613ecbef00199693225d9c088b7db15618e425f4cec9bd41dbeb3e45909aa`. The binary is not committed.
2. **Stage** `lvqguard` in the RAM tmpfs `/tmp_bt` (in the emulator guest: `mount -t tmpfs -o size=256k tmpfs /tmp_bt`
   first if it is not mounted). Never in `/tmp`: on this body `/tmp` is persistent vfat.
3. **Connect** USB in PC Remote mode, open the PTP session (E0818) and start fetching live view.
4. **Run** `/tmp_bt/lvqguard status | install | remove`:
   - `status` (also the default) writes nothing. It prints `before vt=… w28=… w2c=… w30=… w244=…`
     and `state=stock|lvq+|unknown`.
   - `install` prints `st=ok lvq+ armed`; `remove` prints `st=ok stock restored`; `st=already`
     means nothing was needed.
   - Refusals write nothing: `err=open_devmem` (exit 2), `err=oril_hdr` (3, not build `8.2.5.7`),
     `err=read` (4), `err=preflight` (5).
   - `st=write_err rb=ok|fail` (6) follows a rollback of both words; `st=did_not_hold` (7) means the
     values were gone at the re-check.
5. **Reinstall after each USB connect.** JPEG open runs again at a reconnect and reloads the stock
   values, so LVQ+ is off until `install` runs again. `status` then shows `state=stock`.

### Preflight

Before any write the guard checks, read-only:

- the av-cam build header (`ORIL` magic, version 4, data `0x644D3380` / `0x000CEE64`): build `8.2.5.7` only;
- the object: vtable `0x64500638`, width 1024, no explicit height, size limit 256 KiB, min index 5;
- both target words: **all stock or all LVQ+**. Any other mix means `err=preflight` and no write.

Movie mode and any live-view state other than the stock PC Remote request should fail these checks;
that was not tested (C).

Each write maps one 4 KiB page of `/dev/mem` (`O_SYNC`), writes one aligned word, issues `dsb sy`
and reads it back. The max word is written first, then the ratio word; on any error both are
restored. After 1.5 s, with frames running, both fields are read again.

## Safety record

| What it writes | Where | How long |
| :--- | :--- | :--- |
| two aligned data words (`+0x28`, `+0x244`) | av-cam RAM, the live-view JPEG object (PA `0x043A6C8C`) | until `remove`, a USB reconnect or a reboot |
| `lvqguard`, 2,656 B | tmpfs `/tmp_bt` | until deleted or a reboot |

- No code is loaded and nothing is patched in `im.elf`; no ptrace.
- Nothing is written to NAND, Backup, `/setting`, any file, or `/tmp`.
- Fail closed: an unknown build or any unexpected object field means no write.
- The LCD after `install` was identical to before. `remove` = stock: the frames after `remove` had
  the stock size and quantisation tables. Reboot = stock (av-cam is reloaded from flash).
- Recording with LVQ+ was not checked (no card in that snapshot).

## What a real body must confirm

- **Cache coherence of the `/dev/mem` write.** The emulator has no cache model. On a camera av-cam
  reads that object every frame through its own data cache, so a line it holds could hide the new
  value or write the old one back later than the 1.5 s re-check.
- The real encoder load and frame rate at about 200 KB per frame.
- What happens when a frame overflows the output extent.
- That movie mode is refused.
- The real picture gain, and the colour (the emulator source is luma only).

## Files

| File | What |
| :--- | :--- |
| [`lvqguard.c`](lvqguard.c), [`start.S`](start.S), [`libc_min.c`](libc_min.c) | the guard (raw EABI syscalls) |
| [`build_wsl.sh`](build_wsl.sh) | build script |
| [`jpeginfo.py`](jpeginfo.py) | live-view object analysis: Sony header, SOF, DQT, IJG-quality fit, decode check |
| [`mkfixture.py`](mkfixture.py), [`mkfixture_med.py`](mkfixture_med.py) | the `detail` and `med1.5` luma test charts for `LIVEVIEW_SOURCE=pgm:` |

Offline tests: `python -m unittest tests.test_liveview_quality_mod`. The preflight cases compile the
guard's own `classify()` for the host and need a C compiler; the decode case needs Pillow.
