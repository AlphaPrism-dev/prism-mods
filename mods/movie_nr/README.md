# Movie NR (`MovieNR.mod`): ILCE-6400 FW 2.00 public updater (`8.2.5.7`)

RAM-only SMOD v2 mod (ON/OFF plus two options) for the two YC noise-reduction blocks that Sony's
per-frame video sequence computes from one tuning **working copy** in av-cam RAM. It writes words
of that working copy and, while ON, one CamShadow pointer word, and nothing else. The package is
[`mods/ilce_6400_8257/MovieNR.mod`](../ilce_6400_8257/README.md); it targets only the public-updater
build `8.2.5.7` (`av-cam.bin` `90d515cf…`) and refuses any other build.

| Option | Values (default first) | Block |
| :--- | :--- | :--- |
| `Movie NR` | `Off` · `Stock` | block 1, `CAMNRMOV` (the earlier "Movie NR Off" behaviour) |
| `2nd NR block` | `Stock` · `Off` | block 2, `CAMNRSTL` |

With the defaults the mod does exactly what the earlier `Movie NR Off` package did. Options can be
changed while ON (`nr_cfg`); OFF restores every word the mod saved.

## What it changes

- The working copy: GOT slot VA `0x645A6B04` → VA `0x64338B70` (PA `0x04338B70`), filled at boot
  from Backup property `0x3002E` (12,544 B, `Backup.bin` offset `0x36448`).
