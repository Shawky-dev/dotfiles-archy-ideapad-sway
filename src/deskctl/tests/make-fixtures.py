#!/usr/bin/env python3
"""Write fixtures/*.json: what the Python scripts deskctl replaces answer. Run from a checkout
that still has them: python3 tests/make-fixtures.py"""
import importlib.util
import json
import os
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[2]
sys.dont_write_bytecode = True
DIM = "#a89984"

os.environ["HOME"] = tempfile.mkdtemp()
theme = Path(os.environ["HOME"]) / ".local/state/theme"
theme.mkdir(parents=True)
(theme / "colors.json").write_text(json.dumps({"soft": DIM}))


def load(path, name):
    spec = importlib.util.spec_from_file_location(name, REPO / path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


media = load("home/.config/waybar/scripts/media.py", "media")
monitors = load("home/scripts/display/monitor-layout.py", "monitors")

YT, SP = "https://www.youtube.com/watch?v=abc", "https://open.spotify.com/track/abc"
# (title, artist, url, player, status)
SONGS = [
    ("Adele - Hello (Official Music Video)", "AdeleVEVO", YT),
    ("Scorpions - Still Loving You (Official Video) - YouTube", "Scorpions", YT),
    ("Still Loving You", "Scorpions", SP),
    ("Bohemian Rhapsody - Remastered 2011", "Queen", SP),
    ("Queen – Bohemian Rhapsody (Remastered)", "Queen - Topic", YT),
    ("Daft Punk — Get Lucky [Official Audio] | Random Access Memories", "Daft Punk", YT),
    ("Blinding Lights (Lyrics)", "The Weeknd", ""),
    ("Song Title 4K HD", "Someone", ""),
    ("Song Title [4K] 1080p", "", YT),
    ("Nightcall (Visualiser)", "Kavinsky", SP),
    ("Nightcall (M/V) [HQ]", "Kavinsky", YT),
    ("Intro (Explicit) (feat. Someone)", "Band", ""),
    ("Intro (feat. Someone)", "Band", ""),
    ("Videotape (Videotape)", "Radiohead", ""),
    ("Musical (Musicals) (audiophile) (hdx) (x4k)", "", ""),
    ("Lyric (Lyric) Clip【Official MV】", "YOASOBI", YT),
    ("Mismatch (Official Video] tail", "A", ""),
    ("Nested ([x] Official)", "A", ""),
    ("(Official Video)", "A", YT),
    ("- - -", "", ""),
    ("A - B", "", ""),
    ("A - B", "C", SP),
    ("A - B", "C", YT),
    ("Hello - Adele", "Adele", SP),
    ("Artist - Song - Part 2", "Artist", YT),
    ("Trailing dash - ", "x", ""),
    ("Hyphen-ated Word", "Ated", ""),
    ("Title | Channel Name", "Channel Name", YT),
    ("Title - YouTube Music", "", ""),
    ("A very long title that certainly will not fit inside the bar at all", "An extremely long artist name too", ""),
    ("Exactly twenty eight letters", "Exactly eighteen c", ""),
    ("Ends with spaces where cut    off here", "Spaces  everywhere  here", ""),
    ("Tom & Jerry <theme> \"quoted\" 'single'", "R&B <3", ""),
    ("Weiß ΟΔΟΣ - Straße", "weiss οδοσ", ""),
    ("عمرو دياب - تملي معاك (فيديو كليب)", "Amr Diab", YT),
    ("تملي معاك - عمرو دياب", "عمرو دياب", SP),
    ("أم كلثوم - إنت عمري | حفلة كاملة", "روتانا", YT),
    ("فيروز – نسم علينا الهوى [كلمات]", "فيروز - Topic", YT),
    ("محمد منير - علي صوتك (حصريًا) 2020", "Mohamed Mounir", YT),
    ("شيرين - على بالي (حصريا)", "", ""),
    ("كاظم الساهر — زيديني عشقا (أوديو) - YouTube", "Kadim", YT),
    ("أغنية (اوديو)", "فنان", ""),
    ("أغنية (بالكلمات)", "فنان", ""),
    ("أغنية (الكلمات)", "فنان", ""),
    ("أغنية (كلماتُ)", "فنان", ""),
    ("أغنية (كليبات)", "فنان", ""),
    ("مُحَمَّد - أُغْنِيَة طَوِيلَة جِدًّا لَا تَتَّسِعُ فِي الشَّرِيطِ أَبَدًا", "محمد", YT),
    ("سورة الكهف - القارئ مشاري العفاسي", "مشاري العفاسي", YT),
    ("عبد الحليم حافظ - أهواك | Abdel Halim - Ahwak", "عبدالحليم", YT),
    ("١٢٣ (فيديو)", "", ""),
    ("Stream title", "streamer", "https://www.twitch.tv/x"),
    ("Film.mkv", "", "file:///tmp/Film.mkv"),
    ("Anything", "", "https://youtu.be/x"),
    ("", "Nobody", ""),
]
songs = []
for i, (title, artist, url) in enumerate(SONGS):
    player = ["playerctld", "mpv", "vlc", "spotify", "firefox"][i % 5]
    status = ["Playing", "Paused", "Playing", "Stopped"][i % 4] if i % 8 == 3 else ["Playing", "Paused"][i % 2]
    info = {"player": player, "status": status, "artist": artist, "title": title, "url": url}
    songs.append(info | {"line": json.dumps(media.render(info), ensure_ascii=False)})

SCREENS = [
    [("eDP-1", 1920)],
    [("eDP-1", 1920), ("HDMI-A-1", 2560)],
    [("HDMI-A-1", 2560), ("eDP-1", 1920), ("DP-2", 3840)],
    [("DP-1", 1366), ("DP-2", 1280)],
    [("LVDS-1", 1280), ("DSI-1", 1080), ("DP-1", 1920)],
    [],
]
layouts = []
for outputs in SCREENS:
    for side in ("left", "right", "mirror"):
        for zooms in ([], [110, 125, 90], [133, 0, 175], [101, 250, 67]):
            zoom = {name: value for (name, _), value in zip(outputs, zooms)}
            layouts.append({"outputs": outputs, "side": side, "zoom": zoom,
                            "placed": monitors.layout(outputs, side, zoom)})

(HERE / "fixtures").mkdir(exist_ok=True)
(HERE / "fixtures/songs.json").write_text(json.dumps({"dim": DIM, "songs": songs}, ensure_ascii=False, indent=0) + "\n")
(HERE / "fixtures/layouts.json").write_text(json.dumps(layouts) + "\n")
print(len(songs), "songs,", len(layouts), "layouts")
