#!/usr/bin/env bash

## Rofi : App launcher
## instant-icons stops the icons and banner from popping in after the window opens.
## It's built on first use; without a compiler the launcher works, just with the flash.

src="$HOME/.config/rofi/scripts/instant-icons.c"
lib="${XDG_CACHE_HOME:-$HOME/.cache}/rofi-instant-icons.so"
if [[ ! -s $lib || $src -nt $lib ]]; then
    cc -O2 -shared -fPIC -o "$lib.new" "$src" $(pkg-config --cflags --libs glib-2.0) 2>/dev/null \
        && mv "$lib.new" "$lib"
fi
[[ -s $lib ]] && export LD_PRELOAD="$lib"

exec rofi -show drun -theme "$HOME/.config/rofi/themes/launcher.rasi"
