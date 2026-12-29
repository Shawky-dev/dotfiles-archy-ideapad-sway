#!/bin/bash
# Icon for a media button, or a bracket around them; prints nothing when no player is running.
# Usage: media-button.sh prev|play|next|open|close   (refreshed by media.py through signal 8)
status=$(playerctl --player=playerctld,%any status 2>/dev/null)
[[ $status == Playing || $status == Paused ]] || { echo; exit 0; }
case $1 in
  prev) echo $'\uf048' ;;
  next) echo $'\uf051' ;;
  open) echo '[' ;;
  close) echo ']' ;;
  play) [[ $status == Playing ]] && echo $'\uf04c' || echo $'\uf04b' ;;
esac
