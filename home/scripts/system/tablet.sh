#!/usr/bin/env bash
# Turn the drawing tablet's driver on or off by hand. It also follows the plug by itself.
# rofi-args: on|off
case $1 in
    on) systemctl --user start opentabletdriver.service && notify-send "󰏫 Tablet driver on" ;;
    off) systemctl --user stop opentabletdriver.service && notify-send "󰏫 Tablet driver off" ;;
    *) echo "usage: tablet.sh on|off"; exit 1 ;;
esac
