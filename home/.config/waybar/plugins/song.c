/* Waybar plugin (cffi module): water inside the song's brackets that moves with the music.
 * It adds nothing to the layout, it draws behind the song. Every frame it measures the
 * brackets again, so it always fits the song name. Sound is only listened to while a song
 * plays, and nothing is drawn while nothing moves. The mouse can stir and splash it.
 * Built by start.sh. */
#include <gtk/gtk.h>
#include <math.h>
#include <pulse/simple.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Waybar's plugin interface (resources/custom_modules/cffi_example in its source) */
typedef struct wbcffi_module wbcffi_module;
typedef struct {
  wbcffi_module *obj;
  const char *waybar_version;
  GtkContainer *(*get_root_widget)(wbcffi_module *);
  void (*queue_update)(wbcffi_module *);
} wbcffi_init_info;
typedef struct {
  const char *key, *value;
} wbcffi_config_entry;
const size_t wbcffi_version = 2;

/* ---- Listening ---- */

enum { RATE = 22050, WINDOW = 1024, HOP = 256, BANDS = 24 };

static _Atomic float band[BANDS]; /* 0 to 1, low to high notes */
static atomic_int listeners;      /* bars that are showing a playing song */
static atomic_bool listening;

static void fft(float *re, float *im) {
  for (int i = 1, j = 0; i < WINDOW; i++) {
    int bit = WINDOW >> 1;
    for (; j & bit; bit >>= 1)
      j ^= bit;
    j ^= bit;
    if (i < j) {
      float t = re[i];
      re[i] = re[j], re[j] = t;
    }
  }
  for (int len = 2; len <= WINDOW; len <<= 1) {
    float a = -2 * G_PI / len, wr = cosf(a), wi = sinf(a);
    for (int i = 0; i < WINDOW; i += len) {
      float cr = 1, ci = 0;
      for (int k = i; k < i + len / 2; k++) {
        int m = k + len / 2;
        float xr = re[m] * cr - im[m] * ci, xi = re[m] * ci + im[m] * cr;
        re[m] = re[k] - xr, im[m] = im[k] - xi;
        re[k] += xr, im[k] += xi;
        float t = cr * wr - ci * wi;
        ci = cr * wi + ci * wr, cr = t;
      }
    }
  }
}

static gpointer listen(G_GNUC_UNUSED gpointer data) {
  const char *test = g_getenv("BAR_SONG_PCM"); /* a raw s16 mono file instead of the speakers */
  FILE *file = test ? fopen(test, "rb") : NULL;
  pa_simple *pulse = NULL;
  if (!test) {
    pa_sample_spec spec = {PA_SAMPLE_S16NE, RATE, 1};
    pa_buffer_attr attr = {-1, -1, -1, -1, HOP * 2};
    pulse = pa_simple_new(NULL, "Bar", PA_STREAM_RECORD, "@DEFAULT_MONITOR@", "Song wave", &spec, NULL, &attr, NULL);
  }
  static float sound[WINDOW], re[WINDOW], im[WINDOW];
  float loudest = 0.5;
  memset(sound, 0, sizeof sound);
  while (atomic_load(&listeners) > 0 && (pulse || file)) {
    int16_t in[HOP];
    if (pulse ? pa_simple_read(pulse, in, sizeof in, NULL) < 0 : fread(in, 2, HOP, file) != HOP)
      break;
    if (file)
      g_usleep(1000000L * HOP / RATE);
    memmove(sound, sound + HOP, sizeof sound - sizeof in / 2 * sizeof *sound);
    for (int i = 0; i < HOP; i++)
      sound[WINDOW - HOP + i] = in[i] / 32768.0f;
    for (int i = 0; i < WINDOW; i++)
      re[i] = sound[i] * (0.5f - 0.5f * cosf(2 * G_PI * i / WINDOW)), im[i] = 0;
    fft(re, im);
    float level[BANDS], top = 0;
    for (int b = 0; b < BANDS; b++) { /* 45 Hz to 9 kHz, evenly spaced to the ear */
      int from = MAX(1, 45 * powf(200, (float)b / BANDS) * WINDOW / RATE);
      int to = MAX(from + 1, 45 * powf(200, (b + 1.0f) / BANDS) * WINDOW / RATE);
      float peak = 0;
      for (int i = from; i < to; i++)
        peak = MAX(peak, hypotf(re[i], im[i]));
      level[b] = sqrtf(peak) * (0.6f + 0.9f * b / BANDS); /* high notes are quieter */
      top = MAX(top, level[b]);
    }
    /* Follow the volume, so quiet songs move too */
    loudest = MAX(MAX(top, loudest * 0.9985f), 0.35f);
    for (int b = 0; b < BANDS; b++)
      atomic_store(&band[b], powf(level[b] / loudest, 1.6f));
  }
  for (int b = 0; b < BANDS; b++)
    atomic_store(&band[b], 0);
  if (pulse)
    pa_simple_free(pulse);
  if (file)
    fclose(file);
  g_usleep(200000); /* if the sound server is away, don't hammer it */
  atomic_store(&listening, FALSE);
  return NULL;
}

/* ---- One bar (there is one per screen) ---- */

enum { MOST = 500, DROPS = 40, PAST = 256 };
static const double GAP = 2, STEP = 1 / 240.0; /* px between columns of water, seconds */

