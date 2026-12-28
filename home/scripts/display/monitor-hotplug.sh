#!/bin/sh
# Watch for monitor cables being plugged/unplugged and re-run monitor-layout.sh.
# Started from i3 (exec_always); the lock keeps it to a single instance.

exec 9>"${XDG_RUNTIME_DIR:-/tmp}/monitor-hotplug.lock"
flock -n 9 || exit 0

snapshot() { cat /sys/class/drm/card*-*/status 2>/dev/null; }

last=$(snapshot)
while sleep 2; do
  now=$(snapshot)
  [ "$now" = "$last" ] && continue
  last=$now
  # Unplugged outputs keep their screen area until turned off
  xrandr --query | awk '/ disconnected [0-9]/ {print $1}' | while read -r out; do
    xrandr --output "$out" --off
  done
  "$HOME/scripts/display/monitor-layout.sh"
done
