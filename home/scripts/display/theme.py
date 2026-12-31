#!/usr/bin/env python3
"""Switch the colours and wallpaper of the whole desktop.

  theme                      show the themes; * marks the current one
  theme set <name>           switch to a theme
  theme wallpaper <image>    change the current theme's wallpaper
  theme new <image> [name]   draft a theme from an image's colours
  theme menu                 pick a theme in rofi

A theme is ~/.config/theme/themes/<name>.toml. Every file in ~/.config/theme/templates
is filled in with its colours and written to ~/.local/state/theme, where the apps read it.
"""
import colorsys
import json
import re
import subprocess as sp
import sys
import tomllib
from pathlib import Path

import gtk_theme

HOME = Path.home()
CONF = HOME / ".config/theme"
STATE = HOME / ".local/state/theme"
CURRENT = STATE / "current"
# Apps that only read their own folder get a link to the generated file
LINKS = {
    "dunst.conf": HOME / ".config/dunst/dunstrc.d/50-theme.conf",
    "btop.theme": HOME / ".config/btop/themes/current.theme",
    "kde.colors": HOME / ".local/share/color-schemes/current-theme.colors",
    "gtk": HOME / ".local/share/themes/current-theme",
    "icons": HOME / ".local/share/icons/current-theme",
}
FALLBACK = {
    "danger_background": "background", "panel": "surface", "faint": "muted", "base": "background",
    "cream": "text", "aqua": "good", "purple": "accent", "red_dim": "danger", "green_dim": "good",
    "yellow_dim": "notice", "blue_dim": "info", "aqua_dim": "good", "orange_dim": "warning",
}
REQUIRED = ["background", "surface", "muted", "soft", "text", "bright", "accent",
            "info", "good", "notice", "warning", "danger"]
# Redraws the boot menu, if it is installed: github.com/Shawky-dev/grub, themed/install.sh
GRUB = Path("/usr/local/bin/grub-theme")
BANNER = "1120x284"  # menu banner, twice its size on screen so it stays sharp when zoomed
HEX = re.compile(r"#[0-9a-fA-F]{6}")


def theme_file(name):
    path = CONF / "themes" / f"{name}.toml"
    if not path.is_file():
        sys.exit(f"No theme called '{name}'. Themes: {', '.join(names())}")
    return path


def names():
    return sorted(p.stem for p in (CONF / "themes").glob("*.toml"))


def current():
    return CURRENT.read_text().strip() if CURRENT.exists() else None


def load(name):
    """The theme as one flat dict: accent, terminal.cursor, terminal.0, wallpaper..."""
    data = tomllib.loads(theme_file(name).read_text())
    colors = data.get("colors", {}) | data.get("extra", {})
    if missing := [k for k in REQUIRED if k not in colors]:
        sys.exit(f"{name}: missing colours: {', '.join(missing)}")
    for key, source in FALLBACK.items():
        colors.setdefault(key, colors[source])
    terminal = dict(data.get("terminal", {}))
    for i, color in enumerate(terminal.pop("palette", [])):
        terminal[str(i)] = color
    colors |= {f"terminal.{k}": v for k, v in terminal.items()}
    if bad := [f"{k} = {v}" for k, v in colors.items() if not HEX.fullmatch(str(v))]:
        sys.exit(f"{name}: colours must look like #962b1f: {', '.join(bad)}")
    wallpaper = Path(data.get("wallpaper", "")).expanduser()
    if not wallpaper.is_file():
        sys.exit(f"{name}: wallpaper not found: {wallpaper}")
    return colors | {"wallpaper": str(wallpaper), "banner": str(STATE / "banner.png"),
                     "banner_crop": str(data.get("banner", ""))}


def render(theme):
    """Fill in every template first, so a mistake in one changes nothing."""
    def value(match):
        if match[1] not in theme:
            raise KeyError(match[1])
        return theme[match[1]]

    files = {}
    for path in sorted((CONF / "templates").iterdir()):
        try:
            files[path.name] = re.sub(r"\{\{([\w.]+)\}\}", value, path.read_text())
        except KeyError as e:
            sys.exit(f"{path.name} needs the colour {e}, which this theme doesn't have")
    files["colors.json"] = json.dumps(theme, indent=1)
    # For shell scripts: $theme_accent, $theme_wallpaper...
    files["colors.sh"] = "".join(f"theme_{k}='{v}'\n" for k, v in theme.items() if "." not in k)
    return files


def make_banner(theme):
    """Cut the strip shown above every rofi menu out of the wallpaper."""
    crop = ["-crop", theme["banner_crop"], "+repage"] if theme["banner_crop"] else []
    tmp = STATE / ".banner.new.png"
    if quiet("magick", theme["wallpaper"], *crop, "-resize", f"{BANNER}^", "-gravity", "center",
             "-extent", BANNER, str(tmp)):
        print("Couldn't make the menu banner from the wallpaper", file=sys.stderr)
    else:
        tmp.replace(STATE / "banner.png")


