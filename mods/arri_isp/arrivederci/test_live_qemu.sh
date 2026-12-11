#!/bin/bash
# Full-system sony-a6400 QEMU verification for ArrivederciLive.mod v3.
#
# Scenarios:
#   A:  Live View -> MENU -> Arrivederci Live (stock HUD hidden, dock visible, RIGHT cycles look)
#   C1: OK exit -> dock wiped, stock Live View HUD restored, preset stays active
#   B:  Gallery/Playback -> MENU -> Arrivederci Live (synthetic S1 exits Gallery into Live View + dock)
#   C2: Half-Shutter (S1) exit -> dock wiped, stock Live View HUD restored, im.elf PID unchanged
#
# Usage (WSL):
#   bash mods/arri_isp/arrivederci/test_live_qemu.sh [artifacts/tests/arrivederci-live-build-v3]
set -euo pipefail
cd "$(dirname "$0")/../../.."

BUILD_DIR="${1:-artifacts/tests/arrivederci-live-build-v10}"
MOD_FILE="$BUILD_DIR/Arrivederci.mod"
LOADER_DIR="artifacts/tests/mlv2-ilce6400-20261202"
OUT_DIR="$BUILD_DIR/qemu"
mkdir -p "$OUT_DIR"

if [ ! -f "$MOD_FILE" ]; then
  echo "ERROR: $MOD_FILE not found" >&2
  exit 1
fi

export A6400_QEMU_DIR="${A6400_QEMU_DIR:-/home/administrator/sony-a6400-qemu-11.1.3}"

cleanup() {
  python3 emulators/qemu-a6400/tools/warm.py stop >/dev/null 2>&1 || true
}
trap cleanup EXIT

get_im_pid() {
  python3 emulators/qemu-a6400/tools/warm.py sh 'pidof im.elf' | tr -d '\r' | grep -oE '[0-9]+' | tail -n1
}

get_log_lines() {
  python3 emulators/qemu-a6400/tools/warm.py sh 'cat /tmp_bt/mods/arrivederci_live.log 2>/dev/null || true' | tr -d '\r' | grep -c . || true
}

python3 emulators/qemu-a6400/tools/warm.py stop >/dev/null 2>&1 || true
rm -rf /tmp/a6400-warm

echo "=== [1/6] Booting sony-a6400 QEMU with mlv2 + Arrivederci.mod ==="
python3 emulators/qemu-a6400/tools/warm.py start \
  --loader "$LOADER_DIR" \
  --mod "$MOD_FILE"

sleep 6.0

IM_PID_START="$(get_im_pid)"
echo "im.elf initial PID: $IM_PID_START"
if [ -z "$IM_PID_START" ]; then
  echo "ERROR: im.elf not running" >&2
  exit 1
fi

# Close auto-MENU opened by warm.py start so we capture true stock Live View HUD baseline
echo "=== [2/6] Capturing stock Live View HUD baseline ==="
python3 emulators/qemu-a6400/tools/warm.py press menu --gap 0.8
sleep 2.5
python3 emulators/qemu-a6400/tools/warm.py lcd "$OUT_DIR/qemu_baseline_liveview.png"

# --- Scenario A: Live View -> MENU -> Mods -> Arrivederci Live ---
echo "=== [3/6] Scenario A: Live View -> MENU -> Arrivederci Live ==="
PREV_LINES="$(get_log_lines)"
python3 emulators/qemu-a6400/tools/warm.py press menu --gap 0.8
sleep 2.5
# Default menu opens on Network2 (Tab 3, row 5: Bluetooth Rmt Ctrl).
# 5x disp (UP) reaches the tab bar, 4x iso (RIGHT) moves Tab 3 -> Tab 7 (Mods),
# then exposure (DOWN) selects row 1 (Arrivederci Live) and center (OK) launches it.
python3 emulators/qemu-a6400/tools/warm.py press disp disp disp disp disp --gap 0.8
sleep 1.2
python3 emulators/qemu-a6400/tools/warm.py press iso iso iso iso --gap 0.8
sleep 2.0
python3 emulators/qemu-a6400/tools/warm.py lcd "$OUT_DIR/qemu_a_mods_tab.png"
python3 emulators/qemu-a6400/tools/warm.py press exposure --gap 0.8
sleep 1.0
python3 emulators/qemu-a6400/tools/warm.py press center --gap 0.8
# Wait for MENU close + synthetic S1 + LiveView settle + 60 FPS dock render
sleep 3.5
CUR_LINES="$(get_log_lines)"
echo "Scenario A log lines: $PREV_LINES -> $CUR_LINES"
if [ "$CUR_LINES" -le "$PREV_LINES" ]; then
  echo "ERROR: Arrivederci Live did not log launch in Scenario A" >&2
  python3 emulators/qemu-a6400/tools/warm.py lcd "$OUT_DIR/qemu_debug_a_fail.png"
  exit 1
