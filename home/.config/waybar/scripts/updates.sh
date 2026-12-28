#!/bin/sh
# Pending updates (repos + AUR); prints nothing when up to date.
# One check runs at a time and is reused for 5 minutes: checkupdates fails when
# the bars on both screens run it at once.
cache="${XDG_RUNTIME_DIR:-/tmp}/waybar-updates"
exec 9>"$cache.lock"
flock 9
if [ -z "$(find "$cache" -mmin -5 2>/dev/null)" ]; then
  echo $(( $(checkupdates 2>/dev/null | wc -l) + $(paru -Qua 2>/dev/null | wc -l) )) > "$cache"
fi
n=$(cat "$cache")
[ "$n" -gt 0 ] && echo "󰏖 $n" || echo