typedef struct {
  double x, y, vx, vy, size;
} Drop;

typedef struct {
  GtkWidget *root, *box, *open, *close, *media, *volume, *cover;
  gulong handler, cover_handler;
  guint slow, tick;
  GFileMonitor *watch;
  char look[12];
  gboolean opposite, drops, strong, still, by_volume, mouse; /* see scripts/utils/bar-song.py */

  gboolean playing, counted;
  gint64 last;
  double time, owed, shown; /* shown: 0 to 1, how full it is */
  double lip;               /* px from the water up to the top of the brackets */
  double level;             /* how high the water stands, 0 to 1 */
  double x, w;              /* where it was drawn last */

  double stroke;         /* px moved since the last paddle stroke */
  double hand_x, hand_y; /* the pointer, from the water's left end */
  gint64 touched, flicked;
  gboolean in_hand;

  double corner;                   /* the album cover: px */
  gboolean dips, floats, dims, fades;
  guint picture;
  cairo_surface_t *current, *old; /* it and the one before, to fade between them */
  double dim, faded, bob, tilt;

  int n; /* columns */
  double up[MOST], speed[MOST];
  Drop drop[DROPS];
  float now[BANDS], low, mid, usual, wait;
  float past[PAST];
  int newest;
} Bar;

static gboolean look_is(Bar *bar, const char *name) { return !strcmp(bar->look, name); }
static gboolean is_water(Bar *bar) { return look_is(bar, "water"); }

static gboolean place(GtkWidget *w, GtkWidget *in, GdkRectangle *r) {
  if (!w || !gtk_widget_get_mapped(w) || !gtk_widget_translate_coordinates(w, in, 0, 0, &r->x, &r->y))
    return FALSE;
  r->width = gtk_widget_get_allocated_width(w);
  r->height = gtk_widget_get_allocated_height(w);
  return TRUE;
}

/* Where a bracket is really drawn, to the pixel */
static gboolean ink(GtkWidget *w, GtkWidget *in, GdkRectangle *r) {
  if (!GTK_IS_LABEL(w) || !place(w, in, r))
    return FALSE;
  PangoRectangle glyph;
  GtkAllocation at;
  int x, y;
  pango_layout_get_pixel_extents(gtk_label_get_layout(GTK_LABEL(w)), &glyph, NULL);
  gtk_label_get_layout_offsets(GTK_LABEL(w), &x, &y);
  gtk_widget_get_allocation(w, &at);
  *r = (GdkRectangle){r->x + x - at.x + glyph.x, r->y + y - at.y + glyph.y, glyph.width, glyph.height};
  return TRUE;
}

/* The song's brackets are the walls of the tank and their feet are its floor */
static gboolean tank(Bar *bar, double *x, double *y, double *w, double *h) {
  GdkRectangle a, b;
  if (!bar->box || !bar->media || !gtk_widget_get_mapped(bar->media) || !ink(bar->open, bar->box, &a) ||
      !ink(bar->close, bar->box, &b))
    return FALSE;
  *x = a.x + 1, *w = b.x + b.width - 1 - *x; /* the bracket covers the first pixel */
  *y = a.y, *h = a.height;
  return *w > 20;
}

/* ---- Water ---- */

/* Half full, or by the volume in the bar: 100% is half full, muted is empty */
static double level_wanted(Bar *bar) {
  const char *text = GTK_IS_LABEL(bar->volume) ? gtk_label_get_text(GTK_LABEL(bar->volume)) : NULL;
  if (!bar->by_volume || !text)
    return 0.5;
  const char *end = strchr(text, '%');
  while (end && end > text && g_ascii_isdigit(end[-1]))
    end--;
  return end ? CLAMP(atoi(end) / 200.0, 0, 0.8) : 0;
}

/* Pushes the middle down and the sides up by as much, so it makes rings, not a flood */
static void push(Bar *bar, double x, double width, double speed) {
  int from = MAX(0, (x - 3 * width) / GAP), to = MIN(bar->n - 1, (x + 3 * width) / GAP);
  for (int i = from; i <= to; i++) {
    double d = (i * GAP - x) / width;
    bar->speed[i] += speed * (1 - 2 * d * d) * exp(-d * d);
  }
}

static double height_at(Bar *bar, double x) {
  double i = CLAMP(x / GAP, 0, bar->n - 1.001);
  int k = i;
  return bar->up[k] + (bar->up[k + 1] - bar->up[k]) * (i - k);
}

/* A new song name moves the wall: stretch the water to fit and let it slosh */
static void fit(Bar *bar, double w) {
  int n = CLAMP((int)ceil(w / GAP) + 1, 4, MOST);
  if (n == bar->n)
    return;
  double up[MOST], speed[MOST];
  for (int i = 0; i < n && bar->n > 1; i++) {
    double at = (double)i / (n - 1) * (bar->n - 1);
    int k = MIN((int)at, bar->n - 2);
    up[i] = bar->up[k] + (bar->up[k + 1] - bar->up[k]) * (at - k);
    speed[i] = bar->speed[k] + (bar->speed[k + 1] - bar->speed[k]) * (at - k);
  }
  int was = bar->n;
  bar->n = n;
  if (was > 1) {
    memcpy(bar->up, up, sizeof(double) * n);
    memcpy(bar->speed, speed, sizeof(double) * n);
    push(bar, (n - 1) * GAP, 22, was > n ? 60 : -60);
  }
}