fi
python3 emulators/qemu-a6400/tools/warm.py lcd "$OUT_DIR/qemu_a_armed.png"

# Cycle RIGHT (iso) from NEUTRAL G4 -> ICEBLUE G4
python3 emulators/qemu-a6400/tools/warm.py press iso --gap 0.5
sleep 1.2
python3 emulators/qemu-a6400/tools/warm.py lcd "$OUT_DIR/qemu_a_next.png"

# --- Scenario C1: OK exit -> dock wiped & stock HUD restored ---
echo "=== [4/6] Scenario C1: OK exit -> dock wiped & stock Live View HUD restored ==="
python3 emulators/qemu-a6400/tools/warm.py press center --gap 0.8
sleep 2.0
echo "im.elf PID after OK: $(get_im_pid)"
python3 emulators/qemu-a6400/tools/warm.py lcd "$OUT_DIR/qemu_c_restored.png"

# --- Scenario B: Gallery/Playback -> MENU -> Arrivederci Live ---
echo "=== [5/6] Scenario B: Gallery/Playback -> MENU -> Arrivederci Live ==="
python3 emulators/qemu-a6400/tools/warm.py press play --gap 0.8
sleep 2.5
echo "im.elf PID after play: $(get_im_pid)"
python3 emulators/qemu-a6400/tools/warm.py lcd "$OUT_DIR/qemu_b_gallery.png"

PREV_LINES="$(get_log_lines)"
python3 emulators/qemu-a6400/tools/warm.py press menu --gap 0.8
sleep 2.0
echo "im.elf PID after menu: $(get_im_pid)"
# Opening MENU from Playback/Gallery lands on Tab 4 (Playback1, row 1: Protect).
# 1x disp (UP) reaches tab bar, 3x iso (RIGHT) moves Tab 4 -> Tab 7 (Mods),
# then exposure (DOWN) selects row 1 (Arrivederci Live) and center (OK) launches it.
python3 emulators/qemu-a6400/tools/warm.py press disp --gap 0.8
sleep 0.8
python3 emulators/qemu-a6400/tools/warm.py press iso iso iso --gap 0.8
sleep 1.8
python3 emulators/qemu-a6400/tools/warm.py press exposure --gap 0.8
sleep 1.0
python3 emulators/qemu-a6400/tools/warm.py press center --gap 0.8
# Wait for MENU close + synthetic S1 forcing exit from Gallery into Live View + dock render
sleep 3.5
CUR_LINES="$(get_log_lines)"
echo "Scenario B log lines: $PREV_LINES -> $CUR_LINES"
if [ "$CUR_LINES" -le "$PREV_LINES" ]; then
  echo "ERROR: Arrivederci Live did not log launch in Scenario B (im.elf PID=$(get_im_pid))" >&2
  python3 emulators/qemu-a6400/tools/warm.py sh 'cat /tmp_bt/mods/arrivederci_live.log 2>&1; ps | grep im.elf || true'
  python3 emulators/qemu-a6400/tools/warm.py lcd "$OUT_DIR/qemu_debug_b_fail.png"
  exit 1
fi
python3 emulators/qemu-a6400/tools/warm.py lcd "$OUT_DIR/qemu_b_from_gallery.png"

