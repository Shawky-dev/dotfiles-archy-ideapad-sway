#!/usr/bin/env bash
## Start waybar, after building glide.c if it is new or changed. Without a compiler
## the bar still works, the red just jumps instead of sliding.
cd || exit
src="$HOME/.config/waybar/glide/glide.c"
lib="$HOME/.cache/waybar-glide.so"
if [[ ! -s $lib || $src -nt $lib ]]; then
    mkdir -p "$HOME/.cache"
    cc -O2 -shared -fPIC -o "$lib.new" "$src" $(pkg-config --cflags --libs gtk+-3.0) -lm 2>/dev/null \
        && mv "$lib.new" "$lib"
fi
exec waybar "$@"
