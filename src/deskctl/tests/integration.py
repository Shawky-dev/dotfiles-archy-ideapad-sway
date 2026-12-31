#!/usr/bin/env python3
"""deskctl against a private D-Bus, a fake player and a headless Sway, side by side with the
scripts it replaces where a checkout still has them. Nothing here reaches the real desktop.

    cargo build --release && python3 tests/integration.py [media] [lock] [layout] [signal]
"""
import http.server
import json
import os
import select
import shutil
import signal
import socket
import struct
import subprocess as sp
import sys
import tempfile
import threading
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[2]
BIN = Path(os.environ.get("DESKCTL", HERE.parent / "target/release/deskctl"))
MEDIA_PY = REPO / "home/.config/waybar/scripts/media.py"
BUTTON_SH = MEDIA_PY.with_name("media-button.sh")
COVER_SH = MEDIA_PY.with_name("cover.sh")
INFO_PY = REPO / "home/.config/gtklock/info.py"
LAYOUT_PY = REPO / "home/scripts/display/monitor-layout.py"
started, failures, boxes = [], [], []


def check(what, got, wanted=True):
    if got != wanted:
        failures.append(what)
        print(f"FAIL {what}: got {got!r}, wanted {wanted!r}")
    else:
        print(f"ok   {what}")


def start(*command, env, **options):
    options.setdefault("stdout", sp.PIPE)
    options.setdefault("stderr", sp.DEVNULL)
    proc = sp.Popen([str(c) for c in command], env=env, **options)
    started.append(proc)
    return proc


def out(*command, env):
    return sp.run([str(c) for c in command], env=env, capture_output=True, timeout=20).stdout.decode(errors="replace")


def lines(proc, quiet=0.7, first=4):
    """What it printed until it went quiet."""
    got, fd, wait = b"", proc.stdout.fileno(), first
    while select.select([fd], [], [], wait)[0]:
        chunk = os.read(fd, 65536)
        if not chunk:
            break
        got, wait = got + chunk, quiet
    return got.decode().splitlines()


def gone(pid, within=3):
    until = time.time() + within
    while True:
        try:
            if Path(f"/proc/{pid}/stat").read_text().rsplit(")", 1)[1].split()[0] == "Z":
                return True
        except OSError:
            return True
        if time.time() >= until:
            return False
        time.sleep(0.05)


class Sandbox:
    def __init__(self):
        self.root = Path(tempfile.mkdtemp(prefix="dk", dir="/tmp"))
        boxes.append(self)
        self.runtime, home, shims = self.root / "run", self.root / "home", self.root / "bin"
        for d in (self.runtime, home / ".local/state/theme", home / ".config/waybar/scripts", shims):
            d.mkdir(parents=True)
        self.runtime.chmod(0o700)
        (home / ".local/state/theme/colors.json").write_text('{"soft": "#a89984"}')
        # The old scripts would signal the real waybar and stop the real wl-mirror
        self.script(shims / "pkill", "#!/bin/sh\nexit 0\n")
        if COVER_SH.exists():
            (home / ".config/waybar/scripts/cover.sh").symlink_to(COVER_SH)
            (home / ".config/waybar/scripts/media.py").symlink_to(MEDIA_PY)
        keep = {k: v for k, v in os.environ.items() if k in ("PATH", "LANG", "DBUS_SESSION_BUS_ADDRESS")}
        self.env = keep | {"HOME": str(home), "XDG_RUNTIME_DIR": str(self.runtime), "DESKCTL_NO_SIGNAL": "1",
                           "PATH": f"{shims}:{keep['PATH']}", "PYTHONDONTWRITEBYTECODE": "1"}
        self.home, self.shims = home, shims

    @staticmethod
    def script(path, text):
        path.write_text(text)
        path.chmod(0o755)


class Player:
    def __init__(self, box, name):
        self.proc = start("python3", HERE / "fake-player.py", name, env=box.env, stdin=sp.PIPE)
        assert self.proc.stdout.readline() == b"ready\n"

    def set(self, status, title=None, artist=None, url=None, art=None, **raw):
        meta = {k: v for k, v in {"xesam:title": title and ("s", title), "xesam:artist": artist and ("as", [artist]),
                                  "xesam:url": url and ("s", url), "mpris:artUrl": art and ("s", art)}.items() if v}
        meta.update(raw.get("meta", {}))
        self.proc.stdin.write((json.dumps({"status": status, "meta": meta, "can_play": raw.get("can_play", True)}) + "\n").encode())
        self.proc.stdin.flush()
        assert self.proc.stdout.readline() == b"ok\n"

    def quit(self):
        self.proc.stdin.close()
        self.proc.wait(5)