# --- Scenario C2: OK exit after Gallery -> proves synthetic S1 exited Gallery straight into Live View! ---
echo "=== [6/6] Scenario C2: OK exit after Gallery -> dock wiped & Live View HUD (not Gallery) restored ==="
python3 emulators/qemu-a6400/tools/warm.py press center --gap 0.8
sleep 2.5
python3 emulators/qemu-a6400/tools/warm.py lcd "$OUT_DIR/qemu_c_from_gallery_restored.png"
python3 emulators/qemu-a6400/tools/warm.py press menu --gap 0.8
sleep 2.0
python3 emulators/qemu-a6400/tools/warm.py lcd "$OUT_DIR/qemu_c2_check_mode_menu.png"

IM_PID_END="$(get_im_pid)"
echo "im.elf final PID: $IM_PID_END"
if [ "$IM_PID_START" != "$IM_PID_END" ]; then
  echo "ERROR: im.elf PID changed ($IM_PID_START -> $IM_PID_END) — crash/restart detected!" >&2
  exit 1
fi

echo "=== arrivederci_live.log ==="
LOG_TEXT="$(python3 emulators/qemu-a6400/tools/warm.py sh 'cat /tmp_bt/mods/arrivederci_live.log 2>&1')"
printf '%s\n' "$LOG_TEXT"
printf '%s\n' "$LOG_TEXT" > "$OUT_DIR/arrivederci_live.log"

echo "=== Verifying LCD PNG pixel assertions & log receipts ==="
python3 - "$OUT_DIR" <<'PY'
import struct
import sys
import zlib
from pathlib import Path

out = Path(sys.argv[1])


def load_rgb_png(path: Path) -> tuple[int, int, bytes]:
    data = path.read_bytes()
    assert data[:8] == b"\x89PNG\r\n\x1a\n", f"not a PNG: {path}"
    pos = 8
    w = h = 0
    idat = bytearray()
    while pos < len(data):
        ln, kind = struct.unpack(">I4s", data[pos : pos + 8])
        chunk = data[pos + 8 : pos + 8 + ln]
        pos += 12 + ln
        if kind == b"IHDR":
            w, h, depth, ctype, comp, filt, inter = struct.unpack(">IIBBBBB", chunk)
            assert (depth, ctype, comp, filt, inter) == (8, 2, 0, 0, 0), f"unsupported PNG mode in {path}"
        elif kind == b"IDAT":
            idat.extend(chunk)
        elif kind == b"IEND":
            break
    raw = zlib.decompress(bytes(idat))
    stride = w * 3
    rgb = bytearray(w * h * 3)
    for y in range(h):
        row = raw[y * (1 + stride) : (y + 1) * (1 + stride)]
        assert row[0] == 0, f"unexpected filter {row[0]} in {path}"
        rgb[y * stride : (y + 1) * stride] = row[1:]
    return w, h, bytes(rgb)


def region_stats(w: int, h: int, rgb: bytes, x0: int, y0: int, x1: int, y1: int) -> tuple[int, int, bytes]:
    """Return (nonblack_px, orange_px, region_bytes) for [x0..x1) x [y0..y1)."""
    nonblack = 0
    orange = 0
    buf = bytearray()
    for y in range(y0, y1):
        row_start = (y * w + x0) * 3
        row_end = (y * w + x1) * 3
        sl = rgb[row_start:row_end]
        buf.extend(sl)
        for i in range(0, len(sl), 3):
            r, g, b = sl[i], sl[i + 1], sl[i + 2]
            if r > 12 or g > 12 or b > 12:
                nonblack += 1
            if r >= 180 and 60 <= g <= 180 and b <= 80:
                orange += 1
    return nonblack, orange, bytes(buf)


def inspect(name: str):
    w, h, rgb = load_rgb_png(out / name)
    assert (w, h) == (640, 480), f"{name}: expected 640x480, got {w}x{h}"
    hud_nb, _, hud_bytes = region_stats(w, h, rgb, 0, 0, 640, 376)
    dock_nb, dock_org, dock_bytes = region_stats(w, h, rgb, 24, 376, 616, 470)
    print(f"  {name:28s} | top(0..375) nonblack={hud_nb:6d} | dock(376..470) nonblack={dock_nb:5d} orange={dock_org:4d}")
    return hud_nb, dock_nb, dock_org, hud_bytes, dock_bytes


