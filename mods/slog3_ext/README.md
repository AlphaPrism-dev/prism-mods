# S-Log3 Ext (`SLog3Ext.mod`): ILCE-6400 FW 2.00 public updater (`8.2.5.7`)

RAM-only SMOD v2 mod (plain ON/OFF) that continues Sony's S-Log3 tone curve above the point
where Sony's record stops rising. It writes eight words of EC record 31 in av-cam RAM and nothing
else. Package: [`mods/ilce_6400_8257/SLog3Ext.mod`](../ilce_6400_8257/README.md); it targets only the
public-updater build `8.2.5.7` (`av-cam.bin` `90d515cf…`) and refuses any other build.

**It only helps if the sensor/ISP delivers data above the stock clip point. Only real footage can
show that.** If the EC input never goes above 4096, the mod changes nothing visible.

## What it changes

- EC record 31 (VA `0x63E3C9D8`, 105 words: 96 × 10-bit code `<< 6` at 96 knots of a 13-bit linear
  input, then 9 knot-spacing exponents `3,3,4,4,3,3,3,4,3`) is the Movie S-Log3 curve: only slot 63
  of the curve table `0x64564EC8` points to it; in QEMU with Picture Profile PP8 the EC work record
  selects it (`+0x639 = 31`, `+0x636 = 1`) and five runtime copies of the curve, including the
  hardware staging buffer `0x6440AF64`, are built from it (with the mod ON, all five carried the new
  codes once PP8 was selected). Upstream E0505 saw EC rebuild the Movie gamma buffer from record 31
  every frame on a camera.
- Stock codes rise to `803` at input `4096` (4.94 stops over 18 % grey, B) and stay `803` for the
  last eight knots (`4608 … 8191`). ON writes the published S-Log3 curve (Sony's formula, fitted to
  Sony's own knots 40..87: rms 0.27 code, max 0.50) for those eight knots, anchored at `803`:
  `816 828 839 849 858 867 874 882`. Every knot at or below `4096` is unchanged.
- 8-bit view (quantiser `round(v/4)` assumed, C): the top stop of input goes from 1 code to 21
  (`201 → 221` at the top; ≈201 is that assumed quantiser's output, not a measured level); 168 → 188
  distinct codes; shadows and mid-tones identical.
- Sony's three-stage EC evaluator (`0x63BA88B8`) that runs every frame on the same work record gives
  the same result for every input 0..1023 with the live configuration (wide flag `0x64490B5A = 0`):
  its first stage clips the linear value at 4095, below the changed knots. This is a safety property
  (exposure control is not disturbed at the live flag value), not a statement about the picture.

## Persistence

The record lives in the av-cam image that LIRO loads from flash at every boot; it is not in the
Backup RAM image and not a CamShadow buffer (QEMU: no copy of the curve in Backup RAM, PP off or
PP8). A power cycle restores it (upstream E0505 saw a RAM change of record 31 return to stock after
a restart, while a changed colour matrix, which is Backup data, survived).

## Safety

- ON: ORIL build header; slot 63 must hold the record address; FNV-1a of words 0..87 and 96..104 must
  equal the retail record (`0x0F64E280`); words 88..95 must be all stock (then written) or all ours
  (no-op). OFF writes stock back only if each of the eight is still stock or ours (this also undoes a
  partial application). Anything else: `err=…`, nothing written. Read-back of each write; on a write
  error every top word is written back to stock and read back: `st=write_err rb=stock` only when all
  eight read back stock, else `st=write_err rb=fail` (the record is left mixed: ON refuses it, OFF
  retries it).
- Maps three pages (ORIL header and slot read-only, the record page read-write). Never writes Backup,
  flash, `/setting` or any file except its log `/tmp_bt/mods/slog3_ext.log`, e.g.
  `SL3X_ON rsn=1 top=0000c8c0 st=ok w=00000008 now=0000dc80`.

## Build and test

```bash
bash mods/slog3_ext/build_wsl.sh artifacts/tests/slog3-ext
bash mods/slog3_ext/build_wsl.sh artifacts/tests/slog3-ext-mut -DREC31_VA=0x63E3C9DCu   # wrong-address mutant
python -m unittest tests.test_slog3_ext_mod -v
```

## Known limits

- Whether the EC input of a real body ever exceeds 4096 (half the 13-bit range) is not known. If the
  colour channels clip at different levels above it, the extra stop can show coloured highlights.
- The 8-bit quantiser after the gamma and the exact S-Log3 code scale at the encoder are assumed.
- If a mode sets the EC wide flag (`0x64490B5A = 1`), Sony's evaluator gives different results for
  inputs above 803 with the extension (71 of 1024 inputs); in QEMU the flag was 0 with PP off and PP8.
- Upstream E0505 notes that a data cache could delay the change until eviction; QEMU rebuilt all
  five copies at once. Not tested on a camera.

Details: [external receipt](../../docs/evidence/external-slog3-ext-retail-200/README.md).
