#!/usr/bin/env python3
# Pre-renders the "ship it" overlay as one transparent full-screen video (VP9 + alpha,
# with the clip's audio plus generated booms/whoosh), so playback is a single
# frame-perfect overlay (shipit.py).
# Usage: shipit_render.py OUT.webm
#
# Story: a hero "sticker" (rounded clip, white border, drop shadow) slams in,
# "SHIP IT" slams under it and keeps getting T's typed onto it, `git push origin
# main` types out above, cyan/magenta echo ghosts trail during the chaos part, and
# glitch bursts (RGB split, slice tears, scanlines) land on audio hits. On the
# clip's last big hit the text and the git command explode into flying letters,
# then a rocket flies in, latches onto the sticker and blasts it off screen.
import json, math, multiprocessing, os, subprocess, sys, tempfile, wave
from pathlib import Path
import cairo
import numpy as np

VIDEO = os.path.expanduser("~/Videos/Emotes/shipittt.mp4")
FONT = "/usr/share/fonts/TTF/IosevkaNerdFont-Heavy.ttf"  # the big "SHIP IT" text
TERM_FONT = "Iosevka NFM"  # terminal + enter key (cairo family name)
W, H, FPS = 1600, 900, 30
HERO, BORDER, RADIUS = 480, 10, 40
STICKER = HERO + 2 * BORDER
YELLOW = "0xFFD400"
# "SHIP IT" typing, in two phases. The text is centered, so it grows off both screen edges.
SHIP_CPS = 12  # 1) letters/sec while "SHIP IT" types in (starts on the clip's first audio hit)
TS_START = 1.0  # 2) seconds into the clip when the extra T's start (never before "SHIP IT" is done)
TS_CPS = 20  # extra T's per second when they start...
TS_RAMP = 0  # ...plus this much per second, every second (0 = steady speed)
EXTRA_TS = 40  # max extra T's; typing stops here if it gets there before the explosion
TAIL = 1.1  # seconds after the clip ends, for the rocket exit
RATE = 48000
ROCKET_SCALE = 0.78
CMD = "git push -u origin main"
REPO = "github.com:shawky/ship-it.git"
TYPE_T = 1.5  # terminal appears and the command starts typing
ENTER_T = 2.85  # enter gets pressed
TERM_SIZE, LINE_H, TERM_LINES = 19, 24, 5
TERM_W, TERM_HEADER, TERM_PAD = 720, 26, 10
TERM_H = TERM_HEADER + TERM_LINES * LINE_H + 2 * TERM_PAD


def hex_rgb(h):
    return tuple(int(h[i:i + 2], 16) / 255 for i in (1, 3, 5))


# The user's rice: terminal colors, sway focused border, starship prompt.
THEME = json.loads((Path.home() / ".local/state/theme/colors.json").read_text())
TERM_BG, TERM_BG_ALPHA = hex_rgb(THEME["terminal.background"]), 0.95  # kitty background_opacity
TERM_FG = hex_rgb(THEME["terminal.foreground"])
TERM_BLUE = hex_rgb(THEME["terminal.4"])  # starship os icon + "bold blue" directory
TERM_GREEN = hex_rgb(THEME["terminal.2"])  # git branch + ❯
TERM_CURSOR = hex_rgb(THEME["terminal.cursor"])  # solid block, kitty cursor_blink_interval 0
KEY_BORDER = hex_rgb(THEME["accent"])  # sway focused border
KEY_FACE, KEY_LIP = hex_rgb(THEME["terminal.0"]), hex_rgb(THEME["terminal.background"])

rng = np.random.default_rng(42)


# ---------- easing / motion helpers ----------

def clamp01(x):
    return min(max(x, 0.0), 1.0)


def ease_out_back(p, s=2.2):
    p -= 1
    return 1 + (s + 1) * p ** 3 + s * p ** 2


def noise(seed, x):
    i = math.floor(x)
    a, b = (np.random.default_rng(seed * 100003 + n).uniform(-1, 1) for n in (i, i + 1))
    u = x - i
    return a + (b - a) * u * u * (3 - 2 * u)


class Spring:
    """Bouncy 1D spring around 1.0; kick() adds velocity for a punch."""

    def __init__(self, f, z):
        self.w, self.z, self.x, self.v = 2 * math.pi * f, z, 1.0, 0.0

    def kick(self, v):
        self.v += v

    def step(self, dt, substeps=8):
        h = dt / substeps  # stiff springs blow up at a plain 1/30s step
        for _ in range(substeps):
            self.v += (-self.w ** 2 * (self.x - 1) - 2 * self.z * self.w * self.v) * h
            self.x += self.v * h
        return self.x


# ---------- image helpers (premultiplied float RGBA, 0..255 color, 0..1 alpha) ----------

def rounded_mask(w, h, r):
    """Anti-aliased rounded-rect coverage via a signed distance field."""
    ys, xs = np.mgrid[0:h, 0:w].astype(np.float32)
    px, py = np.abs(xs + 0.5 - w / 2), np.abs(ys + 0.5 - h / 2)
    qx, qy = px - (w / 2 - r), py - (h / 2 - r)
    d = np.hypot(np.maximum(qx, 0), np.maximum(qy, 0)) + np.minimum(np.maximum(qx, qy), 0) - r
    return np.clip(0.5 - d, 0, 1)