/* Drops fly up from x; next to a wall they fly away from it */
static void splash(Bar *bar, double x, double strength, double along) {
  double end = (bar->n - 1) * GAP, side = along + (x < 12 ? 22 : x > end - 12 ? -22 : 0);
  for (int k = 0, left = 2 + (strength > 0.5); k < DROPS && left; k++) {
    Drop *d = &bar->drop[k];
    if (d->size > 0)
      continue;
    *d = (Drop){CLAMP(x + g_random_double_range(-6, 6), 2, end - 2), height_at(bar, x) + 1, side + g_random_double_range(-26, 26),
                g_random_double_range(45, 75) * (0.6 + 0.5 * strength), g_random_double_range(0.7, 1.3)};
    left--;
  }
}

/* Each column is pulled by its neighbours, which is what makes waves travel and bounce */
static void flow(Bar *bar, double dt) {
  static const double SPEED = 105; /* px a second a wave travels */
  int n = bar->n;
  double k = SPEED * SPEED / (GAP * GAP), mean = 0, pull[MOST];
  for (int e = 0; e < 3; e++) { /* voices and melody stir it gently in a few drifting spots */
    double x = (0.5 + 0.46 * sin(bar->time * (0.23 + 0.11 * e) + e * 2.1)) * (n - 1) * GAP;
    push(bar, x, 8 + 3 * e, sin(bar->time * (11 + 4.3 * e)) * bar->mid * (bar->strong ? 850 : 380) * dt);
  }
  for (int i = 0; i < n; i++) {
    double l = i ? i - 1 : 0, r = i < n - 1 ? i + 1 : n - 1;
    pull[i] = k * (bar->up[(int)l] + bar->up[(int)r] - 2 * bar->up[i]) * dt +
              0.02 * (bar->speed[(int)l] + bar->speed[(int)r] - 2 * bar->speed[i]);
  }
  for (int i = 0; i < n; i++) {
    bar->speed[i] = (bar->speed[i] + pull[i] - 40 * bar->up[i] * dt) * (1 - 1.5 * dt); /* 40: gravity levels it */
    bar->speed[i] = CLAMP(bar->speed[i], -260, 260);
    bar->up[i] = CLAMP(bar->up[i] + bar->speed[i] * dt, -16, 16);
    mean += bar->up[i] / n;
  }
  for (int i = 0; i < n; i++)
    bar->up[i] -= mean; /* no water is lost */
  for (int i = 0; i < DROPS; i++) {
    Drop *d = &bar->drop[i];
    if (d->size <= 0)
      continue;
    d->vy -= 260 * dt;
    d->x += d->vx * dt, d->y += d->vy * dt;
    if (d->x < 1 || d->x > (n - 1) * GAP - 1)
      d->vx = -d->vx * 0.5, d->x = CLAMP(d->x, 1, (n - 1) * GAP - 1);
    if (d->vy > 0 && d->y > bar->lip && (d->x < 6 || d->x > (n - 1) * GAP - 6))
      d->vy = -d->vy * 0.4; /* under the bracket's top lip */
    if (d->vy < 0 && d->y < height_at(bar, d->x)) {
      push(bar, d->x, 4, -32 * d->size);
      d->size = 0;
    }
  }
}

/* The theme's accent, or its opposite on the colour wheel */
static GdkRGBA paint(Bar *bar) {
  GdkRGBA c = {0.6, 0.2, 0.1, 1};
  gtk_style_context_lookup_color(gtk_widget_get_style_context(bar->box), "accent", &c);
  if (bar->opposite) {
    double hue, saturation, value;
    gtk_rgb_to_hsv(c.red, c.green, c.blue, &hue, &saturation, &value);
    gtk_hsv_to_rgb(fmod(hue + 0.5, 1), saturation, value, &c.red, &c.green, &c.blue);
  }
  return c;
}

/* light: -1 black, 0 as it is, 1 white */
static GdkRGBA shade(GdkRGBA c, double light, double alpha) {
  double mix = fabs(light), to = light > 0;
  return (GdkRGBA){c.red + (to - c.red) * mix, c.green + (to - c.green) * mix, c.blue + (to - c.blue) * mix, alpha};
}

static void color(cairo_t *cr, GdkRGBA c, double light, double alpha) {
  c = shade(c, light, alpha);
  gdk_cairo_set_source_rgba(cr, &c);
}

static void stop(cairo_pattern_t *p, double at, GdkRGBA c, double light, double alpha) {
  c = shade(c, light, alpha);
  cairo_pattern_add_color_stop_rgba(p, at, c.red, c.green, c.blue, c.alpha);
}

/* Waves are as lively at any depth, but stay between the bottom and the top of the tank */
static double wave(double up, double depth, double h) {
  double room = up > 0 ? MIN(h - depth - 1, 9) : MIN(depth, 9);
  return room > 0.1 ? room * tanh(up / room) : 0;
}

/* Water creeps up a little where it touches a wall */
static double cling(Bar *bar, int i) { return 1.8 * exp(-MIN(i, bar->n - 1 - i) * GAP / 3.5); }