def quiet(*cmd):
    try:
        return sp.run(cmd, stdout=sp.DEVNULL, stderr=sp.DEVNULL, timeout=5).returncode
    except (FileNotFoundError, sp.TimeoutExpired):
        return 1


def set_theme(name):
    theme = load(name)
    files = render(theme)
    STATE.mkdir(parents=True, exist_ok=True)
    make_banner(theme)
    for filename, text in files.items():
        tmp = STATE / f".{filename}.new"
        tmp.write_text(text)
        tmp.replace(STATE / filename)
    made = {f"gtk/{version}/gtk.css": css for version, css in gtk_theme.themes(theme).items()}
    made |= {f"icons/{path}": text for path, text in gtk_theme.icons(theme).items()}
    for filename, text in made.items():
        path = STATE / filename
        path.parent.mkdir(parents=True, exist_ok=True)
        tmp = path.with_name(f".{path.name}.new")
        tmp.write_text(text)
        tmp.replace(path)
    CURRENT.write_text(name + "\n")
    for source, link in LINKS.items():
        link.parent.mkdir(parents=True, exist_ok=True)
        if link.is_symlink() or not link.exists():
            link.unlink(missing_ok=True)
            link.symlink_to(STATE / source)
        else:
            print(f"Left {link} alone: it isn't a link", file=sys.stderr)
    # Apply live. rofi, btop, Dolphin, libadwaita apps and the lock screen read their files when they start,
    # and the to-do card watches its own.
    for line in files["sway.conf"].splitlines():
        if line and not line.startswith("#"):
            quiet("swaymsg", line)
    quiet("pkill", "-USR2", "-x", "waybar")
    quiet("pkill", "-USR1", "-x", "kitty")
    quiet("dunstctl", "reload")
    for gtk in ("Adwaita", "current-theme"):  # GTK apps only read a theme again when its name changes
        quiet("gsettings", "set", "org.gnome.desktop.interface", "gtk-theme", gtk)
        quiet("gsettings", "set", "org.gnome.desktop.interface", "icon-theme", gtk)
    if GRUB.exists():  # goes on by itself; errors are in journalctl -t grub-theme
        colors = [theme[k].lstrip("#").lower() for k in ("background", "surface", "text", "bright", "accent")]
        sp.Popen(["systemd-cat", "-t", "grub-theme", "sudo", "-n", str(GRUB), *colors], start_new_session=True)
    print(f"Theme: {name}")


def set_wallpaper(image):
    image = Path(image).expanduser().resolve()
    if quiet("magick", "identify", str(image)):
        sys.exit(f"Not an image: {image}")
    name = current() or sys.exit("Set a theme first")
    path = theme_file(name)
    text, n = re.subn(r'(?m)^wallpaper\s*=.*$', lambda _: f'wallpaper = "{short(image)}"', path.read_text(), count=1)
    if not n:
        sys.exit(f"No wallpaper line in {path}")
    # The old banner position was picked for the old wallpaper
    text = re.sub(r'(?m)^banner\s*=.*\n', "", text)
    path.write_text(text)
    set_theme(name)


def short(path):
    return str(path).replace(str(HOME), "~", 1)


# ---- drafting a theme from an image ----

def hls(rgb):
    return colorsys.rgb_to_hls(*(c / 255 for c in rgb))


def to_hex(h, l, s):
    return "#" + "".join(f"{round(c * 255):02x}" for c in colorsys.hls_to_rgb(h, l, s))


def contrast(a, b):
    def lum(color):
        parts = [int(color[i:i + 2], 16) / 255 for i in (1, 3, 5)]
        r, g, b = (c / 12.92 if c <= 0.03928 else ((c + 0.055) / 1.055) ** 2.4 for c in parts)
        return 0.2126 * r + 0.7152 * g + 0.0722 * b
    hi, lo = sorted((lum(a), lum(b)), reverse=True)
    return (hi + 0.05) / (lo + 0.05)


def warn_contrast(colors):
    for front, back, need in (("text", "background", 4.5), ("soft", "background", 3), ("bright", "accent", 4.5)):
        ratio = contrast(colors[front], colors[back])
        if ratio < need:
            print(f"Hard to read: {front} on {back} ({ratio:.1f}, should be {need} or more)")


def common_hue(pixels, weight):
    """The strongest hue among the pixels, from a smoothed 36-step colour wheel."""
    wheel = [0.0] * 36
    for h, l, s in pixels:
        wheel[int(h * 36) % 36] += weight(l, s)
    best = max(range(36), key=lambda i: wheel[i - 1] + 2 * wheel[i] + wheel[(i + 1) % 36])
    return (best + 0.5) / 36


