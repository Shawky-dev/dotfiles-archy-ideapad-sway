#!/usr/bin/env bash

## Rofi : Per-screen zoom (Sway output scale)
#
## Usage: screen-scale.sh          open the menu
##        screen-scale.sh apply    re-apply saved zoom levels (same as scripts/display/monitor-layout.py)

theme="$HOME/.config/rofi/themes/menu.rasi"
state="${XDG_STATE_HOME:-$HOME/.local/state}/screen-scale"
step=10
presets=(100 110 125 150 175 200)

# Active outputs as "name modeW modeH mmW mmH x"
outputs() {
	# Sway doesn't report the physical size; read it (in cm) from the EDID
	local name w h x cw ch
	swaymsg -t get_outputs -r | jq -r '.[] | select(.active) | "\(.name) \(.current_mode.width) \(.current_mode.height) \(.rect.x)"' |
	while read -r name w h x; do
		read -r cw ch < <(cat /sys/class/drm/card*-"$name"/edid 2>/dev/null | od -An -tu1 -j21 -N2)
		echo "$name $w $h $(( ${cw:-0} * 10 )) $(( ${ch:-0} * 10 )) $x"
	done | sort -k6 -n
}

zoom_of() {
	local z
	z="$(awk -v n="$1" '$1 == n {print $2}' "$state" 2>/dev/null)"
	echo "${z:-100}"
}

apply() {
	"$HOME/scripts/display/monitor-layout.py"
}

set_zoom() {
	local z=$2
	(( z < 50 )) && z=50
	(( z > 300 )) && z=300
	mkdir -p "$(dirname "$state")"
	{ grep -v "^$1 " "$state" 2>/dev/null; (( z != 100 )) && echo "$1 $z"; } > "$state.tmp"
	mv "$state.tmp" "$state"
	apply
}

# Adjust one screen; stays open so you can keep pressing Bigger/Smaller
screen_menu() {
	local name=$1 row=0 w h mmw mmh z o ow oh omw omh pos labels actions i
	read -r _ w h mmw mmh _ < <(outputs | awk -v n="$name" '$1 == n')
	while :; do
		z="$(zoom_of "$name")"
		labels=("  Bigger  (+$step%)" "  Smaller (-$step%)")
		actions=($(( z + step )) $(( z - step )))
		# Zoom that makes this screen's text the same physical size as another's
		while read -r o ow oh omw omh pos; do
			[[ $o == "$name" ]] && continue
			(( mmw > 0 && omw > 0 )) || continue
			i=$(( (w * omw * 100 + mmw * ow / 2) / (mmw * ow) ))
			labels+=("󰹑  Match $o size  ($i%)"); actions+=("$i")
		done < <(outputs)
		for i in "${presets[@]}"; do
			labels+=("󰍉  $i%$( (( i == z )) && echo '  (current)')"); actions+=("$i")
		done
		labels+=("  Back"); actions+=(back)

		row="$(printf '%s\n' "${labels[@]}" | ~/.config/rofi/helper/rofi.sh -dmenu -i -format i \
			-selected-row "$row" -no-custom \
			-p "󰍹  $name · $z%" -theme "$theme")" || exit 0
		[[ ${actions[row]} == back ]] && return
		set_zoom "$name" "${actions[row]}"
	done
}

main_menu() {
	local names labels choice name w h mmw mmh pos
	while :; do
		names=(); labels=()
		while read -r name w h mmw mmh pos; do
			names+=("$name")
			labels+=("󰍹  $name   ${w}x${h}   zoom $(zoom_of "$name")%")
		done < <(outputs)
		labels+=("󰑓  Reset all to 100%")

		choice="$(printf '%s\n' "${labels[@]}" | ~/.config/rofi/helper/rofi.sh -dmenu -i -format i -no-custom \
			-p "󰍹  Screen scale" -theme "$theme")" || exit 0
		if (( choice == ${#names[@]} )); then
			rm -f "$state"
			apply
		else
			screen_menu "${names[choice]}"
		fi
	done
}

case "$1" in
	apply)     apply ;;
	""|menu)   main_menu ;;
	*)         echo "usage: $0 [menu|apply]" >&2; exit 1 ;;
esac
