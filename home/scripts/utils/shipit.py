#!/usr/bin/env python3
"""Plays the pre-rendered "ship it" overlay (see shipit_render.py) over the focused
monitor: a transparent layer above everything that lets clicks and keys through.
Renders the video first if the cache is missing or older than the clip / renderer.
"""
import fcntl
import json
import os
import subprocess
import sys

import cairo
import gi
import numpy as np

gi.require_version("Gtk", "3.0")
gi.require_version("Gdk", "3.0")
gi.require_version("GtkLayerShell", "0.1")
gi.require_version("Gst", "1.0")
from gi.repository import Gdk, GLib, Gst, Gtk, GtkLayerShell  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
VIDEO = os.path.expanduser("~/Videos/Emotes/shipittt.mp4")
RENDERER = os.path.join(HERE, "shipit_render.py")
CACHE = os.path.expanduser("~/.cache/shipit/shipit.webm")
RUNDIR = os.environ.get("XDG_RUNTIME_DIR", "/tmp")


def ensure_render():
    if os.path.exists(CACHE) and os.path.getmtime(CACHE) > max(os.path.getmtime(VIDEO), os.path.getmtime(RENDERER)):
        return
    os.makedirs(os.path.dirname(CACHE), exist_ok=True)
    subprocess.run(["notify-send", "SHIP IT", "Rendering the overlay (one time, ~1 min)..."])
    subprocess.run([sys.executable, "-I", RENDERER, CACHE], check=True)


def focused_monitor():
    spaces = json.loads(subprocess.check_output(["swaymsg", "-t", "get_workspaces", "-r"]))
    r = next(w for w in spaces if w["focused"])["rect"]
    return Gdk.Display.get_default().get_monitor_at_point(r["x"] + r["width"] // 2, r["y"] + r["height"] // 2)


class Overlay(Gtk.Window):
    def __init__(self):
        super().__init__()
        self.frame = None
        GtkLayerShell.init_for_window(self)
        GtkLayerShell.set_namespace(self, "shipit")
        GtkLayerShell.set_layer(self, GtkLayerShell.Layer.OVERLAY)
        GtkLayerShell.set_monitor(self, focused_monitor())
        GtkLayerShell.set_exclusive_zone(self, -1)  # cover the bar too
        for edge in ("TOP", "BOTTOM", "LEFT", "RIGHT"):
            GtkLayerShell.set_anchor(self, getattr(GtkLayerShell.Edge, edge), True)
        self.set_app_paintable(True)
        self.set_visual(self.get_screen().get_rgba_visual())
        self.input_shape_combine_region(cairo.Region())  # clicks go to whatever is below
        self.connect("draw", self.draw)

        # Gst keeps the picture in sync with the sound
        self.play = Gst.ElementFactory.make("playbin3")
        self.play.set_property("uri", Gst.filename_to_uri(CACHE))
        sink = Gst.ElementFactory.make("appsink")
        sink.set_property("caps", Gst.Caps.from_string("video/x-raw,format=BGRA"))
        sink.set_property("emit-signals", True)
        sink.set_property("max-buffers", 2)
        sink.set_property("drop", True)
        sink.connect("new-sample", self.on_frame)
        self.play.set_property("video-sink", sink)
        bus = self.play.get_bus()
        bus.add_signal_watch()
        bus.connect("message::eos", lambda *_: Gtk.main_quit())
        bus.connect("message::error", self.on_error)

    def on_frame(self, sink):
        """Runs in a Gst thread: turn the frame into a cairo surface."""
        sample = sink.emit("pull-sample")
        info = sample.get_caps().get_structure(0)
        w, h = info.get_value("width"), info.get_value("height")
        buf = sample.get_buffer()
        px = np.frombuffer(buf.extract_dup(0, buf.get_size()), np.uint8).reshape(h, w, 4)
        # cairo wants colors multiplied by alpha
        alpha = px[..., 3:].astype(np.uint16)
        out = ((px * alpha + 127) // 255).astype(np.uint8)
        out[..., 3] = px[..., 3]
        frame = cairo.ImageSurface.create_for_data(bytearray(out.tobytes()), cairo.FORMAT_ARGB32, w, h)
        GLib.idle_add(self.show_frame, frame)
        return Gst.FlowReturn.OK

    def show_frame(self, frame):
        self.frame = frame
        self.queue_draw()

    def draw(self, _w, cr):
        cr.set_operator(cairo.OPERATOR_SOURCE)
        if self.frame:
            cr.scale(self.get_allocated_width() / self.frame.get_width(),
                     self.get_allocated_height() / self.frame.get_height())
            cr.set_source_surface(self.frame)
        else:
            cr.set_source_rgba(0, 0, 0, 0)
        cr.paint()
        return True

    def on_error(self, _bus, msg):
        print(msg.parse_error(), file=sys.stderr)
        Gtk.main_quit()


def main():
    lock = open(os.path.join(RUNDIR, "shipit.lock"), "w")
    try:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except BlockingIOError:
        sys.exit(0)  # already shipping

    ensure_render()
    Gst.init(None)
    win = Overlay()
    win.show_all()
    win.play.set_state(Gst.State.PLAYING)
    try:
        Gtk.main()
    finally:
        win.play.set_state(Gst.State.NULL)


if __name__ == "__main__":
    main()