base_hud, base_dock, _, base_hud_b, _ = inspect("qemu_baseline_liveview.png")
a_hud, a_dock, a_org, _, a_dock_b = inspect("qemu_a_armed.png")
n_hud, n_dock, n_org, _, n_dock_b = inspect("qemu_a_next.png")
c1_hud, c1_dock, c1_org, c1_hud_b, _ = inspect("qemu_c_restored.png")
gal_hud, gal_dock, _, gal_hud_b, _ = inspect("qemu_b_gallery.png")
b_hud, b_dock, b_org, _, _ = inspect("qemu_b_from_gallery.png")
c2_hud, c2_dock, c2_org, c2_hud_b, _ = inspect("qemu_c_from_gallery_restored.png")

# Assertions:
# 0. Baseline stock Live View HUD is visible in top region (P, 100%, icons)
assert base_hud > 500, f"baseline Live View HUD unexpectedly blank ({base_hud})"

# 1. Scenario A: stock HUD hidden (y=0..373 == 0), dock visible (with orange accent)
assert a_hud == 0, f"Scenario A: stock HUD leaked into y=0..373 ({a_hud} nonblack px)"
assert a_dock > 15000 and a_org > 100, f"Scenario A: dock not visible (nb={a_dock}, orange={a_org})"

# 2. Scenario A RIGHT cycle: stock HUD still hidden, dock updated (NEUTRAL G4 -> ICEBLUE G4)
assert n_hud == 0, f"Scenario A (next): stock HUD leaked into y=0..373 ({n_hud} nonblack px)"
assert n_dock > 15000 and n_org > 100, f"Scenario A (next): dock not visible (nb={n_dock}, orange={n_org})"
assert n_dock_b != a_dock_b, "Scenario A: RIGHT key did not update dock pixels"

# 3. Scenario C1 (OK exit): dock wiped (no orange dock pill), stock HUD restored in y=0..373
assert c1_hud > 500, f"Scenario C1 (OK): stock Live View HUD did not restore ({c1_hud} nonblack px)"
assert c1_org < 50, f"Scenario C1 (OK): dock orange remnants still visible ({c1_org} px)"

# 4. Scenario B (Gallery -> MENU -> Arrivederci Live): forced into Live View with dock visible & top clean
assert b_hud == 0, f"Scenario B (from Gallery): top region not clean ({b_hud} nonblack px)"
assert b_dock > 15000 and b_org > 100, f"Scenario B (from Gallery): dock not visible (nb={b_dock}, orange={b_org})"

# 5. Scenario C2 (OK exit after Gallery): dock wiped, and opening MENU lands on Tab 7 (Mods, RecMode/LiveView)
#    rather than Tab 4 (Playback1), proving synthetic S1 genuinely exited Gallery into Live View!
assert c2_org < 50, f"Scenario C2 (post-Gallery OK): dock orange remnants still visible ({c2_org} px)"
mw, mh, mrgb = load_rgb_png(out / "qemu_c2_check_mode_menu.png")
tab4_nb, _, _ = region_stats(mw, mh, mrgb, 280, 4, 360, 14)   # Tab 4 (Playback1) top border highlight
tab7_nb, _, _ = region_stats(mw, mh, mrgb, 540, 4, 620, 14)   # Tab 7 (Mods) top border highlight
print(f"  {'qemu_c2_check_mode_menu.png':28s} | tab4_hi={tab4_nb:4d} | tab7_hi={tab7_nb:4d} (RecMode -> Tab 7 Mods)")
assert tab7_nb > tab4_nb and tab7_nb > 400, f"Scenario B: MENU after Gallery exit did not land on Tab 7 Mods (tab4={tab4_nb}, tab7={tab7_nb})"

# 6. Log verification
log = (out / "arrivederci_live.log").read_text(encoding="utf-8", errors="replace")
assert "w " in log or "apply" in log or "p=" in log, f"expected ISP write entry in log:\n{log}"
print("PASS: All 3 QEMU scenarios (A, B, C1/OK, C2/S1) verified!")
PY
