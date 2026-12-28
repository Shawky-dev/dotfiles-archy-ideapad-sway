#!/usr/bin/env python3
"""Place the screens under Sway: external(s) left/right of the laptop, or mirrored,
with the saved per-screen zoom. Called by scripts/display/monitor-layout.sh and the
rofi screen-scale menu, which share these state files with the i3 session.

Usage: outputs.py [left|right|mirror]   (no argument: re-apply the saved layout)
"""
import json
import os
import subprocess
import sys
from pathlib import Path

STATE = Path(os.environ.get("XDG_STATE_HOME", Path.home() / ".local/state"))
SIDE, ZOOM = STATE / "monitor-layout", STATE / "screen-scale"


def read(path):
    try:
        return path.read_text().strip()
    except OSError:
        return ""


def layout(outputs, side, zoom):
    """[(name, scale, x)] from left to right; outputs is [(name, width)]."""
    internal = [o for o in outputs if o[0].startswith(("eDP", "LVDS", "DSI"))]
    external = [o for o in outputs if o not in internal]
    order = external[::-1] + internal if side == "left" else internal + external
    placed, x = [], 0
    for name, width in order:
        # Sway rounds scales to 1/120 steps
        scale = max(round(zoom.get(name, 100) * 1.2), 1) / 120
        placed.append((name, scale, x))
        x += round(width / scale)
    return placed


def main():
    side = sys.argv[1] if len(sys.argv) > 1 else read(SIDE) or "right"
    if side not in ("left", "right", "mirror"):
        sys.exit("usage: outputs.py [left|right|mirror]")
    if len(sys.argv) > 1:
        STATE.mkdir(parents=True, exist_ok=True)
        SIDE.write_text(side + "\n")

    outs = json.loads(subprocess.check_output(["swaymsg", "-t", "get_outputs", "-r"]))
    outs = [(o["name"], o["current_mode"]["width"]) for o in outs if o["active"]]
    zoom = {}
    for line in read(ZOOM).splitlines():
        name, value = line.split()
        zoom[name] = int(value)
    placed = layout(outs, side, zoom)
    subprocess.run(["swaymsg", "-q", "; ".join(
        f"output {n} scale {s:.6f} position {x} 0" for n, s, x in placed)], check=True)

    # Sway can't mirror by itself: wl-mirror shows the laptop screen fullscreen on the others
    subprocess.run(["pkill", "-x", "wl-mirror"])
    if side == "mirror" and len(placed) > 1:
        for name, _, _ in placed[1:]:
            subprocess.Popen(["wl-mirror", "--fullscreen-output", name, placed[0][0]],
                             start_new_session=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


if __name__ == "__main__":
    main()
