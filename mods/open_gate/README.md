# Open Gate 3:2 Recording (`OpenGate32.mod` & `OpenGateSensor.mod`)

Relocatable **`SMOD v2`** runtime mods with a **`Mod Loader v2` nested submenu (`SMNU`)** enabling configurable **4K & HD 3:2 Open Gate** Movie recording on Sony **`ILCE-6400` (`2.00` captured layout)**, **`ILCE-6400A` (`1.01`)** and **`ILCE-6100` (`1.00`, one hardware run: the default 4K canvas does not record, see below; no binary committed: build it with `--target ilce_6100`)** across **three selectable `Sensor Gate` tiers**:

1. **`5.1K True 4K` *(default — genuine >4K unbinned oversampling, `FE` kept within the `E0721–E0728` `Lost CAMOUT_V` bound)*:**
   - **`XAVC S 4K 24p/25p`:** Keeps Sony's native unbinned `1:1` 11-bit 2H **`IMX284` Mode 16/17 (`0x1F` / `0x89`, `6000 × 3376`)** and keeps `FE[6]`/`FE[9]` **100% stock (`FE max = 3445 <= 3445`, within the `E0721–E0728` `Lost CAMOUT_V` ceiling)** while unlocking `ExlHelper` `3:2` (`output_aspect = 0`, invoking `0x6376E17C` / `0x63CE2232`). Extracts the centered **`5064 × 3376` (`17.09 MP` = `5.06K × 3.38K`, `1.185×` Super-35 4-perf gate)** 3:2 region and **supersamples `1.563×`** into razor-sharp **`3240 × 2160` (`3:2` 4K)** (identical oversampling density to Sony's `6K → 3.84K` 4K!).
   - **`XAVC S 4K 30p`:** Keeps unbinned **`IMX284` Mode 15 (`0x13`, `4896 × 2760`)** → extracts **`4140 × 2760` (`11.43 MP` = `4.14K × 2.76K`)** and **supersamples `1.278×`** into true **`3240 × 2160` (`3:2` 4K)**.
   - **`XAVC S HD`:** Sensor mode stock by default. The `ExlHelper` `3:2` crop patch is not limited by `Movie Scope`: while the mod is ON it applies to every movie mode, HD included (on one `ILCE-6100`, 1080p 59.94 with the mod ON matched OFF; other HD rates not checked). Only when `Movie Scope` includes HD (experimental): routes HD to full-width `IMX284` Mode 10 (`0x44`, `1996 × 1332` `1.00×` FOV) → **`1620 × 1080` (`3:2` HD)**.
2. **`6K Reg01 Full` *(experimental uncropped `6000 × 4000` `24 MP` `6K → 4K` probe)*:**
   - Diffing all 13 `IMX284` `reglist` columns (`0x6454C484` / `0x64550F4C`) revealed that every `16:9` / windowed video column (`col 6, 7, 9, 10, 11`) sets **`reg 0x0001 = 0x41`** (`bit 0 = 1`), whereas every full-gate `3:2` continuous column (`col 3, 4, 12`) sets **`reg 0x0001 = 0x40`** (`bit 0 = 0`) — a bit left untouched at `0x41` in all 16 `E0721–E0728` runs.
   - Flips `col 11` `reg 0x0001` (`0x41 -> 0x40`) + `Y_START = 30, Y_SIZE = 4020` + all `66 × 2` `FE[6]`/`FE[9]` vertical offsets (`+624` → `4016` active) + `size_rows[16,17]`/`rt_t14[16,17]` `V_ACTIVE = 4000` + `6` `rcv_desc` halfwords (`+624`) + lockstep `24p` `(731, 2052)` / `25p` `(701, 2052)` timings. Sony's `S-Ele` recovery restart (the deliberate fault at `0x603F`) is **left stock**: if the `IMX284` rejects `(0x0C, 0x40)`, the camera reboots instead of running on in a bad state. Earlier builds replaced it with a NOP; that was removed because it hid the failure rather than preventing it.
