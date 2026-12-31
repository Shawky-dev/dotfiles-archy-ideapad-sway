#!/usr/bin/env bash
# Boot, login and services: the part of this setup that needs root.
#   sudo system/boot-setup.sh          apply (safe to run again)
#   sudo system/boot-setup.sh undo     put back what was there before
#   sudo system/boot-setup.sh remove-old   uninstall Proton VPN, blueberry (asks first)
# The linux-lts entry in GRUB keeps its old boot image, as a way back in.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
backup=/var/backups/dotfiles-boot
user=${SUDO_USER:-}
[[ $EUID == 0 && -n $user && $user != root ]] || { echo "Run it with sudo, from your own user." >&2; exit 1; }
home=$(getent passwd "$user" | cut -d: -f6)

say() { printf '\n\033[1m%s\033[0m\n' "$*"; }
need() { "$@" || { echo "Stopped: '$*' failed." >&2; exit 1; }; }

# Files we change that belong to packages; everything in files/ is new
changed=(/etc/pam.d/gtklock /etc/pam.d/swaylock /etc/pam.d/greetd /etc/mkinitcpio.d/linux.preset
    /etc/greetd/config.toml /etc/plymouth/plymouthd.conf)
own=(/etc/mkinitcpio-fast.conf /etc/udev/rules.d/90-drawing-tablet.rules /usr/local/bin/sway-session
    /usr/local/bin/splash-handover /etc/systemd/system/sway-boot.service /etc/pam.d/sway-boot
    /etc/systemd/system/plymouth-quit.service.d/{handover,keep-picture}.conf)

save() { # keeps the first copy only, so running twice doesn't save our own version
    local f
    mkdir -p "$backup"
    for f in "${changed[@]}"; do
        [[ -e $f && ! -e $backup$f ]] && install -D -m "$(stat -c %a "$f")" "$f" "$backup$f"
    done
    [[ -e $backup/services ]] || for s in lightdm docker NetworkManager-wait-online; do
        echo "$s $(systemctl is-enabled "$s.service" 2>/dev/null || true)"
    done > "$backup/services"
}

keyring_line() { # file, kind, options
    grep -qE "^-?$2 .*pam_gnome_keyring" "$1" || printf -- '-%s optional pam_gnome_keyring.so%s\n' "$2" "${3:+ $3}" >> "$1"
}

apply() {
    # The new Sway config is what locks the screen. Without it the desktop would open.
    grep -q 'when.sh' "$home/.config/sway/config" && [[ -x $home/scripts/system/when.sh ]] \
        || { echo "The new Sway config isn't in place yet; nothing was changed." >&2; exit 1; }

    say "Installing greetd and Plymouth"
    need pacman -S --needed --noconfirm greetd greetd-agreety plymouth
    save

    say "Copying the settings"
    ( cd "$here/files" && find . -type f -print0 | while IFS= read -r -d '' f; do
        mode=644; [[ -x $f ]] && mode=755
        install -D -m "$mode" "$f" "/${f#./}"
    done )
    # From an earlier version, which kept Sway from getting the screens
    rm -f /etc/systemd/system/plymouth-quit.service.d/keep-picture.conf
    sed -i "s/@USER@/$user/" /etc/systemd/system/sway-boot.service
    # Typing your password at the lock screen or the text login also unlocks the keyring
    keyring_line /etc/pam.d/gtklock auth
    keyring_line /etc/pam.d/swaylock auth
    keyring_line /etc/pam.d/greetd auth
    keyring_line /etc/pam.d/greetd session auto_start

    say "Building the smaller boot image (fallback and linux-lts stay as they are)"
    grep -q '^default_config=' /etc/mkinitcpio.d/linux.preset \
        || echo 'default_config="/etc/mkinitcpio-fast.conf"' >> /etc/mkinitcpio.d/linux.preset
    if ! mkinitcpio -p linux || ! list=$(lsinitcpio /boot/initramfs-linux.img) \
        || ! grep -q 'amdgpu\.ko' <<< "$list" || ! grep -q 'plymouthd' <<< "$list"; then
        echo "The new boot image isn't right; going back." >&2
        undo
        exit 1
    fi
    ls -lh /boot/initramfs-linux*.img

    say "Services"
    systemctl daemon-reload
    udevadm control --reload
    systemctl disable NetworkManager-wait-online.service
    # Docker starts the first time something uses it. What runs now keeps running.
    systemctl disable docker.service
    systemctl enable docker.socket
    # --now is left out on purpose: your session is running under LightDM
    systemctl disable lightdm.service greetd.service
    systemctl enable sway-boot.service

    say "Done. Reboot to see it."
    echo "If something is wrong: pick linux-lts in GRUB, or press Ctrl+Alt+F2 and log in, then run"
    echo "  sudo $here/boot-setup.sh undo"
}

undo() {
    [[ -d $backup ]] || { echo "Nothing to undo."; exit 1; }
    say "Putting the old setup back"
    local f state service
    for f in "${changed[@]}"; do
        [[ -e $backup$f ]] && install -m "$(stat -c %a "$backup$f")" "$backup$f" "$f"
    done
    systemctl disable sway-boot.service greetd.service docker.socket || true
    rm -f "${own[@]}"
    systemctl daemon-reload
    udevadm control --reload
    while read -r service state; do
        [[ $state != enabled ]] || systemctl enable "$service.service" || true
    done < "$backup/services"
    mkinitcpio -p linux
    say "Done. Reboot."
}

remove_old() {
    local p old=()
    for p in proton-vpn-gtk-app proton-vpn-daemon python-proton-vpn-api-core python-proton-keyring-linux \
        python-proton-core blueberry; do
        pacman -Qq "$p" &>/dev/null && old+=("$p")
    done
    (( ${#old[@]} )) || { echo "Already gone."; return; }
    # Only these: "with dependencies" would also take clang and numpy
    systemctl disable --now proton.VPN.service 2>/dev/null || true
    pacman -Rn "${old[@]}"
}

case ${1:-apply} in
    apply) apply ;;
    undo) undo ;;
    remove-old) remove_old ;;
    *) sed -n '2,6s/^# \{0,1\}//p' "${BASH_SOURCE[0]}"; exit 1 ;;
esac