def new_theme(image, name=None):
    image = Path(image).expanduser().resolve()
    name = re.sub(r"[^a-z0-9]+", "-", (name or image.stem).lower()).strip("-")
    if not name:
        sys.exit("That file name has no Latin letters or digits: give the theme a name too")
    path = CONF / "themes" / f"{name}.toml"
    if path.exists():
        sys.exit(f"'{name}' already exists: {short(path)}")
    raw = sp.run(["magick", str(image), "-resize", "96x96!", "-alpha", "off", "-colorspace", "sRGB",
                  "-depth", "8", "rgb:-"], capture_output=True)
    if raw.returncode:
        sys.exit(f"Not an image: {image}")
    pixels = sorted((hls(raw.stdout[i:i + 3]) for i in range(0, len(raw.stdout), 3)), key=lambda p: p[1])
    dark, light = pixels[:len(pixels) // 3], pixels[-len(pixels) // 4:]
    base = common_hue(dark, lambda l, s: s)
    base_s = min(sum(s for _, _, s in dark) / len(dark), 0.18)
    text = common_hue(light, lambda l, s: s)
    accent = common_hue(pixels, lambda l, s: s * s * (1 - abs(2 * l - 1)))
    c = {
        "background": to_hex(base, 0.11, base_s), "surface": to_hex(base, 0.21, base_s * 0.7),
        "muted": to_hex(base, 0.37, base_s * 0.6), "soft": to_hex(text, 0.62, 0.15),
        "text": to_hex(text, 0.77, 0.3), "bright": to_hex(text, 0.93, 0.6),
        "accent": to_hex(accent, 0.34, 0.6),
        # These mean something, so they stay recognisable in every theme
        "info": "#83a598", "good": "#b8bb26", "notice": "#fabd2f", "warning": "#fe8019", "danger": "#fb4934",
    }
    while contrast(c["bright"], c["accent"]) < 4.5:
        h, l, s = hls([int(c["accent"][i:i + 2], 16) for i in (1, 3, 5)])
        c["accent"] = to_hex(h, l * 0.92, s)
    term_bg = to_hex(base, 0.07, base_s)
    palette = [c["surface"], "#cc241d", "#98971a", "#d79921", "#458588", "#b16286", "#689d6a", c["soft"],
               c["muted"], "#fb4934", "#b8bb26", "#fabd2f", "#83a598", "#d3869b", "#8ec07c", c["bright"]]
    lines = [f"# Drafted from {image.name}. Adjust anything, then run: theme set {name}",
             f'wallpaper = "{short(image)}"', "", "[colors]"]
    lines += [f'{k:<10} = "{v}"' for k, v in c.items()]
    lines += ["", "[terminal]", f'background = "{term_bg}"', f'foreground = "{c["text"]}"',
              f'cursor     = "{c["soft"]}"', f'selection_background = "{c["accent"]}"',
              f'selection_foreground = "{c["bright"]}"', f'tab_text            = "{c["bright"]}"',
              f'tab_background      = "{c["accent"]}"', f'tab_idle_text       = "{c["text"]}"',
              f'tab_idle_background = "{term_bg}"', f'border      = "{c["muted"]}"',
              f'border_idle = "{c["surface"]}"',
              "# black, red, green, yellow, blue, magenta, cyan, white, then the bright ones", "palette = ["]
    lines += ["    " + ", ".join(f'"{x}"' for x in palette[i:i + 8]) + "," for i in (0, 8)] + ["]", ""]
    path.write_text("\n".join(lines))
    warn_contrast(c)
    print(f"Drafted {short(path)}\nTry it with: theme set {name}")


def menu():
    rows, all_names = [], names()
    for name in all_names:
        data = tomllib.loads(theme_file(name).read_text())
        rows.append(f"{name}\0icon\x1f{Path(data.get('wallpaper', '')).expanduser()}")
    args = [str(HOME / ".config/rofi/helper/rofi.sh"), "-dmenu", "-i", "-no-custom", "-show-icons", "-format", "i", "-p", "󰏘  Themes",
            "-theme", str(HOME / ".config/rofi/themes/menu.rasi"),
            "-theme-str", 'element { children: [ "element-icon", "element-text" ]; } element-icon { size: 72px; }']
    if current() in all_names:
        args += ["-selected-row", str(all_names.index(current()))]
    picked = sp.run(args, input="\n".join(rows), text=True, stdout=sp.PIPE).stdout.strip()
    if picked:
        set_theme(all_names[int(picked)])


def main(args):
    match args:
        case []:
            for name in names():
                print("*" if name == current() else " ", name)
        case ["set", name]:
            set_theme(name)
        case ["wallpaper", image]:
            set_wallpaper(image)
        case ["new", image, *name] if len(name) < 2:
            new_theme(image, *name)
        case ["menu"]:
            menu()
        case _:
            sys.exit(__doc__.strip())


if __name__ == "__main__":
    main(sys.argv[1:])