def soft_disc(size, rgb, hardness=2.0):
    ys, xs = np.mgrid[0:size, 0:size].astype(np.float32)
    d = np.hypot(xs + 0.5 - size / 2, ys + 0.5 - size / 2) / (size / 2)
    a = np.clip(1 - d, 0, 1) ** hardness
    return premul(np.broadcast_to(np.array(rgb, np.float32), (size, size, 3)), a)


def box_blur(a, r, passes=3):
    for _ in range(passes):
        for axis in (0, 1):
            pad = [(0, 0)] * a.ndim
            pad[axis] = (r + 1, r)
            c = np.cumsum(np.pad(a, pad), axis=axis)
            a = (np.take(c, range(2 * r + 1, c.shape[axis]), axis=axis)
                 - np.take(c, range(0, c.shape[axis] - 2 * r - 1), axis=axis)) / (2 * r + 1)
    return a


def premul(rgb, alpha):
    return np.dstack([rgb * alpha[..., None], alpha])


def edge(img, px=2):
    """Transparent margin so blit's clamped sampling fades sprite edges instead of hard-cutting them."""
    return np.pad(img, ((px, px), (px, px), (0, 0)))


def blit(canvas, src, cx, cy, scale=1.0, angle=0.0, opacity=1.0):
    """Draw premultiplied src centered at (cx, cy), scaled and rotated (radians), bilinear.
    Sources should have a transparent margin (see edge()); samples are clamped to the source."""
    if scale <= 0.001 or opacity <= 0:
        return
    h, w = src.shape[:2]
    c, s = math.cos(angle), math.sin(angle)
    ex = abs(c) * w / 2 * scale + abs(s) * h / 2 * scale
    ey = abs(s) * w / 2 * scale + abs(c) * h / 2 * scale
    x0, x1 = max(0, int(cx - ex) - 1), min(canvas.shape[1], int(cx + ex) + 2)
    y0, y1 = max(0, int(cy - ey) - 1), min(canvas.shape[0], int(cy + ey) + 2)
    if x0 >= x1 or y0 >= y1:
        return
    dx = np.arange(x0, x1, dtype=np.float32) + np.float32(0.5 - cx)
    dy = np.arange(y0, y1, dtype=np.float32)[:, None] + np.float32(0.5 - cy)
    cs, ss = np.float32(c / scale), np.float32(s / scale)
    u = cs * dx + ss * dy + np.float32(w / 2 - 0.5)
    v = cs * dy - ss * dx + np.float32(h / 2 - 0.5)
    inside = (u > -1) & (u < w) & (v > -1) & (v < h)
    np.clip(u, 0, w - 1.001, out=u)
    np.clip(v, 0, h - 1.001, out=v)
    u0, v0 = u.astype(np.int32), v.astype(np.int32)
    fu, fv = (u - u0)[..., None], (v - v0)[..., None]
    flat = src.reshape(-1, 4)
    idx = v0 * w + u0
    a, b = flat[idx], flat[idx + 1]
    top = a + (b - a) * fu
    a, b = flat[idx + w], flat[idx + w + 1]
    samp = top + ((a + (b - a) * fu) - top) * fv
    samp *= (inside * np.float32(opacity))[..., None]
    region = canvas[y0:y1, x0:x1]
    region *= 1 - samp[..., 3:4]
    region += samp


def render_text(text, size, color, stroke):
    """Rasterize text with ffmpeg drawtext; returns premultiplied RGBA cropped to the glyphs."""
    with tempfile.NamedTemporaryFile("w", suffix=".txt", delete=False) as f:
        f.write(text)
    try:
        cw, ch = int(size * len(text) * 0.75 + 4 * stroke + 40), int(size * 1.8 + 4 * stroke)
        raw = subprocess.run([
            "ffmpeg", "-v", "error", "-f", "lavfi", "-i", f"color=c=0x00000000:s={cw}x{ch},format=rgba",
            "-vf", f"drawtext=fontfile={FONT}:textfile={f.name}:fontsize={size}:fontcolor={color}"
                   f":borderw={stroke}:bordercolor=black:x=(w-tw)/2:y=(h-th)/2",
            "-frames:v", "1", "-f", "rawvideo", "-pix_fmt", "rgba", "-",
        ], capture_output=True, check=True).stdout
    finally:
        os.unlink(f.name)
    img = np.frombuffer(raw, np.uint8).reshape(ch, cw, 4).astype(np.float32)
    a = img[..., 3] / 255
    ys, xs = np.nonzero(a > 0.01)
    img, a = img[ys.min():ys.max() + 1, xs.min():xs.max() + 1], a[ys.min():ys.max() + 1, xs.min():xs.max() + 1]
    return edge(premul(img[..., :3], a))


def load_rocket():
    """The color 🚀 emoji via pango, with the decorative stars around it cut away."""
    with tempfile.TemporaryDirectory() as tmp:
        png = os.path.join(tmp, "rocket.png")
        subprocess.run(["pango-view", "--no-display", "--font=Noto Color Emoji 200", "--background=transparent",
                        "--margin=0", "-t", "🚀", "-o", png], check=True, capture_output=True)
        w, h = map(int, subprocess.check_output(["magick", "identify", "-format", "%w %h", png]).split())
        raw = subprocess.check_output(["magick", png, "-depth", "8", "rgba:-"])
    img = np.frombuffer(raw, np.uint8).reshape(h, w, 4).astype(np.float32)
    ys, xs = np.mgrid[0:h, 0:w]
    body = np.abs((xs / w + ys / h) * 320 - 320) < 148  # the rocket lies along the bottom-left/top-right diagonal
    a = img[..., 3] / 255 * body
    return edge(premul(img[..., :3], a))