/* The surface as a line. The far side of the tank is the same water, seen a little higher and later. */
static void surface(Bar *bar, cairo_t *cr, double x, double top, double depth, double h, gboolean far) {
  for (int i = 0; i < bar->n; i++) {
    int j = far ? CLAMP(bar->n - 1 - i, 0, bar->n - 1) : i;
    cairo_line_to(cr, x + i * GAP, top - wave((far ? 0.55 : 1) * bar->up[j] + cling(bar, i), depth, h));
  }
}

static void draw_water(Bar *bar, cairo_t *cr, double x, double y, double w, double h) {
  GdkRGBA c = paint(bar);
  double depth = h * bar->level * (1 + 0.2 * bar->low) * bar->shown, top = y + h - depth;
  bar->lip = h - depth - 2;
  if (depth < 0.3)
    return;
  cairo_pattern_t *p;

  cairo_move_to(cr, x, y + h);
  surface(bar, cr, x, top - MIN(2.2, depth * 0.3), depth, h, TRUE);
  cairo_line_to(cr, x + w, y + h);
  cairo_close_path(cr);
  color(cr, c, 0.05, 0.3);
  cairo_fill(cr);

  cairo_move_to(cr, x, y + h);
  surface(bar, cr, x, top, depth, h, FALSE);
  cairo_line_to(cr, x + w, y + h);
  cairo_close_path(cr);
  p = cairo_pattern_create_linear(0, top - 5, 0, y + h);
  stop(p, 0, c, 0.12, 0.85);
  stop(p, 1, c, -0.55, 0.75);
  cairo_set_source(cr, p);
  cairo_fill(cr);
  cairo_pattern_destroy(p);

  /* Light on the surface: brighter where it tilts towards the light */
  cairo_set_line_width(cr, 1);
  for (int i = 0; i + 2 < bar->n; i += 2) {
    double a = wave(bar->up[i] + cling(bar, i), depth, h), b = wave(bar->up[i + 2] + cling(bar, i + 2), depth, h);
    color(cr, c, 0.55, CLAMP(0.38 + (b - a) * 0.4, 0.12, 0.95) * bar->shown);
    cairo_move_to(cr, x + i * GAP, top - a);
    cairo_line_to(cr, x + (i + 2) * GAP, top - b);
    cairo_stroke(cr);
  }
  color(cr, c, 0.4, 0.9 * bar->shown);
  for (int i = 0; i < DROPS; i++)
    if (bar->drop[i].size > 0) {
      cairo_arc(cr, x + bar->drop[i].x, top - bar->drop[i].y, bar->drop[i].size, 0, 2 * G_PI);
      cairo_fill(cr);
    }
}

/* ---- The other looks ---- */

static void draw_wave(Bar *bar, cairo_t *cr, double x, double y, double w, double h) {
  GdkRGBA c = paint(bar);
  for (int k = 1; k >= 0; k--) {
    cairo_new_path(cr);
    for (double i = 0; i <= w; i += 1.5) {
      float loud = bar->past[(bar->newest - MIN((int)(i / 90 * 60), PAST - 1) + PAST) % PAST];
      double ends = sin(G_PI * i / w), size = (bar->strong ? 1 : 0.6) * (0.1 + 0.9 * loud) * ends * bar->shown;
      cairo_line_to(cr, x + i, y + h / 2 + sin((i / (k ? 47 : 68) - bar->time * (k ? 1.7 : 1.3)) * 2 * G_PI) * size * (h / 2 - 1.5));
    }
    color(cr, c, k ? 0.3 : 0.05, (k ? 0.4 : 1) * bar->shown);
    cairo_set_line_width(cr, k ? 1.2 : 1.8);
    cairo_stroke(cr);
  }
}

static void draw_bars(Bar *bar, cairo_t *cr, double x, double y, double w, double h) {
  int n = MAX(4, w / 6);
  double each = w / n;
  color(cr, paint(bar), 0, 0.7 * bar->shown);
  for (int i = 0; i < n; i++) { /* low notes in the middle, high ones at the ends */
    double at = fabs((i + 0.5) / n * 2 - 1) * (BANDS - 1.01);
    int b = at;
    double v = bar->now[b] + (bar->now[b + 1] - bar->now[b]) * (at - b);
    double tall = 2 + (h - 4) * MIN(1, v * (bar->strong ? 1.15 : 0.7)) * bar->shown;
    cairo_rectangle(cr, x + i * each + 1, y + h - tall, each - 2, tall);
  }
  cairo_fill(cr);
}

static gboolean draw(G_GNUC_UNUSED GtkWidget *box, cairo_t *cr, gpointer data) {
  Bar *bar = data;
  double x, y, w, h;
  if (bar->shown <= 0 || !tank(bar, &x, &y, &w, &h))
    return FALSE;
  cairo_save(cr);
  cairo_rectangle(cr, x, y, w, h);
  cairo_clip(cr);
  if (is_water(bar)) {
    fit(bar, w);
    draw_water(bar, cr, x, y, w, h);
  } else if (look_is(bar, "wave")) {
    draw_wave(bar, cr, x, y, w, h);
  } else if (look_is(bar, "bars")) {
    draw_bars(bar, cr, x, y, w, h);
  }
  cairo_restore(cr);
  cairo_new_path(cr);
  return FALSE; /* then the song and the brackets draw themselves on top */
}

/* ---- The album cover ---- */

static gboolean frame(GtkWidget *box, GdkFrameClock *clock, gpointer data);