def web(box):
    class Handler(http.server.BaseHTTPRequestHandler):
        hits = []

        def log_message(self, *a):
            pass

        def do_GET(self):
            self.hits.append(self.path)
            if self.path == "/404":
                return self.send_error(404)
            self.send_response(200)
            if self.path != "/big-unsized":
                self.send_header("Content-Length", str(3_000_000 if self.path.startswith("/big") else 100))
            self.end_headers()
            if self.path == "/slow":
                time.sleep(9)
            try:
                self.wfile.write(b"x" * (3_000_000 if self.path.startswith("/big") else 100))
            except OSError:
                pass

    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return f"http://127.0.0.1:{server.server_address[1]}", Handler.hits


def parent_death(box, command):
    """Kill the parent while stdout stays open: only the parent's death can end it."""
    read, write = os.pipe()
    parent = start("python3", "-c", "import subprocess,sys,time\n"
                   "p=subprocess.Popen(sys.argv[2:], stdout=int(sys.argv[1]), pass_fds=[])\n"
                   "print(p.pid, flush=True); time.sleep(60)", write, *command, env=box.env, pass_fds=[write])
    child = int(parent.stdout.readline())
    time.sleep(0.5)
    parent.kill()
    parent.wait()
    check(f"{command[1]}: dies with its parent", gone(child))
    os.close(read)
    os.close(write)


def closed_stdout(box, command, orphan=False):
    """Close stdout while nothing happens."""
    if orphan:  # as GLib spawns it: the parent is already gone
        proc = start("sh", "-c", '"$@" & echo $! >&2', "sh", *command, env=box.env, stderr=sp.PIPE)
        pid = int(proc.stderr.readline())
    else:
        proc = start(*command, env=box.env)
        pid = proc.pid
    time.sleep(1)
    proc.stdout.close()
    check(f"{command[1]}: ends when stdout closes{' (orphan)' if orphan else ''}", gone(pid))


