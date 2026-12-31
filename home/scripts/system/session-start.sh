#!/usr/bin/env bash
# Run by Sway when it starts. At boot (see /usr/local/bin/sway-session) nobody has typed a
# password yet: lock first, then let the keyboard and mouse in. Without a lock screen Sway
# ends, which leaves a text login instead of an open desktop.
boot="$XDG_RUNTIME_DIR/sway-boot"
if [[ -d $boot ]]; then
    exec 9<"$boot" && flock 9 # held until you unlock; when.sh waits for it
    ~/scripts/system/lock.sh 9<&-
    if ! pgrep -x -u "$UID" 'gtklock|swaylock' >/dev/null; then
        touch "$XDG_RUNTIME_DIR/splash-failed"
        swaymsg exit
        exit 1
    fi
    touch "$XDG_RUNTIME_DIR/splash-covered"
    swaymsg -q 'input * events enabled'
    sleep 0.5 # it counts as locked a moment before it has drawn
    rm -f "$boot/hold.conf"
    while pgrep -x -u "$UID" 'gtklock|swaylock' >/dev/null; do
        pidwait -x -u "$UID" 'gtklock|swaylock'
    done
    pkill -u "$UID" -f 'swaybg .*/cover.png'
    rm -rf "$boot"
    exec 9<&-
fi

# The tablet's driver needs Sway, so one that was plugged in before is started here
if systemctl --user -q is-active dev-drawing_tablet.device; then
    systemctl --user restart tablet.service
fi
