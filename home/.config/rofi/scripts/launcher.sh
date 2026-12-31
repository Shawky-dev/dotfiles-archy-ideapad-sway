#!/usr/bin/env bash
## Rofi : App launcher. Alt+P pins the highlighted app to the top, or unpins it.
## Pins are saved in ../pins, one app name per line; ../helper/rofi-helper.c does the pinning.
exec ~/.config/rofi/helper/rofi.sh -show drun -kb-custom-1 "Alt+p" -theme ~/.config/rofi/themes/launcher.rasi
