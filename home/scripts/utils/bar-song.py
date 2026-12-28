#!/usr/bin/env python3
"""Rofi : choose the music animation between the song's brackets in the bar.

Scroll to try a look, Enter keeps it or flips a switch, Esc closes. Saved in
~/.local/state/bar-song; ~/.config/waybar/plugins/song.c does the drawing.
"""
import json
import os
import subprocess as sp
import sys
from pathlib import Path

HOME = Path.home()
STATE = HOME / ".local/state/bar-song"
ROWS = HOME / ".cache/bar-song-rows.json"  # what each visible row means, for --preview
ROFI = HOME / ".config/rofi/helper/rofi.sh"
THEME = HOME / ".config/rofi/themes/menu.rasi"
DEFAULT = "water drops strong"  # also in song.c

# No quotes in the descriptions: rofi passes them through a command line.
LOOKS = {
    "water": ("Water", "ripples, bounces off the brackets"),
    "wave": ("Wave", "a line through the middle"),
    "bars": ("Bars", "equalizer"),
    "off": ("Off", "no animation"),
}
SWITCHES = {
    "blue": ("Blue", "off: the theme red"),
    "drops": ("Splashes", "drops jump out on the beat"),
    "strong": ("Strong", "off: calmer movement"),
    "volume": ("Level by volume", "100% volume is half full"),
    "still": ("Stay when paused", "off: drains away"),
}
ONLY_WATER = {"drops", "volume", "still"}  # shown only while water is chosen


def shown(look):
    if look == "off":
        return []
    return [s for s in SWITCHES if look == "water" or s not in ONLY_WATER]


def write(path, text):
    tmp = path.with_name(f"{path.name}.{os.getpid()}")
    tmp.write_text(text)
    tmp.replace(path)


def key(text):
    return " ".join(text.split())


def setting(look, on):
    return " ".join([look, *(s for s in SWITCHES if s in on)]) + "\n"


def main():
    if sys.argv[1:2] == ["--preview"]:
        if text := json.loads(ROWS.read_text()).get(key(" ".join(sys.argv[2:]))):
            write(STATE, text)
        return

    words = (STATE.read_text() if STATE.exists() else DEFAULT).split() or ["off"]
    look = words[0] if words[0] in LOOKS else "off"
    on = set(words[1:])
    at = list(LOOKS).index(look)
    while True:
        names = [*LOOKS, *shown(look)]
        rows, shows = [], {}
        for name in names:
            title, about = (LOOKS | SWITCHES)[name]
            if name in LOOKS:
                mark = "●" if name == look else "○"
            else:
                mark = "󰄲" if name in on else "󰄱"
            rows.append(f"{mark}  {title:<18}{about}")
            shows[key(rows[-1])] = setting(name if name in LOOKS else look, on)
        write(ROWS, json.dumps(shows))
        picked = sp.run(
            [ROFI, "-dmenu", "-i", "-no-custom", "-format", "i", "-p", "󰎇  Song", "-theme", THEME,
             "-theme-str", f"listview {{ lines: {len(rows)}; }}", "-selected-row", str(at),
             "-mesg", "Scroll to try, Enter to choose, Esc to close",
             "-on-selection-changed", f"{Path(__file__).resolve()} --preview {{entry}}"],
            input="\n".join(rows), text=True, stdout=sp.PIPE,
        ).stdout.strip()
        if picked.isdigit():
            at = int(picked)
            name = names[at]
            if name in LOOKS:
                look = name
            else:
                on ^= {name}
        write(STATE, setting(look, on))
        if not picked.isdigit():
            return


if __name__ == "__main__":
    main()
