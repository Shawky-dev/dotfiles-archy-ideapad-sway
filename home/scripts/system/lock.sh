#!/bin/sh
# Lock the screen with a dimmed, blurred wallpaper (built once, then cached)
pgrep -x swaylock >/dev/null && exit 0
wall="$HOME/Pictures/wallpapers/Nighthawks.png"
img="${XDG_CACHE_HOME:-$HOME/.cache}/swaylock.png"
if [ ! -s "$img" ] || [ "$wall" -nt "$img" ]; then
  magick "$wall" -resize 1920x1080^ -gravity center -extent 1920x1080 \
    -blur 0x8 -brightness-contrast -40 "$img" || rm -f "$img"
fi
set -- -f -c 1d2021 --ring-color 665c54 --key-hl-color 962b1f --inside-color 1d2021 --text-color d5c4a1
[ -s "$img" ] && set -- "$@" -s fill -i "$img"
exec swaylock "$@"
