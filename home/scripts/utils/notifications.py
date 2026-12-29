#!/usr/bin/env python3
"""Notifications as a list that hangs from the bar. Takes the place of dunst.

Urgent ones on top, then the newest. The line under each one is its timer; it waits while the mouse is on the list.
Left click opens, right click closes, middle click closes all.
Low ones are grey; urgent ones are red, stay until closed and ignore do not disturb.
A number (notify-send -h int:value:51) is drawn as a row of blocks: see osd.sh.

Answers dunst's commands too, so "dunstctl set-paused toggle" and the like keep working.
To go back to dunst, start it in ~/.config/sway/config instead of this.
"""
import json
import re
import subprocess as sp
import sys
import time
from html import escape
from pathlib import Path

import cairo
import gi

gi.require_version("Gdk", "3.0")
gi.require_version("Gtk", "3.0")
gi.require_version("GtkLayerShell", "0.1")
gi.require_version("PangoCairo", "1.0")
from gi.repository import Gdk, GdkPixbuf, Gio, GLib, Gtk, GtkLayerShell, Pango, PangoCairo

COLORS = Path(GLib.get_user_state_dir()) / "theme/colors.json"
FONT = "Iosevka Nerd Font 12"
MONO = "Iosevka Nerd Font Mono"
ICONS = "breeze-dark"
WIDTH = 430
RIGHT = 10  # as far from the screen's edge as the bar
OPACITY = 0.85
SHOWN = 5  # more than this wait under "3 more"
SECONDS = {0: 10, 1: 10, 2: 0}  # low, normal, critical; 0 stays until closed
OPEN, CLOSE = 0.16, 0.11  # seconds, like the Crisp style of the menus
PAD, SLOT, TEXT = 14, 60, 90  # edge, width of "[ icon ]", where the text starts
LOW, NORMAL, CRITICAL = 0, 1, 2
EXPIRED, DISMISSED, CLOSED = 1, 2, 3  # reasons, from the notification standard

BUS, PATH = "org.freedesktop.Notifications", "/org/freedesktop/Notifications"
API = """<node>
<interface name="org.freedesktop.Notifications">
  <method name="Notify"><arg type="s" direction="in"/><arg type="u" direction="in"/><arg type="s" direction="in"/>
    <arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="as" direction="in"/>
    <arg type="a{sv}" direction="in"/><arg type="i" direction="in"/><arg type="u" direction="out"/></method>
  <method name="CloseNotification"><arg type="u" direction="in"/></method>
  <method name="GetCapabilities"><arg type="as" direction="out"/></method>
  <method name="GetServerInformation"><arg type="s" direction="out"/><arg type="s" direction="out"/>
    <arg type="s" direction="out"/><arg type="s" direction="out"/></method>
  <signal name="NotificationClosed"><arg type="u"/><arg type="u"/></signal>
  <signal name="ActionInvoked"><arg type="u"/><arg type="s"/></signal>
  <signal name="ActivationToken"><arg type="u"/><arg type="s"/></signal>
</interface>
<interface name="org.dunstproject.cmd0">
  <method name="NotificationAction"><arg type="u" direction="in"/></method>
  <method name="NotificationCloseLast"/><method name="NotificationCloseAll"/>
  <method name="NotificationShow"/><method name="NotificationClearHistory"/>
  <method name="NotificationListHistory"><arg type="aa{sv}" direction="out"/></method>
  <method name="ConfigReload"><arg type="as" direction="in"/></method>
  <method name="Ping"/>
  <property name="paused" type="b" access="readwrite"/>
  <property name="displayedLength" type="u" access="read"/>
  <property name="historyLength" type="u" access="read"/>
  <property name="waitingLength" type="u" access="read"/>
</interface></node>"""

GLYPH = re.compile("[\ue000-\uf8ff\U000f0000-\U0010fffd]")
DEFAULT_GLYPH = {LOW: "\U000f009a", NORMAL: "\U000f009a", CRITICAL: "\U000f0026"}
TITLE_GLYPH = {"System": "\U000f035b", "Calendar": "\U000f00ed"}


def rgb(color):
    return [int(color[i:i + 2], 16) / 255 for i in (1, 3, 5)]


def ease(t):
    return 1 - (1 - min(max(t, 0), 1)) ** 3


