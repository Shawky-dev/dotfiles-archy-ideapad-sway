#!/usr/bin/env bash
# Lock the screen with the design chosen in lock-designs.py, and return once it is locked.
# gtklock does the locking and ~/.config/gtklock/lock.c draws it. When that can't start, isn't
# ready in 5 seconds or crashes, swaylock takes over, so the screen never stays open.
pgrep -x -u "$UID" 'gtklock|swaylock' >/dev/null && exit 0

plain() { # dimmed, blurred wallpaper (built once, then cached)
    . "$HOME/.local/state/theme/colors.sh"
    local wall=$theme_wallpaper img
    img="${XDG_CACHE_HOME:-$HOME/.cache}/swaylock-$(basename "$wall").png"
    if [[ ! -s $img || $wall -nt $img ]]; then
        magick "$wall" -resize 1920x1080^ -gravity center -extent 1920x1080 \
            -blur 0x8 -brightness-contrast -40 "$img" || rm -f "$img"
    fi
    set -- -f -c "${theme_background#?}" --ring-color "${theme_muted#?}" --key-hl-color "${theme_accent#?}" \
        --inside-color "${theme_background#?}" --text-color "${theme_text#?}"
    [[ -s $img ]] && set -- "$@" -s fill -i "$img"
    swaylock "$@"
}

module="${XDG_CACHE_HOME:-$HOME/.cache}/lock-screen.so"
# (a module that can't be loaded would leave gtklock's own bare screen)
works() { python3 -c 'import ctypes, sys; ctypes.CDLL(sys.argv[1], ctypes.RTLD_LOCAL)' "$module" 2>/dev/null; }
# lock.c knows gtklock 5.0 from the inside; another version needs a look at it first
if [[ $(gtklock --version 2>/dev/null) != *"v5.0."* ]] || ! "$HOME/.config/gtklock/build.sh" || ! works; then
    plain
    exit
fi

locked=$(mktemp -u "$XDG_RUNTIME_DIR/locked.XXXXXX")
(
    gtklock --follow-focus --modules "$module" --lock-command "touch $locked" $LOCK_OPTIONS || plain
    touch "$locked"
) >/dev/null 2>&1 &

for _ in {1..100}; do
    [[ -e $locked ]] && break
    sleep 0.05
done
if [[ ! -e $locked ]]; then # stuck: stop it, and swaylock starts above
    pkill -KILL -x -P $! gtklock
    for _ in {1..60}; do [[ -e $locked ]] && break; sleep 0.05; done
fi
rm -f "$locked"
