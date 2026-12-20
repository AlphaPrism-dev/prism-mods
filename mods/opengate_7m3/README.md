# Open Gate 7M3 (`OpenGate7M3.mod`): ILCE-7M3 FW 4.04, experimental

> **Target:** ILCE-7M3 (a7 III) FW 4.04, device profile [`devices: src/a6400/targets/bodies/ilce_7m3.py`](https://github.com/AlphaPrism-dev/devices/blob/main/src/a6400/targets/bodies/ilce_7m3.py)
> (`firmware_version="4.04"`, updater model `0x71030014`, E0482).
> **Build, generator and tests live in [`AlphaPrism-dev/prism-research`](https://github.com/AlphaPrism-dev/prism-research):**
> `tools/research/opengate_7m3_plan.py`, `tools/native_camera/mlv2/` (linker script, reference layout) and
> `tests/test_opengate_7m3_*.py` / `tests/test_liveview_desqueeze_7m3_mod.py` (`PRISM_MODS_DIR` = this repo's `mods/`).
> Run `build_macos.sh` from a prism-research checkout root with this folder copied or linked to `mods/<name>/`.
> No compiled `.mod` is committed here.

RAM-only `SMOD v2` mod with an `SMNU` submenu (`MENU -> Mods -> Open Gate 7M3`).

> **Current version: v27** (menu `OpenGate R726 3:2` default | `R731 3:2` | `R739 3:2` | `A3rL17 17:10` |
> `Probe read-only`). The sections below describe v21 and are kept as the record of that version; the v22-v27
> history, camera results (R726 = full 3:2 open gate at 4K 23.976p) and usage are in
> [docs/opengate-7m3/README.md](https://github.com/AlphaPrism-dev/prism-research/blob/main/docs/opengate-7m3/README.md) and
> [docs/opengate-7m3/CAMERA_USAGE.md](https://github.com/AlphaPrism-dev/prism-research/blob/main/docs/opengate-7m3/CAMERA_USAGE.md).

**v21** = v20 + one CalcRC aspect byte per row mode (menu item `RC fit`, see [RC fit](#rc-fit-v21)). Hardware and
QEMU showed that the extra rows of A3 do reach the CalcRC input (QEMU `FitAspect` `0x63D4537A` input, Q12
half-sensor units: stock `3000.7 x 1688.4`, A3 `3000.7 x 1762.4`), but the 16:9 case of the CalcRC aspect switch
inscribes 16:9 again, so the A3 clip had no extra field (SIFT `sx = sy = 1.000`). Every v20 unit is unchanged (a
test pins the v20 unit digests of all four modes); v21 has **not** run on a camera or in QEMU (host tests and the
ARM build under Unicorn only).

**v20.** Hardware results of v19 decided the menu: Mode C (kit test 22) gave no live row and is removed; A3 ran with
every row live; A1 (kit test 24) was cut at about 69 % of the rows and is replaced by **A2** (A1 + the `0xFC0A1524`
lead fix); **A3p** (+244 rows at period 801 + the lead fix) is new. Both new modes follow SYNTHESIS
(`scripts_locales/sesion-29/static/SYNTHESIS.md` 4.1 / 4.2, Appendix A / B). A2 and A3p have **not** run on a camera
or in QEMU; host tests only: the writer compiled natively against a simulated `/dev/mem` and the ARM release build
under Unicorn. After turning A1 OFF in movie mode the camera restarted: apply **and** OFF only in stills.

The mod writes camera-core (av-cam) DRAM from `im.elf` through single 4 KiB `/dev/mem` pages, under the owner's
authorization for this mod (stock check before writing, readback, full restore on OFF). Mode B also patches
`libmpr.so` in-process.

## Menu

| Item | Options | Meaning |
| :--- | :--- | :--- |
| `Mode` | `Off`, `A2 A1+lead fix`, `A3 823+148 NTSC`, `B 3456x2304`, `A3p +244 NTSC`, `Probe read-only` | what is written; `Probe` writes nothing (see Probe). Six options is the SMNU limit |
| `Guard 0x40` | `On` (default), `Off` | OR bit `0x40` into the hot guard byte at PA `0x0433CD5E` (kit `GUARD_NOFORCE`) |
| `DFE log` | `Off` (default), `Every start`, `Mode change` | `Off`: no DFE-log byte is read or written (passive). `Every start`: OR `0x01` into PA `0x0404D243` (the `[DrvSgc0Start]` printf at every start, no dumps; statically the bit-`0x01` path of `FUN_637A35BC` only loads its arguments and calls the av-cam printf `0x6396ABC0`). `Mode change` (**active, diagnostic**): OR `0x0F` into PA `0x0404D242` (kit `DFELOG_BITS`; `[DrvSgc0Start]` and three dumps when the sensor mode changes; the first dump helper `0x637A2B50` reaches the DFE latch store at `0x637AB694`, `regbase+0xA1114`, so it writes a DFE register at every drive-mode change). OFF clears only the bits this mod set |
| `PAL B` | `Refuse` (default), `Allow exp.` | Mode B on a 50 Hz body is refused unless this is `Allow exp.`; A2, A3 and A3p are 59.94 Hz only and are always refused on a 50 Hz body (`st=refused_ntsc_only`) |
| `RC fit` (v21) | `Auto` (default), `Stock 16:9` | `Auto`: A2, A3 and A3p also write tbb[0] of the CalcRC aspect switch (PA `0x035D6432`, `0x14` -> `0x0E` for A2, -> `0x33` for A3/A3p). `Stock 16:9`: that unit is skipped (exactly the v20 bytes) and the switch must be fully stock. No effect on B |

The fifth item uses the SMNU byte at `bss + 8`; `struct og_state` now reserves `cfg[8]` (`bss + 4 .. + 11`), so
`run_count` and the rest of the state moved by 4 bytes (a static assert keeps the state inside the 256-byte BSS).

**A menu press writes nothing.** `Mode` is a cycling item: every press advances it by one and the core calls
`og_cfg`, which only records and logs the selection (`OG_CFG ... selected=B held=A2 nothing_written`). The selection
is applied on the next mod ON: **toggle the mod OFF and ON** (OFF restores the held mode, ON applies the selected
one). Scrolling from A2 to A3p therefore does not apply A3 and B on the way.

## RC fit (v21)

CalcRC aspect switch in av-cam (4.04, checked byte for byte against `av-cam.bin` by the generator):

```
0x635D642A  062b      cmp  r3, #6
0x635D642C  05d8      bhi  0x635D643A
0x635D642E  dfe803f0  tbb  [pc, r3]          ; table at 0x635D6432 (= pc), PA 0x035D6432
0x635D6432  14 1b 0e 24 2d 33 3c 00          ; case 0 16:9, 1 4:3, 2 3:2, 3 16:6, 4 1:1, 5 15:9, 6 17:9 (+ pad)
```

The 4K movie takes case 0 (16:9). With `RC fit = Auto` (default) each row mode points case 0 at the branch of
another case by writing **one byte**, tbb[0]:

| Mode | tbb[0] | Case taken | Model estimate of the CalcRC output (Q12 half-sensor units) |
| :--- | :--- | :--- | :--- |
| A2 | `0x14` -> `0x0E` | 3:2 | about `2993 x 1995` (~4060 rows -> full 3:2, ~3000 x 2000) |
| A3 | `0x14` -> `0x33` | 15:9 | about `2935 x 1761` (+4.3 % vertical; brief: 2937 x 1762, +4.4 %) |
| A3p | `0x14` -> `0x33` | 15:9 | `3000.7 x 1800` (+6.6 % vertical, full width) |
| B | none | 16:9 (stock) | B has no CalcRC unit |

The estimate scales the QEMU stock input height by the sensor lines `(3436 + rows) / 3436` and inscribes the case
aspect (`opengate_7m3_plan.json` -> `writer.rcfit`); it is not a measurement. Precedent on hardware: a third-party
dev build wrote u16 `0x1B14 -> 0x1B0E` at PA `0x035D6432` and recorded a coherent 3:2 crop with valid clips; this
mod stores only the byte that changes.

- tbb reads its table with a **data** load, so the store is an ordinary D-side data write in the verified av-cam
  image page `0x035D6000` through the same `/dev/mem` route. It is not an `OG_AV_CODE` range and is not reported as
  `icache=unverified`.
- The unit is class 5 (`OG_CLS_RCFIT`): last in the table, so it is **written last and restored first**. Same rules
  as every other unit: its check segment is the 16 bytes `cmp`/`bhi`/`tbb` + the whole table (fail closed on any
  other byte, including the `0x0E` of the dev build: A2 Auto -> `st=refused_mixed`, every other case ->
  `st=refused_not_stock`), readback per page, final readback, rollback and restore only while the byte still holds
  this mod's target. B checks the segment as another mode's segment (`xsegs=1`), so a leftover byte refuses B too.
- `RC fit = Stock 16:9` leaves the unit out: A2/A3/A3p write exactly the v20 bytes and the CalcRC segment must be
  fully stock. The selection is part of the applied configuration: changing it restores the held set and applies
  the new one on the next ON (never `ok_unchanged`), and OFF restores what was applied (the selection at apply
  time), not the current menu value.
- Log: `apply ... tv=59.94 rcfit=auto`, then `final_rb=ok units=208 bytes=407 ... tbb=14->0e` (A2; A3p
  `units=208 bytes=403 ... tbb=14->33`, A3 `units=204 bytes=254`). With `Stock 16:9`: `rcfit=stock` and the v20
  counts (207/406, 207/402, 203/253). `OG_ON` and `OG_CFG` lines show `rcfit=auto|stock`.

## Probe (physical test step 0)

`Mode = Probe read-only`, then OFF and ON. It runs every pre-check of the writer for A3p, A3, A2 and B and **stores
nothing**: `/dev/mem` is opened exactly like the writer (same flags, same `mmap.debug` gate), every page is mapped
`PROT_READ` (mmap2 prot 1), one at a time; the ORIL page first (nothing else is mapped if it fails), then each mode's
check pages. It logs the route flags, `mmdbg`, the ORIL words, the TV system, whether the T14 rows are built, the
guard and DFE bytes, the CalcRC tbb[0] byte (`tbb=14` stock, `0e` A2, `33` A3/A3p), a per-segment class (`S` stock, `T` target, `M` mixed, `F` foreign, `E` map error) and a
verdict per mode (`would_apply`, `would_adopt`, `would_refuse(<reason>)`, same reasons and order as the writer). A
held mode is not restored (`probe: held mode left as is (held=A2; ...)`). The verdicts read the bytes as they are:
with a mode held, the other modes that share its segments report `would_refuse(not_stock)` although OFF/ON would
restore the held mode first. Run the Probe with nothing held (`held=0`). Stock 59.94 Hz body:

```
 probe tbl=cd1750f25a41f2ec rcfit=auto route=wb open_flags=00080002 prot=read mmdbg=0 fd=ok
 probe oril=ok w=ea00000a,4c49524f,00000004,635c6044 b8=64696c80 bc=000bcc34
 probe tv=59.94 h28=0000020d h27=00000001 t14=built row5994=00000344,000006b6 row50=00000000,00000000 guard=00 d242=00 d243=00 tbb=14
 probe A3p segs=SSSSSSSSSSSSSSSSSSSSSSSSSSS stock=27 target=0 mixed=0 foreign=0 maperr=0
 ...
 probe verdict A3p=would_apply A3=would_apply A2=would_apply B=would_apply
 probe maps=80 stores=0 st=probe_done nothing_written
```

The probe classifies with the current `RC fit` selection (Auto: the CalcRC unit counts; Stock: the segment must be
stock), the same rule as the writer. Tests: the host simulator counts stores into read-only mappings (`stores_ro == 0`), Unicorn maps every probe page
`UC_PROT_READ` (a store would stop the run), and the probe's verdicts equal the writer's outcome in 21 scenarios (6 of them for the RC fit byte and selection).

## Modes

v21 counts are with `RC fit = Auto` (v20 count + 1 unit / 1 byte for A2, A3 and A3p); `Stock 16:9` gives the v20
counts below.

| Mode | Source of the bytes | av-cam bytes (one TV system) | Notes |
| :--- | :--- | :--- | :--- |
| `A2` | kit test 24, 59.94 Hz subset (the v19 A1 NTSC units, including the T14 rows and the derived byte; the 7 PAL units of v19 A1 are dropped) + `0xFC0A1524` lead 635 -> 506 (period 707 - 201) at `0x63E19CEC` | 406 (207 units) | NTSC only (SYNTHESIS 4.2; the Appendix B 50 Hz rows are checked but not written) |
| `A3` | rule from r3-dfe-timing: period 823, +148 rows | 253 (203 units) | NTSC only; `0x1524` stays at stock 635 (VERIFY R4); units identical to v19 |
| `B` | kit test 25 without `fmt_4k_size` + the 4K descriptor halves + the QEMU round-3 sites + libmpr FULL25 | 521 + 18 libmpr sites | libmpr writer runs only in B; `enc_ch_size` and `strip_w_imm` are av-cam **code** patches (see below); units identical to v19 (B keeps the stock lead 635 at period 707, i.e. the stale lead that A2 tests) |
| `A3p` | same rule: period 801, +244 rows (3412 -> 3656 sensor rows, window 251/1828) + lead 635 -> 600 | 402 (207 units) | NTSC only (SYNTHESIS 4.1) |

B is built from kit test 25 directly, not from A1/A2 units, so dropping A1 left every B unit as in v19 (a test pins
the v19 unit digest of B and of A3). Consequence: if A2 shows every row live, the v20 B is not a valid follow-up (it
still carries lead 635 and would most likely be cut like A1); a later build needs a B + lead-fix variant (the B units
plus `0x03E19CEC` `0x27B -> 0x1FA`). Selecting B while A2 is held replaces A2 (OFF/ON restores A2 first); the modes
do not stack. A 50 Hz A2 is not possible without regenerating the tables (add the `sys=2` units of Appendix B,
including the PAL lead `0x63E16D8C` 635 -> 495, behind an Allow option like `PAL B`).

Tests 26 and 27 (3840x2560) are excluded: they rewrite `dmm.ko` `.bss` (kernel memory) after a page-table walk.

Mode B leaves out the kit's `fmt_4k_size` block (u32 at PA `0x0392A914`, u8 at `0x0392A91C`): it is av-cam Thumb
code (`mov.w r1,#0xf00` at `0x6392A912`, `mov.w r2,#0x870` at `0x6392A91A`) that runs only at boot, so writing it
later changes nothing (ROUND2_PLAN 3.2 B-A5 and 5, r3-modeB-yc 4). The 4K descriptor halves `0x0433A378`/`0x0433A382`
replace it. B is 2 av-cam bytes smaller than kit test 25 + descriptor.

Mode B adds five av-cam sites found in QEMU round 3 (`artifacts/opengate-v17/round3/qemu/q2_REPORT.md`, corrected by
`VERIFY.json`; campaign file `q-modeB-yc/tools/modeb_extra.cmd`). They are tagged `qemu-r3` in the plan JSON and in
`og_avcam_sites.h`. The plan tool lists only address and field kind, re-reads the stock bytes from `av-cam.bin` and
derives the new bytes from the 3840x2160 -> 3456x2304 rule (it raises if a stock byte is not as expected):

| Id | VA (PA) | Stock (memory order) | Target | Store unit |
| :--- | :--- | :--- | :--- | :--- |
| B-A6 APL movie row idx 0 | `0x63E08B3C` (`0x03E08B3C`) | `00 0f 70 08` (u16 3840, u16 2160) | `80 0d 00 09` (3456, 2304) | u32 |
| B-A6 APL movie row idx 19 | `0x63E08B4C` (`0x03E08B4C`) | as above | as above | u32 |
| B-A9 strip-stage width, code | `0x63777784` (`0x03777784`), in `mov.w r3,#0xf00` at `0x63777782` (`4f f4 70 63`) | imm8 `0x70` | `0x58` (`#0xd80`, same rotation) | u16 (second halfword) |
| B-A10 T180 strip height idx 0 | `0x63E4C228` (`0x03E4C228`) | `1c 02` (540) | `40 02` (576 = 2304/4) | u16 |
| B-A10 T180 strip height idx 19 | `0x63E4C2C0` (`0x03E4C2C0`) | as above | as above | u16 |

All five are aligned, Mode B only, one check segment each (the B-A9 segment is the whole 4-byte instruction), on
pages `0x03E08000`, `0x03777000` and `0x03E4C000`, inside the av-cam memrsv, and touch no address of the kit
blocks or of another mod. B-A6 is required in emulation: without it the APL lookup misses (`idx=-1`) and the strip
stage reads its tables at index -1. Evidence is [E] in QEMU only (`MOVIE_CODEC_HLE=1`, REC timer at 0:00, 4K-path
events logged after the STOP marker): it shows the APL/strip stages read these values in emulation, not that real
recording uses them.

Mode B still patches `enc_ch_size` (PA `0x039F4566` u16, `0x039F456C` u8): the immediates of `mov.w r3,#0xf00` /
`mov.w r3,#0x870` at `0x639F4564`/`0x639F456A`, executed at every OPEN (the height is needed for the encoder match,
r3-modeB-yc B-A4). The store goes through the `/dev/mem` **data** alias; the writer cannot maintain the av-cam core's
I-cache, so the new code may take effect late, partly or not at all until av-cam fetches those lines cold
(I-cache line evicted). The readback proves only the data side: the log marks this as
`code_units=3 icache=unverified` (the two `enc_ch_size` units plus `strip_w_imm`, B-A9, which has the same caveat),
and Mode B's encoder and strip sizes are **not** verified by `final_rb=ok`. The same applies to the restore and any
rollback of those three units. Code ranges are generated into `OG_AV_CODE` (`og_avcam_sites.h`).

No byte is typed by hand. `tools/research/opengate_7m3_plan.py` parses the kit's `m3og_design.h` as text,
re-reads every stock byte from the local 4.04 `av-cam.bin` / `libmpr.so`, and generates:
- `og_avcam_sites.h`: 653 store units (`pa, stock, target, width, sys, modes, class`; v20 651 + the two class-5
  CalcRC units), 45 per-page check segments (FNV-1a of the full stock block) and 3 av-cam code ranges (`OG_AV_CODE`:
  `enc_ch_size`, `fmt_4k_size`, `strip_w_imm`), plus the ORIL header, TV-system, guard, DFE-log and CalcRC
  (`OG_CLS_RCFIT`, `OG_RCFIT_PA`, `OG_RCFIT_STOCK`) constants and a table sha (`cd1750f25a41f2ec`; v20
  `a6c5c54b721a036b`).
- `og_libmpr_sites.h`: 4 kit blocks + 14 FULL25 rule sites (ThumbExpandImm / literal / METAMGR; `0x7BE746` hvcC
  skipped) and 12 FNV identity windows of the 4.04 `libmpr.so` (ELF header + every page that holds a site).
  `libmpr.so` is linked with `DT_TEXTREL`: `ld.so` adds the load base to `R_ARM_RELATIVE` words and a symbol value
  to `R_ARM_ABS32` words of the r-x mapping, so the live text is not the file. The header lists the 863 relocated
  words inside the windows (`OG_MPR_IDREL`); the mod reads a RELATIVE word as `live - base` and hashes an ABS32 word
  as 0. Step 0 on the body (first build, raw page hashes) logged `mpr=0744e000 id=bad`; that is the cause. No site
  overlaps a relocated word (the generator refuses one that does). On an identity failure the log adds
  ` mpr_id win=<i> off=<file offset> fnv=<live> want=<stock> b=<first 16 live bytes>`.

A3 is derived by rule and enabled only because the same rule, run with A1's parameters (624 rows, periods
707/696), reproduces kit test 24 byte for byte (a test checks this, and that A3 equals
`artifacts/opengate-v17/round3/r3-fe-timing/A3_823_plus148.csv` apart from the dropped `0x63E19CEC`).
The FE step value is the interpolated 6072; `floor()` would give 6071 (open question).

A3p uses the same rule (+244 rows, period 801; FE step 6236) and `lead_fix` sets the lead word of the 59.94 Hz
transfer list (`dfe_trs` +0x24) to period - 201 after checking stock 635 = 836 - 201 and that kit test 24 leaves it
stock. A2 is kit test 24 + `lead_fix`. The generator refuses to emit the header unless the changed bytes of A3p and of
A2 (both TV systems) hash to the digests of SYNTHESIS Appendix A (+ the added `0x63E19CEC` row) and Appendix B, the
32 key rows of SYNTHESIS 4.1/4.2 match, and every stock byte of every writer block equals `av-cam.bin` (boot-built
rows: zero in the file). With the CSVs present, tests compare both appendices row for row.

## Write route

- `/dev/mem` opened `O_RDWR`, **without `O_SYNC`** (cacheable WBWA alias, coherent for CPU consumers).
  `-DOG_DEVMEM_OSYNC=1` builds the Cine422-style `O_SYNC` variant; it refuses unless
  `/sys/module/mmap/parameters/debug` reads `0` (with mmap.debug set the `O_SYNC` route returns `-EINVAL` or hits
  a kernel BUG).
- One `mmap2(4096, RW, MAP_SHARED)` at a time, unmapped after each page batch. Only PAs inside the av-cam memrsv
  `0x02E68000..0x048C6000` are mapped. No `read()`/`pread()`/`pwrite()` on `/dev/mem`, no scans, no page-table walk.
- Before any write (all-or-nothing):
  1. ORIL header at PA `0x035C6000` (16 bytes) and the `+0xB8`/`+0xBC` words.
  2. TV system from the T14 hmax words (slot 28 = 525 and slot 27 = 1: 59.94; reversed: 50). Anything else refuses.
  3. Every check segment of the mode (blocks that cross a page are split per page) must be fully stock. If all are
     already at target the state is adopted (nothing written). A mix of stock and target segments, or any other
     byte, refuses.
  4. Every segment of every **other** mode for this TV system (`xsegs`) must be fully stock: a leftover of another
     mode (`chk pa=... not_stock_other_mode`, `xdirty>0`) refuses both a fresh apply and an adopt. This includes
     the five Mode B `qemu-r3` segments for A2, A3 and A3p. For modes other
     than B, the 18 libmpr sites must be stock as well (`st=refused_mpr_not_stock`).
- Stores: aligned `u32`/`u16` where alignment and width allow, byte stores otherwise; the descriptor
  `0x0433A378`/`0x0433A382` as two `u16` halves each. Guard and DFE log are byte ORs; the original byte is saved and
  OFF clears only the bits this mod set.
- After each page: barrier, readback of every unit of that page. On a mismatch, an mmap failure or a libmpr failure
  (Mode B), the units written so far are put back in reverse order.
- A final pass re-reads every unit through fresh mappings.
- Rollback and OFF (or a mode change) restore a unit only when it still holds the target; a unit that holds
  anything else changed after the write (firmware rebuilding the T14 rows, `TrsSgcStart`, the reglist loop, another
  writer) and is logged (`rollback skip pa=...` / `restore skip pa=...`) and left alone.
- **Held state.** While a rollback or restore is incomplete (a foreign unit, a mapping error, a libmpr site that
  could not be restored, a flag bit that could not be cleared), the mode stays recorded as held
  (`held=A2+incomplete`) and **nothing new is applied** (`restore=incomplete st=held_off nothing_applied`). Every later
  ON/OFF retries the restore. A battery pull reloads av-cam from flash and clears everything.
- Mode B counts as applied only while the mod also holds the libmpr gates: a failed libmpr step during an adopt
  (`st=adopt_mpr_failed`) is retried by the next ON (restore, then a fresh apply), never reported as `ok_unchanged`.
- Guard and DFE log: the byte is read, OR-ed and stored (one `ldrb`/`strb` pair, the shortest window possible
  without exclusives; `LDREXB`/`STREXB` are not used because exclusives across the two OSes on this alias are not
  shown to work), then re-read. If the other bits of the byte moved meanwhile the log says `+set+race` /
  `=cleared+race` (an av-cam update to those bits may have been lost). A flag whose clear failed with a mapping
  error stays recorded as set by this mod and is retried.

## Timing

Apply in **stills**, before entering movie 4K: the boot-built rows are read when the 4K drive is set up. After ON,
the log says `NEXT: toggle to stills, then to movie 4K`. **Turn the mod OFF (restore) in stills too**: on hardware,
turning A1 OFF in movie mode was followed by a camera restart; every restore logs
`note: restore only in stills, never in movie mode`. The mod cannot see the REC or movie state (no cheap in-process
source was found), so it does not refuse; the operator must follow the notes. A mode change (select another mode,
then OFF/ON) is a restore of the held mode followed by an apply, so it must also be done in stills. A later version
could look for a cheap av-cam movie/REC state byte and refuse restore and apply while it is set (fail-closed).

## Log

`/tmp_bt/mods/opengate_7m3.log`, for example (A2, NTSC, RC fit Auto; A3p logs `units=208 bytes=403 ... tbb=14->33`):

```
OG_ON rsn=1 mode=A2 guard=on dfelog=off pal=refuse rcfit=auto held=0 mpr=075ef000 id=ok sites=SSSSSSSSSSSSSSSSSS
 note: apply only in stills, never during movie REC (the mod cannot see the REC state)
 apply mode=A2 tbl=cd1750f25a41f2ec route=wb mmdbg=0 oril=ok tv=59.94 rcfit=auto
 chk segs=27 stock=27 target=0 other=0 xsegs=14 xdirty=0
 wr pg=03e0d000 n=65 rb=ok
 ...
 wr pg=035d6000 n=1 rb=ok
 guard=00+set final_rb=ok units=208 bytes=407 batches=16 tbb=14->0e maps=61 st=ok
 NEXT: toggle to stills, then to movie 4K (boot-built rows are read at 4K entry)
```

With `DFE log = Every start` the flag part adds `dfelog@243=00+set` (OFF: `dfelog@243=cleared`); with `Mode change`
it adds `dfelog=00+set` (OFF: `dfelog=cleared`). With the default `Off` no DFE-log byte appears.
A menu press: `OG_CFG rsn=2 selected=B ... held=A2 nothing_written (apply: toggle the mod OFF and ON)`.
Mode B adds `code_units=3 icache=unverified` after the final readback (B, NTSC: `chk segs=40 ... xsegs=1`,
`final_rb=ok units=241 bytes=521`).

Refusals end in `st=refused_*` with nothing written; failures in `rollback units=N rb=ok n=0 foreign=0` and
`st=write_err_rolled_back` / `st=failed_rolled_back`, or, when something could not be put back,
`st=write_err_rollback_incomplete` / `st=failed_rollback_incomplete` (mode held).

## Operator preconditions (from the kit's K2_TEST.md, not detected by the mod)

- `File Format: XAVC S 4K`, `Record Setting: 24p` (NTSC) or `25p` (PAL), full frame.
- `APS-C/Super 35mm: Off`, `Distortion Comp.: Off`.
- Battery out for ten seconds before each attempt. A frozen picture, a black screen, a recording error or a restart
  is a result.

## Known open points

- The cacheable route has never run on a camera. It is not coherent with DMA readers (verifier C1).
- The reglist second loop may override the reglist window (C3); `TrsSgcStart` may rewrite `1520/1524` (dfe VERIFY R1).
- Mode B: YC pin, I-cache of the `enc_ch_size` and `strip_w_imm` code (data-side readback only, see Modes), type-0x0E rows;
  `im.elf` forks, so it is not proven that the recorder sees the in-process `libmpr` pages.
- The descriptor halves are boot-built: if they are not yet `3840x2160` when a mode is applied, the other-mode check
  refuses every mode (not observed; boot builds them in StaticSetInfo).
- Adopted state leaves the flag bytes as found.

## Coexistence

- Mode B and Cine422 change the same encoder tables (`tests/test_opengate_v17_footprints.py`); they must be mutually
  exclusive. Modes A2/A3/A3p share no address with ModsTabLook, MenuTouchFull, Cine422, Arrivederci, FilmSims3D or
  RecipeLab. No other mod touches `libmpr.so`.

## Build and test

```bash
MOD_PY=~/.venv-a7m3/bin/python bash mods/opengate_7m3/build_macos.sh build/opengate-v21/mods/opengate_7m3
# tests build the host simulator themselves (default dir: <system temp>/opengate_7m3_hosttest, env OG_HOST_DIR)
OG_KIT_HEADER=<m3og_design.h> ~/.venv-a7m3/bin/python -m pytest tests/test_opengate_7m3_mod.py tests/test_opengate_7m3_plan.py -q
```

The host-simulator build carries the log tag ` og_test_build`; `tools/research/build_opengate_v17_pack.py`
refuses to package it.

To regenerate the headers (needs the kit header and the extracted 4.04 firmware):

```bash
python -m tools.research.opengate_7m3_plan --header <m3og_design.h> --fw-dev <.../0700_part_image/dev> \
    --json build/opengate-v21/opengate_7m3_plan.json --c-header mods/opengate_7m3/og_libmpr_sites.h \
    --avcam-header mods/opengate_7m3/og_avcam_sites.h
```