/* Waybar's own picture, as something to paint with */
static cairo_surface_t *picture(GtkWidget *cover, guint *id, double *w, double *h) {
  GdkPixbuf *pixbuf = gtk_image_get_pixbuf(GTK_IMAGE(cover));
  cairo_surface_t *surface = NULL;
  double sx = 1, sy = 1;
  if (pixbuf)
    surface = gdk_cairo_surface_create_from_pixbuf(pixbuf, 1, NULL);
  else if (gtk_image_get_storage_type(GTK_IMAGE(cover)) == GTK_IMAGE_SURFACE)
    g_object_get(cover, "surface", &surface, NULL);
  if (!surface || cairo_surface_get_type(surface) != CAIRO_SURFACE_TYPE_IMAGE) {
    g_clear_pointer(&surface, cairo_surface_destroy);
    return NULL;
  }
  cairo_surface_get_device_scale(surface, &sx, &sy);
  *w = cairo_image_surface_get_width(surface) / sx, *h = cairo_image_surface_get_height(surface) / sy;
  /* Waybar makes a new one on every pause, so tell songs apart by the pixels */
  cairo_surface_flush(surface);
  const guchar *pixels = cairo_image_surface_get_data(surface);
  *id = 2166136261u;
  for (int i = 0, n = cairo_image_surface_get_stride(surface) * cairo_image_surface_get_height(surface); i < n; i++)
    *id = (*id ^ pixels[i]) * 16777619u;
  return surface;
}

static void rounded(cairo_t *cr, double x, double y, double w, double h, double r) {
  cairo_new_sub_path(cr);
  cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
  cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
  cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
  cairo_arc(cr, x + r, y + r, r, G_PI, 1.5 * G_PI);
  cairo_close_path(cr);
}

/* Draws the cover in place of waybar: rounded, level with the brackets, and in the water */
static gboolean draw_cover(GtkWidget *cover, cairo_t *cr, gpointer data) {
  Bar *bar = data;
  GdkRectangle at;
  guint id;
  double w, h, x, y, tw, th;
  cairo_surface_t *image = picture(cover, &id, &w, &h);
  if (!image)
    return FALSE; /* let waybar do it */
  if (id != bar->picture) { /* another song */
    g_clear_pointer(&bar->old, cairo_surface_destroy);
    bar->old = g_steal_pointer(&bar->current);
    bar->faded = bar->fades && bar->old ? 0 : 1;
    bar->picture = id;
    if (!bar->tick && bar->faded < 1)
      bar->tick = gtk_widget_add_tick_callback(bar->box, frame, bar, NULL);
  }
  g_clear_pointer(&bar->current, cairo_surface_destroy);
  bar->current = image;
  double cx = gtk_widget_get_allocated_width(cover) / 2.0, cy = gtk_widget_get_allocated_height(cover) / 2.0;
  gboolean in_tank = tank(bar, &x, &y, &tw, &th) && place(cover, bar->box, &at);
  if (in_tank)
    cy = y + th / 2 - at.y;
  double left = round(cx - w / 2), top = round(cy - h / 2);
  cx = left + w / 2, cy = top + h / 2;

  cairo_save(cr);
  cairo_translate(cr, cx, cy + bar->bob);
  cairo_rotate(cr, bar->tilt);
  cairo_translate(cr, -cx, -cy);
  cairo_push_group(cr);
  if (bar->faded < 1 && bar->old) {
    cairo_set_source_surface(cr, bar->old, left, top);
    cairo_paint(cr);
  }
  double in = 1 - pow(1 - bar->faded, 3); /* quick at first, then it settles */
  cairo_save(cr);
  cairo_translate(cr, cx, cy);
  cairo_scale(cr, 0.9 + 0.1 * in, 0.9 + 0.1 * in);
  cairo_translate(cr, -cx, -cy);
  cairo_set_source_surface(cr, image, left, top);
  cairo_paint_with_alpha(cr, in);
  cairo_restore(cr);
  if (bar->dim > 0) {
    GdkRGBA c = {0, 0, 0, 1};
    gtk_style_context_lookup_color(gtk_widget_get_style_context(cover), "background", &c);
    c.alpha = 0.5 * bar->dim;
    gdk_cairo_set_source_rgba(cr, &c);
    cairo_paint(cr);
  }
  if (bar->corner > 0) { /* a faint light edge, so dark covers don't melt into the bar */
    rounded(cr, left + 0.5, top + 0.5, w - 1, h - 1, MAX(0, bar->corner - 0.5));
    cairo_set_source_rgba(cr, 1, 1, 1, 0.16);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
  }
  if (bar->dips && in_tank && is_water(bar) && bar->shown > 0 && bar->n > 1 && bar->level > 0) {
    double depth = th * bar->level * (1 + 0.2 * bar->low) * bar->shown;
    cairo_save(cr);
    cairo_translate(cr, cx, cy); /* the water doesn't move with the cover */
    cairo_rotate(cr, -bar->tilt);
    cairo_translate(cr, x - at.x - cx, y - at.y - cy - bar->bob);
    surface(bar, cr, 0, th - depth, depth, th, FALSE);
    cairo_line_to(cr, tw, th + 4);
    cairo_line_to(cr, 0, th + 4);
    cairo_close_path(cr);
    color(cr, paint(bar), 0, 0.4);
    cairo_fill(cr);
    surface(bar, cr, 0, th - depth, depth, th, FALSE);
    cairo_set_line_width(cr, 1);
    color(cr, paint(bar), 0.55, 0.7);
    cairo_stroke(cr);
    cairo_restore(cr);
  }
  cairo_pop_group_to_source(cr);
  rounded(cr, left, top, w, h, bar->corner);
  cairo_clip(cr);
  cairo_paint(cr);
  cairo_restore(cr);
  return TRUE;
}

