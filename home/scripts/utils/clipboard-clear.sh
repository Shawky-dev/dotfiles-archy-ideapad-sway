#!/usr/bin/env bash
if [ -n "$WAYLAND_DISPLAY" ]; then
    cliphist wipe
    wl-copy --clear
    wl-copy --primary --clear
    notify-send "Clipboard history cleared"
    exit
fi
# Clear copyq history
copyq remove $(seq 0 $(copyq count))
# Clear system clipboard
xclip -selection clipboard -i /dev/null
xclip -selection primary -i /dev/null
notify-send "Clipboard history cleared"