def clean_markup(text):
    """The few tags apps may use; anything Pango can't read is shown as plain text."""
    text = re.sub(r"<img[^>]*>", "", text)
    text = re.sub(r"<a\b[^>]*>", "<u>", text).replace("</a>", "</u>").strip()
    text = re.sub(r"""font=(["'])monospace\1""", f"font='{MONO}'", text)
    try:
        Pango.parse_markup(text, -1, "\0")
        return text
    except GLib.Error:
        return escape(text)


def fit(pixbuf, width, height):
    scale = min(width / pixbuf.get_width(), height / pixbuf.get_height(), 1)
    size = [max(1, round(n * scale)) for n in (pixbuf.get_width(), pixbuf.get_height())]
    return pixbuf.scale_simple(*size, GdkPixbuf.InterpType.BILINEAR)


def picture(app_icon, hints, theme):
    """The picture sent along, else the app's icon, else None."""
    for name in ("image-data", "image_data", "icon_data"):
        if data := hints.lookup_value(name, GLib.VariantType("(iiibiiay)")):
            w, h, stride, alpha, bits = (data.get_child_value(i).unpack() for i in range(5))
            pixels = data.get_child_value(6).get_data_as_bytes()
            if w > 0 and h > 0 and bits == 8 and pixels.get_size() >= stride * (h - 1) + w * (4 if alpha else 3):
                return fit(GdkPixbuf.Pixbuf.new_from_bytes(pixels, GdkPixbuf.Colorspace.RGB, alpha, 8, w, h, stride), 38, 32)
    names = [hint(hints, "image-path"), hint(hints, "image_path"), app_icon]
    if entry := hint(hints, "desktop-entry"):
        try:
            if icon := Gio.DesktopAppInfo.new(f"{entry}.desktop").get_icon():
                names.append(icon.to_string())
        except TypeError:  # no such app
            pass
        names.append(entry)
    for name in filter(None, names):
        if name.startswith("file://"):
            name = Gio.File.new_for_uri(name).get_path() or ""
        try:
            if name.startswith("/"):
                return fit(GdkPixbuf.Pixbuf.new_from_file_at_size(name, 76, 64), 38, 32)
            if theme.has_icon(name):
                return fit(theme.load_icon(name, 28, Gtk.IconLookupFlags.FORCE_SIZE), 38, 32)
        except GLib.Error:
            pass
    return None


def hint(hints, name, default=None):
    value = hints.lookup_value(name, None)
    return default if value is None else value.unpack()


class Row:
    def __init__(self, number, app, title, body, icon, actions, hints, timeout, theme):
        self.id, self.app = number, app
        self.urgency = min(int(hint(hints, "urgency", NORMAL)), CRITICAL)
        value = hint(hints, "value")
        self.value = value if isinstance(value, (int, float)) else None
        self.actions = list(zip(actions[::2], actions[1::2]))
        self.keep = bool(hint(hints, "resident", False))
        self.tag = next((t for n in ("x-dunst-stack-tag", "x-canonical-private-synchronous") if (t := hint(hints, n))), None)
        if app == "Sessions":
            self.tag = "sessions"  # one at a time
        self.picture = picture(icon, hints, theme)
        # Our own scripts put an icon in the title: move it into the brackets
        found = GLYPH.search(title)
        self.glyph = found[0] if found else TITLE_GLYPH.get(title, DEFAULT_GLYPH[self.urgency])
        self.title, self.body = GLYPH.sub("", title).strip() if found else title.strip(), clean_markup(body)
        self.total = timeout / 1000 if timeout > 0 else 0 if timeout == 0 else SECONDS[self.urgency]
        self.left = self.total
        self.born, self.count = time.time(), 1
        self.open, self.moving = 0.0, None  # how far it has slid out; (from, to, start, seconds)
        self.height, self.buttons = 0, []

    def slide(self, to, seconds):
        self.moving = (self.open, to, time.monotonic(), seconds)

    def age(self):
        minutes = int((time.time() - self.born) / 60)
        text = "now" if minutes < 1 else f"{minutes}m" if minutes < 60 else f"{minutes // 60}h"
        return f"×{self.count} {text}" if self.count > 1 else text


