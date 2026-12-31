#!/usr/bin/env bash
# Sway runs this instead of swaybg at boot, so the wallpaper doesn't show before the lock screen
exec ~/scripts/system/when.sh locked swaybg "$@"