# ---------- explosion ----------

def fbm(size, octaves=5):
    out, amp, total = np.zeros((size, size)), 1.0, 0.0
    for o in range(octaves):
        cells = 4 * 2 ** o
        grid = rng.random((cells, cells))
        g = np.linspace(0, cells, size, endpoint=False)
        i0 = g.astype(int)
        f = g - i0
        f = f * f * (3 - 2 * f)
        i1 = (i0 + 1) % cells
        fy, fx = f[:, None], f[None, :]
        a, b, c, d = grid[i0][:, i0], grid[i0][:, i1], grid[i1][:, i0], grid[i1][:, i1]
        out += amp * ((a * (1 - fx) + b * fx) * (1 - fy) + (c * (1 - fx) + d * fx) * fy)
        total += amp
        amp *= 0.5
    return out / total


RAMP_T = np.array([0.0, 0.25, 0.45, 0.65, 0.85, 1.0])
RAMP_C = np.array([[60, 55, 52], [90, 40, 25], [200, 50, 15], [255, 130, 20], [255, 220, 80], [255, 255, 230]])


def fireball_frames(size=320, n=27):
    """A cartoon fireball: flash, billowing fire cooling into smoke, shockwave ring."""
    half = size / 2
    yy, xx = np.mgrid[0:size, 0:size] - half + 0.5
    dist = np.hypot(xx, yy) / half
    tex = fbm(256)
    frames = []
    for f in range(n):
        p = f / (n - 1)
        grow = 1 - (1 - min(p / 0.4, 1)) ** 3
        radius = 0.25 + 0.55 * grow
        zoom = 70 / (0.7 + p)
        nz = tex[((yy / half) * zoom + 128).astype(int) % 256, ((xx / half) * zoom + 128).astype(int) % 256]
        edge = dist / radius + (nz - 0.5) * 0.8
        body = np.clip((1 - edge) * 4, 0, 1)
        temp = np.clip((1 - edge) * 1.3 + (nz - 0.5) * 0.6 + 0.35 - p ** 0.8 * 1.1, 0, 1)
        rgb = np.stack([np.interp(temp, RAMP_T, RAMP_C[:, i]) for i in range(3)], -1)
        alpha = body * np.clip(1.25 - p ** 1.6 * 1.3, 0, 1)
        ring = np.exp(-((dist - (0.2 + p * 2.2)) / 0.03) ** 2) * max(0, 1 - p / 0.35)
        rgb = rgb * (1 - ring[..., None]) + np.array([255, 240, 200]) * ring[..., None]
        alpha = np.maximum(alpha, ring * 0.8)
        if f < 3:
            flash = np.clip(1 - dist / (0.5 + f * 0.15), 0, 1) * (1 - f / 3)
            rgb = rgb * (1 - flash[..., None]) + 255 * flash[..., None]
            alpha = np.maximum(alpha, flash)
        frames.append(premul(rgb.astype(np.float32), alpha.astype(np.float32)))
    return frames


def shatter(sprite, pieces, cx, cy, scale, angle, t0, burst_x):
    """Cut a sprite into vertical strips that fly apart from (burst_x, cy) with spin and gravity."""
    w = sprite.shape[1]
    shards = []
    for j in range(pieces):
        a, b = int(j * w / pieces), int((j + 1) * w / pieces)
        ox = ((a + b) / 2 - w / 2) * scale
        px, py = cx + math.cos(angle) * ox, cy + math.sin(angle) * ox
        away = 1 if px >= burst_x else -1
        shards.append({
            "img": edge(sprite[:, a:b]), "x": px, "y": py, "t0": t0, "scale": scale, "angle": angle,
            "vx": away * rng.uniform(250, 900) + (px - burst_x) * 1.5, "vy": rng.uniform(-1400, -500),
            "spin": rng.uniform(-9, 9),
        })
    return shards


# ---------- assets ----------

def read_frames():
    raw = subprocess.run([
        "ffmpeg", "-v", "error", "-i", VIDEO, "-vf", f"fps={FPS},scale={HERO}:{HERO}:flags=lanczos",
        "-f", "rawvideo", "-pix_fmt", "rgb24", "-",
    ], capture_output=True, check=True).stdout
    return np.frombuffer(raw, np.uint8).reshape(-1, HERO, HERO, 3).astype(np.float32)


def read_audio():
    raw = subprocess.run(["ffmpeg", "-v", "error", "-i", VIDEO, "-ac", "1", "-ar", str(RATE), "-f", "f32le", "-"],
                         capture_output=True, check=True).stdout
    return np.frombuffer(raw, np.float32)


def audio_hits(audio, n_frames):
    """[(frame, strength 0..1)] at sharp audio onsets, so glitches land on the sound."""
    hop = RATE // FPS
    hp = np.diff(audio, prepend=0)
    e = np.array([np.sqrt(np.mean(hp[i * hop:(i + 1) * hop] ** 2)) for i in range(n_frames)])
    flux = np.maximum(0, np.diff(e, prepend=e[0]))
    thr = flux.mean() + 1.2 * flux.std()
    return [(i, max(0.35, flux[i] / flux.max())) for i in range(1, n_frames - 1)
            if flux[i] > thr and flux[i] >= flux[i - 1] and flux[i] >= flux[i + 1]]


