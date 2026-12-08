# Picture Profile Unlock (`PictureProfileUnlock.mod`) — ILCE-6100 FW 1.00

RAM-only `SMOD v2` mod (plain ON/OFF) that unlocks **Picture Profile** on the Sony `ILCE-6100` (FW `1.00`) without modifying `/usr/lib/CautionConfig.so` on flash or sacrificing *Soft Skin Effect*.

## How it works

1. On `ILCE-6100`, `CautionConfig.so`, `viewUnified2.so`, `Backup.bin`, and `av-cam.bin` already carry the full Picture Profile UI and ISP pipeline ([E9101](../../docs/evidence/9101-a6100-picture-profile-gate.md)), gated at runtime by `CmnForUseMultipleViewStatus::setPictureProfileValidInfo(bool)` (`viewUnified2.so +0x413940`).
2. `pp_on` verifies the GOT literals at `+0x10` / `+0x14` (`0x00531d60` / `0x00003e30`), resolves the live `s_pictureProfileValidInfo` byte in `viewUnified2.so`'s `.bss`, saves its original value, and sets it to `1`.
3. `pp_hook` intercepts any subsequent calls to `setPictureProfileValidInfo(bool)` while ON, recording the caller's argument and keeping the flag `1`.
4. `pp_off` (or a battery pull) restores the original flag byte.

## Build and test

```bash
bash mods/pp_unlock/build_wsl.sh artifacts/tests/pp-unlock --target a6100
python3 -m unittest mods/pp_unlock/test_mod_v2_unicorn.py -v
```
