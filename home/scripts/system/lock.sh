#!/bin/sh
# Lock the screen with a dimmed, blurred wallpaper (built once, then cached)
pgrep -x swaylock >/dev/null && exit 0
. "$HOME/.local/state/theme/colors.sh"
wall="$theme_wallpaper"
img="${XDG_CACHE_HOME:-$HOME/.cache}/swaylock-$(basename "$wall").png"
if [ ! -s "$img" ] || [ "$wall" -nt "$img" ]; then
  magick "$wall" -resize 1920x1080^ -gravity center -extent 1920x1080 \
    -blur 0x8 -brightness-contrast -40 "$img" || rm -f "$img"
fi
set -- -f -c "${theme_background#?}" --ring-color "${theme_muted#?}" --key-hl-color "${theme_accent#?}" \
  --inside-color "${theme_background#?}" --text-color "${theme_text#?}"
[ -s "$img" ] && set -- "$@" -s fill -i "$img"
exec swaylock "$@"
