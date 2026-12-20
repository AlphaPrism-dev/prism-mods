# LiveView Desqueeze 7M3 (`LiveViewDesqueeze.mod`): ILCE-7M3 FW 4.04, experimental

> **Target:** ILCE-7M3 (a7 III) FW 4.04, device profile [`devices: src/a6400/targets/bodies/ilce_7m3.py`](https://github.com/AlphaPrism-dev/devices/blob/main/src/a6400/targets/bodies/ilce_7m3.py)
> (`firmware_version="4.04"`, updater model `0x71030014`, E0482).
> **Build, generator and tests live in [`AlphaPrism-dev/prism-research`](https://github.com/AlphaPrism-dev/prism-research):**
> `tools/research/opengate_7m3_plan.py`, `tools/native_camera/mlv2/` (linker script, reference layout) and
> `tests/test_opengate_7m3_*.py` / `tests/test_liveview_desqueeze_7m3_mod.py` (`PRISM_MODS_DIR` = this repo's `mods/`).
> Run `build_macos.sh` from a prism-research checkout root with this folder copied or linked to `mods/<name>/`.
> No compiled `.mod` is committed here.

RAM-only `SMOD v2` mod with three `im.elf` hooks and an `SMNU` submenu (`MENU -> Mods -> LiveView Desqueeze >`).
**Not tested on a camera or in QEMU.** Host Unicorn tests only.

Design and evidence: `artifacts/opengate-v17/round3/r3-desqueeze-fix_REPORT.md` with the corrections in
`r3-desqueeze-fix_VERIFY.md` (the verifier overrides the report), building on
`artifacts/opengate-v17/A3_liveview_scaler.md` and the round-2 verifier.

## Menu

| Item | Values (default first) | Out box (logical 640x480 raster) | Picture aspect |
| :--- | :--- | :--- | :--- |
| `Desqueeze` | `Off` | none (stock message, original pointer) | stock |
| | `1.185x OG 3:2` | `0,27,640,426` | 1.502 (3:2) |
| | `1.33x anamorph` | `0,105,640,270` | 2.370 (16:9 x 4/3) |
| | `1.5x anamorph` | `0,120,640,240` | 2.667 (16:9 x 1.5) |

All boxes are centred, `y = (480 - h) / 2`. Only 640x480-space boxes are sent; av-cam computes the device box
itself (for example a 1024x768 EVF would get `0,43,1024,681` for `1.185x`, `[A]` device size). The boxes always
go to the panel and the EVF together. HDMI (Line) is never changed. There is no Outputs item any more.

`1.185x OG 3:2` is the one meant for Open Gate tests 22/24: Mode A squeezes a 3:2 picture into the 16:9 3840x2160
pin, which looks 1.185x too wide. Showing the whole 16:9 pin in a 3:2 window stretches it back vertically. The
anamorphic options shrink the height instead (lens desqueeze).

Frame guides (2.39:1, 16:9 inside 3:2, 1.85:1) are **not implemented**: nothing in this mod or its hooks draws
lines, Marker Display's line enum was not decoded, and drawing on the OSD planes would need `/dev/mem`. Proposed
guide boxes for a later version (logical raster): 16:9 `0,60,640,360`; 2.39 `0,106,640,268`; 1.85 `0,67,640,346`;
3:2 inside 16:9 `50,60,540,360`.

## How it works

`im.elf` places live view with one 0x28-byte `VDF_PRM_INPUT_SET_YUV_LAYOUT` message to the av-cam display framework:

| Offset | Field | av-cam semantics `[O]` |
| :--- | :--- | :--- |
| `+0x08` | output bitmask: 1 panel, 2 EVF, 4 Line | |
| `+0x09` | 1 = AUTO, 0 = MAN | per-output AUTO flags D+0xAB4 (panel) / D+0xAB8 (EVF), set by the MAN/AUTO dispatchers `0x63730014` / `0x6373028C` |
| `+0x0C` | In (x, y, w, h) | normalised to the pin's valid area: `(0,0,640,480)` = the whole pin (`0x63CB8078`). sel 1 and sel 8 use the panel In getter, sel 2 the EVF one, sel 4 Line, sel 3/5/6/7 the default `(0,0,640,480)`. The same In getters also build a second rectangle for a second pin (vt+0x784, via `0x63CB817A`) |
| `+0x14` | Out (x, y, w, h) | destination box in the logical 640x480 raster; av-cam scales it per device (`0x63CAC7E4`/`0x63CAC7F4`), rounds x to even and w with `(w&3)==3` up (no effect here: x = 0, w = 640) |
| `+0x1C` | aspect | stored as a 32-bit word (D+0xABC/0xAC0/0xAC4); read only when the device box is all zero (`0x63727254`) |

`VdfCh::setYUVLayout` copies the caller's struct into the message field by field at the same offsets
(libBizFw `0x394A6..0x394F4`).

| Hook | Site (ELF VA, reference address) | Original bytes (14, unique in the file) |
| :--- | :--- | :--- |
| `ds_biz_hook` | libBizFw `0x39464` `VdfCh::setYUVLayout` entry (`0x055CF464`) | `b0b592b004af05460c46f3f7f0ea` |
| `ds_obj_hook` | libObj `0x2540FA` `ExecCommandSetYuvLayout` send (`0x065140FA`) | `3046664907f114022823adf61aef` |
| `ds_col_hook` | libObj `0x2A2DA4` OBJRENDERER live layout dispatcher (`0x06562DA4`) | `2de9f04784b004af054688463c6a` |

Each 12-byte jump ends inside an instruction, so every hook covers 14 bytes and its trampoline replays them:
`getPrintLevel` (libBizFw PLT `0x2CA50`), `ObjAvbbcCmn::OsalSndMsg` (libObj PLT `0x101F3C`, endpoint literal
`0x0059000E` at `0x254298`), and the dispatcher prologue (`push.w {r4-r10,lr}` .. `ldr r4,[r7,#0x20]`, none
PC-relative, resume at `0x2A2DB2`). The first 12 bytes of the column site occur 5 times in libObj, so the loader's
14-byte compare matters. The build re-reads all three sites from the extracted firmware and fails unless each
original matches at its offset and is unique (skipped with a warning when the firmware is absent;
`LVDSQ_REQUIRE_FW=1` makes that an error).

### Column hook

The dispatcher `0x2A2DA4` has exactly two callers: `0x2A2F06` passes `r3 = 0xD` (override cell) and `0x2A335E`
passes `r2 = [obj+0x37]` (contMode) and `r3 = [obj+0x38]` (target column). The column mapping (tbb at `0x2A3048`)
is aspect 0 -> column 2 (4:3), 1 -> 0 (3:2), 2 -> 1 (16:9), 3 -> 3, else 5. `ds_col_c` records `r3` unless it is
`0xD`. Caveats from the verifier: `[obj+0x38]` is recomputed only when `[obj+0x36] != 0`, the dispatcher is skipped
when `0x2A2F88` returns non-zero, and the constructor initialises `[obj+0x38] = 0x0C` (outside the mapping). An
unknown or stale column is therefore never 1 by accident, and the gate fails safe (stock). The column resets to
unknown (`0xFF`) at every ON, because the hook is not installed while the mod is OFF.

### Gate and rewrite

A message is rewritten only when all of these hold:
- the option is not `Off` and the mod is ON;
- `layout == AUTO` (Out and In are ignored: the override-type AUTO cell carries a non-zero Out, libObj `0x2552C8`);
- it names the panel and/or the EVF;
- the last recorded column is 1 (16:9 pin). 16:9 stills are included, which is acceptable for anamorphic use.

Every other message (MAN cells such as the panel 3:2 type 2, other columns, Line only) goes out unchanged with the
caller's own pointer. A rewritten message is a **copy** with `layout = MAN`, `sel = 3` (panel + EVF, even when the
stock message named only one), In `0,0,640,480` (what AUTO uses, `0x6372F3F4`), the option's Out box and aspect
`+0x1C = 0`; every other byte is kept, including `+0x1D` (vt+0x210/0x218). A Line bit (or any other non-panel/EVF
bit) goes first in an unmodified copy with only those bits. The hook returns the panel/EVF send status (OnEntry
checks r0 at `0x23E0BE`/`0x23E166`); a failed Line send is counted in `rerr`. The caller's struct is never written.

Why both outputs: the MAN dispatcher stores the box and clears the AUTO flag for each named output but applies only
the active one (`0x63CAC80C`). On `SetPanelOut` av-cam re-applies the stored box itself: the panel in `0x6372FDD4`
(output != 2) and the EVF in `0x6372FC8C` (output 2), behind the per-output MAN gates (`0x636B7BA4` for the panel,
`0x63CA9992`/`+0x5AEC` for the EVF), and only when vt+0x79C returns neither 1 nor 3 (`0x63725D20..0x63725D2C`).
The sender comparison at `0x63725CE0` (`0x0059000E`) only skips a vt+0x98C call and a log; it does not gate the
re-apply.

## Log

`/tmp_bt/mods/liveview_desqueeze.log`: one line per ON/OFF/menu change (`opt`, `seen`, `rw`, `split`, `skip`,
`rerr`, `ncol`, `col`) and, after each ON, the first 16 stock messages before any rewrite (`BIZ`/`OBJ`, column,
sel/layout/aspect, In, Out). The stock lines cost one open/write/close each in the layout send path.

## Not known / not verified

- The AUTO fit for a zero destination box happens outside av-cam ARM code (B0 6F command); the stock AUTO 16:9 box
  (`0,60,640,360`) is `[I]`.
- The pin valid area of the Mode A 16:9 pin (vt+0x77C pin info +0x1C..+0x22) is assumed to be the whole image.
- Panel and EVF device sizes come from runtime type bytes; 640x480 / 1024x768 are `[A]` and only matter for the
  device-pixel boxes, which av-cam computes.
- Whether every movie layout send passes through `0x2A2DA4` first. If the libBizFw path sends a layout without it,
  the column can be stale or unknown, which makes the gate conservative (no rewrite) rather than wrong.
- Whether the vt+0x79C gate passes during the EVF/LCD switch (re-apply of the stored boxes).
- When the change appears: a new option applies at the next layout message (mode or display change). The mod does
  not force a relayout.
- Encoder and clean HDMI: the encoder does not read this message [inference]; HDMI bits are sent unmodified
  [checked in the Unicorn test]. Neither was observed on a camera.

## Coexistence

The three hooks are in libBizFw and libObj, away from every other ILCE-7M3 hook: ModsTabLook libObj `+0x8159FE`,
MenuTouchFull `+0x5E6DD8/+0x5E6EE4`, FilmSims3D `+0x863F9C` (`0x06B23F9C`), RecipeLab `0x06B23F88`, RearLcd60fps
libbackup `+0x1204` and the loader's viewUnified2 hooks. The column hook range is checked against
`tools/research/opengate_v17_footprints.py` in this mod's test (that module's `DESQUEEZE` list still has only the
first two hooks). No Backup read or write, no av-cam write.

## Build and test

```bash
MOD_PY=~/.venv-a7m3/bin/python bash mods/liveview_desqueeze_7m3/build_macos.sh \
    build/opengate-v17/mods/liveview_desqueeze_7m3
~/.venv-a7m3/bin/python -m pytest -q tests/test_liveview_desqueeze_7m3_mod.py
```

The build checks the three hook sites against the firmware, asserts position-independent relocations only, no
runtime helpers, no NEON, and exactly five relocated literal words (two libBizFw, three libObj: OsalSndMsg and
the two libObj resume addresses), compared by value.
