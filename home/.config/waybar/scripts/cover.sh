#!/bin/bash
# Path of the current album cover for waybar's image module. Without one it prints "none", which
# is no file and clears it: on empty output waybar keeps showing the last cover.
# Web art goes to RAM ($XDG_RUNTIME_DIR), keeping only the current song's file.
none() { echo none; exit 0; }
[[ $(playerctl --player=playerctld,%any status 2>/dev/null) =~ ^(Playing|Paused)$ ]] || none
# Some players send a new song first and its cover a moment later. Wait for it, so the old
# cover can fade into the new one.
for _ in {1..10}; do
  url=$(playerctl --player=playerctld,%any metadata mpris:artUrl 2>/dev/null)
  [[ $url ]] && break
  sleep 0.15
done
case $url in
  file://*) path=${url#file://}; printf '%b\n' "${path//%/\\x}" ;;
  http*)
    dir="$XDG_RUNTIME_DIR/waybar-cover"; mkdir -p "$dir"
    file="$dir/$(printf %s "$url" | md5sum | cut -c1-16)"
    if [[ ! -s $file ]]; then
      tmp=$(mktemp "$dir/tmp.XXXXXX")
      curl -fsSL --proto '=http,https' --max-time 3 --retry 1 --max-filesize 2000000 -o "$tmp" -- "$url" && mv "$tmp" "$file" || { rm -f "$tmp"; none; }
      find "$dir" -type f ! -path "$file" -mmin +1 -delete
    fi
    echo "$file" ;;
  *) none ;;
esac
