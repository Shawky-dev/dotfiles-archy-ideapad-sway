#!/usr/bin/env bash
# Warns when the battery runs low: at 20%, then urgently at 10% and 5%.
# UPower turns the laptop off at 2% (PercentageAction in /etc/UPower/UPower.conf).
# Started by sway. To try it: BATTERY=/some/folder EVERY=1 battery-warning.sh

battery=${BATTERY:-/sys/class/power_supply/BAT1}
warned=100 id=

say() { id=$(notify-send -p ${id:+-r "$id"} -a Battery "$@"); }

# "about 25 minutes left", or nothing while the battery doesn't know
time_left() {
    local energy power minutes
    read -r energy < "$battery/energy_now"; read -r power < "$battery/power_now"
    (( power > 0 )) || return
    minutes=$(( energy * 60 / power ))
    (( minutes >= 60 )) && echo ", about $(( minutes / 60 )) h $(( minutes % 60 )) min left" || echo ", about $minutes min left"
} 2>/dev/null

while [[ -r $battery/capacity ]]; do
    read -r level < "$battery/capacity"; read -r status < "$battery/status"
    if [[ $status == Discharging ]]; then
        for step in 5 10 20; do
            (( level <= step )) || continue
            if (( step < warned )); then
                warned=$step
                case $step in
                    20) say "󰁻 Battery low" "$level%$(time_left)" ;;
                    10) say -u critical "󰁺 Battery very low" "$level%$(time_left). Plug in soon." ;;
                    5)  say -u critical "󰂃 Plug in now" "$level%$(time_left). The laptop turns off at 2%, save your work." ;;
                esac
            fi
            break
        done
    elif (( warned < 100 )); then
        say -t 3000 "󰂄 Plugged in" "$level%"  # takes the place of the warning
        warned=100 id=
    fi
    sleep "${EVERY:-30}"
done
