# Porting `OpenGate v3` to Other Sony BIONZ X (`CXD90045`) Bodies

This guide provides the exact 4-step recipe to port **`OpenGate v3`** (`5.1K OpenGate` 4K + `tkhd` 3:2 DAR + optional `1080p M10`) to **`ILCE-7M3` (a7 III)**, **`ILCE-7C` (a7C)**, and **`ZV-E10`**.

Full architectural proofs, Unicorn harnesses, and disassembly specs live in **`AlphaPrism-dev/prism-research`**:
- [`docs/avcam-map/og-4k-camcore-3to2-spec.md`](https://github.com/AlphaPrism-dev/prism-research/blob/main/docs/avcam-map/og-4k-camcore-3to2-spec.md) — 1-site post-`RSZ6K` `SyncRCCalc` 3:2 horizontal crop (`RC0_H`/`RC1_H`, `0.000000 px` L/R seam).
- [`docs/avcam-map/og-4k-mode15-and-rsz-audit.md`](https://github.com/AlphaPrism-dev/prism-research/blob/main/docs/avcam-map/og-4k-mode15-and-rsz-audit.md) — Proof of why `fe_rec` / `RSZ6K` (`in_w`) **must remain 100% stock** (`S-Ele Refresh` invariant).
- [`src/a6400/avcam/og_patch_specs.py`](https://github.com/AlphaPrism-dev/prism-research/blob/main/src/a6400/avcam/og_patch_specs.py) & [`tests/test_opengate_v3.py`](https://github.com/AlphaPrism-dev/prism-research/blob/main/tests/test_opengate_v3.py) — Fail-closed table codegen & Cortex-A5 Unicorn verification harness.

---

## The 4-Step Porting Recipe (4K `5.1K OpenGate` + `tkhd` 3:2 DAR)

Because **Path A** keeps `DMM`, `VPI`, `ZIMA DVENC`, `rec_fmt_tbl`, `fe_rec`, and `RSZ6K` 100% stock, porting 4K `3:2` Open Gate to another BIONZ X body only requires **2 patch addresses** plus header pins:

### Step 1 — Pin `ORIL` Header (`av-cam.bin`)
Read the `ORIL` header of the target body's `av-cam.bin`:
- `AVCAM_PHYS_BASE` (typically `0x035C6000u` on `CXD90045`; verify on target)
- `ORIL_DATA_VA_EXP` (offset `0xB8`)
- `ORIL_DATA_SZ_EXP` (offset `0xBC`)

### Step 2 — Locate the 1-Site 4K `SyncRCCalc` `tbb[0]` Patch (`U16`)
In `av-cam.bin`, search `.text` for the Thumb-2 `SyncRCCalc` aspect jump table:
```text
cmp r3, #6; bhi ...; tbb [pc, r3]
Hex signature: df e8 03 f0 12 16 0c 1c 23 2b 34 00
```
- The byte immediately following `df e8 03 f0` is `tbb[0]` (`0x12`, `16:9` case).
- Patch the `U16` halfword `(tbb[1] << 8) | tbb[0]` from **`0x1612` -> `0x160C`** (redirecting case `0` [`16:9`] to case `2` [`3:2`]).
- **Critical rules:**
  - Touch **`0` bytes** in `fe_rec_0a` / `fe_rec_19` (`Stage 1/2/3` and `RSZ6K`). Shrinking `in_w` below stock causes `Lost CAMOUT_V` -> `S-Ele Refresh` (`5`-frame stutter).
  - If you also port `OG_GRP_HD_SYNCRCCALC` (`1080p M10` bypass), `compute_want_mask()` **must** mask `OG_GRP_HD_SYNCRCCALC` OFF whenever `OG_GRP_4K_5K1` is active (already implemented in `opengate_v3.c`).

### Step 3 — Locate the `libmpr.so` `tkhd` Serializer Hook (1 Site)
In the target body's `libmpr.so`, search `.text` for the `tkhd` v0 payload serializer prologue:
```text
2d e9 f0 4f b7 b0 04 af 4f f0 00 08
```
- Set `LIBMPR_REF_BASE` and `--hook "<HOOK_VA>:2de9f04fb7b004af4ff00008:tkhd_ser_tramp"` in `build_v2_wsl.sh` alongside the body's `--reloc-layout` file (`reference_layout_<body_id>.txt`).
- The hook rewrites `3840x2160 -> 3840x2560` (and `1920x1080 -> 1920x1280` for HD) in-place and restores `desc+0x60` immediately after `orig()`.

### Step 4 — Generate Header, Build, & Verify in Unicorn First
1. Add a target entry in `src/a6400/avcam/og_patch_specs.py` (fail-closed stock-byte check against pinned `av-cam.bin` + `libmpr.so`) and export `generated_tables_<target>.h`.
2. Build with `build_v2_wsl.sh` and verify `reloc_words == 1` (`ml_ret_tkhd_ser`), `0` forbidden relocs, and `0` `__aeabi_*` calls.
3. Run `tests/test_opengate_v3.py` in Cortex-A5 Unicorn to verify `ORIL` rejection, single-site mismatch fail-closed abort, byte-identical `OFF` restore, and live `tkhd` `3840x2560` output before testing on hardware.

---

## Per-Body Notes

| Body | Firmware / Sensor | 4K `5.1K OpenGate` Difficulty | HD `1080p M10` Notes | Existing Port Assets in `prism-mods` |
| :--- | :--- | :--- | :--- | :--- |
| **`ZV-E10`** | `2.02` (`8.2.7.6`) / **APS-C `IMX284`** | **Easiest (same sensor family as `ILCE-6400`)** — 1-site `SyncRCCalc` + 1-site `tkhd` hook | Same `IMX284` Mode 10 architecture; port `GetInfo_MainLsi` drive-key `0x44` + `S-Ele` guard + `rt_t14` timing | [`mods/zv_e10_202/`](../zv_e10_202/README.md) |
| **`ILCE-7M3` (a7 III)** | `4.04` (`av-cam.bin e1b0f84e...`) / **FF `IMX410`** | **Fastest first PR** — 1-site `SyncRCCalc` + 1-site `tkhd` hook (`0` `fe_rec` edits) | Different full-frame `IMX410` drive-key & timing tables (`Cine422` already supports `--target ilce_7m3` for 4K 4:2:2!) | [`mods/ilce_7m3/`](../ilce_7m3/README.md), [`mods/cine422/`](../cine422/README.md) |
| **`ILCE-7C` (a7C)** | `2.03` / **FF `IMX410`** | **Fastest first PR** — 1-site `SyncRCCalc` + 1-site `tkhd` hook (`0` `fe_rec` edits) | Same `IMX410` sensor family as `ILCE-7M3`; start with 4K `5.1K OpenGate` (`HD Gate = OFF`) first | [`mods/ilce_7c_203/`](../ilce_7c_203/) |
