"""GTK's own dark theme in the colours of ours. Used by theme.py.

GTK has most of its colours written out in its theme, so naming a palette isn't enough. This
reads the theme out of the installed GTK 3 and 4 and swaps every colour: greys go to our range
from background to bright, blue to the accent, and red, orange and green to ours.
Apps made with libadwaita don't use themes; they get templates/libadwaita.css.
"""
import colorsys
import re
import subprocess as sp
from pathlib import Path

SOURCES = {
    "gtk-3.0": ("/usr/lib/libgtk-3.so", "/org/gtk/libgtk/theme/Adwaita/", "gtk-contained-dark.css"),
    "gtk-4.0": ("/usr/lib/libgtk-4.so", "/org/gtk/libgtk/theme/Default/", "Default-dark.css"),
}
# What GTK's greys become, darkest first; the ones in between are mixed
GREYS = [(0x00, "#000000"), (0x1E, "background"), (0x2D, "background"), (0x35, "base"), (0x45, "surface"),
         (0x5B, "muted"), (0x91, "soft"), (0xEE, "text"), (0xFF, "bright")]
LINES = {"#1b1b1b", "#202020", "#070707"}  # borders are lighter than what they're around, as in the bar and the menus
COLOUR = re.compile(r"#[0-9a-fA-F]{6}\b|#[0-9a-fA-F]{3}\b|\brgba?\(\s*\d+,\s*\d+,\s*\d+(?:,\s*[\d.]+)?\s*\)"
                    r"|(?<=[\s,(])(?:white|black)(?=[\s,;)])")
# Buttons are a faint grey gradient, too close to the window behind them
BUTTON = re.compile(r"linear-gradient\(to top, #(?:2[d-f]|3[0-9a-f])\w{4}(?: \w+%?)?, #(?:2[d-f]|3[0-9a-f])\w{4}(?: \w+%?)?\)"
                    r"|(?<=background-image: )image\(#353535\)")
FLAT = """
/* Flat and with thin lines, like the bar and the menus */
* {{ text-shadow: none; -gtk-icon-shadow: none; }}
*:link, link {{ color: {info}; }}
scale slider, scale > trough > slider, switch slider, switch > slider {{ background-image: image({soft}); border-color: {soft}; }}
scale:disabled slider, scale:disabled > trough > slider, switch:disabled slider, switch:disabled > slider {{ background-image: image({muted}); border-color: {muted}; }}
*:selected *:link, *:selected link {{ color: {bright}; }}
"""


def rgb(color):
    if len(color) == 4:
        color = "#" + "".join(c * 2 for c in color[1:])
    return tuple(int(color[i:i + 2], 16) for i in (1, 3, 5))


def shades(theme):
    """A function from one of GTK's colours to ours, both as (r, g, b)."""
    greys = [(at, rgb(theme.get(name, name))) for at, name in GREYS]
    hues = [(40, 70, "warning"), (70, 170, "good"), (170, 280, "accent")]  # degrees; the rest is red

    def ours(color):
        r, g, b = color
        h, l, s = colorsys.rgb_to_hls(r / 255, g / 255, b / 255)
        if max(color) - min(color) < 14:
            at = sum(color) / 3
            for (low, dark), (high, light) in zip(greys, greys[1:]):
                if at <= high:
                    t = (at - low) / (high - low)
                    return tuple(round(d + (e - d) * t) for d, e in zip(dark, light))
        name = next((n for low, high, n in hues if low <= h * 360 < high), "red_dim")
        if 20 <= h * 360 < 40:
            name = "warning"
        hue, _, strength = colorsys.rgb_to_hls(*(c / 255 for c in rgb(theme[name])))
        return tuple(round(c * 255) for c in colorsys.hls_to_rgb(hue, l, strength))
    return ours


def recolour(css, theme, folder):
    ours = shades(theme)

    def swap(match):
        old = match[0].lower()
        if old in LINES:
            return theme["surface"]
        if old == "black":
            return old
        if old == "white":
            return theme["bright"]
        if old.startswith("#"):
            return "#%02x%02x%02x" % ours(rgb(old))
        r, g, b, *alpha = re.findall(r"[\d.]+", old)
        return "rgba(%d, %d, %d, %s)" % (*ours((int(r), int(g), int(b))), alpha[0] if alpha else "1")

    css = COLOUR.sub(swap, "\n".join(
        BUTTON.sub("image(%s)" % ("SURFACE" if ":hover" in line.split("{")[0] else "PANEL"), line) for line in css.split("\n")))
    css = css.replace("image(SURFACE)", f"image({theme['surface']})").replace("image(PANEL)", f"image({theme['panel']})")
    # Knobs of sliders with marks are pictures of a dark grey drop
    css = re.sub(r'-gtk-scaled\(url\("assets/slider-[^)]*\)(?:, *url\([^)]*\))*\)', f"image({theme['soft']})", css)
    return css.replace('url("assets/', f'url("resource://{folder}assets/') + FLAT.format(**theme)


def themes(theme):
    """{"gtk-3.0": its gtk.css, ...}, without the ones that aren't installed"""
    found = {}
    for name, (library, folder, file) in SOURCES.items():
        got = sp.run(["gresource", "extract", library, folder + file], capture_output=True, text=True)
        if got.returncode == 0 and got.stdout:
            found[name] = recolour(got.stdout, theme, folder)
    return found


# Folder pictures: Adwaita's own, with the blues swapped for a lighter accent that also shows on a
# selected row. Dolphin's folders take the accent by themselves.
FOLDERS = Path("/usr/share/icons/Adwaita/scalable/places")
BLUES = {  # blue: (colour, mixed with, how much)
    "#438de6": ("accent", "text", 0.1), "#62a0ea": ("accent", "text", 0.2),
    "#a4caee": ("accent", "text", 0.5), "#afd4ff": ("accent", "text", 0.7), "#c0d5ea": ("accent", "text", 0.7),
}
ICON_INDEX = """[Icon Theme]
Name=current-theme
Comment=Adwaita with folders in the theme's colours
Inherits=Adwaita,hicolor
Directories=scalable/places

[scalable/places]
Context=Places
Size=128
MinSize=8
MaxSize=512
Type=Scalable
"""


def icons(theme):
    """{path: text} of an icon theme that only replaces the blue pictures."""
    def mix(first, second, part):
        pairs = zip(bytes.fromhex(theme[first][1:]), bytes.fromhex(theme[second][1:]))
        return "#" + "".join(f"{round(a + (b - a) * part):02x}" for a, b in pairs)

    files = {"index.theme": ICON_INDEX}
    for path in FOLDERS.glob("*.svg"):
        svg = path.read_text()
        if "#a4caee" in svg:
            for blue, recipe in BLUES.items():
                svg = svg.replace(blue, mix(*recipe))
            files[f"scalable/places/{path.name}"] = svg
    return files
