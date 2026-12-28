#!/bin/sh
# Rofi clipboard history (cliphist)
item=$(cliphist list | rofi -dmenu -i -display-columns 2 -p "󰅌  Clipboard" \
  -theme "$HOME/.config/rofi/themes/clipboard.rasi") || exit 0
printf '%s' "$item" | cliphist decode | wl-copy