- **Block 1** — `CAMNRMOV::job_YC_CalcParam` (`0x6397EB20`) calls `NR::CalcOnOff` (`0x6397CA18`); for
  `ApiIdx` 2, 4 and 7 it copies six on/off bytes from offset 0..5 (stock `01 01 01 01 01 00`).
  `Off` writes `0` to them (Sony's own `CamNrMov` mode-1 state).
- **Block 2** — `CAMNRSTL::job_YC_CalcParam` (`0x63977E7C`, `ApiIdx` 2, every frame, before
  `CAMNRMOV`) calls its on/off routine `0x63975820`. For `ApiIdx` 1/2 that routine produces twelve
  bytes: six copied from `+0xA60..+0xA65` (stock `01 01 01 01 01 00`; Sony's log text names
  `+0xA64` `pbxh_on` and `+0xA65` `pbxh_null`) and six gain gates comparing the query
  (`param+0x5E`) with halfword tables indexed by the bank (`param+0x5C`): `+0x1B00` and `+0x1B10`
  (`q < t`), `+0x1B20`, `+0x1B30`, `+0x1B40`, `+0x2FA0` (`q >= t`). `Off` writes `0` to the six
  switches, `0` to the two `q < t` tables and `0xFFFF` to the four `q >= t` tables (8 banks each), so
  all twelve outputs are `0` for every query up to 65,534: the state Sony's own `CamNrOnOff == 1` path writes (`0x63977F54`).
  The hardware "set" sequence (`0x639A2514` → `0x63975B98` → `SetNrOnOff` `0x63975A4C`) then
  publishes enables `00 00 00 00 01 00`, as for Sony's off state.
- ON saves every word it may write (2 + 26 words), per unit, then writes the state the options ask
  for. OFF writes the saved words back. A power cycle refills the working copy from Backup.
- The working copy is a CamShadow buffer (pointer slot `0x64542568`). CamShadow copies it back
  into Backup on `CamShadowWriteBackup` (adjust command `0x0404/0xE2`, bkid `0x3002E` or 0 = all)
  and on `CamShadowFinalize` (av-cam teardown). A save while a block is off would store it in
  Backup (shown in QEMU with the earlier package `a58fc104…`). So while ON the mod points that
  slot at the property's live copy in Backup RAM (NTSC `0x62EB6448`, PAL `0x62ECADD4`): a save copies
  Backup onto itself. Both blocks live in the same property, so the one redirect covers both.
  Sony's change callback then copies Backup into the working copy, so after such a save the
  blocks are back on until the mod is switched OFF and ON again.

## Safety

- Writes only the working copy (PA `0x04338B70..0x04338B77`, `+0xA60..+0xA67`, `+0x1B00..+0x1B4F`,
  `+0x2FA0..+0x2FAF`) and, while ON, the CamShadow slot PA `0x04542568`. It maps four pages of the
  Backup image (PA `0x02E80000`, `0x118484` B) read-only, to compare the working copy with the live
  copy, and never writes Backup, flash, `/setting` or any file except its log in `/tmp_bt`.
- ON refuses (`err=cs_tab`, `err=cs_pal`, `err=cs_sync`, nothing written) unless the slot holds
  the working copy, the id table holds `0x3002E` (NTSC) or `0x300D7` (PAL) for the flag at
  `0x6448FBB4`, and the working copy equals the Backup live copy byte for byte. OFF restores the
  words, then the slot, and leaves a slot it no longer owns (`cs_err=moved`).
- Ownership and retries: every ON and option change re-reads the slot; if it no longer holds the
  live copy, the saved words go back first and the ON is redone, or refused (`cs_lost`). OFF writes
  every saved word back, past a failed one, and gives the slot back only once all are back; what
  could not be restored stays pending, is retried by the next OFF or ON, and that OFF logs
  `st=fail err=restore` / `st=fail err=cs_restore`, never `st=ok`. An ON never re-saves words while
  a restore is pending.
- ORIL build header and GOT slot value; block-1 bytes 0..5 must be `0`/`1` (`err=preflight`);
  block 2 is switched off only if its six saved switch bytes are `0`/`1` (otherwise `stl=x`, block 2
  stays stock). Read-back of each write; rollback to the saved words on a write error.
- Log: `/tmp_bt/mods/movie_nr.log`, e.g.
  `NR_ON rsn=1 mov=o stl=o st=ok w=0000001a saved=01010101/01020001 now=00000000/01020000 a60=00000000/00000000 cs=62eb6448`
  (`mov`/`stl`: `o` off, `s` stock, `x` refused; `w` = words written; `cs` = the slot value read now).

## Build and test

```bash
bash mods/movie_nr/build_wsl.sh artifacts/tests/movie-nr
bash mods/movie_nr/build_wsl.sh artifacts/tests/movie-nr-mut -DNR_GOT_SLOT_PA=0x045A6B08u   # wrong-address mutant
bash mods/movie_nr/build_wsl.sh artifacts/tests/movie-nr-cs -DCS_PTR_NR_PA=0x0454256Cu    # wrong CamShadow slot
python -m unittest tests.test_movie_nr_mod -v
```

## Known limits

- The `ApiIdx` used while recording is measured only in the emulator (block 1: 7; block 2: 2).
  A real body that records with other indices is not affected (the mod does not fail).
- Which stage each switch controls is not decoded, except the `pbxh` pair named by Sony's log text.
  Luma versus chroma, spatial versus temporal, are not known for the twelve block-2 outputs, so
  there is no separate "chroma" or "luma" option, and no "low" setting. The chroma NR calculation
  (`YC: CalcCnr`, `0x63977750`) keeps running; its strengths are noise-model thresholds read from
  the same working copy (`+0xAF0` gain knots, banks around `+0x1F50`, `+0x1FA0`, `+0x2000`); their
  polarity is not measured.
- The block-2 tables are also read by a sibling routine near `0x63979940` (not in the movie path in
  QEMU) and by the still path for `ApiIdx` 1/2; while ON and `Off`, those reads see the off state too.
  A query of exactly `0xFFFF`, or a bank index above 7, would leave a `q >= t` gate on (never
  observed: banks 0/1, queries far below).
- What starts av-cam's teardown (task 8, `CamShadowFinalize`) on a real body is not identified;
  in QEMU it never ran. The redirect makes that save harmless either way.
- The emulator's ISP does not apply NR to the picture: QEMU shows the computed switches and the
  hardware parameter buffers, not the image. Not tested on a camera.

Details: [external receipt](../../docs/evidence/external-movie-nr-retail-200/README.md) (block 1, CamShadow, block 2, persistence checks).
