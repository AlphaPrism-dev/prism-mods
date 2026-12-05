#!/bin/sh
# WiFiSync 5 GHz AP control. RAM-only: every file write stays in
# /tmp_bt/wifisync, but for four network buffer sizes in /proc/sys/net.
set -u
DIR=/tmp_bt/wifisync
CFG=$DIR/wifisync.cfg
IFACE=wlan0
LOG=$DIR/ap.log
STATE=$DIR/ap.state
PROC=/proc
SYS=/sys
KMOD=/usr/kmod
NVRAM=/usr/share/network/nvram
IP=192.168.122.1
say() { echo "[wifisync] $*" >> "$LOG"; }
val() {
  key=$1
  while IFS='=' read -r k v; do
    [ "$k" = "$key" ] && { echo "$v"; return 0; }
  done < "$CFG"
  return 1
}
loaded() { grep -q "^$1 " /proc/modules 2>/dev/null; }
ins_if() {
  loaded "$1" && return 0
  [ -f "$2" ] || { say "module_missing $1"; return 1; }
  insmod "$2" $3 2>>"$LOG"
}
# compat and cfg80211 only where their file exists: the ILCE-6700 has neither
# (its kernel has cfg80211 built in). Every other module is required.
ins_opt() {
  if [ ! -f "$2" ] && ! loaded "$1"; then
    say "module_absent $1"
    return 0
  fi
  ins_if "$@"
}
# The radio settings file: nvram= when set (it must exist), else the first of
# the two names Sony ships with the same settings: high/ on the ILCE-6400,
# 6100, 6400A and 7RM3A, 2_4GHz_high_5GHz_high/ on the 7C, ZV-E10 and 6700.
pick_nvram() {
  if [ -n "$nvram" ]; then
    [ -f "$NVRAM/$nvram" ] && return 0
    say "nvram_missing $nvram"
    return 1
  fi
  for f in high/bcm4339_H_14.txt 2_4GHz_high_5GHz_high/bcm4339_H_H_14.txt; do
    [ -f "$NVRAM/$f" ] && { nvram=$f; return 0; }
  done
  say nvram_none
  return 1
}
# The pid in our pidfile, only while it is still that daemon ($2): a daemon
# that died on its own leaves its pidfile, and the pid may be reused.
ours() {
  [ -f "$1" ] || return 1
  pid=$(cat "$1" 2>/dev/null)
  case "$pid" in ''|*[!0-9]*) return 1 ;; esac
  read -r comm 2>/dev/null < "$PROC/$pid/comm" || return 1
  [ "$comm" = "$2" ]
}
# Only the daemons this script started (their pidfiles in $DIR): Sony's own
# wpa_supplicant and dhcpd are never ours to stop. SIGTERM to both, one
# pause for both (it is on the camera's menu thread at OFF), then SIGKILL to
# any still there.
stop_user() {
  t=0
  ours "$DIR/dhcpd.pid" dhcpd && { kill "$pid" 2>/dev/null; t=1; }
  ours "$DIR/wpa.pid" wpa_supplicant && { kill "$pid" 2>/dev/null; t=1; }
  [ "$t" = 1 ] && sleep 1
  ours "$DIR/dhcpd.pid" dhcpd && kill -9 "$pid" 2>/dev/null
  ours "$DIR/wpa.pid" wpa_supplicant && kill -9 "$pid" 2>/dev/null
  rm -f "$DIR/dhcpd.pid" "$DIR/wpa.pid"
  ifconfig "$IFACE" down 2>/dev/null
}
# Sony's own Wi-Fi holds the chip: bcmdhd is loaded and ap.sh did not load it.
sony_holds_chip() { loaded bcmdhd && [ ! -f "$DIR/owned" ]; }
# Run "$@" until it succeeds or about $1 ms have passed, $2 ms apart. Without
# usleep in this BusyBox each pause is a whole second and counts as one, so
# the waits of `up` stay inside the mod's 30 s cap either way.
retry_ms() {
  left=$1; step=$2; shift 2
  while :; do
    "$@" && return 0
    [ "$left" -gt 0 ] || return 1
    if usleep $((step * 1000)) 2>/dev/null; then
      left=$((left - step))
    else
      sleep 1; left=$((left - 1000))
    fi
  done
}
wlan_present() { [ -d "$SYS/class/net/$IFACE" ]; }
ap_completed() {
  wpa_cli -p "$DIR/ctrl" -i "$IFACE" status 2>/dev/null | grep -q 'wpa_state=COMPLETED'
}
# The same state without wpa_cli (the ILCE-6400A has none) and without asking
# the chip: at COMPLETED our wpa_supplicant logs CTRL-EVENT-CONNECTED to
# wpa.log (new at each `up`) and turns wlan0's operstate from dormant to up.
# Either sign counts, only while that wpa_supplicant runs. op is read first,
# so `up` can log the last one seen.
ap_seen() {
  op=none
  read -r op 2>/dev/null < "$SYS/class/net/$IFACE/operstate"
  ours "$DIR/wpa.pid" wpa_supplicant || return 1
  grep -q CTRL-EVENT-CONNECTED "$DIR/wpa.log" 2>/dev/null && { seen=wpa_log; return 0; }
  [ "$op" = up ] && seen=operstate
}
# Bigger socket buffers for the transfers (kernel RAM, back to the defaults
# at the next boot), by plain redirection: neither camera's BusyBox has `tee`
# (nor the ILCE-6400's `printf`). `up` logs which ones were applied.
tune() {
  if echo "$2" 2>/dev/null > "$PROC/sys/net/$1"; then
    tuned="$tuned $1=applied"
  else
    tuned="$tuned $1=not_applied"
  fi
}
# The AP's width. When wpa_supplicant starts the AP, bcmdhd 1.141 sets the
# chanspec again itself (wl_cfg80211_set_channel), at the widest width that
# `bw_cap 5g` allows (80 MHz unless narrowed), whatever `chanspec` said: so
# 40 or 20 MHz narrow bw_cap first. 80 MHz leaves the chip's value as it is,
# except to undo a narrowing of ours (modules still loaded from an earlier
# `up`). A firmware that refuses bw_cap while up gets down, set, up.
set_bw_cap() {
  cur=$(wl -i "$IFACE" bw_cap 5g 2>/dev/null)
  case "$cur" in 0x01) cur=0x1 ;; 0x03) cur=0x3 ;; 0x07) cur=0x7 ;; esac
  case "$1" in
    40) want=0x3 ;;
    20) want=0x1 ;;
    *) case "$cur" in
         0x1|0x3) want=0x7 ;;
         *) say "bw_cap 5g ${cur:-unknown}"; return 0 ;;
       esac ;;
  esac
  [ "$cur" = "$want" ] && { say "bw_cap 5g $cur"; return 0; }
  if ! wl -i "$IFACE" bw_cap 5g "$want" 2>>"$LOG"; then
    wl -i "$IFACE" down 2>>"$LOG"
    wl -i "$IFACE" bw_cap 5g "$want" 2>>"$LOG"
    rc=$?
    wl -i "$IFACE" up 2>>"$LOG"
    [ "$rc" = 0 ] || { say "bw_cap_failed ${cur:-unknown} $want"; return 0; }
  fi
  say "bw_cap 5g ${cur:-unknown} to $want"
}
# Our modules only (owned), no ifconfig, no wl. `owned` goes with them only:
# after a failed rmmod the driver still loaded is ours, not Sony's.
unload_mods() {
  if [ -f "$DIR/owned" ]; then
    for m in bcmdhd mmcioWrapper mmc_core cfg80211 compat wlanIrq; do
      loaded "$m" && rmmod "$m" 2>>"$LOG" || true
    done
    if loaded bcmdhd || loaded mmcioWrapper; then
      say rmmod_failed
    else
      rm -f "$DIR/owned"
    fi
  fi
  echo 'state=OFF' > "$STATE" 2>/dev/null
}
down() {
  say down
  if sony_holds_chip; then
    say "down skipped: Sony WiFi holds the chip"
    return 0
  fi
  stop_user
  unload_mods
  return 0
}
# /tmp_bt is a 1 MiB tmpfs: each `up` starts a new ap.log and wpa.log and
# keeps the previous one (the mod also empties them past 32 KiB).
rotate() { [ -f "$1" ] && mv -f "$1" "$1.1"; return 0; }
up() {
  rotate "$LOG"
  rotate "$DIR/wpa.log"
  ssid=$(val ssid) || ssid=A6400-5G-SYNC
  psk=$(val psk) || psk=a6400-wifisync
  chan=$(val channel) || chan=36
  width=$(val width) || width=80
  nvram=$(val nvram) || nvram=
  country=$(val country) || country=
  allow_2g=$(val allow_2g) || allow_2g=0
  case "$chan" in 36|40|44|48) ;; *) say "bad_channel $chan"; return 1 ;; esac
  case "$width" in 20|40|80) ;; *) width=80 ;; esac
  if sony_holds_chip; then
    say "busy Sony WiFi ON"
    return 3
  fi
  # No radio file, no driver: refused before anything is loaded or owned.
  if ! wlan_present; then
    pick_nvram || return 6
    say "nvram $nvram"
  fi
  : > "$DIR/owned"
  if ! wlan_present; then
    ins_if wlanIrq "$KMOD/wlanIrq.ko" "" || return 1
    ins_opt compat "$KMOD/compat.ko" "" || return 1
    ins_opt cfg80211 "$KMOD/cfg80211.ko" "" || return 1
    ins_if mmc_core "$KMOD/mmc_core.ko" "" || return 1
    ins_if mmcioWrapper "$KMOD/mmcioWrapper.ko" "" || return 1
    ins_if bcmdhd "$KMOD/bcmdhd.ko" "firmware_path=/usr/wlan/bcm/bcm4339.bin nvram_path=$NVRAM/$nvram op_mode=2" || return 1
    retry_ms 3000 100 wlan_present || { say wlan0_missing; return 1; }
  fi
  stop_user
  ifconfig "$IFACE" "$IP" netmask 255.255.255.0 up
  tuned=
  tune core/wmem_max 1048576
  tune core/rmem_max 1048576
  tune ipv4/tcp_wmem '4096 131072 1048576'
  tune ipv4/tcp_rmem '4096 131072 1048576'
  say "net_buffers$tuned"
  wl -i "$IFACE" frameburst 1 >/dev/null 2>&1 || true
  [ -n "$country" ] && wl -i "$IFACE" country "$country" 2>>"$LOG"
  band=$(wl -i "$IFACE" bands 2>/dev/null)
  say "bands $band"
  case "$band" in
    *a*) ;;
    *) say 5g_unavailable
       [ "$allow_2g" = "1" ] || return 4 ;;
  esac
  spec="$chan/$width"
  set_bw_cap "$width"
  wl -i "$IFACE" chanspec "$spec" 2>>"$LOG" || true
  if ! wl -i "$IFACE" chanspec 2>/dev/null | grep -q "$chan"; then
    for w in 40 20; do
      wl -i "$IFACE" chanspec "$chan/$w" 2>>"$LOG" || true
      wl -i "$IFACE" chanspec 2>/dev/null | grep -q "$chan" && { spec="$chan/$w"; break; }
    done
  fi
  say "chanspec $spec"
  {
    echo "ctrl_interface=$DIR/ctrl"
    echo 'ap_scan=2'
    echo 'max_num_sta=1'
    echo 'beacon_int=100'
    echo 'network={'
    echo "  ssid=\"$ssid\""
    echo '  mode=2'
    echo "  frequency=$((5180 + (chan - 36) * 5))"
    echo '  key_mgmt=WPA-PSK'
    echo '  proto=RSN'
    echo '  pairwise=CCMP'
    echo '  group=CCMP'
    echo "  psk=\"$psk\""
    echo '}'
  } > "$DIR/wpa.conf"
  chmod 600 "$DIR/wpa.conf"
  wpa_supplicant -B -Dnl80211 -i "$IFACE" -c "$DIR/wpa.conf" -P "$DIR/wpa.pid" -f "$DIR/wpa.log"
  # wpa_cli looked up once; without it, never a false ap_not_completed.
  if type wpa_cli >/dev/null 2>&1; then
    retry_ms 5000 200 ap_completed || say ap_not_completed
  elif retry_ms 5000 200 ap_seen; then
    say "no_wpa_cli: ap_completed ($seen)"
  else
    say "no_wpa_cli: ap_unconfirmed (operstate $op)"
  fi
  # No AP without our wpa_supplicant: never report success then.
  ours "$DIR/wpa.pid" wpa_supplicant || { say wpa_not_running; return 5; }
  ifconfig "$IFACE" "$IP" netmask 255.255.255.0 up
  {
    echo 'default-lease-time 600;'
    echo 'max-lease-time 7200;'
    echo 'authoritative;'
    echo 'subnet 192.168.122.0 netmask 255.255.255.0 {'
    echo '  range 192.168.122.10 192.168.122.20;'
    echo '}'
  } > "$DIR/dhcpd.conf"
  : > "$DIR/dhcpd.leases"
  if [ -x /usr/sbin/dhcpd ]; then
    /usr/sbin/dhcpd -cf "$DIR/dhcpd.conf" -lf "$DIR/dhcpd.leases" -pf "$DIR/dhcpd.pid" "$IFACE" 2>>"$LOG" || say dhcpd_failed
  fi
  # What the AP really runs on (see set_bw_cap), read once it is up.
  now=$(wl -i "$IFACE" chanspec 2>/dev/null)
  say "chanspec now ${now:-unknown}"
  echo "state=ACTIVE chanspec=$spec ssid=$ssid ip=$IP" > "$STATE"
  say "up ok $spec"
  return 0
}
case "${1:-status}" in
  up) up ;;
  down) down ;;
  standby) wl -i "$IFACE" pm 2 2>>"$LOG" && echo 'state=STANDBY' > "$STATE" ;;
  active) wl -i "$IFACE" pm 0 2>>"$LOG" && echo 'state=ACTIVE' > "$STATE" ;;
  # Sony is about to suspend and the chip is still alive: the mod already
  # killed wpa_supplicant and dhcpd; stop the interface and unload, fast.
  suspend) say suspend; ifconfig "$IFACE" down 2>/dev/null; unload_mods; ! loaded bcmdhd ;;
  status) cat "$STATE" 2>/dev/null || echo 'state=OFF' ;;
  *) echo 'usage: ap.sh up|down|standby|active|suspend|status' >&2; exit 2 ;;
esac
exit $?