/* It rides on the water under it. Returns whether it is still moving. */
static gboolean ride(Bar *bar, double dt) {
  GdkRectangle at;
  double x, y, w, h, bob = 0, tilt = 0, dim = bar->dims && !bar->playing;
  if (bar->floats && is_water(bar) && bar->n > 1 && bar->level > 0 && place(bar->cover, bar->box, &at) &&
      tank(bar, &x, &y, &w, &h)) {
    double middle = at.x + at.width / 2.0 - x, l = height_at(bar, MAX(0, middle - 9)), r = height_at(bar, middle + 9);
    bob = CLAMP(-(l + r) / 2 * 0.45, -1.5, 1.5) * bar->shown;
    tilt = CLAMP(-(r - l) / 18 * 0.35, -0.09, 0.09) * bar->shown;
  }
  bar->bob += (bob - bar->bob) * MIN(1, dt * 7); /* it is heavy, so it follows slowly */
  bar->tilt += (tilt - bar->tilt) * MIN(1, dt * 6);
  bar->dim += (dim - bar->dim) * MIN(1, dt * 7);
  bar->faded = MIN(1, bar->faded + dt / 0.35);
  if (fabs(dim - bar->dim) > 0.01 || bar->faded < 1 || fabs(bar->bob - bob) > 0.05 || fabs(bar->tilt - tilt) > 0.003)
    return TRUE;
  bar->dim = dim, bar->bob = bob, bar->tilt = tilt;
  return FALSE;
}

/* ---- Moving ---- */

static void hear(Bar *bar, double dt) {
  float low = 0, mid = 0;
  for (int b = 0; b < BANDS; b++) { /* up fast, down slowly */
    float v = bar->playing ? atomic_load(&band[b]) : 0;
    bar->now[b] += (v - bar->now[b]) * MIN(1, dt * (v > bar->now[b] ? 30 : 8));
    *(b < 7 ? &low : &mid) += bar->now[b] / (b < 7 ? 7 : BANDS - 7);
  }
  bar->low = 1 - expf(-3 * low), bar->mid = 1 - expf(-4 * mid);
  bar->newest = (bar->newest + 1) % PAST;
  bar->past[bar->newest] = MAX(bar->low, bar->mid);
  bar->usual += (bar->low - bar->usual) * dt * 3;
  bar->wait -= dt;
  float hit = bar->low - bar->usual;
  if (is_water(bar) && bar->n > 1 && hit > 0.1 && bar->wait <= 0) { /* a beat lands somewhere in the water */
    double end = (bar->n - 1) * GAP, x = g_random_double_range(0.08, 0.92) * end, strength = MIN(1, hit * 2.2);
    if (strength > 0.5 && g_random_double() < 0.45) /* some slam into a wall and run to the other one */
      x = g_random_boolean() ? 5 : end - 5;
    push(bar, x, g_random_double_range(8, 14), -(bar->strong ? 210 : 105) * (0.4 + strength));
    if (bar->drops && bar->level > 0 && strength > 0.35)
      splash(bar, x, strength, 0);
    bar->wait = 0.17;
  }
}

/* ---- Playing with it ---- */

/* Is there water: while a song plays, and for a moment after it is touched */
static gboolean filled(Bar *bar) {
  if (bar->playing)
    return TRUE;
  if (!is_water(bar) || !bar->media || !gtk_widget_get_mapped(bar->media))
    return FALSE;
  return bar->still || (bar->touched && g_get_monotonic_time() - bar->touched < 3 * G_TIME_SPAN_SECOND);
}

/* The pointer is a finger in the water: it piles up in front and leaves a wake */
static gboolean touch(G_GNUC_UNUSED GtkWidget *w, GdkEvent *event, gpointer data) {
  Bar *bar = data;
  if (event->type == GDK_LEAVE_NOTIFY)
    bar->in_hand = FALSE;
  if (!bar->mouse || !is_water(bar) || (event->type != GDK_MOTION_NOTIFY && event->type != GDK_BUTTON_PRESS))
    return FALSE;
  GtkWidget *window = gtk_widget_get_toplevel(bar->box);
  double x, y, wide, h, px, py;
  int left, top;
  gdk_window_get_device_position_double(gtk_widget_get_window(window), gdk_event_get_device(event), &px, &py, NULL);
  if (!tank(bar, &x, &y, &wide, &h) || !gtk_widget_translate_coordinates(bar->box, window, 0, 0, &left, &top))
    return FALSE;
  px -= left + x, py -= top + y;
  if (px < 0 || px > wide)
    return FALSE;
  fit(bar, wide);
  gint64 now = g_get_monotonic_time();
  double dx = px - bar->hand_x, dy = py - bar->hand_y, seconds = CLAMP((now - bar->touched) / 1e6, 0.004, 0.1);
  gboolean known = bar->in_hand;
  bar->hand_x = px, bar->hand_y = py, bar->touched = now, bar->in_hand = TRUE;
  if (!bar->tick)
    bar->tick = gtk_widget_add_tick_callback(bar->box, frame, bar, NULL);
  if (event->type == GDK_BUTTON_PRESS) {
    push(bar, px, 11, -250);
    splash(bar, px, 1, 0);
  } else if (known) {
    double fast = hypot(dx, dy) / seconds;
    int steps = 1 + fabs(dx) / 6; /* a fast flick skips over pixels, the water doesn't */
    for (int k = 1; k <= steps; k++) {
      double at = px - dx * (1 - (double)k / steps);
      for (int i = MAX(0, (at - 27) / GAP); i <= MIN(bar->n - 1, (at + 27) / GAP); i++) {
        double d = (i * GAP - at) / 9;
        bar->speed[i] += CLAMP(dx / steps * 22, -130, 130) * d * exp(-d * d);
      }
      bar->stroke += fabs(dx) / steps;
      if (bar->stroke > 30) { /* an even push cancels itself out, separate strokes leave waves behind */
        push(bar, at, 10, -CLAMP(60 + fast * 0.12, 60, 190));
        bar->stroke = 0;
      }
    }
    push(bar, px, 9, -CLAMP(fabs(dy) * 16, 0, 110));
    if (bar->drops && fast > 350 && now - bar->flicked > 70000) {
      splash(bar, px, MIN(1, fast / 1400), CLAMP(dx / seconds * 0.09, -90, 90));
      bar->flicked = now;
    }
  }
  return FALSE; /* the buttons still work */
}

