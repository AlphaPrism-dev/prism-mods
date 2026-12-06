#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/../.."
OUT="${1:-artifacts/tests/modsui-build-2}"
mkdir -p "$OUT"

export A6400_QEMU_DIR=/home/administrator/sony-a6400-qemu-11.1.3
python3 emulators/qemu-a6400/tools/warm.py stop >/dev/null 2>&1 || true
rm -rf /tmp/a6400-warm

python3 emulators/qemu-a6400/tools/warm.py start \
  --loader artifacts/tests/mlv2-ui-build-1 \
  --mod mods/mods_tab_look/ModsTabLook.mod \
  --mod "$OUT/ModsUI.mod" \
  --mod mods/open_gate/OpenGate32.mod \
  --mod mods/menu_touch_full/MenuTouchFull.mod \
  --mod mods/rear_lcd_60fps/RearLcd60fps.mod \
  --mod mods/silent_shutter_unlock/SilentShutterUnlock.mod

# Wait for post-install auto-MENU, then focus tab bar (disp) and step left (drive) until Mods tab opens
sleep 5.0
for i in 1 2 3 4 5 6; do
  python3 emulators/qemu-a6400/tools/warm.py press disp drive
  sleep 0.5
  if python3 emulators/qemu-a6400/tools/warm.py sh 'grep -q enter_tab /tmp_bt/mods/modsui.log 2>/dev/null && echo YES || echo NO' | grep -q YES; then
    break
  fi
done
sleep 0.8
python3 emulators/qemu-a6400/tools/warm.py lcd "$OUT/lcd_mods_tablook.png"

# Test touch interactions:
# 1) Tap Open Gate 3:2 (row 3: y ~ 0.70) -> opens submenu
# 2) Tap Sensor Gate (row 1: y ~ 0.44) -> cycles option + toast
# 3) Tap < Back pill (x ~ 0.09, y ~ 0.194) -> returns to Mods list
# 4) Tap Rear LCD 60fps (row 4: y ~ 0.83) -> toggles ON + toast
python3 - "$OUT" <<'PY'
import json, subprocess, sys, time, urllib.request
out = sys.argv[1]
H = {"Origin": "http://127.0.0.1:8650", "X-Camera-Panel": "1", "Content-Type": "application/json"}
def tap(x, y):
    req = urllib.request.Request("http://127.0.0.1:8650/touch",
        data=json.dumps({"action": "tap", "x": x, "y": y}).encode(), headers=H)
    print("tap", x, y, urllib.request.urlopen(req, timeout=5).read().decode())
def snap(name):
    subprocess.run(["python3", "emulators/qemu-a6400/tools/warm.py", "lcd", f"{out}/{name}"], check=True)

tap(0.50, 0.70); time.sleep(0.7); snap("lcd_touch_submenu.png")
tap(0.50, 0.44); time.sleep(0.5); snap("lcd_touch_option.png")
tap(0.09, 0.194); time.sleep(0.7); snap("lcd_touch_back.png")
tap(0.50, 0.83); time.sleep(0.5); snap("lcd_touch_toggle.png")
PY

echo "=== modsui.log ==="
python3 emulators/qemu-a6400/tools/warm.py sh 'cat /tmp_bt/mods/modsui.log 2>&1'

# Switch left to Tab 6 (My Menu)
python3 emulators/qemu-a6400/tools/warm.py press drive
sleep 0.8
python3 emulators/qemu-a6400/tools/warm.py lcd "$OUT/lcd_tab6.png"

python3 emulators/qemu-a6400/tools/warm.py stop