def media_tests(box, daemon):
    old = MEDIA_PY.exists()
    new = start(BIN, "media", env=box.env)
    ref = start(MEDIA_PY, env=box.env) if old else None
    check("nothing printed without a player", lines(new, first=1.5), [])

    def one_shots(step):
        for which in ["prev", "play", "next", "open", "close", "nonsense"]:
            if old:
                check(f"{step}: button {which}", out(BIN, "media-button", which, env=box.env),
                      out(BUTTON_SH, which, env=box.env))
        if old:
            check(f"{step}: cover", out(BIN, "cover", env=box.env), out(COVER_SH, env=box.env))

    one_shots("no player")
    daemon_proc = start("playerctld", env=box.env, stdout=sp.DEVNULL) if daemon else None
    time.sleep(0.5)
    player = Player(box, "mpv")
    base, hits = web(box)
    art = box.root / "my cover é.png"
    art.write_bytes(b"png")
    steps = [
        ("playing", dict(status="Playing", title="Adele - Hello (Official Video)", artist="AdeleVEVO",
                         url="https://youtu.be/x", art="file://" + str(art).replace(" ", "%20").replace("é", "%C3%A9"))),
        ("paused", dict(status="Paused", title="Adele - Hello (Official Video)", artist="AdeleVEVO")),
        ("arabic", dict(status="Playing", title="عمرو دياب - تملي معاك (فيديو كليب)", artist="Amr Diab",
                        art=base + "/a")),
        ("no artist", dict(status="Playing", title="Tom & Jerry's <song>", art=base + "/404")),
        ("odd types", dict(status="Playing", meta={"xesam:title": ["i", 42], "xesam:artist": ["s", "solo"],
                                                   "mpris:artUrl": ["b", True]})),
        ("two artists", dict(status="Playing", meta={"xesam:title": ["s", "Duet"],
                                                     "xesam:artist": ["as", ["One", "Two"]]})),
        ("no art", dict(status="Playing", title="Quiet one")),
        ("too big", dict(status="Playing", title="Big", art=base + "/big")),
        ("other scheme", dict(status="Playing", title="Ftp", art="ftp://x/y")),
        ("stopped", dict(status="Stopped", title="Gone")),
        ("no title", dict(status="Playing")),
        ("cannot play", dict(status="Playing", title="Hidden", artist="x", can_play=False)),
        ("again", dict(status="Playing", title="Back again", artist="Someone")),
    ]
    for step, change in steps:
        player.set(**change)
        got = lines(new)
        if old:
            check(f"{step}: line", got[-1:], lines(ref, quiet=0.3, first=1)[-1:])
        else:
            print(step, got)
        one_shots(step)

    player.set("Playing", title="Web", art=base + "/w")
    lines(new)
    hits.clear()
    both = [start(BIN, "cover", env=box.env) for _ in range(2)]
    paths = {p.communicate(timeout=10)[0].decode().strip() for p in both}
    check("two covers at once: one path", len(paths), 1)
    check("two covers at once: fetched once", hits.count("/w"), 1)
    check("cover downloaded", Path(paths.pop()).read_bytes(), b"x" * 100)
    for path, what in [("/big-unsized", "big without a length"), ("/slow", "slow server")]:
        player.set("Playing", title=what, art=base + path)
        lines(new)
        before = time.time()
        check(f"{what}: none", out(BIN, "cover", env=box.env), "none\n")
        check(f"{what}: gave up in time", time.time() - before < 9)
    check("no temporary files left", list((box.runtime / "waybar-cover").glob("tmp.*")), [])

    state = box.runtime / "deskctl-media"
    check("state file written", json.loads(state.read_text())[0], new.pid)
    second = start(BIN, "media", env=box.env)
    lines(second)
    check("a second bar leaves the state alone", json.loads(state.read_text())[0], new.pid)
    second.kill()
    new.kill()
    new.wait()
    player.set("Paused", title="After the follower died")
    check("stale state: asks D-Bus", out(BIN, "media-button", "play", env=box.env), "\uf04b\n")
    state.write_bytes(b"\xff\xfe junk")
    check("broken state file: asks D-Bus", out(BIN, "media-button", "play", env=box.env), "\uf04b\n")

    follower = start(BIN, "media", env=box.env)
    lines(follower)
    player.quit()
    check("player gone: empty line", lines(follower)[-1:], ['{"text": ""}'])
    closed_stdout(box, [BIN, "media"])
    parent_death(box, [BIN, "media"])
    if daemon_proc:
        daemon_proc.kill()
        daemon_proc.wait()


class FakeSway:
    """Just enough of the IPC for the keyboard language: no headless Sway has a keyboard."""

    def __init__(self, path):
        self.name, self.subscribers = "English (US)", []
        self.server = socket.socket(socket.AF_UNIX)
        self.server.bind(str(path))
        self.server.listen()
        threading.Thread(target=self.accept, daemon=True).start()

    def accept(self):
        while True:
            conn = self.server.accept()[0]
            threading.Thread(target=self.serve, args=[conn], daemon=True).start()

    @staticmethod
    def send(conn, kind, value):
        body = json.dumps(value).encode()
        conn.sendall(b"i3-ipc" + struct.pack("=II", len(body), kind) + body)

    def serve(self, conn):
        try:
            while head := conn.recv(14, socket.MSG_WAITALL):
                length, kind = struct.unpack("=II", head[6:])
                conn.recv(length, socket.MSG_WAITALL) if length else None
                if kind == 2:
                    self.send(conn, 2, {"success": True})
                    self.subscribers.append(conn)
                else:
                    self.send(conn, kind, [{"type": "pointer"}, {"xkb_active_layout_name": self.name}])
        except OSError:
            pass

    def switch(self, name):
        self.name = name
        for conn in self.subscribers:
            try:
                self.send(conn, 0x80000015, {"change": "xkb_layout"})
            except OSError:
                pass