static void feel(GtkWidget *w, gpointer data) {
  gtk_widget_add_events(w, GDK_POINTER_MOTION_MASK | GDK_LEAVE_NOTIFY_MASK | GDK_BUTTON_PRESS_MASK);
  g_signal_connect(w, "event", G_CALLBACK(touch), data);
}

static void unfeel(GtkWidget *w, gpointer data) { g_signal_handlers_disconnect_by_func(w, touch, data); }

static gboolean frame(GtkWidget *box, GdkFrameClock *clock, gpointer data) {
  Bar *bar = data;
  gint64 now = gdk_frame_clock_get_frame_time(clock);
  if (bar->last && now - bar->last < 14000) /* about 60 a second is plenty */
    return G_SOURCE_CONTINUE;
  double dt = bar->last ? CLAMP((now - bar->last) / 1e6, 0, 0.05) : 0.016, x, y, w, h;
  bar->last = now;
  bar->time += dt;
  double to = filled(bar) ? 1 : 0;
  bar->shown += (to - bar->shown) * MIN(1, dt * 4);
  if (fabs(bar->shown - to) < 0.004)
    bar->shown = to;
  double level = level_wanted(bar);
  bar->level += (level - bar->level) * MIN(1, dt * 6);
  if (fabs(bar->level - level) < 0.002)
    bar->level = level;
  hear(bar, dt);
  double moved = 0;
  if (is_water(bar) && bar->n > 1) {
    for (bar->owed += dt; bar->owed >= STEP; bar->owed -= STEP)
      flow(bar, STEP);
    for (int i = 0; i < bar->n; i++)
      moved = MAX(moved, MAX(fabs(bar->up[i]), fabs(bar->speed[i]) / 10));
  }
  gboolean riding = bar->cover && ride(bar, dt);
  if (tank(bar, &x, &y, &w, &h)) {
    double from = bar->w ? MIN(bar->x, x) : x, end = bar->w ? MAX(bar->x + bar->w, x + w) : x + w;
    gtk_widget_queue_draw_area(box, from - 16, 0, end - from + 32, gtk_widget_get_allocated_height(box) + 16);
    bar->x = x, bar->w = w;
  }
  if (riding || bar->playing || bar->shown != to || bar->level != level || (to && (moved > 0.15 || !bar->still)))
    return G_SOURCE_CONTINUE;
  bar->tick = 0, bar->last = 0;
  return G_SOURCE_REMOVE;
}

static void count_listener(Bar *bar, gboolean on) {
  if (on != bar->counted)
    atomic_fetch_add(&listeners, on ? 1 : -1);
  bar->counted = on;
  if (on && !atomic_exchange(&listening, TRUE))
    g_thread_unref(g_thread_new("bar-song", listen, NULL));
}

/* A few times a second: is a song playing? */
static gboolean check(gpointer data) {
  Bar *bar = data;
  gboolean on = !look_is(bar, "off") && bar->media && gtk_widget_get_mapped(bar->media);
  bar->playing = on && gtk_style_context_has_class(gtk_widget_get_style_context(bar->media), "playing");
  count_listener(bar, bar->playing);
  gboolean cover = bar->cover && (bar->dim != (bar->dims && !bar->playing) || bar->faded < 1);
  if (bar->box && !bar->tick && (bar->playing || cover || (bar->shown > 0) != filled(bar) ||
                                  (bar->shown > 0 && bar->level != level_wanted(bar))))
    bar->tick = gtk_widget_add_tick_callback(bar->box, frame, bar, NULL);
  return G_SOURCE_CONTINUE;
}

/* ---- Finding the song in the bar ---- */

static void keep(GtkWidget **at, GtkWidget *w) {
  if (*at)
    g_object_remove_weak_pointer(G_OBJECT(*at), (gpointer *)at);
  *at = w;
  if (w)
    g_object_add_weak_pointer(G_OBJECT(w), (gpointer *)at);
}

