#!/usr/bin/env bash
## Start waybar, after building the plugins that are new or changed. Without a compiler
## the bar still works, it just doesn't move.
cd || exit
mkdir -p "$HOME/.cache"
for src in "$HOME"/.config/waybar/plugins/*.c; do
    name=$(basename "$src" .c)
    lib="$HOME/.cache/waybar-$name.so"
    if [[ ! -s $lib || $src -nt $lib ]]; then
        cc -O2 -shared -fPIC -o "$lib.new" "$src" $(pkg-config --cflags --libs gtk+-3.0 libpulse-simple) -lm 2>/dev/null \
            && mv "$lib.new" "$lib"
    fi
done
exec waybar "$@"
