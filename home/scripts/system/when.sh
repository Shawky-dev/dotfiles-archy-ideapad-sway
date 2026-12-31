#!/usr/bin/env bash
# when.sh locked|unlocked command...
# Starts a program once the lock screen covers the desktop at boot, or once you have typed your
# password. Before that the keyring is closed, and a program that needs it asks for the
# password a second time. Outside of boot the program starts at once.
boot="$XDG_RUNTIME_DIR/sway-boot"
until=$1
shift
while [[ -e $boot/hold.conf ]]; do sleep 0.05; done
[[ $until == unlocked && -d $boot ]] && flock -s "$boot" true
exec "$@"