class Daemon:
    def __init__(self, bus):
        self.bus = bus
        self.rows, self.waiting, self.history = [], [], []
        self.last_id, self.paused, self.hover = 0, False, False
        self.ticking = self.timer = 0
        self.last = time.monotonic()
        self.theme = Gtk.IconTheme()
        self.theme.set_custom_theme(ICONS)
        self.load_colors()

        self.window = window = Gtk.Window()
        window.set_app_paintable(True)
        window.set_visual(window.get_screen().get_rgba_visual())
        GtkLayerShell.init_for_window(window)
        GtkLayerShell.set_namespace(window, "notifications")
        GtkLayerShell.set_layer(window, GtkLayerShell.Layer.OVERLAY)
        for edge in (GtkLayerShell.Edge.TOP, GtkLayerShell.Edge.RIGHT):
            GtkLayerShell.set_anchor(window, edge, True)
        GtkLayerShell.set_margin(window, GtkLayerShell.Edge.RIGHT, RIGHT)
        self.area = Gtk.DrawingArea()
        self.area.add_events(Gdk.EventMask.BUTTON_PRESS_MASK | Gdk.EventMask.BUTTON_RELEASE_MASK |
                             Gdk.EventMask.ENTER_NOTIFY_MASK | Gdk.EventMask.LEAVE_NOTIFY_MASK)
        self.area.connect("draw", self.draw)
        self.area.connect("button-release-event", self.click)
        self.area.connect("enter-notify-event", self.set_hover, True)
        self.area.connect("leave-notify-event", self.set_hover, False)
        window.add(self.area)
        self.area.show()

    def load_colors(self):
        self.hex = json.loads(COLORS.read_text())
        self.rgb = {name: rgb(value) for name, value in self.hex.items() if str(value).startswith("#")}

    # ---- what is on the list ----

    def visible(self):
        """Urgent first, then the newest; volume and the like last."""
        rows = sorted(self.rows, key=lambda r: (r.value is not None, r.urgency != CRITICAL, -r.id))
        leaving = [r for r in rows if r.moving and r.moving[1] == 0]
        stay = [r for r in rows if r not in leaving]
        shown = set(stay[:SHOWN] + leaving)
        return [r for r in rows if r in shown], len(stay[SHOWN:])

    def notify(self, app, replaces, icon, title, body, actions, hints, timeout):
        self.last_id += 1
        row = Row(replaces or self.last_id, app, title, body, icon, actions, hints, timeout, self.theme)
        if replaces > self.last_id:
            self.last_id = replaces
        if self.paused and row.value is None and row.urgency != CRITICAL:
            self.waiting = [w for w in self.waiting if w.id != row.id] + [row]
            self.tell("waitingLength")
            return row.id
        self.add(row)
        return row.id

    def add(self, row):
        for old in self.rows:
            if old.moving and old.moving[1] == 0:
                continue
            same = (old.app, old.title, old.body, old.actions) == (row.app, row.title, row.body, row.actions) and row.value is None
            if old.id == row.id or (row.tag and old.tag == row.tag) or same:
                row.count = old.count + 1 if same and old.id != row.id else 1
                row.open, row.moving = old.open, old.moving  # takes over its place
                self.rows[self.rows.index(old)] = row
                if old.id != row.id:
                    self.signal("NotificationClosed", "(uu)", old.id, CLOSED)
                break
        else:
            if not self.rows:
                self.go_to_focused_screen()
            self.rows.append(row)
            row.slide(1, OPEN)
        self.refresh()

    def close(self, row, reason):
        if row.moving and row.moving[1] == 0:
            return
        row.slide(0, CLOSE)
        if row.value is None:
            self.history = (self.history + [row])[-20:]
        self.signal("NotificationClosed", "(uu)", row.id, reason)
        self.refresh()

    def close_all(self):
        for row in list(self.rows):
            self.close(row, DISMISSED)

    def act(self, row, key):
        if key in dict(row.actions):
            # Lets the app bring its window to the front
            context = Gdk.Display.get_default().get_app_launch_context()
            info = Gio.AppInfo.create_from_commandline("true", None, Gio.AppInfoCreateFlags.SUPPORTS_STARTUP_NOTIFICATION)
            if token := context.get_startup_notify_id(info, []):
                self.signal("ActivationToken", "(us)", row.id, token)
            self.signal("ActionInvoked", "(us)", row.id, key)
        if not row.keep:
            self.close(row, DISMISSED)

    def pause(self, on):
        self.paused = on
        if not on:
            waiting, self.waiting = self.waiting, []
            for row in waiting:
                row.born = time.time()
                self.add(row)
        self.tell("paused", "waitingLength")
        self.tell_bar()

    def tell_bar(self):
        """The bar's do not disturb button changes at once instead of asking again and again."""
        sp.Popen(["pkill", "-RTMIN+9", "-x", "waybar"])

    # ---- time ----

    def refresh(self):
        """Something changed: lay the list out again and keep it moving."""
        self.last = time.monotonic()
        rows, more = self.visible()
        for row in rows:
            self.measure(row)
        height = sum(r.height for r in rows) + (30 if more else 0) + 1
        self.area.set_size_request(WIDTH, max(height, 1))
        self.window.resize(WIDTH, max(height, 1))
        if rows and not self.window.get_visible():
            self.window.show()
        self.area.queue_draw()
        if not self.ticking and any(r.moving for r in self.rows):
            self.ticking = self.area.add_tick_callback(self.frame)
        if not self.timer and self.rows:
            self.timer = GLib.timeout_add(50, self.count_down)
        self.tell("displayedLength", "historyLength")

    def frame(self, *_):
        now = time.monotonic()
        for row in list(self.rows):
            if row.moving:
                start, to, since, seconds = row.moving
                t = (now - since) / seconds
                row.open = start + (to - start) * ease(t)
                if t >= 1:
                    row.open, row.moving = to, None
                    if to == 0:
                        self.rows.remove(row)
        self.area.queue_draw()
        if any(r.moving for r in self.rows):
            return True
        self.ticking = 0
        if self.rows:
            self.refresh()
        else:
            self.window.hide()
            self.hover = False
        return False

    def count_down(self):
        now = time.monotonic()
        passed, self.last = now - self.last, now
        if not self.rows:
            self.timer = 0
            return False
        rows, _ = self.visible()
        y = 0
        for row in rows:
            y += row.height * row.open
            if row.total and not row.moving and not self.hover:
                row.left -= passed
                if row.left <= 0:
                    self.close(row, EXPIRED)
                elif row.value is None:
                    self.area.queue_draw_area(0, int(y) - 3, WIDTH, 5)
        return True

    # ---- drawing ----

    def text(self, markup, width=None, lines=1, size=None):
        layout = self.area.create_pango_layout("")
        font = Pango.FontDescription(FONT)
        if size:
            font.set_size(size * Pango.SCALE)
        layout.set_font_description(font)
        layout.set_markup(markup, -1)
        if width:
            layout.set_width(width * Pango.SCALE)
            layout.set_wrap(Pango.WrapMode.WORD_CHAR)
            layout.set_ellipsize(Pango.EllipsizeMode.END)
            layout.set_height(-lines)
        return layout

    def measure(self, row):
        age = self.text(row.age(), size=10).get_pixel_size()[0]
        if row.value is not None:
            row.height = 42
            return
        width = WIDTH - TEXT - PAD
        row.head = self.text(f"<b>{escape(row.title or row.app)}</b>", width - age - 10)
        # Long details like the calendar are sent as low; the rest shouldn't cover the screen
        row.text = self.text(row.body, width, 18 if row.urgency == LOW else 4) if row.body else None
        height = row.head.get_pixel_size()[1] + (row.text.get_pixel_size()[1] if row.text else 0)
        row.buttons, x = [], TEXT
        for key, label in row.actions:
            if key == "default" or not label:
                continue
            layout = self.text(f"[ {escape(label)} ]")
            w, h = layout.get_pixel_size()
            if x + w > WIDTH - PAD:
                break
            row.buttons.append((key, layout, x, height + 4, w, h))
            x += w + 12
        if row.buttons:
            height += 4 + row.buttons[0][5]
        row.height = max(60, height + 17)
        row.top = (row.height - 1 - height) // 2

    def put(self, cr, layout, x, y, color):
        cr.set_source_rgb(*self.rgb[color])
        cr.move_to(x, y)
        PangoCairo.show_layout(cr, layout)

    def draw_row(self, cr, row):
        height = row.height
        middle = (min(height, 60) - 1) / 2 if row.value is None else (height - 1) / 2
        line, strong = {LOW: ("muted", "soft"), NORMAL: ("accent", "bright"), CRITICAL: ("danger", "danger")}[row.urgency]
        if row.value is not None:
            strong = "bright"
        if row.urgency == CRITICAL:
            cr.set_operator(cairo.Operator.SOURCE)
            cr.set_source_rgba(*self.rgb["danger_background"], OPACITY + 0.1)
            cr.rectangle(0, 0, WIDTH, height)
            cr.fill()
            cr.set_operator(cairo.Operator.OVER)
        bracket = self.text("[", size=14)
        w, h = bracket.get_pixel_size()
        self.put(cr, bracket, PAD, middle - h / 2, "soft")
        self.put(cr, self.text("]", size=14), PAD + SLOT - w, middle - h / 2, "soft")
        if row.picture:
            pw, ph = row.picture.get_width(), row.picture.get_height()
            Gdk.cairo_set_source_pixbuf(cr, row.picture, round(PAD + (SLOT - pw) / 2), round(middle - ph / 2))
            cr.paint()
        else:
            glyph = self.text(row.glyph, size=18)
            ink = glyph.get_pixel_extents()[0]
            self.put(cr, glyph, PAD + SLOT / 2 - ink.x - ink.width / 2, middle - ink.y - ink.height / 2, strong)

        if row.value is not None:  # 20 blocks are 100%; above that they turn the warning colour
            label = self.text(f"{round(row.value)}%")
            lw, lh = label.get_pixel_size()
            self.put(cr, label, WIDTH - PAD - lw, middle - lh / 2, "soft")
            step = (WIDTH - PAD - 48 - TEXT) / 20
            on, over = round(row.value / 5), round((row.value - 100) / 5)
            for i in range(20):
                cr.set_source_rgb(*self.rgb["warning" if i < over else "accent" if i < on else "surface"])
                cr.rectangle(round(TEXT + i * step), round(middle - 5), round(step) - 3, 10)
                cr.fill()
        else:
            self.put(cr, row.head, TEXT, row.top, strong)
            if row.text:
                self.put(cr, row.text, TEXT, row.top + row.head.get_pixel_size()[1], "text" if row.urgency == CRITICAL else "soft")
            for _, layout, x, y, _, _ in row.buttons:
                self.put(cr, layout, x, row.top + y, "text")
            age = self.text(row.age(), size=10)
            aw, _ = age.get_pixel_size()
            self.put(cr, age, WIDTH - PAD - aw, row.top + 2, "soft")

        if row.value is None:
            cr.set_source_rgb(*self.rgb["surface"])
            cr.rectangle(0, height - 1, WIDTH, 1)
            cr.fill()
            cr.set_source_rgb(*self.rgb[line])
            cr.rectangle(0, height - 2, WIDTH * (row.left / row.total if row.total else 1), 2)
            cr.fill()

    def draw(self, _, cr):
        cr.set_operator(cairo.Operator.SOURCE)
        cr.set_source_rgba(0, 0, 0, 0)
        cr.paint()
        cr.set_operator(cairo.Operator.OVER)
        rows, more = self.visible()
        total = sum(r.height * r.open for r in rows) + (30 if more else 0)
        if total < 1:
            return
        cr.rectangle(0, 0, WIDTH, total + 1)
        cr.clip()
        cr.set_source_rgba(*self.rgb["background"], OPACITY)
        cr.paint()
        y = 0
        for row in rows:
            room = row.height * row.open
            cr.save()
            cr.rectangle(0, y, WIDTH, room)
            cr.clip()
            cr.translate(0, round(y + room - row.height))  # slides out from under the one above
            self.draw_row(cr, row)
            cr.restore()
            y += room
        if more:
            self.put(cr, self.text(f"{more} more", size=11), TEXT, y + 6, "soft")
        # The outline, open at the top where the bar's own line is
        cr.set_source_rgb(*self.rgb["accent"])
        cr.set_line_width(1)
        cr.move_to(0.5, 0)
        cr.line_to(0.5, total + 0.5)
        cr.line_to(WIDTH - 0.5, total + 0.5)
        cr.line_to(WIDTH - 0.5, 0)
        cr.stroke()

    # ---- mouse and screen ----

    def set_hover(self, _, event, on):
        self.hover = on
        self.last = time.monotonic()

    def click(self, _, event):
        if event.button == 2:
            self.close_all()
            return
        y = 0
        for row in self.visible()[0]:
            room = row.height * row.open
            if y <= event.y < y + room:
                if event.button == 3:
                    self.close(row, DISMISSED)
                elif event.button == 1:
                    for key, _, x, top, w, h in row.buttons:
                        if x <= event.x <= x + w and 0 <= event.y - y - row.top - top <= h:
                            return self.act(row, key)
                    self.act(row, "default")
                return
            y += room

    def go_to_focused_screen(self):
        try:
            out = sp.run(["swaymsg", "-t", "get_workspaces"], capture_output=True, text=True, timeout=1)
            r = next(w for w in json.loads(out.stdout) if w["focused"])["rect"]
            monitor = Gdk.Display.get_default().get_monitor_at_point(r["x"] + r["width"] // 2, r["y"] + r["height"] // 2)
            GtkLayerShell.set_monitor(self.window, monitor)
        except (OSError, ValueError, StopIteration, sp.TimeoutExpired):
            pass  # sway picks one

    # ---- messages from apps and dunstctl ----

    def signal(self, name, kind, *values):
        self.bus.emit_signal(None, PATH, BUS, name, GLib.Variant(kind, values))

    def tell(self, *names):
        changed = {name: self.get(None, None, None, None, name) for name in names}
        self.bus.emit_signal(None, PATH, "org.freedesktop.DBus.Properties", "PropertiesChanged",
                             GLib.Variant("(sa{sv}as)", ("org.dunstproject.cmd0", changed, [])))

    def get(self, _bus, _sender, _path, _interface, name):
        if name == "paused":
            return GLib.Variant("b", self.paused)
        return GLib.Variant("u", len({"displayedLength": self.rows, "historyLength": self.history,
                                      "waitingLength": self.waiting}[name]))

    def set(self, _bus, _sender, _path, _interface, name, value):
        if name == "paused":
            self.pause(value.unpack())
        return True

    def call(self, _bus, _sender, _path, _interface, method, args, reply):
        try:
            reply.return_value(self.answer(method, args))
        except Exception as e:  # one odd notification mustn't leave its app waiting
            print(f"{method}: {e!r}", file=sys.stderr)
            reply.return_dbus_error("org.freedesktop.DBus.Error.Failed", str(e))

    def answer(self, method, args):
        find = lambda number: next((r for r in self.rows if r.id == number), None)
        match method:
            case "Notify":
                app, replaces, icon, title, body, actions = (args.get_child_value(i).unpack() for i in range(6))
                return GLib.Variant("(u)", (self.notify(app, replaces, icon, title, body, actions,
                                                       args.get_child_value(6), args.get_child_value(7).unpack()),))
            case "GetCapabilities":
                return GLib.Variant("(as)", (["body", "body-markup", "actions", "icon-static", "x-dunst-stack-tag"],))
            case "GetServerInformation":
                return GLib.Variant("(ssss)", ("bar-notifications", "dotfiles", "1", "1.2"))
            case "CloseNotification":
                number = args.unpack()[0]
                self.waiting = [w for w in self.waiting if w.id != number]
                if row := find(number):
                    self.close(row, CLOSED)
            case "NotificationAction":
                rows = self.visible()[0]
                if args.unpack()[0] < len(rows):
                    self.act(rows[args.unpack()[0]], "default")
            case "NotificationCloseLast":
                if rows := self.visible()[0]:
                    self.close(rows[0], DISMISSED)
            case "NotificationCloseAll":
                self.close_all()
            case "NotificationClearHistory":
                self.history = []
                self.tell("historyLength")
            case "NotificationShow":  # brings back the last one that closed
                if self.history:
                    row = self.history.pop()
                    row.left = row.total
                    if row not in self.rows:
                        row.open, row.moving = 0.0, None
                        self.add(row)
            case "NotificationListHistory":
                pack = lambda r: {"id": GLib.Variant("i", r.id), "appname": GLib.Variant("s", r.app),
                                  "summary": GLib.Variant("s", r.title), "body": GLib.Variant("s", r.body)}
                return GLib.Variant("(aa{sv})", ([pack(r) for r in reversed(self.history)],))
            case "ConfigReload":
                self.load_colors()
                self.area.queue_draw()
        return None


def main():
    running = []

    def on_bus(bus, _name):
        daemon = Daemon(bus)
        for interface in Gio.DBusNodeInfo.new_for_xml(API).interfaces:
            bus.register_object(PATH, interface, daemon.call, daemon.get, daemon.set)
        running.append(daemon)

    def on_lost(*_):
        print("Another notification program is running (dunst?)", file=sys.stderr)
        Gtk.main_quit()

    Gio.bus_own_name(Gio.BusType.SESSION, BUS, Gio.BusNameOwnerFlags.DO_NOT_QUEUE, on_bus,
                     lambda *_: running[0].tell_bar(), on_lost)
    Gtk.main()


if __name__ == "__main__":
    main()
