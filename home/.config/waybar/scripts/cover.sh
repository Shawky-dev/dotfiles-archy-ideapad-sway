#!/bin/bash
# Path of the current album cover for waybar's image module (nothing = hidden).
# Web art goes to RAM ($XDG_RUNTIME_DIR), keeping only the current song's file.
[[ $(playerctl --player=playerctld,%any status 2>/dev/null) =~ ^(Playing|Paused)$ ]] || exit 0
url=$(playerctl --player=playerctld,%any metadata mpris:artUrl 2>/dev/null)
case $url in
  file://*) path=${url#file://}; printf '%b\n' "${path//%/\\x}" ;;
  http*)
    dir="$XDG_RUNTIME_DIR/waybar-cover"; mkdir -p "$dir"
    file="$dir/$(printf %s "$url" | md5sum | cut -c1-16)"
    if [[ ! -s $file ]]; then
      tmp=$(mktemp "$dir/tmp.XXXXXX")
      curl -fsSL --proto '=http,https' --max-time 3 --max-filesize 2000000 -o "$tmp" -- "$url" && mv "$tmp" "$file" || { rm -f "$tmp"; exit 0; }
      find "$dir" -type f ! -path "$file" -mmin +1 -delete
    fi
    echo "$file" ;;
esac
