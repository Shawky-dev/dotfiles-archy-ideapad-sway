#!/usr/bin/env bash

# Dotfiles installer for Shawky's Arch + Sway setup.
# Installs packages actually referenced by the repo, optional AUR extras,
# fonts used by the active themes, wallpapers, and executable bits.

set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
BLUE='\033[0;34m'
NC='\033[0m'

PACMAN_PACKAGES=(
    base-devel
    git
    curl
    wget
    unzip
    bc
    jq
    gnome-keyring
    pipewire-pulse
    wireplumber
    pavucontrol
    playerctl
    polkit-gnome
    network-manager-applet
    blueman
    bluez-utils
    swaybg
    gtklock
    swaylock
    swayidle
    waybar
    xorg-xwayland
    xorg-xhost
    xdg-desktop-portal-wlr
    xdg-desktop-portal-gtk
    wl-clipboard
    cliphist
    grim
    slurp
    satty
    wl-mirror
    wayvnc
    openssl
    openssh
    gtk-layer-shell
    gst-plugins-good
    gst-plugins-bad-libs
    python-numpy
    python-gobject
    python-cairo
    python-websocket-client
    json-glib
    rust
    greetd
    plymouth
    xdg-utils
    imagemagick
    libnotify
    pacman-contrib
    github-cli
    easyeffects
    rofi
    dunst
    kitty
    tmux
    btop
    dolphin
    kdegraphics-thumbnailers
    ffmpegthumbs
    zsh
    zsh-completions
    zsh-autosuggestions
    zsh-syntax-highlighting
    starship
    zoxide
    fzf
    fastfetch
    bat
    neovim
    python
    python-pip
    pkgfile
    xdg-user-dirs
    viewnior
    brightnessctl
    tesseract
    tesseract-data-eng
    ffmpeg
    zathura
    zathura-pdf-mupdf
    vlc
    acpi
    acpi_call
    cpupower
    power-profiles-daemon
    docker
    ttf-iosevka-nerd
    ttf-jetbrains-mono-nerd
    ttf-nerd-fonts-symbols
    noto-fonts
    noto-fonts-extra
    noto-fonts-emoji
    breeze
    breeze-gtk
    breeze-icons
    libsecret
    seahorse
    python-i3ipc
    firefox
    stow
)

REQUIRED_AUR_PACKAGES=(
    swayfx
    fzf-tab-git
    visual-studio-code-bin
    opentabletdriver
)

OPTIONAL_AUR_PACKAGES=(
    ttf-feather
    ttf-grape-nuts
)

print_section() {
    echo -e "${BLUE}$1${NC}"
}

warn() {
    echo -e "${YELLOW}$1${NC}"
}

ensure_paru() {
    if command -v paru >/dev/null 2>&1; then
        return
    fi

    print_section "Installing paru..."
    sudo pacman -S --needed --noconfirm base-devel git

    local build_dir="/tmp/paru"
    rm -rf "$build_dir"
    git clone https://aur.archlinux.org/paru.git "$build_dir"
    (
        cd "$build_dir"
        makepkg -si --noconfirm
    )
}

install_pacman_packages() {
    print_section "Updating system..."
    sudo pacman -Syu --noconfirm

    print_section "Installing official repo packages..."
    sudo pacman -S --needed --noconfirm "${PACMAN_PACKAGES[@]}"
}

install_aur_packages() {
    print_section "Installing required AUR packages..."
    paru -S --needed --noconfirm "${REQUIRED_AUR_PACKAGES[@]}"

    print_section "Installing optional AUR packages when available..."
    local pkg
    for pkg in "${OPTIONAL_AUR_PACKAGES[@]}"; do
        if paru -S --needed --noconfirm "$pkg"; then
            :
        else
            warn "Skipping optional AUR package: $pkg"
        fi
    done
}