def boom_sound(seconds=1.3):
    n = int(RATE * seconds)
    t = np.arange(n) / RATE
    brown = np.cumsum(rng.normal(size=n))
    brown -= np.convolve(brown, np.ones(400) / 400, "same")
    brown /= np.abs(brown).max()
    thump = np.sin(2 * np.pi * (55 * t - 12 * t * t))
    crack = rng.normal(size=n) * np.exp(-t * 60)
    sig = (brown * 0.9 * np.exp(-t * 3.2) + thump * np.exp(-t * 6) + crack * 0.35) * np.minimum(t / 0.004, 1)
    return np.tanh(sig * 1.8) * 0.9


def whoosh_sound(seconds, peak):
    """Rocket roar: filtered noise that swells to `peak` seconds in, then trails away."""
    n = int(RATE * seconds)
    t = np.arange(n) / RATE
    hiss = np.convolve(rng.normal(size=n), np.ones(12) / 12, "same")
    rumble = np.cumsum(rng.normal(size=n))
    rumble -= np.convolve(rumble, np.ones(300) / 300, "same")
    rumble /= np.abs(rumble).max()
    env = np.where(t < peak, (t / peak) ** 2, np.exp(-(t - peak) * 3))
    return np.tanh((hiss * 1.2 + rumble * 0.8) * env * 1.5) * 0.6


def make_sticker_parts():
    outer = np.pad(rounded_mask(STICKER, STICKER, RADIUS + BORDER), 2)
    inner = np.pad(rounded_mask(HERO, HERO, RADIUS), BORDER + 2)
    shadow_a = box_blur(np.pad(outer, 40), 10) * 0.5
    shadow_a = np.roll(shadow_a, (18, 10), axis=(0, 1))  # offset down-right of the sticker
    shadow = premul(np.zeros(shadow_a.shape + (3,), np.float32), shadow_a)
    return outer, inner, shadow


def sticker_with_shadow(frame, outer, inner, shadow):
    """Sticker composited over its drop shadow, so the pair costs one blit."""
    out = shadow.copy()
    st = sticker(frame, outer, inner)
    region = out[40:40 + st.shape[0], 40:40 + st.shape[1]]
    region *= 1 - st[..., 3:4]
    region += st
    return out


def sticker(frame, outer, inner, tint=None):
    img = np.zeros(outer.shape + (3,), np.float32)
    img[BORDER + 2:-BORDER - 2, BORDER + 2:-BORDER - 2] = frame
    rgb = 255 * (1 - inner[..., None]) + img * inner[..., None]  # white border around the clip
    if tint is not None:
        rgb = rgb * np.array(tint, np.float32)
    return premul(rgb, outer)


# ---------- terminal ----------

