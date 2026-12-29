#!/usr/bin/env python3
"""For the lock screen (lock.c): the song, the keyboard language and the battery, a line for each change."""
import ctypes
import html
import json
import os
import re
import signal
import subprocess as sp
import sys
import threading
import time
from pathlib import Path

SCRIPTS = Path.home() / ".config/waybar/scripts"
sys.path.insert(0, str(SCRIPTS))
sys.dont_write_bytecode = True
import media  # the bar's way of tidying up titles

BATTERY = Path(os.environ.get("BATTERY", "/sys/class/power_supply/BAT1"))
COVER = Path(os.environ.get("XDG_RUNTIME_DIR", "/tmp")) / "lock-cover.png"
LEVELS = "󰂎󰁺󰁼󰁾󰂁"  # as in the bar


def die_with_parent():
    ctypes.CDLL(None).prctl(1, signal.SIGTERM)  # PR_SET_PDEATHSIG


def say(*values):
    print("\t".join(re.sub(r"[\t\n]", " ", v) for v in values), flush=True)


def output(*command):
    return sp.run(command, capture_output=True, text=True).stdout


def small_cover():
    """The bar's album cover as a small PNG, the kind lock.c reads fastest."""
    path = output(str(SCRIPTS / "cover.sh")).strip()
    if path != "none" and sp.run(["magick", f"{path}[0]", "-thumbnail", "160x160^", "-gravity", "center",
                                  "-extent", "160x160", COVER], stderr=sp.DEVNULL).returncode == 0:
        return str(COVER)
    return ""


def follow_song():
    fields = "\t".join("{{%s}}" % f for f in ["status", "artist", "title", "xesam:url", "mpris:artUrl"])
    last = None
    while True:
        status, artist, title, url, art = (output("playerctl", "--player=playerctld,%any", "metadata", "--format", fields)
                                         .rstrip("\n").split("\t") + [""] * 5)[:5]
        now = ("", "", "")
        if status in ("Playing", "Paused") and title:
            name, by = media.split_artist(media.clean_title(title) or title, media.clean_artist(artist), url)
            now = (name, by, art)
        if now != last:
            say("song", *now[:2], small_cover() if now[0] else "")
            last = now
        time.sleep(3)


def short_names():
    """{'English (US)': 'en', ...}"""
    rules = Path("/usr/share/X11/xkb/rules/evdev.xml")
    found = re.findall(r"<shortDescription>(.*?)</shortDescription>\s*<description>(.*?)</description>",
                       rules.read_text() if rules.exists() else "")
    return {html.unescape(name): short for short, name in found}


def follow_language():
    names = short_names()
    events = sp.Popen(["swaymsg", "-m", "-t", "subscribe", '["input"]'], stdout=sp.PIPE, preexec_fn=die_with_parent)
    last = None
    while True:
        for device in json.loads(output("swaymsg", "-rt", "get_inputs") or "[]"):
            if name := device.get("xkb_active_layout_name"):
                if name != last:
                    say("language", names.get(name, name[:2].lower()))
                    last = name
                break
        if not events.stdout.readline():
            return


def follow_battery():
    last = None
    while (BATTERY / "capacity").exists():
        level = int((BATTERY / "capacity").read_text())
        charging = (BATTERY / "status").read_text().strip() == "Charging"
        now = f"{'󰂄' if charging else LEVELS[min(level * len(LEVELS) // 100, len(LEVELS) - 1)]} {level}%"
        if now != last:
            say("battery", now)
            last = now
        time.sleep(10)


if __name__ == "__main__":
    die_with_parent()
    for follow in (follow_language, follow_battery):
        threading.Thread(target=follow, daemon=True).start()
    follow_song()