prepare_directories() {
    print_section "Creating runtime directories..."

    mkdir -p \
        "$HOME/Pictures/wallpapers" \
        "$HOME/Pictures/Screenshots" \
        "$HOME/Pictures/OCR" \
        "$HOME/.local/share/cheatsheets" \
        "$HOME/.local/share/i3-sessions"

    xdg-user-dirs-update || true
    fc-cache -fv >/dev/null 2>&1 || true
}

download_wallpapers() {
    print_section "Downloading wallpapers if needed..."

    if [ -d "$HOME/Pictures/wallpapers" ] && [ -n "$(ls -A "$HOME/Pictures/wallpapers" 2>/dev/null)" ]; then
        echo "Wallpaper directory already has content. Skipping download."
        return
    fi

    local tmp_dir="/tmp/wallpapers-temp"
    rm -rf "$tmp_dir"
    git clone https://github.com/Shawky-dev/wallpapers.git "$tmp_dir"
    cp -r "$tmp_dir"/. "$HOME/Pictures/wallpapers/"
    rm -rf "$tmp_dir"

    echo "Wallpapers downloaded to $HOME/Pictures/wallpapers/"
}

chmod_repo_scripts() {
    print_section "Making repo scripts executable..."

    find "$ROOT_DIR" -type f \
        \( -name "*.sh" -o -path "*/scripts/*" \) \
        -exec chmod +x {} +
}

chmod_deployed_scripts() {
    print_section "Making deployed scripts executable when present..."

    if [ -d "$HOME/.config" ]; then
        find "$HOME/.config" -type f -name "*.sh" -exec chmod +x {} + 2>/dev/null || true
    fi

    if [ -d "$HOME/scripts" ]; then
        find "$HOME/scripts" -type f -exec chmod +x {} + 2>/dev/null || true
    fi
}

disable_pc_speaker() {
    # The PC speaker beeps loudly on errors (login screen, Firefox find) and ignores the volume
    print_section "Disabling the PC speaker beep..."
    echo "blacklist pcspkr" | sudo tee /etc/modprobe.d/nobeep.conf >/dev/null
    sudo rmmod pcspkr 2>/dev/null || true
}

stow_dotfiles() {
    print_section "Stowing dotfiles into \$HOME..."
    stow -d "$ROOT_DIR" -t "$HOME" home
}

set_default_theme() {
    # The configs read their colours from generated files, so make them before the first login
    if [ ! -f "$HOME/.local/state/theme/current" ]; then
        print_section "Setting the default theme..."
        "$HOME/scripts/display/theme.py" set gruvbox
    fi
}

set_file_manager() {
    # KDE apps rewrite kdeglobals themselves, so it is set here and not kept in the repo
    print_section "Setting up Dolphin..."
    xdg-mime default org.kde.dolphin.desktop inode/directory
    kwriteconfig6 --file kdeglobals --group UiSettings --key ColorScheme current-theme
    kwriteconfig6 --file kdeglobals --group Icons --key Theme breeze-dark
}

link_firefox_profile() {
    # Profiles have random folder names, so stow cannot reach them. The styles are made by theme.py.
    local base="$HOME/.config/mozilla/firefox" profile dir state="$HOME/.local/state/theme"
    [ -f "$base/profiles.ini" ] || base="$HOME/.mozilla/firefox"
    if [ ! -f "$base/profiles.ini" ]; then
        warn "No Firefox profile yet; start Firefox once, then rerun setup.sh to link its colours."
        return
    fi
    profile="$(awk -F= '/^\[Install/{f=1} f && /^Default=/{print $2; exit}' "$base/profiles.ini")"
    dir="$base/$profile"
    if [ -z "$profile" ] || [ ! -d "$dir" ]; then
        warn "Firefox's default profile not found; skipping its colours."
        return
    fi

    print_section "Linking the Firefox colours into $dir..."
    if [ -e "$dir/chrome" ] && [ ! -L "$dir/chrome/userChrome.css" ]; then
        mv "$dir/chrome" "$dir/chrome.bak.$(date +%s)"
    fi
    mkdir -p "$dir/chrome"
    ln -sf "$state/firefox-colors.css" "$dir/chrome/colors.css"
    ln -sf "$state/firefox-chrome.css" "$dir/chrome/userChrome.css"
    ln -sf "$state/firefox-content.css" "$dir/chrome/userContent.css"
    # Firefox ignores the chrome folder without this
    local pref='user_pref("toolkit.legacyUserProfileCustomizations.stylesheets", true);'
    grep -qsF "$pref" "$dir/user.js" || echo "$pref" >> "$dir/user.js"
}

