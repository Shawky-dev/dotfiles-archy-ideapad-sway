#!/usr/bin/env python3
# Plays the pre-rendered "ship it" overlay (see shipit_render.py) as one transparent,
# click-through window covering the focused monitor. Renders it once if the cache is
# missing or older than the clip / renderer.
# i3 needs: for_window [title="^shipit-clone"] floating enable, sticky enable, border none
#           no_focus [title="^shipit-clone"]
# picom needs 'shipit-' excluded from blur and inactive-opacity.
import fcntl, json, os, subprocess, sys, time
from Xlib import display
from Xlib.ext import shape

HERE = os.path.dirname(os.path.abspath(__file__))
VIDEO = os.path.expanduser("~/Videos/Emotes/shipittt.mp4")
RENDERER = os.path.join(HERE, "shipit_render.py")
CACHE = os.path.expanduser("~/.cache/shipit/shipit.webm")
TITLE = "shipit-clone-overlay"
RUNDIR = os.environ.get("XDG_RUNTIME_DIR", "/tmp")


def ensure_render():
    if os.path.exists(CACHE) and os.path.getmtime(CACHE) > max(os.path.getmtime(VIDEO), os.path.getmtime(RENDERER)):
        return
    subprocess.run(["notify-send", "SHIP IT", "Rendering the overlay (one time, ~1 min)..."])
    subprocess.run([sys.executable, "-I", RENDERER, CACHE], check=True)


def focused_output():
    ws = next(w for w in json.loads(subprocess.check_output(["i3-msg", "-t", "get_workspaces"])) if w["focused"])
    out = next(o for o in json.loads(subprocess.check_output(["i3-msg", "-t", "get_outputs"])) if o["name"] == ws["output"])
    return out["rect"]


def make_click_through(title):
    """Empty input shape on the mpv window and its i3 frame, so clicks fall through to what's below."""
    d = display.Display()
    deadline = time.time() + 5
    while time.time() < deadline:
        wids = subprocess.run(["xdotool", "search", "--name", f"^{title}$"], capture_output=True, text=True).stdout.split()
        if wids:
            break
        time.sleep(0.02)
    for wid in wids:
        win = d.create_resource_object("window", int(wid))
        for w in (win, win.query_tree().parent):
            w.shape_rectangles(shape.SO.Set, shape.SK.Input, 0, 0, 0, [])
    d.flush()


def main():
    lock = open(os.path.join(RUNDIR, "shipit.lock"), "w")
    try:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except BlockingIOError:
        sys.exit(0)  # already shipping

    ensure_render()
    r = focused_output()
    geo = f"{r['width']}x{r['height']}+{r['x']}+{r['y']}"
    mpv = subprocess.Popen([
        "mpv", "--no-config", "--really-quiet", f"--title={TITLE}",
        "--no-border", "--ontop", "--no-osc", "--osd-level=0", "--no-input-default-bindings",
        "--gpu-api=opengl",  # vulkan init is slow to open the window
        "--vd=libvpx-vp9",  # ffmpeg's built-in vp9 decoder drops the alpha channel
        "--background=none",  # transparent window
        f"--geometry={geo}", f"--autofit={r['width']}x{r['height']}", CACHE,
    ])
    make_click_through(TITLE)
    mpv.wait()


if __name__ == "__main__":
    main()