static void find(GtkWidget *w, gpointer data) {
  Bar *bar = data;
  if (GTK_IS_IMAGE(w) && !strcmp(gtk_widget_get_name(gtk_widget_get_parent(w)), "image")) {
    keep(&bar->cover, w); /* other modules have an empty image too */
    return;
  }
  const char *name = gtk_widget_get_name(w);
  if (!strcmp(name, "custom-open") && !bar->media)
    keep(&bar->open, w); /* the last one before the song */
  else if (!strcmp(name, "custom-close") && bar->media && !bar->close)
    keep(&bar->close, w); /* the first one after it */
  else if (!strcmp(name, "custom-media"))
    keep(&bar->media, w);
  else if (!strcmp(name, "wireplumber"))
    keep(&bar->volume, w);
  else if (GTK_IS_CONTAINER(w))
    gtk_container_foreach(GTK_CONTAINER(w), find, bar);
}

static void read_settings(Bar *bar) {
  char *path = g_build_filename(g_get_home_dir(), ".local/state/bar-song", NULL), *text = NULL;
  const char *test = g_getenv("BAR_SONG");
  if (test)
    text = g_strdup(test);
  else if (!g_file_get_contents(path, &text, NULL, NULL))
    text = g_strdup("water drops strong volume mouse round dips dims fades");
  char **words = g_strsplit_set(text, " \n", -1);
  g_strlcpy(bar->look, words[0] ? words[0] : "off", sizeof bar->look);
#define HAS(name) g_strv_contains((const char *const *)words, name)
  bar->opposite = HAS("opposite"), bar->drops = HAS("drops"), bar->strong = HAS("strong"), bar->still = HAS("still"), bar->by_volume = HAS("volume"), bar->mouse = HAS("mouse");
  bar->corner = HAS("round") ? 2 : 1;
  bar->dips = HAS("dips"), bar->floats = HAS("floats"), bar->dims = HAS("dims"), bar->fades = HAS("fades");
  g_strfreev(words);
  g_free(text);
  g_free(path);
}

static void changed(G_GNUC_UNUSED GFileMonitor *m, G_GNUC_UNUSED GFile *a, G_GNUC_UNUSED GFile *b,
                    G_GNUC_UNUSED GFileMonitorEvent e, gpointer data) {
  Bar *bar = data;
  read_settings(bar);
  check(bar);
  if (bar->box)
    gtk_widget_queue_draw(bar->box);
}

/* Waybar loads the modules one by one, so wait until the bar is on screen */
static gboolean start(gpointer data) {
  Bar *bar = data;
  GtkWidget *window = gtk_widget_get_toplevel(bar->root);
  if (!gtk_widget_get_mapped(window))
    return G_SOURCE_CONTINUE;
  bar->slow = 0;
  find(window, bar);
  if (!bar->media || !bar->open || !bar->close)
    return G_SOURCE_REMOVE;
  GtkWidget *box = bar->media;
  while (gtk_widget_get_parent(box) && !gtk_widget_is_ancestor(bar->close, box))
    box = gtk_widget_get_parent(box);
  keep(&bar->box, box);
  bar->handler = g_signal_connect(box, "draw", G_CALLBACK(draw), bar);
  if (bar->cover) {
    bar->cover_handler = g_signal_connect(bar->cover, "draw", G_CALLBACK(draw_cover), bar);
  }
  gtk_container_foreach(GTK_CONTAINER(box), feel, bar);
  bar->slow = g_timeout_add(200, check, bar);
  return G_SOURCE_REMOVE;
}

void *wbcffi_init(const wbcffi_init_info *info, G_GNUC_UNUSED const wbcffi_config_entry *config, G_GNUC_UNUSED size_t n) {
  Bar *bar = g_new0(Bar, 1);
  bar->root = GTK_WIDGET(info->get_root_widget(info->obj));
  read_settings(bar);
  char *path = g_build_filename(g_get_home_dir(), ".local/state/bar-song", NULL);
  GFile *file = g_file_new_for_path(path);
  bar->watch = g_file_monitor_file(file, G_FILE_MONITOR_NONE, NULL, NULL);
  if (bar->watch)
    g_signal_connect(bar->watch, "changed", G_CALLBACK(changed), bar);
  g_object_unref(file);
  g_free(path);
  bar->slow = g_timeout_add(50, start, bar);
  return bar;
}

void wbcffi_deinit(void *data) {
  Bar *bar = data;
  count_listener(bar, FALSE);
  if (bar->slow)
    g_source_remove(bar->slow);
  if (bar->box) {
    if (bar->tick)
      gtk_widget_remove_tick_callback(bar->box, bar->tick);
    g_signal_handler_disconnect(bar->box, bar->handler);
    gtk_container_foreach(GTK_CONTAINER(bar->box), unfeel, bar);
  }
  if (bar->cover && bar->cover_handler)
    g_signal_handler_disconnect(bar->cover, bar->cover_handler);
  GtkWidget **all[] = {&bar->box, &bar->open, &bar->close, &bar->media, &bar->volume, &bar->cover};
  for (size_t i = 0; i < G_N_ELEMENTS(all); i++)
    keep(all[i], NULL);
  g_clear_pointer(&bar->current, cairo_surface_destroy);
  g_clear_pointer(&bar->old, cairo_surface_destroy);
  g_clear_object(&bar->watch);
  g_free(bar);
}
