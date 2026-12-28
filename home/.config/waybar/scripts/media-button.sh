#!/bin/bash
# Icon for a media button; prints nothing when no player is running.
# Usage: media-button.sh prev|play|next   (refreshed by media.py through signal 8)
status=$(playerctl --player=playerctld,%any status 2>/dev/null)
[[ $status == Playing || $status == Paused ]] || { echo; exit 0; }
case $1 in
  prev) echo $'\uf048' ;;
  next) echo $'\uf051' ;;
  play) [[ $status == Playing ]] && echo $'\uf04c' || echo $'\uf04b' ;;
esac
