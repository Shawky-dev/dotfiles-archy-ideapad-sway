/* Three things rofi can't do by itself. Built and loaded by rofi.sh.
 *
 * 1. Icons and pictures are ready when the window opens. Rofi loads them in background
 *    threads and redraws about 90 ms later, which looks like a flash. This waits for
 *    each one to load (100 ms at most) before going on.
 * 2. Motion: the menu opens and closes, the selected row's colour glides to the next row,
 *    and the window resizes smoothly while typing. The numbers come from
 *    ~/.local/state/rofi-animation, which scripts/animations.py writes.
 *    $ROFI_ANIMATE limits it to the parts it names: "open", "close", "move" (0: none).
 * 3. Pins in the app launcher: Alt+P (rofi's custom key 1, set in scripts/launcher.sh) moves
 *    the highlighted app to the top or back. The names are saved in ~/.config/rofi/pins.
 */
#define _GNU_SOURCE
#include <cairo.h>
#include <dlfcn.h>
#include <glib.h>
#include <math.h>
#include <rofi/mode-private.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wayland-client.h>

#define REAL(name) \
  static __typeof__(&name) real; \
  if (!real) \
  real = (__typeof__(&name))dlsym(RTLD_NEXT, #name)

/* A function inside rofi itself */
#define ROFI(ret, name, ...) \
  static ret (*name)(__VA_ARGS__); \
  if (!name) \
  name = (ret(*)(__VA_ARGS__))dlsym(RTLD_DEFAULT, #name)

/* ---- Wait for images ---- */

static GFunc work;
static GMutex lock;
static GCond finished;
static guint64 pushed, done;

static void run(gpointer data, gpointer user_data) {
  work(data, user_data);
  g_mutex_lock(&lock);
  done++;
  g_cond_broadcast(&finished);
  g_mutex_unlock(&lock);
}

GThreadPool *g_thread_pool_new_full(GFunc func, gpointer user_data, GDestroyNotify free_item, gint max,
                                    gboolean exclusive, GError **error) {
  REAL(g_thread_pool_new_full);
  if (work) /* only rofi's own (first) pool */
    return real(func, user_data, free_item, max, exclusive, error);
  work = func;
  return real(run, user_data, free_item, max, exclusive, error);
}

gboolean g_thread_pool_push(GThreadPool *pool, gpointer data, GError **error) {
  REAL(g_thread_pool_push);
  if (pool->func != run)
    return real(pool, data, error);
  gint64 until = g_get_monotonic_time() + 100 * G_TIME_SPAN_MILLISECOND;
  g_mutex_lock(&lock);
  guint64 ticket = ++pushed;
  g_mutex_unlock(&lock);
  gboolean ok = real(pool, data, error);
  g_mutex_lock(&lock);
  while (done < ticket && g_cond_wait_until(&finished, &lock, until))
    ;
  g_mutex_unlock(&lock);
  return ok;
}

/* ---- Style ---- */

static struct {
  double scale;              /* size the menu opens from (1: full size) */
  double rise;               /* px it comes up from */
  double blur;               /* 0 to 1: how blurred it starts */
  double open, open_bounce;  /* spring, seconds (0: opens at once) */
  double fade;               /* ms */
  double move, move_bounce;  /* spring for the selected row, seconds (0: jumps) */
  double close;              /* ms (0: closes at once) */
} style = {0.97, 0, 0, 0.16, 0, 90, 0.14, 0, 70}; /* Crisp */

static void set_style(const char *text) {
  __typeof__(style) s;
  if (text && sscanf(text, "%*s %lf %lf %lf %lf %lf %lf %lf %lf %lf", &s.scale, &s.rise, &s.blur, &s.open,
                     &s.open_bounce, &s.fade, &s.move, &s.move_bounce, &s.close) == 9)
    style = s;
  const char *parts = g_getenv("ROFI_ANIMATE");
  if (parts) {
    style.open *= strstr(parts, "open") != NULL;
    style.close *= strstr(parts, "close") != NULL;
    style.move *= strstr(parts, "move") != NULL;
  }
}

/* A spring as Apple describes them: how long it feels, and how much it bounces (0 to 1).
 * It keeps its speed when the target changes halfway, so quick key presses flow together. */
typedef struct {
  double at, speed;
} Spring;

static gboolean spring(Spring *s, double target, double seconds, double bounce, double dt) {
  if (seconds > 0) {
    double w = 2 * G_PI / seconds, damping = 2 * w * (1 - bounce);
    for (double step = 0.001; dt > 0; dt -= step) {
      s->speed += (w * w * (target - s->at) - damping * s->speed) * MIN(step, dt);
      s->at += s->speed * MIN(step, dt);
    }
  }
  return seconds > 0;
}

static gboolean settle(Spring *s, double target, double near) {
  if (fabs(s->at - target) > near || fabs(s->speed) > near * 40)
    return FALSE;
  s->at = target;
  s->speed = 0;
  return TRUE;
}

/* ---- Drawing the menu as one picture ---- */

typedef struct {
  double x, y, w, h;
} Rect;

static gboolean busy; /* our own cairo calls, not rofi's */
static cairo_surface_t *content; /* the menu as last drawn */
static Rect content_at;          /* where it was drawn */
static double screen_w, screen_h, screen_scale;

static cairo_surface_t *new_surface(double w, double h) {
  cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, ceil(w * screen_scale), ceil(h * screen_scale));
  cairo_surface_set_device_scale(s, screen_scale, screen_scale);
  return s;
}

static void copy(cairo_t *cr, cairo_surface_t *from, double dx, double dy, double x, double y, double w, double h) {
  cairo_save(cr);
  cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
  cairo_rectangle(cr, x, y, w, h);
  cairo_clip(cr);
  cairo_set_source_surface(cr, from, dx, dy);
  cairo_paint(cr);
  cairo_restore(cr);
}

/* The menu at another height: cut or stretched just above its bottom edge */
static cairo_surface_t *at_height(double height) {
  const double edge = 9;
  double w = content_at.w, h = content_at.h, body = MIN(h, height) - edge;
  cairo_surface_t *panel = new_surface(w, height);
  cairo_t *cr = cairo_create(panel);
  copy(cr, content, 0, 0, 0, 0, w, body);
  for (double y = body; y < height - edge; y++)
    copy(cr, content, 0, y - (h - edge - 1), 0, y, w, 1);
  copy(cr, content, 0, height - h, 0, height - edge, w, edge);
  cairo_destroy(cr);
  return panel;
}

static cairo_surface_t *blurred(cairo_surface_t *panel, double w, double h) {
  const double k = 6;
  cairo_surface_t *small = new_surface(w / k, h / k);
  cairo_t *cr = cairo_create(small);
  cairo_scale(cr, 1 / k, 1 / k);
  cairo_set_source_surface(cr, panel, 0, 0);
  cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
  cairo_paint(cr);
  cairo_destroy(cr);
  return small;
}

/* shown: 0 is where opening starts, 1 is the menu in place */
static void draw_menu(cairo_t *cr, double y, double height, double shown, double alpha, double blur) {
  Rect r = content_at;
  double scale = 1 - (1 - style.scale) * (1 - shown), left = r.x, right = screen_w - r.x - r.w;
  double above = y, below = screen_h - y - height;
  /* Grow out of the nearest corner or edge; the middle if it's centred */
  double fx = fabs(left - right) < 40 ? 0.5 : left < right ? 0 : 1;
  double fy = fabs(above - below) < 40 ? 0.5 : above < below ? 0 : 1;
  cairo_surface_t *panel = at_height(height);

  cairo_save(cr);
  cairo_identity_matrix(cr);
  cairo_translate(cr, r.x + r.w * fx, y + height * fy + style.rise * (1 - shown));
  cairo_scale(cr, scale, scale);
  cairo_translate(cr, -r.w * fx, -height * fy);
  cairo_set_source_surface(cr, panel, 0, 0);
  cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
  cairo_paint_with_alpha(cr, alpha * (1 - blur));
  if (blur > 0) {
    cairo_surface_t *soft = blurred(panel, r.w, height);
    cairo_scale(cr, 6, 6);
    cairo_set_operator(cr, CAIRO_OPERATOR_ADD);
    cairo_set_source_surface(cr, soft, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
    cairo_paint_with_alpha(cr, alpha * blur);
    cairo_surface_destroy(soft);
  }
  cairo_restore(cr);
  cairo_surface_destroy(panel);
}

static double ease_out(double t) {
  t = CLAMP(t, 0, 1);
  return 1 - (1 - t) * (1 - t);
}

/* ---- Frame by frame ----
 * Rofi draws a frame as: create, clear everything, move to the menu's corner, draw, destroy.
 * It runs only while something moves, once per screen refresh. */

static cairo_t *fresh, *cleared, *frame;
static gint64 last_frame;
static double dt; /* seconds since the last frame */
static gboolean moving, no_repaint;

static enum { OPENING, STILL, CLOSING } phase = OPENING;
static double phase_time;
static Spring shown, top, height;
static gboolean placed; /* top and height are known */

static Rect menu, list, row;
static gboolean menu_seen, list_seen, row_seen, row_known;
static Spring row_x, row_y; /* the gliding colour, from the list's corner */
static cairo_path_t *row_path;
static double row_color[4];

static char *preview_file, *preview_text;
static gint64 replay_at;

static void redraw(void) {
  ROFI(void, rofi_view_queue_redraw, void);
  if (rofi_view_queue_redraw)
    rofi_view_queue_redraw();
}

/* Ask for another frame. If the screen will still tell rofi about its next refresh, wait
 * for that; if it already has, draw now. */
static struct wl_proxy *surface;
static gboolean drawn, refreshed;

static gboolean ask_frame(G_GNUC_UNUSED gpointer data) {
  no_repaint = !refreshed;
  redraw();
  no_repaint = FALSE;
  return G_SOURCE_REMOVE;
}

guint g_idle_add_full(gint priority, GSourceFunc function, gpointer data, GDestroyNotify notify) {
  REAL(g_idle_add_full);
  return no_repaint ? 0 : real(priority, function, data, notify);
}

/* In case the screen never asks for it */
static gboolean unstick(G_GNUC_UNUSED gpointer data) {
  if (moving && g_get_monotonic_time() - last_frame > 50 * G_TIME_SPAN_MILLISECOND)
    redraw();
  return G_SOURCE_CONTINUE;
}

/* While choosing a style, animations.py writes the highlighted one to a file. Use it at
 * once for the gliding row, and replay closing and opening once the scrolling stops. */
static gboolean check_preview(G_GNUC_UNUSED gpointer data) {
  char *text = NULL;
  gint64 now = g_get_monotonic_time();
  if (g_file_get_contents(preview_file, &text, NULL, NULL) && *text && g_strcmp0(text, preview_text)) {
    g_free(preview_text);
    preview_text = g_strdup(text);
    set_style(text);
    replay_at = now + 350 * G_TIME_SPAN_MILLISECOND;
    phase = STILL;
    redraw();
  } else if (replay_at && now >= replay_at) {
    replay_at = 0;
    phase = CLOSING;
    phase_time = 0;
    redraw();
  }
  g_free(text);
  return G_SOURCE_CONTINUE;
}

/* ---- Pins ---- */

/* Rofi's own app list (drun) with its rows in another order: the pinned apps first */
static Mode *apps, drun; /* rofi's list, and its functions as they were */
static GPtrArray *pins;  /* names, in order */
static unsigned int *rows, row_count, pinned_count; /* row on screen -> drun's own row */

static char *pins_path(void) {
  return g_build_filename(g_get_home_dir(), ".config/rofi/pins", NULL);
}

static int find_pin(const char *name) {
  for (guint i = 0; name && i < pins->len; i++)
    if (!strcmp(pins->pdata[i], name))
      return i;
  return -1;
}

static void read_pins(void) {
  char *path = pins_path(), *text = NULL;
  pins = g_ptr_array_new_with_free_func(g_free);
  if (g_file_get_contents(path, &text, NULL, NULL)) {
    char **lines = g_strsplit(text, "\n", -1);
    for (char **line = lines; *line; line++)
      if (*g_strstrip(*line) && find_pin(*line) < 0)
        g_ptr_array_add(pins, g_strdup(*line));
    g_strfreev(lines);
  }
  g_free(text);
  g_free(path);
}

static void save_pins(void) {
  GString *text = g_string_new(NULL);
  for (guint i = 0; i < pins->len; i++)
    g_string_append_printf(text, "%s\n", (char *)pins->pdata[i]);
  char *path = pins_path();
  g_file_set_contents(path, text->str, text->len, NULL);
  g_free(path);
  g_string_free(text, TRUE);
}

static void order_rows(const Mode *mode) {
  g_clear_pointer(&rows, g_free);
  row_count = pinned_count = 0;
  int state = 0;
  drun._get_display_value(mode, 0, &state, NULL, FALSE);
  if (!state) /* drun is asking for a file to open (Ctrl+L), these are not apps */
    return;
  unsigned int count = drun._get_num_entries(mode), n = 0;
  int *pin = g_new(int, count);
  rows = g_new(unsigned int, count);
  for (unsigned int i = 0; i < count; i++) {
    char *name = drun._get_completion(mode, i);
    pin[i] = find_pin(name);
    g_free(name);
  }
  for (int p = 0; p < (int)pins->len; p++)
    for (unsigned int i = 0; i < count; i++)
      if (pin[i] == p)
        rows[n++] = i;
  pinned_count = n;
  for (unsigned int i = 0; i < count; i++)
    if (pin[i] < 0)
      rows[n++] = i;
  row_count = count;
  g_free(pin);
}

static unsigned int drun_row(unsigned int line) {
  return line < row_count ? rows[line] : line;
}

/* Keep the same app highlighted once rofi has redone the list */
static gboolean follow(gpointer line) {
  ROFI(void *, rofi_view_get_active, void);
  ROFI(void, rofi_view_set_selected_line, void *, unsigned int);
  void *view = rofi_view_get_active ? rofi_view_get_active() : NULL;
  if (view && rofi_view_set_selected_line) {
    rofi_view_set_selected_line(view, GPOINTER_TO_UINT(line));
    redraw();
  }
  return G_SOURCE_REMOVE;
}

static int apps_init(Mode *mode) {
  int ok = drun._init(mode);
  if (!pins)
    read_pins();
  order_rows(mode);
  return ok;
}

static ModeMode apps_result(Mode *mode, int action, char **input, unsigned int line) {
  if ((action & MENU_CUSTOM_COMMAND) && !(action & MENU_LOWER_MASK)) {
    if (line >= row_count)
      return RELOAD_DIALOG;
    unsigned int app = rows[line];
    char *name = drun._get_completion(mode, app);
    int pin = find_pin(name);
    if (pin >= 0)
      g_ptr_array_remove_index(pins, pin);
    else
      g_ptr_array_add(pins, g_strdup(name));
    g_free(name);
    save_pins();
    order_rows(mode);
    for (unsigned int i = 0; i < row_count; i++)
      if (rows[i] == app)
        g_idle_add_full(G_PRIORITY_HIGH, follow, GUINT_TO_POINTER(i), NULL);
    return RELOAD_DIALOG;
  }
  ModeMode next = drun._result(mode, action, input, drun_row(line));
  if (next != MODE_EXIT)
    order_rows(mode);
  return next;
}

static int apps_match(const Mode *mode, rofi_int_matcher **words, unsigned int line) {
  return drun._token_match(mode, words, drun_row(line));
}

static char *apps_text(const Mode *mode, unsigned int line, int *state, GList **attributes, int get_text) {
  char *text = drun._get_display_value(mode, drun_row(line), state, attributes, get_text);
  if (!text || line >= pinned_count)
    return text;
  char *marked = g_strconcat(text, " <span alpha='50%'>󰐃</span>", NULL);
  g_free(text);
  return marked;
}

static cairo_surface_t *apps_icon(const Mode *mode, unsigned int line, unsigned int size) {
  return drun._get_icon(mode, drun_row(line), size);
}

static char *apps_completion(const Mode *mode, unsigned int line) {
  return drun._get_completion(mode, drun_row(line));
}

static void add_pins(void) {
  apps = dlsym(RTLD_DEFAULT, "drun_mode");
  /* Leave it alone if a newer rofi has changed the struct */
  if (!apps || !apps->name || strcmp(apps->name, "drun") || strcmp(apps->cfg_name_key, "display-drun") ||
      apps->type != MODE_TYPE_SWITCHER)
    return;
  drun = *apps;
  apps->_init = apps_init;
  apps->_result = apps_result;
  apps->_token_match = apps_match;
  apps->_get_display_value = apps_text;
  apps->_get_icon = apps_icon;
  apps->_get_completion = apps_completion;
}

__attribute__((constructor)) static void init(void) {
  add_pins();
  unsetenv("LD_PRELOAD"); /* apps started from rofi must not inherit this */
  char *path = g_build_filename(g_get_home_dir(), ".local/state/rofi-animation", NULL), *text = NULL;
  g_file_get_contents(path, &text, NULL, NULL);
  set_style(text);
  g_free(text);
  g_free(path);
  unsetenv("ROFI_ANIMATE");
  if (g_getenv("ROFI_ANIMATE_PREVIEW")) {
    preview_file = g_strdup(g_getenv("ROFI_ANIMATE_PREVIEW"));
    g_file_get_contents(preview_file, &preview_text, NULL, NULL);
  }
  unsetenv("ROFI_ANIMATE_PREVIEW");
}

cairo_t *cairo_create(cairo_surface_t *target) {
  REAL(cairo_create);
  cairo_t *cr = real(target);
  if (!busy)
    fresh = cr;
  return cr;
}

void cairo_paint(cairo_t *cr) {
  REAL(cairo_paint);
  if (!busy) {
    if (cr == fresh && cairo_get_operator(cr) == CAIRO_OPERATOR_SOURCE)
      cleared = cr;
    fresh = NULL;
  }
  real(cr);
}

void cairo_translate(cairo_t *cr, double x, double y) {
  REAL(cairo_translate);
  if (!busy) {
    if (cr == cleared) {
      static gboolean started;
      if (!started) {
        g_timeout_add(50, unstick, NULL);
        if (preview_file)
          g_timeout_add(40, check_preview, NULL);
        started = TRUE;
      }
      gint64 now = g_get_monotonic_time();
      dt = moving ? MIN((now - last_frame) / 1e6, 0.033) : 0.007;
      last_frame = now;
      frame = cr;
      menu_seen = list_seen = row_seen = FALSE;
    }
    cleared = NULL;
  }
  real(cr, x, y);
}

/* Where the current path is on the screen */
static Rect path_rect(cairo_t *cr) {
  double x1, y1, x2, y2;
  cairo_save(cr);
  cairo_identity_matrix(cr);
  cairo_fill_extents(cr, &x1, &y1, &x2, &y2);
  cairo_restore(cr);
  return (Rect){x1, y1, x2 - x1, y2 - y1};
}

/* Every background is painted with this. The themes mark two of them by their opacity:
 * the list (1/255, invisible) and the selected row (254/255). */
void cairo_fill_preserve(cairo_t *cr) {
  REAL(cairo_fill_preserve);
  double c[4];
  if (busy || cr != frame) {
    real(cr);
    return;
  }
  if (!menu_seen) { /* the first one is the whole menu */
    menu = path_rect(cr);
    menu_seen = TRUE;
  }
  if (style.move <= 0 ||
      cairo_pattern_get_rgba(cairo_get_source(cr), &c[0], &c[1], &c[2], &c[3]) != CAIRO_STATUS_SUCCESS) {
    real(cr);
  } else if (fabs(c[3] - 1 / 255.0) < 0.0005) {
    list = path_rect(cr);
    list_seen = TRUE;
    if (row_known) { /* below the rows' text, so before any row */
      spring(&row_x, row.x, style.move, style.move_bounce, dt);
      spring(&row_y, row.y, style.move, style.move_bounce, dt);
      cairo_path_t *path = cairo_copy_path(cr);
      cairo_save(cr);
      cairo_new_path(cr);
      cairo_identity_matrix(cr);
      busy = TRUE;
      cairo_translate(cr, list.x + row_x.at, list.y + row_y.at);
      busy = FALSE;
      cairo_append_path(cr, row_path);
      cairo_set_source_rgba(cr, row_color[0], row_color[1], row_color[2], row_color[3]);
      cairo_fill(cr);
      cairo_restore(cr);
      cairo_new_path(cr);
      cairo_append_path(cr, path);
      cairo_path_destroy(path);
    }
  } else if (fabs(c[3] - 254 / 255.0) < 0.0005) {
    Rect r = path_rect(cr);
    r.x -= list.x;
    r.y -= list.y;
    row_seen = TRUE;
    memcpy(row_color, c, sizeof c);
    if (row_path)
      cairo_path_destroy(row_path);
    cairo_save(cr);
    cairo_identity_matrix(cr);
    busy = TRUE;
    cairo_translate(cr, list.x + r.x, list.y + r.y);
    busy = FALSE;
    row_path = cairo_copy_path(cr);
    cairo_restore(cr);
    row = r;
    if (!row_known)
      real(cr);
    /* Far jumps (paging, wrapping around, new results) don't glide across the list */
    if (!row_known || fabs(r.y - row_y.at) > 3.5 * r.h) {
      row_x = (Spring){r.x, 0};
      row_y = (Spring){r.y, 0};
    }
    row_known = TRUE;
  } else {
    real(cr);
  }
}

static void finish_frame(cairo_t *cr) {
  cairo_surface_t *screen = cairo_get_target(cr);
  double sy;
  cairo_surface_get_device_scale(screen, &screen_scale, &sy);
  screen_w = cairo_image_surface_get_width(screen) / screen_scale;
  screen_h = cairo_image_surface_get_height(screen) / screen_scale;

  Rect r = {floor(menu.x - 1), floor(menu.y - 1), 0, 0};
  r.w = ceil(menu.x + menu.w + 1) - r.x;
  r.h = ceil(menu.y + menu.h + 1) - r.y;
  if (!content || r.w != content_at.w || r.h != content_at.h) {
    if (content)
      cairo_surface_destroy(content);
    content = new_surface(r.w, r.h);
  }
  content_at = r;
  cairo_t *into = cairo_create(content);
  copy(into, screen, -r.x, -r.y, 0, 0, r.w, r.h);
  cairo_destroy(into);

  gboolean row_done = !row_seen || (settle(&row_x, row.x, 0.3) & settle(&row_y, row.y, 0.3));
  row_known = row_seen;

  if (!placed || style.move <= 0 || !list_seen) { /* messages have no list */
    top = (Spring){r.y, 0};
    height = (Spring){r.h, 0};
    placed = TRUE;
  }
  spring(&top, r.y, 0.22, 0, dt);
  spring(&height, r.h, 0.22, 0, dt);
  gboolean size_done = settle(&top, r.y, 0.5) & settle(&height, r.h, 0.5);

  double alpha = 1, blur = 0;
  phase_time += dt;
  if (phase == OPENING) {
    spring(&shown, 1, style.open, style.open_bounce, dt);
    alpha = style.fade > 0 ? ease_out(phase_time * 1000 / style.fade) : 1;
    blur = style.blur * CLAMP(1 - shown.at, 0, 1);
    if (style.open <= 0 || (alpha >= 1 && settle(&shown, 1, 0.004)))
      phase = STILL;
  } else if (phase == CLOSING) { /* only in the preview; see below for the real one */
    double t = style.close > 0 ? ease_out(phase_time * 1000 / style.close) : 1;
    shown.at = 1 - t / 2;
    alpha = 1 - t;
    if (phase_time * 1000 > style.close + (style.close > 0 ? 130 : 0)) {
      phase = OPENING;
      phase_time = 0;
      shown = (Spring){0, 0};
      alpha = style.open <= 0;
    }
  }
  if (phase == STILL) {
    shown = (Spring){1, 0};
    alpha = 1;
    blur = 0;
  }

  if (phase != STILL || !size_done) {
    cairo_reset_clip(cr);
    cairo_identity_matrix(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
    cairo_rectangle(cr, r.x, r.y, r.w, r.h);
    cairo_fill(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    draw_menu(cr, round(top.at), MAX(round(height.at), 30), shown.at, alpha, blur);
  }
  moving = phase != STILL || !size_done || !row_done;
  if (moving)
    g_idle_add_full(G_PRIORITY_HIGH_IDLE + 5, ask_frame, NULL, NULL); /* just after rofi's own redraw */
  drawn = TRUE;
}

void cairo_destroy(cairo_t *cr) {
  REAL(cairo_destroy);
  if (!busy && cr && cr == frame) {
    if (menu_seen) {
      busy = TRUE;
      finish_frame(cr);
      busy = FALSE;
    }
    frame = NULL;
  }
  real(cr);
}

/* ---- Closing ----
 * By the time rofi removes its window the choice is made and the app started, so nothing
 * waits for this. The keyboard is given back first. */

static void close_menu(struct wl_proxy *window) {
  ROFI(void *, rofi_view_get_active, void);
  ROFI(void *, display_buffer_pool_new, int, int);
  ROFI(cairo_surface_t *, display_buffer_pool_get_next_buffer, void *);
  ROFI(void, display_surface_commit, cairo_surface_t *);
  if (!content || style.close <= 0 || !rofi_view_get_active || rofi_view_get_active() || !display_buffer_pool_new ||
      !display_buffer_pool_get_next_buffer || !display_surface_commit)
    return;
  void *pool = display_buffer_pool_new(screen_w, screen_h);
  if (!pool)
    return;
  const uint32_t set_keyboard_interactivity = 4;
  wl_proxy_marshal_flags(window, set_keyboard_interactivity, NULL, wl_proxy_get_version(window), 0, 0);

  cairo_surface_t *buffers[3] = {0};
  gint64 begin = g_get_monotonic_time();
  busy = TRUE;
  for (int i = 0;; i++) {
    double t = (g_get_monotonic_time() - begin) / 1000.0 / style.close;
    if (t >= 1)
      break;
    cairo_surface_t **buffer = &buffers[i % 3];
    if (!*buffer && !(*buffer = display_buffer_pool_get_next_buffer(pool)))
      break;
    cairo_surface_set_device_scale(*buffer, screen_scale, screen_scale);
    cairo_t *cr = cairo_create(*buffer);
    cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
    cairo_rectangle(cr, content_at.x - 40, content_at.y - 40, content_at.w + 80, content_at.h + 80);
    cairo_fill(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    draw_menu(cr, content_at.y, content_at.h, 1 - ease_out(t) / 2, 1 - ease_out(t), 0);
    cairo_destroy(cr);
    cairo_surface_flush(*buffer);
    display_surface_commit(cairo_surface_reference(*buffer));
    ROFI(int, wl_display_flush, struct wl_display *);
    wl_display_flush(wl_proxy_get_display(window));
    gint64 next = begin + (i + 1) * 6944; /* 144 Hz */
    g_usleep(MAX(next - g_get_monotonic_time(), 1000));
  }
  busy = FALSE;
}

struct wl_proxy *wl_proxy_marshal_flags(struct wl_proxy *proxy, uint32_t opcode, const struct wl_interface *interface,
                                        uint32_t version, uint32_t flags, ...) {
  static struct wl_proxy *(*send)(struct wl_proxy *, uint32_t, const struct wl_interface *, uint32_t, uint32_t,
                                  union wl_argument *);
  static const struct wl_interface *(*interface_of)(struct wl_proxy *);
  if (!send) {
    *(void **)&send = dlsym(RTLD_NEXT, "wl_proxy_marshal_array_flags");
    *(void **)&interface_of = dlsym(RTLD_NEXT, "wl_proxy_get_interface");
  }
  const struct wl_interface *type = interface_of(proxy);
  if ((flags & WL_MARSHAL_FLAG_DESTROY) && !strcmp(type->name, "zwlr_layer_surface_v1"))
    close_menu(proxy);

  if (!strcmp(type->name, "wl_surface")) {
    const uint32_t frame_request = 3, commit = 6;
    if (opcode == commit && drawn) {
      surface = proxy;
      drawn = refreshed = FALSE;
    } else if (opcode == frame_request && proxy == surface) {
      refreshed = TRUE; /* rofi asks for the next one as soon as the last has come */
    }
  }

  /* Pass the rest on as it came */
  union wl_argument args[20] = {0};
  va_list ap;
  va_start(ap, flags);
  int n = 0;
  for (const char *s = type->methods[opcode].signature; *s && n < 20; s++) {
    switch (*s) {
    case 'i': args[n++].i = va_arg(ap, int32_t); break;
    case 'u': args[n++].u = va_arg(ap, uint32_t); break;
    case 'f': args[n++].f = va_arg(ap, wl_fixed_t); break;
    case 's': args[n++].s = va_arg(ap, const char *); break;
    case 'o':
    case 'n': args[n++].o = va_arg(ap, struct wl_object *); break;
    case 'a': args[n++].a = va_arg(ap, struct wl_array *); break;
    case 'h': args[n++].h = va_arg(ap, int32_t); break;
    }
  }
  va_end(ap);
  return send(proxy, opcode, interface, version, flags, args);
}
