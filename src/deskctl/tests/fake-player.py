#!/usr/bin/env python3
"""A pretend MPRIS player for the tests. Argument: its name. Each line on stdin is JSON:
{"status": "...", "meta": {"xesam:title": ["s", "..."], ...}}; it answers "ok"."""
import json
import sys

from gi.repository import Gio, GLib

XML = """<node><interface name="org.mpris.MediaPlayer2">
<property name="Identity" type="s" access="read"/></interface><interface name="org.mpris.MediaPlayer2.Player">
<property name="CanPlay" type="b" access="read"/><property name="PlaybackStatus" type="s" access="read"/><property name="Metadata" type="a{sv}" access="read"/>
</interface></node>"""
state = {"status": "Stopped", "meta": {}}
PATH, IFACE = "/org/mpris/MediaPlayer2", "org.mpris.MediaPlayer2.Player"


def value(name):
    if name == "CanPlay":
        return GLib.Variant("b", state.get("can_play", True))
    if name == "Identity":
        return GLib.Variant("s", sys.argv[1])
    if name == "PlaybackStatus":
        return GLib.Variant("s", state["status"])
    return GLib.Variant("a{sv}", {k: GLib.Variant(t, v) for k, (t, v) in state["meta"].items()})


bus = Gio.bus_get_sync(Gio.BusType.SESSION)
for interface in Gio.DBusNodeInfo.new_for_xml(XML).interfaces:
    bus.register_object(PATH, interface, None, lambda *a: value(a[4]), None)
Gio.bus_own_name_on_connection(bus, "org.mpris.MediaPlayer2." + sys.argv[1], 0,
                               lambda *a: print("ready", flush=True), lambda *a: sys.exit(1))
loop = GLib.MainLoop()


def read(source, condition):
    line = sys.stdin.readline()
    if not line:
        loop.quit()
        return False
    state.update(json.loads(line))
    changed = {n: value(n) for n in ("CanPlay", "PlaybackStatus", "Metadata")}
    bus.emit_signal(None, PATH, "org.freedesktop.DBus.Properties", "PropertiesChanged",
                    GLib.Variant("(sa{sv}as)", (IFACE, changed, [])))
    bus.flush_sync()
    print("ok", flush=True)
    return True


GLib.io_add_watch(sys.stdin.fileno(), GLib.IO_IN | GLib.IO_HUP, read)
loop.run()