3. **`Full-FOV 2K` *(100% uncropped `23.5 × 15.6 mm` `1.00×` FOV at `24p`/`25p`/`30p`)*:**
   - Routes both 4K & HD (`Movie Scope`) to Sony's continuous full-gate 3:2 **`IMX284` Mode 10 (`drive_key = 0x44`, `1996 × 1332` @ 12-bit ADC, unity-gain `0.00 dB` `3×3` capacitive averaging / subsampled Bayer readout per [E0680](../../docs/evidence/0680-photonbin-6mp-and-mlv2-nested-submenus.md), stock single-stripe `FE[4]`)**, upscaling to `3240 × 2160` or downsampling to `1620 × 1080` with zero crop even at `30p`.

See **[E0741](../../docs/evidence/0741-open-gate-32-mode10-smod-v2.md)** for full disassembly proofs, Unicorn verification across both targets, and live `sony-a6400` QEMU (`11.1.3`) menu/submenu/memory-readback receipts.

---

## Submenu Options (`MENU` → `Mods` → `Open Gate 3:2 >`)

`OpenGate32.mod` uses `SMOD_V2_FLAG_SUBMENU` (`SMNU`, all 6 rows on a single `1/1` page). Editing any option while `Mod Status = ON` reconfigures RAM live via `og_cfg(2)`:

| Option | Choices | Behavior |
| :--- | :--- | :--- |
| **Sensor Gate** | `5.1K True 4K` *(default)* \| `6K Reg01 Full` \| `Full-FOV 2K` | Selects **`5064×3376` (`5.1K`) / `4140×2760` (`4.1K`)** unbinned oversampled 4K (`FE <= 3445`), experimental uncropped **`6000×4000` (`6K`)** (`reg 0x0001 = 0x40`; a failing 6K setting reboots the camera), or uncropped **`1996×1332` (`1.00×` FOV)** Mode 10. |
| **Canvas Format** | `Native 3:2 4K` *(default)* \| `Native 3:2 HD` \| `Native 3:2 Both` \| `Anamorphic` | `Native 3:2 4K` encodes square-pixel `3240×2160` (`DMM` `idx 6` `3264` stride + `VPI` + `ZIMA DVENC` + `libmpr.so` `MprLibCore::EncOpen` `.text` & `.rodata`); `Native 3:2 HD` encodes `1620×1080`; `Native 3:2 Both` sets both; `Anamorphic` keeps `3840×2160` / `1920×1080` (`1.33×` horizontal squeeze). |
| **M10 Timing** | `24p (23.98fps)` *(default)* \| `30p (29.97fps)` \| `Stock Auto` | Sets Mode 10 (`0x44`) frame timing (`660×2275` = `23.976` fps NTSC / `600×2400` = `25.000` fps PAL, `660×1820` = `29.970` fps, or stock). |
| **Movie Scope** | `4K + HD (exp)` \| `4K Only` *(default)* \| `HD Only (exp)` | Controls whether 4K XAVC S, HD XAVC S, or both Movie paths apply sensor routing (only the sensor routing: the `ExlHelper` `3:2` crop applies to every movie mode while the mod is ON). **HD routing is experimental and off by default:** the HD instruction it rewrites is the catch-all fallback of each movie selector, so it can change HD frame rates beyond 24p/25p/30p (static; which ones reach it was not traced, [E9106](../../docs/evidence/9106-a6100-open-gate-hd-catch-all-identity-and-profile.md)). On hardware, HD routed to Mode 10 gave wrong colours at 1080p 59.94 (ILCE-6100) and a torn live view, then the camera became unreachable at record start, apparently rebooting (ILCE-6400, [E0813](../../docs/evidence/0813-a6400-camera-lab-opengate-hd-m10-and-tkhd-writers.md)). |

`OpenGateSensor.mod` (`Open Gate Sensor`) exposes the same 3-tier **`Sensor Gate`**, **`M10 Timing`**, and **`Movie Scope`** submenu options while keeping `DMM`, `VPI`, `ZIMA DVENC`, and `libmpr.so` 100% stock (`3840×2160` / `1920×1080` `1.33×` anamorphic squeeze).

