#!/usr/bin/env bash
# Run by Sway when it starts. At boot (see /usr/local/bin/sway-session) nobody has typed a
# password yet: lock first, then let the keyboard and mouse in. Without a lock screen Sway
# ends, which leaves a text login instead of an open desktop.
boot="$XDG_RUNTIME_DIR/sway-boot"
if [[ -d $boot ]]; then
    ~/scripts/system/lock.sh
    if ! pgrep -x -u "$UID" 'gtklock|swaylock' >/dev/null; then
        swaymsg exit
        exit 1
    fi
    rm -rf "$boot"
    swaymsg -q 'input * events enabled'
fi

# The tablet's driver needs Sway, so one that was plugged in before is started here
if systemctl --user -q is-active dev-drawing_tablet.device; then
    systemctl --user restart tablet.service
fi
