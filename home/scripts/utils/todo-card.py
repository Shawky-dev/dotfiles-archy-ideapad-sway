#!/usr/bin/env python3
"""Always-on todo card (read-only). Drag it with the mouse to move it.

Shows ~/notes/todo.md and redraws when it changes. Edit with
~/.config/rofi/scripts/todo.sh. Show/hide (or start):
    todo-card.py --toggle
    todo-card.py --here      (move to the focused monitor; the rofi menu does this)
It shows on the focused monitor; toggling while it's on another monitor
brings it over instead of hiding it.
"""
import json
import os
import subprocess
import signal
import sys
from pathlib import Path

import cairo
import gi

gi.require_version("Gtk", "3.0")
gi.require_version("Gdk", "3.0")
gi.require_version("GtkLayerShell", "0.1")
from gi.repository import Gdk, Gio, GLib, Gtk, GtkLayerShell, Pango  # noqa: E402


FILE = Path.home() / "notes" / "todo.md"
WIDTH = 320
# Default spot, measured from the monitor's top-right corner. Dragging the
# card saves a new spot to STATE, used on every monitor.
MARGIN_RIGHT = 12
MARGIN_TOP = 40  # clears the bar
STATE = Path(GLib.get_user_state_dir()) / "todo-card.json"

# Colours come from the current theme (~/scripts/display/theme.py)
COLORS = Path(GLib.get_user_state_dir()) / "theme" / "gtk.css"
CSS = """
#card {
    background-color: alpha(@background, 0.85);
    border: 1px solid @accent;
    border-radius: 2px;
    padding: 8px 12px 12px;
}
label { font-family: "Iosevka Nerd Font"; font-size: 12pt; color: @text; }
#title, #count { color: @bright; font-weight: bold; }
.bracket { color: @soft; font-size: 14.5pt; }
.box { color: @soft; }
.done { color: @faint; }
.text.done { text-decoration-line: line-through; }
progressbar { margin: 4px 0 8px; }
progressbar trough, progressbar progress { min-height: 2px; min-width: 0; border: none; border-radius: 0; box-shadow: none; }
progressbar trough { background: @surface; }
progressbar progress { background: @accent; }
"""


def read_tasks():
    try:
        lines = FILE.read_text().splitlines()
    except FileNotFoundError:
        return []
    tasks = []
    for line in lines:
        if line.startswith("- [ ] "):
            tasks.append((False, line[6:]))
        elif line[:6].lower() == "- [x] ":
            tasks.append((True, line[6:]))
    # open tasks first, like the rofi menu
    return [t for t in tasks if not t[0]] + [t for t in tasks if t[0]]


