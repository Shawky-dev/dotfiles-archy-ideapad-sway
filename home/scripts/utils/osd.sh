#!/usr/bin/env bash
# Shows the volume or the brightness after a key changed it (see notifications.py)
# Usage: osd.sh volume|mic|brightness
case $1 in
  volume|mic)
    [[ $1 == mic ]] && what=SOURCE icons=(󰍬 󰍭) || what=SINK icons=(󰕾 󰝟)
    read -r _ level muted < <(wpctl get-volume "@DEFAULT_AUDIO_$what@")
    value=$(awk -v l="$level" 'BEGIN { printf "%d", l * 100 + 0.5 }')
    icon=${icons[0]}; [[ $muted ]] && icon=${icons[1]} value=0 ;;
  brightness)
    icon=󰃠; value=$(brightnessctl -m | cut -d, -f4 | tr -d %) ;;
  *) exit 1 ;;
esac
notify-send -a OSD -u low -t 1500 -h "int:value:$value" -h "string:x-dunst-stack-tag:$1" "$icon $1"
