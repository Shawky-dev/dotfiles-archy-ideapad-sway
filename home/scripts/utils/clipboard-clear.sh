#!/usr/bin/env bash
# Clear the clipboard and its history
cliphist wipe
wl-copy --clear
wl-copy --primary --clear
notify-send "Clipboard history cleared"
