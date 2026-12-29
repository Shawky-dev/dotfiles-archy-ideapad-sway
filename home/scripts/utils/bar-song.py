#!/usr/bin/env python3
"""Rofi : the song in the bar: its animation, its colour, how it moves, the album cover.

The main menu shows what is set and opens a small page for each part; Esc goes back.
Saved in ~/.local/state/bar-song; ~/.config/waybar/plugins/song.c does the drawing.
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
DEFAULT = "water drops strong volume mouse round dips dims fades"  # also in song.c

# No quotes in the descriptions: rofi passes them through a command line.
LOOKS = {
    "water": ("Water", "ripples, bounces off the brackets"),
    "wave": ("Wave", "a line through the middle"),
    "bars": ("Bars", "equalizer"),
    "off": ("Off", "no animation"),
}
# Pages of switches: name in the state file, title, description
MOVEMENT = {
    "strong": ("Strong", "off: calmer"),
    "drops": ("Splashes", "drops jump out on the beat"),
    "volume": ("Level by volume", "100% volume is half full"),
    "mouse": ("Play with the mouse", "stir it, flick it, click it"),
    "still": ("Stay when paused", "off: drains away"),
}
COVER = {
    "round": ("Rounder corners", "2 px, off: 1 px"),
    "dips": ("In the water", "the water passes in front"),
    "floats": ("Floating", "bobs and tilts with the waves"),
    "dims": ("Dim when paused", "darker until it plays again"),
    "fades": ("Soft change", "a new one fades in gently"),
}
ALL = ["opposite", *MOVEMENT, *COVER]
ONLY_WATER = {"drops", "volume", "mouse", "still", "dips", "floats"}


def write(path, text):
    tmp = path.with_name(f"{path.name}.{os.getpid()}")
    tmp.write_text(text)
    tmp.replace(path)


def key(text):
    return " ".join(text.split())


def setting(look, on):
    return " ".join([look, *(s for s in ALL if s in on)]) + "\n"


def menu(title, rows, at, hint, *options):
    """Index of the chosen row, None on Esc."""
    picked = sp.run(
        [ROFI, "-dmenu", "-i", "-no-custom", "-format", "i", "-p", f"󰎇  {title}", "-theme", THEME,
         "-theme-str", f"listview {{ lines: {len(rows)}; }}", "-selected-row", str(at), "-mesg", hint, *options],
        input="\n".join(rows), text=True, stdout=sp.PIPE,
    ).stdout.strip()
    return int(picked) if picked.isdigit() else None


def choose_look(look, on):
    rows = [f"{'●' if name == look else '○'}  {title:<10}{about}" for name, (title, about) in LOOKS.items()]
    write(ROWS, json.dumps({key(row): setting(name, on) for name, row in zip(LOOKS, rows)}))
    picked = menu("Animation", rows, list(LOOKS).index(look), "Scroll to try, Enter to keep, Esc to go back",
                  "-on-selection-changed", f"{Path(__file__).resolve()} --preview {{entry}}")
    look = look if picked is None else list(LOOKS)[picked]
    write(STATE, setting(look, on))
    return look


def usable(page, look):
    """The switches that do something with this animation."""
    return [s for s in page if look == "water" or s not in ONLY_WATER]


def flip_switches(title, page, look, on):
    names, at = usable(page, look), 0
    while True:
        rows = [f"{'󰄲' if name in on else '󰄱'}  {page[name][0]:<22}{page[name][1]}" for name in names]
        at = menu(title, rows, at, "Enter to switch, Esc to go back")
        if at is None:
            return
        on ^= {names[at]}
        write(STATE, setting(look, on))


def main():
    if sys.argv[1:2] == ["--preview"]:
        if text := json.loads(ROWS.read_text()).get(key(" ".join(sys.argv[2:]))):
            write(STATE, text)
        return

    words = (STATE.read_text() if STATE.exists() else DEFAULT).split() or ["off"]
    look = words[0] if words[0] in LOOKS else "off"
    on = set(words[1:])
    at = 0
    while True:
        def count(page):
            names = usable(page, look)
            return f"{len(on.intersection(names))} of {len(names)} on"

        parts = {"Animation": LOOKS[look][0]}
        if look != "off":
            parts["Colour"] = "Opposite of the theme" if "opposite" in on else "Theme"
            parts["Movement"] = count(MOVEMENT)
        parts["Album cover"] = count(COVER)
        picked = menu("Song", [f"{part:<16}{now}" for part, now in parts.items()], at,
                      "Enter to change, Esc to close")
        if picked is None:
            return
        at, part = picked, list(parts)[picked]
        if part == "Animation":
            look = choose_look(look, on)
        elif part == "Colour":
            on ^= {"opposite"}
            write(STATE, setting(look, on))
        else:
            flip_switches(part, MOVEMENT if part == "Movement" else COVER, look, on)


if __name__ == "__main__":
    main()
