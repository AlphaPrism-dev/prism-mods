# MenuTouchFull on a real ILCE-7M3 (FW 4.04)

Date: 2026-12-05. A real body running the RAM-only MLV2 test pack v3 (USB-to-RAM). Each change was
checked on the camera with diagnostic builds. Those builds log every return path of `handle_menu_touch`
to `/tmp_bt/mods/mtf_diag.log`, and the log was read back over Senser `GET_FILE2`. Only the
`TARGET_ILCE7M3` build changes: the `ILCE-6400`, `ILCE-6400` 8257 and `ILCE-6400A` builds compile to the
same code as before.

## What was wrong and what changed

| # | Symptom on the camera | Cause | Change |
| --- | --- | --- | --- |
| 1 | Touch did nothing in the menu | `MT_VT_MENU_TAB` `0x14c39598` is the **`PAS_MenuListPopup`** vtable (`viewUnified2` `+0x8cd598`). The live menu object is `15PAS_MenuListTab` | `MT_VT_MENU_TAB` = `0x14c41498` (`+0x8d5498`) |
| 2 | — | `MT_VT_VIEW_SETTING` `0x149bcd0c` is not a vtable | `0x14be7600`, the `ViewSettingMenu` primary vtable (`+0x87b600`) |
| 3 | Opening a row started **movie recording** | On the 7M3, `0x15010052` is `KEY_TACT_STARTSTOP`. Key ids differ from the `ILCE-6400` | ENTER `0x15010062`, MENU `0x15010112`, UP `0x15010072`, DOWN `0x15010082`, RIGHT `0x15010092`, LEFT `0x150100a2` (press = base + 2) |
| 4 | Taps inside popups did nothing | Each popup node is its own `CmnViewSettingNode` subclass, for example `_ZTV32CmnViewSettingNodeStillImageSize` (`CautionConfig` `+0x954d50`). An exact vtable compare fails for every popup | Accept any vtable in a window around `_ZTV18CmnViewSettingNode+8` |
| 5 | After fix 4, popups were still ignored | clang folded `vt - (BASE - k)` into an add of the **negated** literal. The RLC1 table never rebases a negated literal | Pin the literal with `__asm__("" : "+r"(v))` |
| 6 | Calling Sony menu code directly from the touch hook forced a camera reboot (two test builds did this) | Popup apply and view enter ran on the touch thread | Popups use key events only: UP/DOWN to the tapped option, then ENTER |
| 7 | Greyed-out items looked available after a touch navigation, and opened once | Writing the selection directly (`set_selected_index` and refresh) skips Sony's grey-out evaluation | Rows, page dots, swipes and tab taps send UP/DOWN/LEFT/RIGHT events. Tab jumps count the pages of each tab in between; My Menu and Mods fall back to the direct switch |

Key ids come from the `viewUnified2` key list `{code, base, 0x7FFFFFFE}` (around `+0xa1bdf4`), joined
with the libObj `KEY_TACT_*` code names. A second list at `+0xa1cbd4` swaps UP/DOWN and LEFT/RIGHT, likely
for the rotated layout.

## Core issue (not changed here)

`KEY_MENU_EVENT 0x15010102` in `core.c` and `ilce7m3_layout.py` is `KEY_TACT_DELETE` on the 7M3. MENU is
`0x15010112`. This probably affects action items and auto-close on this body.

## Verified on the camera

Tab taps, swipes, page dots, row select and open, choosing a popup option (the value sticks when the popup
is reopened), the popup back icon, and greyed-out items showing Sony's "not available" message, as with the
buttons. No reboot with the key-event builds.

## Still open

- Tapping outside a popup does not close it. The popup's own back icon does.
- Key-driven tab jumps animate page by page. A smoother path would run the direct selection on the menu's
  own thread and call Sony's grey-out refresh there.

## Build note

The diagnostic builds were made on macOS with Apple clang and a small linker in place of lld. The `.mod`
in this folder is still the `ILCE-6400` build. Build the 7M3 one with `-DTARGET_ILCE7M3=1 -DMT_MAX_TABS=7u`,
the hooks `0x068a6dd8` (release) and `0x068a6ee4` (press), and
`--reloc-layout tools/native_camera/mlv2/reference_layout_ilce7m3.txt`.
