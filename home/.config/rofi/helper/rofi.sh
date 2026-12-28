#!/usr/bin/env bash
## rofi with motion and no icon flash (see rofi-helper.c). Same options as
## rofi. The helper is built on first use; without a compiler this is just plain rofi.

src="$HOME/.config/rofi/helper/rofi-helper.c"
lib="${XDG_CACHE_HOME:-$HOME/.cache}/rofi-helper.so"
if [[ ! -s $lib || $src -nt $lib ]]; then
    cc -O2 -shared -fPIC -o "$lib.new" "$src" $(pkg-config --cflags --libs glib-2.0 cairo wayland-client) -lm 2>/dev/null \
        && mv "$lib.new" "$lib"
fi
[[ -s $lib ]] && export LD_PRELOAD="$lib"
exec rofi "$@"
