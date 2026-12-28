#!/usr/bin/env python3
"""Rofi clipboard history (cliphist), with thumbnails for images.

Enter: copy the item back   Shift+Delete: remove it from the history
"""
import json
import os
import re
import subprocess as sp
from html import escape
from pathlib import Path

CACHE = Path.home() / ".cache/rofi-clipboard-wayland"
THEME = Path.home() / ".config/rofi/themes/clipboard.rasi"
COLORS = json.loads((Path.home() / ".local/state/theme/colors.json").read_text())
TEXT_ICON = CACHE / f"_text-{COLORS['panel'][1:]}-{COLORS['faint'][1:]}.png"
IMAGE = re.compile(r"^\[\[ binary data .* (\w+) (\d+)x(\d+) \]\]$")
MASK = ["(", "+clone", "-alpha", "extract", "-fill", "black", "-colorize", "100", "-fill", "white",
        "-draw", "roundrectangle 0,0 159,159 18,18", ")", "-alpha", "off", "-compose", "CopyOpacity", "-composite"]


def decode(line):
    return sp.run(["cliphist", "decode"], input=line, stdout=sp.PIPE).stdout


def thumbnail(line, key):
    path = CACHE / f"{key}.png"
    if not path.exists():
        sp.run(["magick", "-", "-auto-orient", "-thumbnail", "160x160^", "-gravity", "center",
                "-extent", "160x160", *MASK, str(path)], input=decode(line), stderr=sp.DEVNULL)
    return path


def text_icon():
    if not TEXT_ICON.exists():
        sp.run(["magick", "-size", "160x160", "xc:none", "-fill", COLORS["panel"],
                "-draw", "roundrectangle 0,0 159,159 18,18", "-fill", COLORS["faint"],
                "-draw", "roundrectangle 46,52 114,60 4,4", "-draw", "roundrectangle 46,76 114,84 4,4",
                "-draw", "roundrectangle 46,100 92,108 4,4", str(TEXT_ICON)], stderr=sp.DEVNULL)
    return TEXT_ICON


def main():
    CACHE.mkdir(parents=True, exist_ok=True)
    lines = [l for l in sp.run(["cliphist", "list"], stdout=sp.PIPE).stdout.split(b"\n") if l]
    rows, used = [], {TEXT_ICON}
    for line in lines:
        key, _, preview = line.decode(errors="replace").partition("\t")
        image = IMAGE.match(preview)
        if image:
            kind, w, h = image.groups()
            icon = thumbnail(line, key)
            label = f"Image  <span alpha='60%'>{w}×{h}  ·  {kind.upper()}</span>"
        else:
            icon, label = text_icon(), escape(" ".join(preview.replace("\0", "").split())[:300])
        used.add(icon)
        rows.append(f"{label}\0icon\x1f{icon}")
    for old in CACHE.iterdir():  # thumbnails of items no longer in the history
        if old not in used:
            old.unlink()

    p = sp.run([str(Path.home() / ".config/rofi/helper/rofi.sh"), "-dmenu", "-i", "-markup-rows", "-show-icons", "-no-custom", "-p", "󰅌  Clipboard",
                "-format", "i", "-kb-delete-entry", "", "-kb-custom-1", "Shift+Delete", "-theme", str(THEME)],
               input="\n".join(rows).encode(), stdout=sp.PIPE)
    choice = p.stdout.strip()
    if not choice.isdigit():
        return
    line = lines[int(choice)]
    if p.returncode == 0:
        sp.run(["wl-copy"], input=decode(line))
    elif p.returncode == 10:
        sp.run(["cliphist", "delete"], input=line)


if __name__ == "__main__":
    main()
