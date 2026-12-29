#!/usr/bin/env python3
"""Rofi : the lock screen's design, with a picture of each.

Enter keeps a design, Alt+Enter keeps it and locks the screen to see it for real.
Saved in ~/.local/state/lock-screen; ~/.config/gtklock/lock.c does the drawing.
"""
import subprocess as sp
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HOME = Path.home()
STATE = HOME / ".local/state/lock-screen"
PICTURES = HOME / ".cache/lock-designs"
PREVIEW = HOME / ".cache/lock-preview"
ROFI = HOME / ".config/rofi/helper/rofi.sh"
THEME = HOME / ".config/rofi/themes/lock-designs.rasi"

DESIGNS = {  # the names are also in lock.c
    "1a": ("All inside", "brackets"),
    "1c": ("On the dark street", "brackets"),
    "1e": ("All inside, on the street", "brackets"),
    "1f": ("One line", "brackets"),
    "1h": ("Everything inside", "brackets"),
    "4a": ("Low tide", "water"),
    "4b": ("Standing in it", "water"),
    "4c": ("Rising", "water"),
    "4e": ("Wading", "water"),
    "4f": ("Rising over the clock", "water"),
    "5c": ("Brackets above the tide", "both"),
    "5d": ("Flooded street", "both"),
}


def draw_pictures():
    """Only the missing ones, and all of them after a change of the theme or of lock.c."""
    sp.run([HOME / ".config/gtklock/build.sh"])
    PICTURES.mkdir(parents=True, exist_ok=True)
    newest = max(p.stat().st_mtime for p in (PREVIEW, HOME / ".local/state/theme/colors.sh") if p.exists())

    def draw(name):
        picture = PICTURES / f"{name}.png"
        if not picture.exists() or picture.stat().st_mtime < newest:
            sp.run([PREVIEW, name, picture, "960", "540"], stderr=sp.DEVNULL)

    with ThreadPoolExecutor(6) as pool:
        list(pool.map(draw, DESIGNS))


def main():
    now = STATE.read_text().strip() if STATE.exists() else ""
    now = now if now in DESIGNS else "1a"
    draw_pictures()
    rows = "\n".join(f"{'●' if name == now else '○'}  {title:<27}{kind}\0icon\x1f{PICTURES / name}.png"
                     for name, (title, kind) in DESIGNS.items())
    picked = sp.run([ROFI, "-dmenu", "-i", "-no-custom", "-format", "i", "-p", "󰌾  Lock screen", "-theme", THEME,
                     "-show-icons", "-selected-row", str(list(DESIGNS).index(now)),
                     "-kb-accept-alt", "", "-kb-custom-1", "Alt+Return",
                     "-mesg", "Enter to keep, Alt+Enter to keep and lock now"],
                    input=rows, text=True, stdout=sp.PIPE)
    if not picked.stdout.strip().isdigit():
        return
    STATE.write_text(list(DESIGNS)[int(picked.stdout)] + "\n")
    if picked.returncode == 10:
        sp.run([HOME / "scripts/system/lock.sh"])


if __name__ == "__main__":
    main()
