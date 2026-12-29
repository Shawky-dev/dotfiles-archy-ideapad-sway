#!/usr/bin/env python3
"""Waybar media title: "icon  Title · Artist", tidy for English and Arabic.

Follows playerctl and prints one JSON line per change. Titles are cleaned of
YouTube-style junk and shortened; waybar handles right-to-left text itself.
Each change also refreshes the cover and the media buttons (signal 8).
"""
import ctypes
import json
import re
import select
import signal
import subprocess
import sys
from html import escape
from pathlib import Path

DIM = json.loads((Path.home() / ".local/state/theme/colors.json").read_text())["soft"]
TITLE_MAX = 28
ARTIST_MAX = 18
SEP = " · "


# Bracketed tags like "(Official Music Video)", "[Lyrics]", "(فيديو كليب)"
JUNK_WORDS = (
    r"official|video|audio|lyrics?|visuali[sz]er|music|hd|hq|4k|1080p|remaster(?:ed)?|"
    r"m/?v|clip|explicit|فيديو|كليب|كلمات|حصريا|حصريًا|اوديو|أوديو|بالكلمات"
)
JUNK_BRACKETS = re.compile(r"\s*[(\[【][^)\]】]*\b(?:" + JUNK_WORDS + r")\b[^)\]】]*[)\]】]", re.I)
JUNK_TAIL = re.compile(r"\s*(?:[-|–—]\s*YouTube(?: Music)?|\|.*)$", re.I)
DASH = re.compile(r"\s+[-–—]\s+")
# Bare quality tags at the end: "Song 4K", "Song HD"
QUALITY_TAIL = re.compile(r"(?:\s+(?:4k|hd|hq|1080p|720p))+$", re.I)

# The cover is only here to be told when it changes: players may send it after the title
FIELDS = ["player", "status", "artist", "title", "url", "cover"]
FORMAT = "\t".join("{{%s}}" % f for f in ["playerName", "status", "artist", "title", "xesam:url", "mpris:artUrl"])


def icon_for(player, url):
    key = f"{player} {url}".lower()
    for needle, icon in [
        ("youtube", "\U000f05c3"),
        ("youtu.be", "\U000f05c3"),
        ("twitch", "\U000f0543"),
        ("spotify", "\U000f04c7"),
        ("mpv", ""),
        ("vlc", "\U000f057c"),
    ]:
        if needle in key:
            return icon
    return "\U000f075a"  # music note (Anghami and everything else)


def clean_title(title):
    title = JUNK_BRACKETS.sub("", title)
    title = JUNK_TAIL.sub("", title)
    title = QUALITY_TAIL.sub("", title.strip())
    return re.sub(r"\s{2,}", " ", title).strip(" -|·–—")


def clean_artist(artist):
    artist = re.sub(r"\s*-\s*Topic$|VEVO$", "", artist, flags=re.I)
    return artist.strip()


def squash(text):
    return re.sub(r"\W", "", text).casefold()


def split_artist(title, artist, url):
    """YouTube titles are often "Artist - Song" with the channel as artist."""
    parts = DASH.split(title, maxsplit=1)
    if len(parts) == 2 and all(parts):
        left, right = parts
        if not artist or "youtu" in url or squash(artist) in squash(left) or squash(left) in squash(artist):
            return right, left
    if artist and squash(artist) in squash(title):
        artist = ""  # already in the title
    return title, artist


def clip(text, limit):
    return text if len(text) <= limit else text[: limit - 1].rstrip() + "…"


def render(info):
    if info.get("status") not in ("Playing", "Paused") or not info.get("title"):
        return {"text": ""}
    raw_title = info["title"]
    title = clean_title(raw_title) or raw_title
    artist = clean_artist(info.get("artist", ""))
    title, artist = split_artist(title, artist, info.get("url", ""))
    text = escape(clip(title, TITLE_MAX))
    if artist:
        text += f'<span color="{DIM}">{SEP}{escape(clip(artist, ARTIST_MAX))}</span>'
    icon = icon_for(info.get("player", ""), info.get("url", ""))
    tooltip = escape(raw_title + (f"\n{info['artist']}" if info.get("artist") else ""))
    return {"text": f"{icon}  {text}", "tooltip": tooltip, "class": info["status"].lower()}


def show(line):
    print(json.dumps(line, ensure_ascii=False), flush=True)
    subprocess.run(["pkill", "-RTMIN+8", "-x", "waybar"])


def main():
    cmd = ["playerctl", "--player=playerctld,%any", "metadata", "--follow", "--format", FORMAT]
    # Waybar kills this script when it reloads; take playerctl along (1 = PR_SET_PDEATHSIG)
    libc = ctypes.CDLL(None)
    with subprocess.Popen(cmd, stdout=subprocess.PIPE, bufsize=0,
                          preexec_fn=lambda: libc.prctl(1, signal.SIGTERM)) as proc:
        shown = False
        while True:
            # playerctl says nothing when the last player quits, so check now and then
            if shown and not select.select([proc.stdout], [], [], 2)[0]:
                if subprocess.run(["playerctl", "status"], capture_output=True).returncode:
                    shown = False
                    show({"text": ""})
                continue
            raw = proc.stdout.readline().decode(errors="replace")
            if not raw:
                break
            values = raw.rstrip("\n").split("\t")
            line = render(dict(zip(FIELDS, values)) if len(values) == len(FIELDS) else {})
            shown = bool(line["text"])
            show(line)


if __name__ == "__main__":
    try:
        main()
    except (KeyboardInterrupt, BrokenPipeError):
        sys.exit(0)
