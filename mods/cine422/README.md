# Cine422 (`Cine422.mod`): ILCE-6400 FW 2.00 camera build (`dd8f8d0c...`)

RAM-only `SMOD v2` mod with an `SMNU` submenu (`MENU -> Mods -> Cine422 >`) combining verified clean 4K modes (`4K 10b 420` High 10 and `4K 8b 422` High 4:2:2), 6K-oversampled 1080p 10-bit 4:2:2 (`C0067`), 4K/HD Bitrate Boost + GOP, DCV Soft 50% debayering, and Movie NR Off.

## Menu (`MENU -> Mods -> Cine422 >`)

| Option | Values (default first) | Effect |
| :--- | :--- | :--- |
| `Video Mode` | `4K 10b 422 I` / `4K 10b 420` / `4K 8b 422` / `6K-1080 10b` / `Stock 420` | `4K 10b 422 I`: High 4:2:2 L5.1 10-bit 4:2:2 with `PredMode=0` (All-Intra `M=1, N=1`) and `EbcMode=(6,6)` (clean up to `200 Mbps`). `4K 10b 420`: High 10 L5.1 4:2:0 10-bit with `PredMode=1` and `EbcMode=(4,6)` (clean up to `240 Mbps`). `4K 8b 422`: High 4:2:2 L5.1 4:2:2 8-bit with `PredMode=1` and `EbcMode=(5,7)` (capped at `100M`). `6K-1080 10b`: bypasses `APL0` into `0x2d9` (`InputFormat = 4`) for 6K-oversampled 1080p 10-bit 4:2:2 (`C0067` path). In modes 0..3, HD 50M rows 10..14 are upgraded to 1080p 10-bit 4:2:2 @ 100M. |
| `4K Bitrate` | `200 Mbps` (default) / `Stock 100M` / `150 Mbps` / `240 Mbps` | Target / Peak / CPB tiers on 4K 100M rows `0, 1, 4` (`4K 10b 422 I` is clamped to `<= 200 Mbps`; `4K 8b 422` is clamped to `100M`; `4K 10b 420` supports up to `240 Mbps`). |
| `GOP` | `Short no-B` / `Short` / `Stock` | `Short no-B` (default): `M = 1` (IPPP), `N = 6` (24-30p) / `12` (50p) / `15` (59.94p); `Short`: same `N` with `M = 3`. |
| `Debayer` | `Soft 50%` / `Stock` | Scales `/usr/sabin/dcv_psf_table_movie*.bin` deconvolution kernels by `1/2` via tmpfs bind-mounts (leaves non-matching files untouched). |
| `Movie NR` | `Off` / `Stock` | Disables `CAMNRMOV` block 1 with the `CamShadow` Backup-redirect guard (writes nothing to Backup or flash). |

## Safety & Build

- Target-locked to camera `av-cam.bin` (`dd8f8d0c...`, `ORIL_DATA_VA = 0x644F1000`, `ORIL_DATA_SZ = 0x000D0798`).
- Preflights all 4K/HD encoder rows, `create_ch` tables, and `6K-1080` sites against stock-or-patched before writing; verifies readback; rolls back on write error; `OFF` restores every byte to stock.
- Log: `/tmp_bt/mods/cine422.log`.

```bash
wsl.exe --exec bash mods/cine422/build_wsl.sh artifacts/tests/cine422-build
# Retail ILCE-6400 8.2.5.7 (90d515cf...):
wsl.exe --exec bash mods/cine422/build_wsl.sh artifacts/tests/cine422-8257 -DTARGET_ILCE6400_8257=1
# macOS (LLVM 22):
bash mods/cine422/build_macos.sh artifacts/tests/cine422-8257 -DTARGET_ILCE6400_8257=1
```
