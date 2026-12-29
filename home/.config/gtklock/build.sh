#!/usr/bin/env bash
## Build the lock screen's module and the program that makes the menu's pictures, if they are
## missing or older than lock.c. Fails when there is no working module.
src="$HOME/.config/gtklock/lock.c"
cache="${XDG_CACHE_HOME:-$HOME/.cache}"
mkdir -p "$cache"

build() { # file, options
    [[ -s $1 && ! $src -nt $1 ]] && return
    cc -O2 "${@:2}" -o "$1.new" "$src" $(pkg-config --cflags --libs gtk+-3.0) -lm 2>/dev/null && mv "$1.new" "$1"
}
build "$cache/lock-screen.so" -shared -fPIC &
build "$cache/lock-preview" -DPREVIEW
wait $!