def focused_monitor(display):
    """Monitor of the focused workspace (falls back to the mouse's)."""
    try:
        out = subprocess.run(["swaymsg", "-t", "get_workspaces"], capture_output=True, text=True, timeout=1)
        ws = next(w for w in json.loads(out.stdout) if w["focused"])
        r = ws["rect"]
        return display.get_monitor_at_point(r["x"] + r["width"] // 2, r["y"] + r["height"] // 2)
    except Exception:
        _, x, y = display.get_default_seat().get_pointer().get_position()[0:3]
        return display.get_monitor_at_point(x, y)


def load_offset():
    try:
        d = json.loads(STATE.read_text())
        return int(d["right"]), int(d["top"])
    except Exception:
        return MARGIN_RIGHT, MARGIN_TOP


def label(text, *classes, **props):
    widget = Gtk.Label(label=text, **props)
    for name in classes:
        widget.get_style_context().add_class(name)
    return widget


def bracketed(text, name):
    """[ text ], like the groups in the bar."""
    box = Gtk.Box(spacing=7)
    middle = label(text)
    middle.set_name(name)
    for part in (label("[", "bracket"), middle, label("]", "bracket")):
        box.pack_start(part, False, False, 0)
    return box


class Card(Gtk.Window):
    def __init__(self):
        # Wayland windows can't place themselves, so this is a transparent layer
        # over the whole screen with the card inside it. Only the card takes clicks.
        super().__init__()
        GtkLayerShell.init_for_window(self)
        GtkLayerShell.set_namespace(self, "todo-card")
        GtkLayerShell.set_layer(self, GtkLayerShell.Layer.TOP)
        GtkLayerShell.set_exclusive_zone(self, -1)  # measure from the screen edge, not the bar
        for edge in ("TOP", "BOTTOM", "LEFT", "RIGHT"):
            GtkLayerShell.set_anchor(self, getattr(GtkLayerShell.Edge, edge), True)
        self.hidden = False
        self.drag = None  # (pointer x, pointer y, right, top) at the start of a drag
        self.offset = load_offset()
        self.mon = focused_monitor(self.get_display())
        self.set_app_paintable(True)
        visual = self.get_screen().get_rgba_visual()
        if visual:
            self.set_visual(visual)
        self.connect("draw", self.clear_bg)

        self.add_events(Gdk.EventMask.BUTTON_PRESS_MASK | Gdk.EventMask.BUTTON_RELEASE_MASK
                        | Gdk.EventMask.POINTER_MOTION_MASK)
        self.connect("realize", lambda *_: self.get_window().set_cursor(
            Gdk.Cursor.new_from_name(self.get_display(), "grab")))
        self.connect("button-press-event", self.drag_start)
        self.connect("motion-notify-event", self.drag_move)
        self.connect("button-release-event", self.drag_end)

        self.box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=4)
        self.box.set_name("card")
        self.box.set_size_request(WIDTH, -1)
        self.add(self.box)
        self.box.set_halign(Gtk.Align.END)
        self.box.set_valign(Gtk.Align.START)
        self.box.connect("size-allocate", self.click_area)

        self.monitor = Gio.File.new_for_path(str(FILE)).monitor_file(Gio.FileMonitorFlags.NONE, None)
        self.monitor.connect("changed", lambda *_: self.render())
        try:
            from gi.repository import GLibUnix
            add_signal = GLibUnix.signal_add
        except ImportError:  # older PyGObject
            add_signal = GLib.unix_signal_add
        add_signal(GLib.PRIORITY_DEFAULT, signal.SIGUSR1, self.toggle)
        add_signal(GLib.PRIORITY_DEFAULT, signal.SIGUSR2, self.come_here)
        self.render()

    def clear_bg(self, _widget, cr):
        cr.set_operator(cairo.OPERATOR_CLEAR)
        cr.paint()
        cr.set_operator(cairo.OPERATOR_OVER)
        return False

    def click_area(self, _box, a):
        self.input_shape_combine_region(cairo.Region(cairo.RectangleInt(a.x, a.y, a.width, a.height)))

    def clamp(self, right, top):
        """Keep the whole card on its monitor."""
        geo = self.mon.get_geometry()
        a = self.box.get_allocation()
        return (int(min(max(right, 0), max(geo.width - max(a.width, WIDTH), 0))),
                int(min(max(top, 0), max(geo.height - a.height, 0))))

    def render(self):
        for child in self.box.get_children():
            child.destroy()
        tasks = read_tasks()
        finished = sum(done for done, _ in tasks)

        header = Gtk.Box()
        header.pack_start(bracketed("Todo", "title"), False, False, 0)
        header.pack_end(bracketed(f"{finished}/{len(tasks)}", "count"), False, False, 0)
        self.box.pack_start(header, False, False, 0)
        # A thin line that fills up as tasks get done
        self.box.pack_start(Gtk.ProgressBar(fraction=finished / max(len(tasks), 1)), False, False, 0)

        for done, text in tasks:
            state = ["done"] if done else []
            row = Gtk.Box(spacing=10)
            row.pack_start(label("󰄲" if done else "󰄱", "box", *state, yalign=0), False, False, 0)
            row.pack_start(label(text, "text", *state, xalign=0, wrap=True, wrap_mode=Pango.WrapMode.WORD_CHAR,
                                 max_width_chars=30), True, True, 0)
            self.box.pack_start(row, False, False, 0)

        if tasks and not self.hidden:
            self.show_all()
            self.place()
        else:
            self.hide()

    def place(self):
        """Put the card at the saved offset from self.mon's top-right corner."""
        if GtkLayerShell.get_monitor(self) != self.mon:
            GtkLayerShell.set_monitor(self, self.mon)
        right, top = self.clamp(*self.offset)
        self.box.set_margin_end(right)
        self.box.set_margin_top(top)

    def drag_start(self, _w, event):
        if event.button == 1:
            self.drag = (event.x, event.y, *self.clamp(*self.offset))
            self.get_window().set_cursor(Gdk.Cursor.new_from_name(self.get_display(), "grabbing"))
        return True

    def drag_move(self, _w, event):
        if self.drag:
            px, py, right, top = self.drag
            self.offset = (int(right - event.x + px), int(top + event.y - py))
            self.place()
        return True

    def drag_end(self, _w, _event):
        if not self.drag:
            return True
        self.drag = None
        self.get_window().set_cursor(Gdk.Cursor.new_from_name(self.get_display(), "grab"))
        # Dropped past the edge: move to the monitor under the card's centre
        geo, card = self.mon.get_geometry(), self.box.get_allocation()
        right, top = self.offset
        x, y = geo.x + geo.width - right - card.width, geo.y + top
        self.mon = self.get_display().get_monitor_at_point(x + card.width // 2, y + card.height // 2)
        geo = self.mon.get_geometry()
        self.offset = self.clamp(geo.x + geo.width - x - card.width, y - geo.y)
        self.place()
        STATE.parent.mkdir(parents=True, exist_ok=True)
        STATE.write_text(json.dumps({"right": self.offset[0], "top": self.offset[1]}))
        return True

    def toggle(self):
        here = focused_monitor(self.get_display())
        if self.hidden or not self.get_visible():
            self.hidden = False  # show it on the focused monitor
        elif here != self.mon:
            pass  # visible on another monitor: bring it here instead of hiding
        else:
            self.hidden = True
        self.mon = here
        self.render()
        return GLib.SOURCE_CONTINUE

    def come_here(self):
        """Move to the focused monitor without changing shown/hidden."""
        self.mon = focused_monitor(self.get_display())
        self.place()
        return GLib.SOURCE_CONTINUE


PIDFILE = Path(GLib.get_user_runtime_dir()) / "todo-card.pid"


def running_pid():
    try:
        pid = int(PIDFILE.read_text())
        os.kill(pid, 0)
        return pid
    except (FileNotFoundError, ValueError, ProcessLookupError, PermissionError):
        return None


def main():
    pid = running_pid()
    if pid:
        # Already running: --toggle shows/hides it, --here moves it to the
        # focused monitor, a plain start does nothing.
        if "--toggle" in sys.argv:
            os.kill(pid, signal.SIGUSR1)
        elif "--here" in sys.argv:
            os.kill(pid, signal.SIGUSR2)
        return
    if "--here" in sys.argv:
        return
    PIDFILE.write_text(str(os.getpid()))

    provider = Gtk.CssProvider()

    def load_css(*_):
        try:
            provider.load_from_data((COLORS.read_text() + CSS).encode())
        except (OSError, GLib.Error) as e:
            print(f"Colours not loaded: {e}", file=sys.stderr)

    load_css()
    colors_watch = Gio.File.new_for_path(str(COLORS)).monitor_file(Gio.FileMonitorFlags.WATCH_MOVES, None)
    colors_watch.connect("changed", load_css)
    Gtk.StyleContext.add_provider_for_screen(
        Gdk.Screen.get_default(), provider, Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION
    )
    FILE.parent.mkdir(parents=True, exist_ok=True)
    FILE.touch(exist_ok=True)
    Card()
    Gtk.main()


if __name__ == "__main__":
    main()