def lock_tests(box):
    fake = FakeSway(box.runtime / "fake.sock")
    battery = box.root / "BAT"
    battery.mkdir()
    (battery / "capacity").write_text("57\n")
    (battery / "status").write_text("Discharging\n")
    env = box.env | {"SWAYSOCK": str(box.runtime / "fake.sock"), "BATTERY": str(battery)}
    cover = box.root / "art.png"
    sp.run(["magick", "-size", "300x200", "xc:red", cover], check=True)

    def read(proc, quiet=1.5):
        return sorted(lines(proc, quiet=quiet))

    new = start(BIN, "lock-info", env=env)
    ref = start(INFO_PY, env=env) if INFO_PY.exists() else None
    first = read(new)
    print(first)
    if ref:
        check("lock-info: first lines", first, read(ref, quiet=4))
    player = Player(box, "vlc")
    player.set("Playing", title="Scorpions - Still Loving You (Official Video)", artist="Scorpions",
               art="file://" + str(cover))
    got = read(new)
    if ref:
        check("lock-info: song", got, read(ref, quiet=4))
    check("lock-info: cover made", (box.runtime / "lock-cover.png").stat().st_size > 0)
    fake.switch("Arabic")
    got = read(new)
    print(got)
    if ref:
        check("lock-info: language", got, read(ref, quiet=4))
    (battery / "status").write_text("Charging\n")
    check("lock-info: battery", lines(new, first=12), ["battery\t\U000f0084 57%"])
    player.set("Stopped")
    check("lock-info: stopped", lines(new), ["song\t\t\t"])
    player.quit()
    check("lock-info: quiet after the player left", lines(new, first=1.5), [])

    lock_env, box.env = box.env, env
    closed_stdout(box, [BIN, "lock-info"])
    closed_stdout(box, [BIN, "lock-info"], orphan=True)
    parent_death(box, [BIN, "lock-info"])
    box.env = {k: v for k, v in env.items() if k != "SWAYSOCK"}
    closed_stdout(box, [BIN, "lock-info"])
    box.env = lock_env


def layout_tests(box):
    config = box.root / "sway.conf"
    config.write_text("xwayland disable\noutput HEADLESS-1 resolution 1920x1080\n")
    env = box.env | {"WLR_BACKENDS": "headless", "WLR_LIBINPUT_NO_DEVICES": "1", "WLR_RENDERER": "pixman"}
    sway = start("sway", "-c", config, env=env, stdout=sp.DEVNULL)
    for _ in range(100):
        socks = list(box.runtime.glob("sway-ipc.*.sock"))
        display = [p for p in box.runtime.glob("wayland-*") if not p.name.endswith(".lock")]
        if socks and display:
            break
        time.sleep(0.05)
    env = box.env | {"SWAYSOCK": str(socks[0]), "WAYLAND_DISPLAY": display[0].name}
    # A pretend wl-mirror that notes how it was started
    log = box.root / "mirrors"
    box.script(box.shims / "wl-mirror", f'#!/bin/sh\necho "$$ $*" >>{log}\nsleep 30 & wait\n')
    time.sleep(0.5)
    for _ in range(2):
        out("swaymsg", "create_output", env=env)
    time.sleep(0.5)

    def screens():
        return sorted((o["name"], round(o["scale"], 6), o["rect"]["x"], o["rect"]["y"])
                      for o in json.loads(out("swaymsg", "-rt", "get_outputs", env=env)) if o["active"])

    def scramble():
        for o in screens():
            out("swaymsg", f"output {o[0]} scale 1 position 0 3000", env=env)

    def mirrors():
        found = {}
        for line in log.read_text().splitlines() if log.exists() else []:
            pid, args = line.split(" ", 1)
            if not gone(int(pid), within=0):
                found[int(pid)] = args
        return found

    check("three screens", len(screens()), 3)
    state = box.home / ".local/state"
    (state / "screen-scale").write_text("HEADLESS-1 125\nHEADLESS-2 110\nbroken\n" if not LAYOUT_PY.exists()
                                        else "HEADLESS-1 125\nHEADLESS-2 110\n")
    # Another session's mirror: same display name, another runtime dir
    foreign = start(box.shims / "wl-mirror", "foreign", stdout=sp.DEVNULL,
                    env=env | {"XDG_RUNTIME_DIR": str(box.root), "SWAYSOCK": "/nowhere"})
    for side in ["left", "right", "mirror", None]:
        args = [side] if side else []
        wanted = None
        if LAYOUT_PY.exists():
            scramble()
            sp.run([LAYOUT_PY, *args], env=env, check=True, timeout=20)
            time.sleep(0.3)
            wanted = screens(), (state / "monitor-layout").read_text()
            for pid in mirrors():  # its own pkill is a shim
                if pid != foreign.pid:
                    os.kill(pid, signal.SIGTERM)
        scramble()
        sp.run([BIN, "layout", *args], env=env, check=True, timeout=20)
        time.sleep(0.3)
        got = screens(), (state / "monitor-layout").read_text()
        if wanted:
            check(f"layout {side}: same places", got, wanted)
        running = {p: a for p, a in mirrors().items() if p != foreign.pid}
        check(f"layout {side}: mirrors", len(running), 2 if got[1] == "mirror\n" else 0)
    check("mirror arguments", sorted(running.values())[0].startswith("--fullscreen-output HEADLESS-"))
    sp.run([BIN, "layout", "right"], env=env, check=True)
    time.sleep(0.3)
    check("mirrors stopped", [p for p in mirrors() if p != foreign.pid], [])
    check("another session's mirror left alone", foreign.poll(), None)
    check("bad argument", sp.run([BIN, "layout", "up"], env=env, capture_output=True).returncode, 1)

    watch = start(BIN, "layout", "watch", env=env)
    time.sleep(0.5)
    before = screens()
    scramble()
    time.sleep(1)
    check("watch: moving screens is no reason to act", screens() != before)
    out("swaymsg", "create_output", env=env)
    time.sleep(1.5)
    check("watch: a new screen is placed", [s[3] for s in screens()], [0, 0, 0, 0])
    sway.terminate()
    sway.wait(10)
    check("watch: ends with sway", watch.wait(5), 0)
    check("layout without sway fails cleanly", sp.run([BIN, "layout"], env=env, capture_output=True).returncode, 1)
    foreign.kill()