---

## Shipped Binaries

| Target | File | Size (B) | SHA-256 |
| :--- | :--- | ---: | :--- |
| `ILCE-6400` (`2.00` captured) | `mods/open_gate/OpenGate32.mod` | `9,780` | `578d2e6325f3104e14d95de58b46b0b42ed9cf28239de8fcfee3a978f1f00464` |
| `ILCE-6400` (`2.00` captured) | `mods/open_gate/OpenGateSensor.mod` | `6,656` | `eaab7fe5a15c8bd768d59b8fb9e799ffae5e1974bf00782a06f2216b60d31368` |
| `ILCE-6400A` (`1.01`) | `mods/ilce_6400a/OpenGate32.mod` | `9,780` | `a240da6eae47d998c3c3dd897a1db667e50d9e6ef58656980abed8e98b5cd894` |
| `ILCE-6400A` (`1.01`) | `mods/ilce_6400a/OpenGateSensor.mod` | `6,656` | `3b2155035b42ebe0df1b32efac9dc8ed8adf63928ae8f3b06557684215bbc4a6` |
| `ILCE-6400` (`2.00` retail, `8.2.5.7`) | `mods/ilce_6400_8257/OpenGate32.mod` | `9,772` | `94ef719833cf21e34e38ffc9898ef33055aa234fa586cd703f1408d938f151a9` |
| `ILCE-6400` (`2.00` retail, `8.2.5.7`) | `mods/ilce_6400_8257/OpenGateSensor.mod` | `6,656` | `faafa6d4f8808a9268a8559575048f851023dd0c2be1b1e970f15fcd96d1d068` |

> **Relocation note:** `OpenGate32.mod` and `OpenGateSensor.mod` intentionally omit `SMOD_V2_FLAG_RELOC` (`RLC1`), because `LIRO` physical addresses (`PA 0x0420xxxx..0x0457xxxx`) numerically overlap user-space library ranges in `im.elf` `/proc/self/maps`. `OpenGate32.mod` resolves `libmpr.so`'s live user-space ASLR base directly from `/proc/self/maps` at runtime.

---

## Build & Verify

```powershell
# Rebuild the targets in WSL (requires zero non-PIE relocations and zero libc helpers)
wsl.exe --exec bash mods/open_gate/build_wsl.sh artifacts/tests/og32-v2-a6400 --target ilce_6400
wsl.exe --exec bash mods/open_gate/build_wsl.sh artifacts/tests/og32-v2-a6400a --target ilce_6400a
wsl.exe --exec bash mods/open_gate/build_wsl.sh artifacts/tests/og32-v2-a6400-8257 --target ilce_6400_8257

# Run synthetic guard/matrix + real-firmware (av-cam.bin + libmpr.so) Unicorn test suite
.\venv\Scripts\python.exe mods/open_gate/test_mod_v2_unicorn.py artifacts/tests/og32-v2-a6400 artifacts/tests/og32-v2-a6400a artifacts/tests/og32-v2-a6400-8257

# Real-firmware Unicorn test for the public-updater build 8.2.5.7. It skips unless the retail images are
# unpacked at firmware/extracted_a6400/firmware.tar_unpacked/0700_part_image/dev/nflasha3_unpacked/av-cam.bin
# and .../dev/nflasha15_unpacked/lib/libmpr.so; expected result: 1 test, OK
.\venv\Scripts\python.exe -m unittest -v tests.test_open_gate_32_mod.TestOpenGateRealFirmwareUnicorn.test_real_ilce_6400_retail_200_firmware_e2e

# Verify an on-camera recorded MP4 clip after supervised physical testing
.\venv\Scripts\python.exe -m tools.research.verify_open_gate --before before_card.json --after C0001.MP4 --size 3240 2160
```

---

## Safety & Verification Boundary