def cairo_sprite(surface):
    """Cairo's premultiplied BGRA bytes -> our premultiplied float RGBA (color 0..255, alpha 0..1)."""
    w, h = surface.get_width(), surface.get_height()
    buf = np.ndarray((h, surface.get_stride() // 4, 4), np.uint8, buffer=surface.get_data())[:, :w]
    out = buf[..., [2, 1, 0, 3]].astype(np.float32)
    out[..., 3] /= 255
    return edge(out)


def rounded_path(ctx, x, y, w, h, r):
    ctx.new_sub_path()
    for cx, cy, a in ((x + w - r, y + r, -math.pi / 2), (x + w - r, y + h - r, 0),
                      (x + r, y + h - r, math.pi / 2), (x + r, y + r, math.pi)):
        ctx.arc(cx, cy, r, a, a + math.pi / 2)
    ctx.close_path()


def progress(label, dt, dur, total, done=", done.", rate_kib=None):
    """A git progress line, counting up in place like git's carriage-return updates."""
    p = clamp01(dt / dur)
    rate = f", {rate_kib * p:.2f} KiB | {rate_kib * p:.2f} MiB/s" if rate_kib else ""
    if p >= 1:
        return f"{label}: 100% ({total}/{total}){rate}{done}"
    return f"{label}: {int(p * 100):3d}% ({round(total * p)}/{total}){rate}"


def push_log(dt):
    """Output of `git push -u origin main`, dt seconds after Enter."""
    events = [
        (0.10, lambda d: "Enumerating objects: 23, done."),
        (0.18, lambda d: progress("Counting objects", d, 0.25, 23)),
        (0.48, lambda d: "Delta compression using up to 12 threads"),
        (0.55, lambda d: progress("Compressing objects", d, 0.30, 14)),
        (0.90, lambda d: progress("Writing objects", d, 0.40, 16, rate_kib=4.20)),
        (1.35, lambda d: "Total 16 (delta 9), reused 0 (delta 0), pack-reused 0"),
        (1.45, lambda d: progress("remote: Resolving deltas", d, 0.25, 9, ", completed with 7 local objects.")),
        (1.80, lambda d: f"To {REPO}"),
        (1.88, lambda d: "   3f9c2a1..c0ffee7  main -> main"),
        (1.96, lambda d: "branch 'main' set up to track 'origin/main'."),
    ]
    return [line(dt - start) for start, line in events if dt >= start]


def prompt(cmd=""):
    """Starship prompt from ~/.config/zsh/starship.toml:  ~/ship-it  main ❯"""
    return [("\uf303 ", TERM_BLUE, False), ("~/ship-it", TERM_BLUE, True), (" ", TERM_FG, False),
            ("\ue0a0 main", TERM_GREEN, False), (" ", TERM_FG, False), ("❯ ", TERM_GREEN, False),
            (cmd, TERM_FG, False)]


def terminal_sprite(t):
    """macOS-style window with the rice inside: typed command, Enter, scrolling push log, fresh prompt."""
    surf = cairo.ImageSurface(cairo.FORMAT_ARGB32, TERM_W, TERM_H)
    ctx = cairo.Context(surf)
    rounded_path(ctx, 0.5, 0.5, TERM_W - 1, TERM_H - 1, 12)
    ctx.set_source_rgba(*TERM_BG, TERM_BG_ALPHA)
    ctx.fill_preserve()
    ctx.set_source_rgba(1, 1, 1, 0.12)  # hairline window border
    ctx.set_line_width(1)
    ctx.stroke()
    for k, rgb in enumerate(((1, 0.37, 0.34), (1, 0.74, 0.18), (0.16, 0.78, 0.25))):  # window buttons
        ctx.arc(18 + 18 * k, TERM_HEADER / 2 + 2, 5.5, 0, 2 * math.pi)
        ctx.set_source_rgb(*rgb)
        ctx.fill()
    ctx.select_font_face(TERM_FONT, cairo.FONT_SLANT_NORMAL, cairo.FONT_WEIGHT_NORMAL)
    ctx.set_font_size(13)
    title = "~/ship-it — zsh"
    ctx.set_source_rgba(1, 1, 1, 0.45)
    ctx.move_to((TERM_W - ctx.text_extents(title).x_advance) / 2, TERM_HEADER / 2 + 6)
    ctx.show_text(title)

    typed = CMD[:max(0, min(len(CMD), int((t - TYPE_T) * 20)))]
    lines = [prompt(typed)]
    after = t - ENTER_T
    at_prompt = after < 0
    if after >= 0:
        log = push_log(after)
        lines += [[(text, TERM_FG, False)] for text in log]
        if len(log) == 10 and after > 2.05:
            lines.append(prompt())  # done: fresh prompt
            at_prompt = True
    lines = lines[-TERM_LINES:]

    ctx.set_font_size(TERM_SIZE)
    x = 0
    for row, segs in enumerate(lines):
        x = TERM_PAD + 6
        baseline = TERM_HEADER + TERM_PAD + row * LINE_H + LINE_H * 0.78
        for text, rgb, bold in segs:
            ctx.select_font_face(TERM_FONT, cairo.FONT_SLANT_NORMAL,
                                 cairo.FONT_WEIGHT_BOLD if bold else cairo.FONT_WEIGHT_NORMAL)
            ctx.set_source_rgb(*rgb)
            ctx.move_to(x, baseline)
            ctx.show_text(text)
            x += ctx.text_extents(text).x_advance
    if at_prompt and t >= TYPE_T:  # solid block cursor, no blink
        row = len(lines) - 1
        ctx.rectangle(x, TERM_HEADER + TERM_PAD + row * LINE_H + 2, ctx.text_extents("M").x_advance, LINE_H - 3)
        ctx.set_source_rgb(*TERM_CURSOR)
        ctx.fill()
    surf.flush()
    return cairo_sprite(surf)


def keycap_sprite(pressed):
    """A chunky 'enter' key in the rice's colors; pressed sinks the face onto its base."""
    w, h, lip = 170, 78, 9
    surf = cairo.ImageSurface(cairo.FORMAT_ARGB32, w, h)
    ctx = cairo.Context(surf)
    sink = lip - 2 if pressed else 0
    rounded_path(ctx, 1, lip, w - 2, h - lip - 1, 10)  # base / lip
    ctx.set_source_rgb(*KEY_LIP)
    ctx.fill()
    rounded_path(ctx, 1, 1 + sink, w - 2, h - lip - 2, 10)  # key face
    ctx.set_source_rgb(*(c * 0.8 for c in KEY_FACE)) if pressed else ctx.set_source_rgb(*KEY_FACE)
    ctx.fill_preserve()
    ctx.set_source_rgb(*KEY_BORDER)
    ctx.set_line_width(2)
    ctx.stroke()
    ctx.select_font_face(TERM_FONT, cairo.FONT_SLANT_NORMAL, cairo.FONT_WEIGHT_BOLD)
    ctx.set_font_size(28)
    label = "⏎  enter"
    ext = ctx.text_extents(label)
    ctx.set_source_rgb(*TERM_FG)
    ctx.move_to((w - ext.x_advance) / 2, 1 + sink + (h - lip) / 2 + ext.height / 2 - 2)
    ctx.show_text(label)
    surf.flush()
    return cairo_sprite(surf)


def click_sound():
    """Mechanical key 'thock'."""
    n = int(RATE * 0.12)
    t = np.arange(n) / RATE
    click = rng.normal(size=n) * np.exp(-t * 500)
    thock = np.sin(2 * np.pi * 140 * t) * np.exp(-t * 45)
    return np.tanh((0.7 * click + 0.9 * thock) * 1.5) * 0.8


def with_cursor(sprite, cursor, gap=10):
    h = max(sprite.shape[0], cursor.shape[0])
    def vpad(s):
        top = (h - s.shape[0]) // 2
        return np.pad(s, ((top, h - s.shape[0] - top), (0, 0), (0, 0)))
    return np.concatenate([vpad(sprite), np.zeros((h, gap, 4), np.float32), vpad(cursor)], axis=1)


# ---------- glitch post-process ----------

def glitch(canvas, g, frame_rng):
    dx = int(4 + 22 * g)
    out = canvas.copy()
    out[..., 0] = np.roll(canvas[..., 0], dx, axis=1)
    out[..., 2] = np.roll(canvas[..., 2], -dx, axis=1)
    out[..., 3] = np.maximum.reduce([canvas[..., 3], np.roll(canvas[..., 3], dx, 1), np.roll(canvas[..., 3], -dx, 1)])
    for _ in range(int(2 + 6 * g)):  # slice tears
        y = frame_rng.integers(0, H - 10)
        h = frame_rng.integers(6, 50)
        out[y:y + h] = np.roll(out[y:y + h], int(frame_rng.uniform(-1, 1) * 90 * g), axis=1)
    out[::3, :, :3] *= 1 - 0.35 * g  # scanlines
    return out


# ---------- main render ----------
# Two passes: simulate() steps the springs/shake/typing/particles through every frame
# in order (cheap, sequential), then draw_frame() paints frames from those records in
# parallel worker processes, which inherit the assets in A via fork.

A = {}  # shared assets + timeline, filled in main() before the worker pool forks


def ship_sprite(text):
    return A["ship"][text]


def typed_text(t):
    """What "SHIP IT" + T's looks like at time t (empty before it starts)."""
    tl = A["tl"]
    d = t - tl["text_hit"] / FPS
    if d < 0:
        return ""
    text = "SHIP IT"[:min(7, 1 + int(d * SHIP_CPS))].rstrip()
    d = t - tl["ts_start"]
    if d >= 0:
        text = "SHIP IT" + "T" * min(EXTRA_TS, 1 + int(TS_CPS * d + 0.5 * TS_RAMP * d * d))
    return text


def simulate(total_n, hits):
    """Per-frame motion records, plus spawn lists for shards, fireballs and smoke."""
    tl = A["tl"]
    fly_dir = tl["fly_dir"]
    punch, text_pop = Spring(5, 0.3), Spring(7, 0.35)
    trauma, g = 0.0, 0.0
    typed, typed_t = "", -1.0
    shards, booms, puffs, records = [], [], [], []
    dt = 1 / FPS
    for i in range(total_n):
        t = i / FPS
        if i in hits:
            s = hits[i]
            punch.kick(4.0 * s)
            trauma = min(1, trauma + 0.55 * s)
            g = max(g, s)
        if i == tl["text_hit"]:
            trauma, g = 1.0, 1.0
        text = typed_text(t)
        if text != typed and t < tl["boom_t"]:
            typed, typed_t = text, t
            text_pop.kick(3.5)
            trauma = min(1, trauma + 0.05)
        if i == tl["boom_f"]:
            trauma, g = 1.0, 1.0
            punch.kick(6.0)
        if ENTER_T <= t < ENTER_T + dt:  # enter slammed
            trauma = min(1, trauma + 0.35)
            g = max(g, 0.45)
            punch.kick(2.5)
        if tl["dock_t"] <= t < tl["dock_t"] + dt:
            trauma = min(1, trauma + 0.6)
            punch.kick(-5.0)  # squashed by the rocket's hit
        if tl["launch_t"] <= t < tl["launch_t"] + 0.5:
            trauma = max(trauma, 0.45)  # rumble on take-off
        pscale, tscale = punch.step(dt), text_pop.step(dt)

        # group transform: entrance, idle float, shake, then the rocket ride
        e = ease_out_back(clamp01(t / 0.35))
        ride = 2600 * clamp01((t - tl["launch_t"]) / 0.9) ** 2  # accelerate off screen
        cx = W / 2 + 26 * trauma ** 2 * noise(1, t * 18) + fly_dir[0] * ride
        cy = (H / 2 + 15 + (1 - e) * 700 + 8 * math.sin(2 * math.pi * 0.6 * t)
              + 26 * trauma ** 2 * noise(2, t * 18) + fly_dir[1] * ride)
        scale = (0.55 + 0.45 * e) * pscale
        angle = math.radians(-12 * (1 - e) + 2 * math.sin(2 * math.pi * 0.4 * t) + 3 * trauma ** 2 * noise(3, t * 14)
                             + 10 * clamp01((t - tl["launch_t"]) / 0.4))
        ty = cy + (HERO * 0.5 + BORDER) * scale + 60
        py = cy - HERO * 0.5 * scale - TERM_H / 2 - 16  # terminal sits just above the sticker

        if i == tl["boom_f"]:
            sprite = ship_sprite(typed)
            ta = math.radians(-6) + angle * 0.5
            shards += shatter(sprite, len(typed), cx, ty, 1.0, ta, t, cx)
            shards += shatter(terminal_sprite(t), 10, cx, py, 1.0, 0, t, cx)
            # fireballs along the part of the text that's still on screen
            left = max(60, cx - sprite.shape[1] / 2)
            right = min(W - 60, cx + sprite.shape[1] / 2)
            booms += [(t, (left + right) / 2, ty, 760), (t + 0.1, cx, py, 520)]
            for j in range(5):
                bx = left + (right - left) * (j + 0.5) / 5
                booms.append((t + 0.03 * (j + 1), bx, ty + (-1) ** j * 15 + math.tan(ta) * (bx - cx), 380))

        # rocket: flies in along its own axis, docks under the sticker's bottom-left corner, then rides
        rocket = None
        if t >= tl["rocket_t0"]:
            rw = A["rocket"].shape[1] * ROCKET_SCALE
            corner_x = cx - (STICKER / 2) * scale * 0.82
            corner_y = cy + (STICKER / 2) * scale * 0.82
            dock_x, dock_y = corner_x - rw * 0.28, corner_y + rw * 0.28
            q = clamp01((t - tl["rocket_t0"]) / (tl["dock_t"] - tl["rocket_t0"]))
            approach = 1 - ease_out_back(q, 1.4)
            rx, ry = dock_x - fly_dir[0] * 900 * approach, dock_y - fly_dir[1] * 900 * approach
            ex, ey = rx - fly_dir[0] * rw * 0.42, ry - fly_dir[1] * rw * 0.42  # exhaust nozzle
            boost = 1.8 if t >= tl["launch_t"] else 1.0
            rocket = (rx, ry, ex, ey, boost)
            for _ in range(2 if t >= tl["launch_t"] else 1):
                puffs.append({"x": ex, "y": ey, "t0": t, "s": rng.uniform(0.6, 1.1) * boost,
                              "vx": -fly_dir[0] * 180 + rng.uniform(-60, 60),
                              "vy": -fly_dir[1] * 180 + rng.uniform(-60, 60)})

        records.append({"i": i, "t": t, "cx": cx, "cy": cy, "scale": scale, "angle": angle, "ty": ty, "py": py,
                        "pscale": pscale, "tscale": tscale, "g": g, "text": typed, "typing": t - typed_t < 0.3, "rocket": rocket})
        trauma = max(0, trauma - 2.2 * dt)
        g *= 0.55
    return records, shards, booms, puffs


def draw_frame(r):
    """Paint one frame from its motion record; returns straight-alpha RGBA bytes."""
    tl, frames, clip_n = A["tl"], A["frames"], len(A["frames"])
    i, t, cx, cy, scale, angle, g = r["i"], r["t"], r["cx"], r["cy"], r["scale"], r["angle"], r["g"]
    fly_dir = tl["fly_dir"]
    outer, inner = A["outer"], A["inner"]
    canvas = np.zeros((H, W, 4), np.float32)

    # echo ghosts during the chaos part: delayed frames, tinted, trailing to each side
    ghost_amt = clamp01((t - 1.9) / 0.3) * clamp01((tl["boom_t"] - t) / 0.3)
    if ghost_amt > 0:
        spread = (60 + 70 * g) * scale
        for j, (tint, side) in enumerate((((0.25, 1, 1), -1), ((1, 0.25, 1), 1))):
            src = frames[max(0, min(i, clip_n - 1) - 4 - 3 * j)]
            gx = cx + side * spread + 10 * math.sin(2 * math.pi * 1.3 * t + j)
            blit(canvas, sticker(src, outer, inner, tint), gx, cy + 10, scale * 0.94, angle + side * 0.06,
                 0.45 * ghost_amt)

    # smoke trail behind the rocket
    for puff in A["puffs"]:
        age = t - puff["t0"]
        if 0 < age < 0.9:
            blit(canvas, A["smoke_puff"], puff["x"] + puff["vx"] * age, puff["y"] + puff["vy"] * age,
                 (0.5 + 1.6 * age) * puff["s"], 0, 0.55 * (1 - age / 0.9))

    blit(canvas, sticker_with_shadow(frames[min(i, clip_n - 1)], outer, inner, A["shadow"]), cx, cy, scale, angle)

    # text and git command, alive until the explosion
    if t < tl["boom_t"]:
        tt = (i - tl["text_hit"]) / FPS
        if tt >= 0 and r["text"]:
            sprite = ship_sprite(r["text"])
            q = clamp01(tt / 0.18)
            ts = (2.6 - 1.6 * ease_out_back(q, 1.6)) * r["tscale"]
            ta = math.radians(-6) + angle * 0.5
            if int(t * 4) % 2 == 0 or r["typing"]:  # typing cursor, blinks while idle
                sprite = with_cursor(sprite, A["text_cursor"])
            blit(canvas, sprite, cx, r["ty"], ts, ta, clamp01(tt / 0.06))  # centered: grows off both edges
        if t >= TYPE_T:
            pop = ease_out_back(clamp01((t - TYPE_T) / 0.2))
            blit(canvas, terminal_sprite(t), cx, r["py"], r["pscale"] * pop)
            # the enter key: pops in, gets slammed, pops away
            kt = t - (ENTER_T - 0.3)
            if 0 <= kt < 0.85:
                ks = ease_out_back(clamp01(kt / 0.2)) * (1 - clamp01((kt - 0.65) / 0.2) ** 2)
                pressed = 0.3 <= kt < 0.42
                blit(canvas, A["keycap"][pressed], cx + TERM_W / 2 - 30, r["py"] + TERM_H / 2 + 20,
                     ks * (0.94 if pressed else 1.0), math.radians(9))

    # flying letters
    for sh in A["shards"]:
        age = t - sh["t0"]
        if age >= 0:
            x = sh["x"] + sh["vx"] * age
            y = sh["y"] + sh["vy"] * age + 1300 * age * age
            blit(canvas, sh["img"], x, y, sh["scale"], sh["angle"] + sh["spin"] * age, clamp01(1.3 - age / 0.8))

    # fireballs
    fire = A["fire"]
    for bt, bx, by, size in A["booms"]:
        f = int((t - bt) * FPS)
        if 0 <= f < len(fire):
            blit(canvas, fire[f], bx, by, size / fire[0].shape[0])

    if r["rocket"]:
        rx, ry, ex, ey, boost = r["rocket"]
        flicker = 1 + 0.06 * noise(7, t * 30)
        blit(canvas, A["flame_puff"], ex - fly_dir[0] * 20, ey - fly_dir[1] * 20, 1.4 * boost * flicker, 0, 0.9)
        blit(canvas, A["rocket"], rx, ry, ROCKET_SCALE * flicker ** 0.3, math.radians(2 * noise(8, t * 20)))

    if g > 0.05:
        canvas = glitch(canvas, g, np.random.default_rng(i))

    a = canvas[..., 3:4]
    out = np.empty((H, W, 4), np.uint8)
    out[..., :3] = np.clip(canvas[..., :3] / np.maximum(a, np.float32(1e-4)), 0, 255)  # un-premultiply
    out[..., 3] = np.clip(a[..., 0] * 255, 0, 255)
    return out.tobytes()


def main():
    out_path = sys.argv[1]
    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
    frames = read_frames()
    clip_n = len(frames)
    total_n = clip_n + int(TAIL * FPS)
    clip_audio = read_audio()
    hits = dict(audio_hits(clip_audio, clip_n))
    A["frames"] = frames
    A["outer"], A["inner"], A["shadow"] = make_sticker_parts()
    A["fire"] = fireball_frames()
    A["rocket"] = load_rocket()
    A["smoke_puff"] = soft_disc(96, (225, 225, 225), 1.5)
    A["flame_puff"] = soft_disc(96, (255, 170, 40), 1.2)

    # Timeline, pinned to the clip's audio hits.
    text_hit = next(f for f in sorted(hits) if f / FPS > 0.2)
    boom_f = max([f for f in hits if f / FPS > 5.0], default=int(5.6 * FPS))
    boom_t = boom_f / FPS
    rocket_t0 = boom_t + 0.3  # rocket starts flying in
    dock_t = rocket_t0 + 0.35  # rocket hits the sticker
    launch_t = dock_t + 0.15  # ...and blasts off with it
    A["tl"] = {"text_hit": text_hit, "boom_f": boom_f, "boom_t": boom_t, "ts_start": max(TS_START, (text_hit / FPS) + 6 / SHIP_CPS),
               "rocket_t0": rocket_t0, "dock_t": dock_t, "launch_t": launch_t,
               "fly_dir": (1 / math.sqrt(2), -1 / math.sqrt(2))}  # up-right, the way the emoji points

    texts = ["SHIP IT"[:n].rstrip() for n in range(1, 8)] + ["SHIP IT" + "T" * k for k in range(1, EXTRA_TS + 1)]
    A["ship"] = {text: render_text(text, 150, YELLOW, 12) for text in dict.fromkeys(texts)}
    cursor = premul(np.dstack([np.full((110, 52), 255, np.float32), np.full((110, 52), 212, np.float32),
                               np.zeros((110, 52), np.float32)]),
                    np.ones((110, 52), np.float32))
    cursor = np.pad(cursor, ((10, 10), (10, 10), (0, 0)))
    cursor[:10, :, :] = cursor[-10:, :, :] = cursor[:, :10, :] = cursor[:, -10:, :] = [0, 0, 0, 1]
    A["text_cursor"] = edge(cursor)

    A["keycap"] = {False: keycap_sprite(False), True: keycap_sprite(True)}

    records, A["shards"], A["booms"], A["puffs"] = simulate(total_n, hits)

    # Mix the soundtrack: clip audio + explosion + rocket roar.
    audio = np.zeros(int(total_n / FPS * RATE) + RATE)
    audio[:len(clip_audio)] += clip_audio
    for start, snd, gain in ((ENTER_T, click_sound(), 0.9), (boom_t, boom_sound(), 0.9), (boom_t + 0.1, boom_sound(1.0), 0.5),
                             (rocket_t0, whoosh_sound(total_n / FPS - rocket_t0 + 0.5, launch_t - rocket_t0 + 0.2), 0.8)):
        i0 = int(start * RATE)
        audio[i0:i0 + len(snd)] += snd[:len(audio) - i0] * gain
    audio = np.tanh(audio[:int(total_n / FPS * RATE)] * 1.1)

    with tempfile.TemporaryDirectory() as tmp:
        wav = os.path.join(tmp, "mix.wav")
        with wave.open(wav, "wb") as wf:
            wf.setnchannels(1)
            wf.setsampwidth(2)
            wf.setframerate(RATE)
            wf.writeframes((audio * 32767).astype("<i2").tobytes())

        enc = subprocess.Popen([
            "ffmpeg", "-v", "error", "-y",
            "-f", "rawvideo", "-pix_fmt", "rgba", "-s", f"{W}x{H}", "-r", str(FPS), "-i", "-",
            "-i", wav, "-map", "0:v", "-map", "1:a",
            "-c:v", "libvpx-vp9", "-pix_fmt", "yuva420p", "-crf", "30", "-b:v", "0",
            "-deadline", "good", "-cpu-used", "4", "-row-mt", "1", "-auto-alt-ref", "0",
            "-c:a", "libopus", "-b:a", "128k", out_path,
        ], stdin=subprocess.PIPE)
        workers = min(4, os.cpu_count() or 1)  # drawing is memory-bandwidth bound: measured no gain past 4
        with multiprocessing.get_context("fork").Pool(workers) as pool:
            for buf in pool.imap(draw_frame, records, chunksize=2):
                enc.stdin.write(buf)
        enc.stdin.close()
        sys.exit(enc.wait())


if __name__ == "__main__":
    main()
