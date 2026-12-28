#!/bin/sh
# Place external monitor(s) relative to the laptop screen, then restart polybar.
# Usage: monitor-layout.sh [left|right|mirror]   (no arg: reuse last choice, default left)
#   mirror = show the laptop screen on the external one too (for presentations)
# rofi-args: left|right|mirror
# Output names are auto-detected, so it works with any HDMI/DP port.

# Sway has its own version
[ -n "$SWAYSOCK" ] && exec "$HOME/scripts/wayland/outputs.py" "$@"

state="${XDG_STATE_HOME:-$HOME/.local/state}/monitor-layout"

case "$1" in
  left|right|mirror) side="$1"; mkdir -p "$(dirname "$state")"; echo "$side" > "$state" ;;
  "")         side="$(cat "$state" 2>/dev/null)"; side="${side:-left}" ;;
  *)          echo "usage: $0 [left|right|mirror]" >&2; exit 1 ;;
esac

internal=$(xrandr --query | awk '/ connected/ && $1 ~ /^(eDP|LVDS|DSI)/ {print $1; exit}')
externals=$(xrandr --query | awk '/ connected/ && $1 !~ /^(eDP|LVDS|DSI)/ {print $1}')

if [ -n "$internal" ] && [ "$side" = mirror ]; then
  # Laptop at native res, unscaled; each external copies it at the same resolution
  # (or scaled to fit if it doesn't support that resolution)
  mode=$(xrandr --query | awk -v o="$internal" '$1 == o {f=1; next} f && /^ / {print $1; exit}')
  xrandr --output "$internal" --auto --primary --scale 1x1 --pos 0x0
  for out in $externals; do
    if xrandr --query | awk -v o="$out" '$1 == o {f=1; next} f && !/^ / {f=0} f {print $1}' | grep -qx "$mode"; then
      xrandr --output "$out" --mode "$mode" --scale 1x1 --same-as "$internal"
    else
      xrandr --output "$out" --auto --scale-from "$mode" --same-as "$internal"
    fi
  done
elif [ -n "$internal" ]; then
  anchor="$internal"
  for out in $externals; do
    xrandr --output "$internal" --auto --primary --output "$out" --auto --"$side"-of "$anchor"
    anchor="$out"  # chain multiple externals outward
  done
fi

# Re-apply per-screen zoom (rofi screen-scale menu); also fixes positions.
# Skipped when mirroring: it lays screens side by side, which would undo the mirror.
[ "$side" = mirror ] || "$HOME/.config/rofi/scripts/screen-scale.sh" apply

# Bars must be relaunched to pick up the new geometry
"$HOME/.config/polybar/launch.sh" >/dev/null 2>&1

# betterlockscreen caches its image for one monitor layout; rebuild it when the layout changes
layout_state="${XDG_STATE_HOME:-$HOME/.local/state}/lockscreen-layout"
layout=$(xrandr --listactivemonitors | tail -n +2)
if [ "$layout" != "$(cat "$layout_state" 2>/dev/null)" ] && command -v betterlockscreen >/dev/null; then
  mkdir -p "$(dirname "$layout_state")"
  (betterlockscreen -u "$HOME/Pictures/wallpapers/Nighthawks.png" --fx dimblur >/dev/null 2>&1 &&
    echo "$layout" > "$layout_state") &
fi