link_librewolf_profile() {
    # Firefox-style profiles have random folder names, so stow cannot reach them.
    # Point the default profile's chrome/ and user.js at ~/.config/browser_stuff instead.
    local base="$HOME/.config/librewolf/librewolf"
    local ini="$base/profiles.ini"

    if [ ! -f "$ini" ]; then
        warn "No LibreWolf profile yet; start LibreWolf once, then rerun setup.sh to link the browser theme."
        return
    fi

    local profile
    profile="$(awk -F= '/^\[Install/{f=1} f && /^Default=/{print $2; exit}' "$ini")"
    if [ -z "$profile" ]; then
        profile="$(awk -F= '/^Path=/{print $2; exit}' "$ini")"
    fi

    local dir="$base/$profile"
    if [ ! -d "$dir" ]; then
        warn "LibreWolf profile $dir not found; skipping browser theme."
        return
    fi

    print_section "Linking LibreWolf theme into $dir..."
    if [ -e "$dir/chrome" ] && [ ! -L "$dir/chrome" ]; then
        mv "$dir/chrome" "$dir/chrome.bak.$(date +%s)"
    fi
    ln -sfn "$HOME/.config/browser_stuff/chrome" "$dir/chrome"
    ln -sf "$HOME/.config/browser_stuff/user.js" "$dir/user.js"

    echo "Sidebery styles live in ~/.config/browser_stuff/sidebery-sidebar.css;"
    echo "paste them into Sidebery settings > Styles editor > Sidebar."
}

set_default_browser() {
    print_section "Setting LibreWolf as the default browser..."
    xdg-settings set default-web-browser librewolf.desktop || true

    local mime
    for mime in text/html application/xhtml+xml \
        x-scheme-handler/http x-scheme-handler/https \
        x-scheme-handler/about x-scheme-handler/unknown; do
        xdg-mime default librewolf.desktop "$mime"
    done
}

set_default_shell() {
    local zsh_path
    zsh_path="$(command -v zsh)"

    if [ -z "$zsh_path" ]; then
        warn "zsh is not installed; skipping default shell change."
        return
    fi

    if [ "${SHELL:-}" = "$zsh_path" ]; then
        echo "Default shell is already set to zsh."
        return
    fi

    print_section "Setting zsh as the default shell..."
    chsh -s "$zsh_path" "$USER"
}

print_summary() {
    echo -e "${GREEN}"
    echo "================================================"
    echo "INSTALLATION COMPLETE"
    echo "================================================"
    echo -e "${NC}"
    echo "Installed packages used by the sway, waybar, rofi, zsh, and helper scripts."
    echo "Installed the main Nerd Fonts and Noto fonts referenced by the repo."
    echo "Ensured script execute bits are set in both the repo and deployed config paths."
    echo
    echo "Next steps:"
    echo "1. Log out and back in so the shell, fonts, and desktop services fully refresh."
    echo "2. Run 'p10k configure' if you want to regenerate your prompt."
    echo "3. If LibreWolf had never been opened, open it once and rerun setup.sh to link the browser theme."
    echo
    warn "Optional theme fonts such as feather/Grape Nuts are attempted from AUR and may be skipped if unavailable."
}

echo -e "${GREEN}Installing dotfiles packages and runtime dependencies...${NC}"

ensure_paru
install_pacman_packages
install_aur_packages
prepare_directories
download_wallpapers
chmod_repo_scripts
chmod_deployed_scripts
disable_pc_speaker
stow_dotfiles
set_default_theme
set_file_manager
link_firefox_profile
link_librewolf_profile
set_default_browser
set_default_shell
print_summary