def signal_tests(box):
    """In its own process space, where the only waybar is a pretend one."""
    got = box.root / "signals"
    box.script(box.shims / "waybar", "#!/usr/bin/python3\nimport signal,time\n"
               f"signal.signal(signal.SIGRTMIN+8, lambda *a: open('{got}','a').write('x'))\n"
               "print(flush=True)\nwhile True: time.sleep(1)\n")
    env = {k: v for k, v in box.env.items() if k != "DESKCTL_NO_SIGNAL"}
    bar = start(box.shims / "waybar", env=env)
    bar.stdout.readline()
    count = lambda: len(got.read_text()) if got.exists() else 0
    bars = [start(BIN, "media", env=env) for _ in range(2)]
    time.sleep(1)
    check("signal at start, once for both bars", count(), 1)
    player = Player(box, "mpv")
    time.sleep(0.5)
    before = count()
    player.set("Playing", title="One", artist="x")
    time.sleep(0.8)
    check("one signal for a song change", count() - before, 1)
    state = json.loads((box.runtime / "deskctl-media").read_text())
    check("state is there when signalled", state[4], "One")
    player.quit()
    for p in bars + [bar]:
        p.kill()


if __name__ == "__main__":
    if os.environ.get("DESKCTL_TEST_BUS") is None:
        wanted = sys.argv[1:] or ["media", "lock", "layout", "signal"]
        code = 0
        for name in wanted:
            env = os.environ | {"DESKCTL_TEST_BUS": "1"}
            for gone_var in ("WAYLAND_DISPLAY", "DISPLAY", "SWAYSOCK", "I3SOCK"):
                env.pop(gone_var, None)
            private = ["dbus-run-session", "--", sys.executable, __file__, name]
            if name == "signal":
                private = ["unshare", "-Urfp", "--mount-proc", "--kill-child", *private]
            print(f"--- {name}")
            code |= sp.run(private, env=env, timeout=150).returncode
        sys.exit(code)
    box = Sandbox()
    name = sys.argv[1]
    try:
        if name == "media":
            media_tests(box, daemon=False)
            media_tests(Sandbox(), daemon=True)
        else:
            {"lock": lock_tests, "layout": layout_tests, "signal": signal_tests}[name](box)
    finally:
        for proc in started:
            if proc.poll() is None:
                proc.kill()
        for b in boxes:
            # mirrors are started detached: end those still noted as running
            log = b.root / "mirrors"
            for line in log.read_text().splitlines() if log.exists() else []:
                pid = int(line.split()[0])
                if not gone(pid, within=0) and str(b.root).encode() in Path(f"/proc/{pid}/cmdline").read_bytes():
                    os.kill(pid, signal.SIGKILL)
            shutil.rmtree(b.root, ignore_errors=True)
    print(f"{len(failures)} failed")
    sys.exit(bool(failures))
