# ISO AUTO Min. SS (`IsoMinSS.mod`) — Sony ZV-E10 (FW 2.02 / 2.03)

Enables **ISO AUTO Minimum Shutter Speed** (`1/250s` floor) on the Sony ZV-E10.

## Background

ZV-E10's `av-cam.bin` (`30110_05.2025031501`) retains `CheckSetIsoAutoMinShutSpeed` (`0x4104`, writer `0x63c1bb60`, AE consumer `0x63bd3fdc`), even though the setting is hidden from the stock ZV-E10 menu:

| Field | `av-cam.bin` VA | Physical Addr | Type | Meaning |
| --- | --- | --- | --- | --- |
| `mode` | `0x6448e734` | `0x0448e734` | `u32` | `0` = Manual (`numer/denom`), `1..5` = Auto |
| `denom` | `0x6448e738` | `0x0448e738` | `u32` | Shutter denominator (`250` for `1/250s`) |
| `numer` | `0x6448e73c` | `0x0448e73c` | `u16` | Shutter numerator (`1`) |

When `mode == 0`, `0x63bd3fdc` computes the APEX `Tv` limit (`0x1800` for `1/250s`), which `A` / `P` AE consumers read from `[ae + 0x50a]` to clamp shutter speed before raising ISO.

## Build & Test

```bash
bash mods/iso_min_ss/build_v2_wsl.sh /tmp/iso_min_ss
python3 mods/iso_min_ss/test_mod_v2_unicorn.py /tmp/iso_min_ss
```