- **RAM-only, fail-closed, two-phase commit:** Both mods verify the `ORIL` `av-cam.bin` build header at `PA 0x035C6000` (`+0xB8/+0xBC`; the `ILCE-6100` build also `+0x48/+0xC0/+0xC4`, because `ILCE-6100` `1.00` and `ILCE-6400` `2.00` captured share the first two, and `/version.txt` = `38115_…`) and check every target word/halfword against `orig` or `patch` before writing a single byte. Turning `Mod Status` `OFF` (or restarting the camera) restores 100% of `av-cam.bin` and `libmpr.so` to stock.
- **Current verification scope:** Verified statically, in Cortex-A5 Thumb-2 Unicorn against real `ILCE-6400` (`2.00` captured) and `ILCE-6400A` (`1.01`) `av-cam.bin` + `libmpr.so`, and end-to-end in full-system `sony-a6400` QEMU (`11.1.3`) across all 3 `Sensor Gate` tiers. Physical on-camera MP4 clip recording (recommended order: `5.1K True 4K` -> `Full-FOV 2K` -> `6K Reg01 Full`) awaits supervised user-authorized hardware testing; a setting the sensor rejects reboots the camera (Sony's `S-Ele` restart is left stock).
- **HD routing (`Movie Scope` with HD) is experimental:** the HD selector sites are catch-all fallbacks, so any HD frame rate that reaches them is rerouted; which ones do was not traced (static: `ILCE-6100` `1.00` `0x03909ED0` / `0x0390A002` / `0x03D4DB2E`, `ILCE-6400` `2.00` `30p` `0x03D4DAC8`; an earlier session matched stock `59.94p` (`C495`, Mode 11) to the `30p` fallback's key, not re-derived). Physical results so far are failures (see the `Movie Scope` row).
- **`ILCE-6100` (`1.00`):** run in Unicorn against `av-cam.bin` `58b2118d…` (and `libmpr.so` `2a6ed00d…`) and once on hardware, RAM-only (E9106 section 8): the body check passed and every write applied, but with the default `5.1K` + `Native 3:2 4K` canvas the camera **stops a 4K 24p recording within a second and saves no file** (no crash). `Anamorphic` canvas (stock `3840 × 2160` encoder) and OFF recorded; 1080p 59.94 with the mod ON matched OFF. The 3240x2160 canvas is the likely cause, not yet traced. 6K, Full-FOV and HD routing are untested on hardware. No `ILCE-6100` binary is committed, so the Mod Manager lists it as unavailable.

---

## Attribution

- **Upstream foundations by ArcaneLantern:** The `6K Reg01 Full` tier's squeezed 3:2 RAM technique (`reglist` Y-window shift, vertical FE record scaling, lockstep `(h, v)` timing scaling, and `S-Ele Refresh` root cause) builds on [`ArcaneLantern/a7iii-open-gate-test`](https://github.com/ArcaneLantern/a7iii-open-gate-test) (commit `1644dac1c30a037f76064b410a96712edda7ed1b`, `og_m3_v2` / `m3og_v3`). The container-dimension concept (`L4-mp4size` in ArcaneLantern's A7 IV kit, also used in `zve1-open-gate-test`) and guarded test-kit pattern (`predictions.json`, `SimDriver.unexpected`, 3-way verdicts) also originate from ArcaneLantern (see [docs/TESTING_STANDARD.md](../../docs/TESTING_STANDARD.md) and [docs/RELATED_REPOSITORIES.md](../../docs/RELATED_REPOSITORIES.md)).
- **Original `CXD90045` / `IMX284` work in this repository:** `5.1K True 4K` (`5064x3376` / `4140x2760` with `FE <= 3445`), the `reg 0x0001 = 0x41 -> 0x40` full-gate unlock, `Mode 10` (`0x44`, `1996x1332`) full-FOV routing, `SMOD v2` / `SMNU` nested-submenu implementation, `DMM`/`VPI`/`ZIMA DVENC`/`libmpr.so` (`MprLibCore::EncOpen`) synchronization, and all `ILCE-6400` / `ILCE-6400A` firmware mappings and Unicorn/QEMU verifications are independent work in this repository.
