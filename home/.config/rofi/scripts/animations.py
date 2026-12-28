#!/usr/bin/env python3
"""Rofi : choose how the menus move.

Scroll to try a style: the red row moves with it at once, and the menu closes and
opens again when you stop. Enter keeps it, Esc leaves things as they were.
The choice is saved in ~/.local/state/rofi-animation; ../helper/rofi-helper.c does the moving.
"""
import json
import os
import subprocess as sp
import sys
from pathlib import Path

HOME = Path.home()
STATE = HOME / ".local/state/rofi-animation"
CACHE = HOME / ".cache/rofi-animation"
PREVIEW = CACHE / "preview"
ROWS = CACHE / "rows.json"  # what each visible row means, for --preview
ROFI = HOME / ".config/rofi/helper/rofi.sh"
THEME = HOME / ".config/rofi/themes/menu.rasi"

# No quotes in the descriptions: rofi passes them through a command line.
# Springs are "seconds, bounce", as in Apple's SwiftUI. 0 seconds: no movement.
#            opens from               opening spring   fade  selected row    closing
#            size  px below  blur     seconds bounce   ms    seconds bounce  ms
STYLES = {
    "Spotlight": ("0.96  0  0    0.28 0     120   0.20 0     110", "soft and quiet, like macOS"),
    "iOS":       ("0.90  0  0.9  0.38 0.18  180   0.28 0.18  140", "comes into focus, slight spring"),
    "Material":  ("0.92  0  0    0.24 0.1   100   0.17 0.1   100", "quick springs, like Android"),
    "Crisp":     ("0.97  0  0    0.16 0     90    0.14 0     70", "over before you notice"),
    "Sheet":     ("1    18  0    0.32 0     140   0.20 0     120", "rises gently into place"),
    "Direct":    ("1     0  0    0    0     0     0.16 0     0", "opens at once, only the row glides"),
    "Off":       ("1     0  0    0    0     0     0    0     0", "nothing moves"),
}


def setting(name):
    return " ".join([name, *STYLES[name][0].split()])


def write(path, text):
    tmp = path.with_name(f"{path.name}.{os.getpid()}")
    tmp.write_text(text)
    tmp.replace(path)


def key(text):
    return " ".join(text.split())


def preview(row):
    """Run by rofi whenever another row is highlighted."""
    if name := json.loads(ROWS.read_text()).get(key(row)):
        write(PREVIEW, setting(name))


def main():
    CACHE.mkdir(parents=True, exist_ok=True)
    if sys.argv[1:2] == ["--preview"]:
        return preview(" ".join(sys.argv[2:]))

    names = list(STYLES)
    try:
        current = STATE.read_text().split()[0]
    except (OSError, IndexError):
        current = ""
    if current not in names:
        current = "Crisp"  # also the default in rofi-helper.c
    rows = {name: f"{name:<12}{STYLES[name][1]}" for name in names}
    write(ROWS, json.dumps({key(row): name for name, row in rows.items()}))
    write(PREVIEW, setting(current))
    picked = sp.run(
        [ROFI, "-dmenu", "-i", "-no-custom", "-format", "i", "-p", "󰁁  Motion", "-theme", THEME,
         "-selected-row", str(names.index(current)),
         "-mesg", "Scroll and pause to see each one, Enter to keep it",
         "-on-selection-changed", f"{Path(__file__).resolve()} --preview {{entry}}"],
        input="\n".join(rows.values()), text=True, stdout=sp.PIPE,
        env=os.environ | {"ROFI_ANIMATE_PREVIEW": str(PREVIEW)},
    ).stdout.strip()
    if picked.isdigit():
        write(STATE, setting(names[int(picked)]) + "\n")


if __name__ == "__main__":
    main()
