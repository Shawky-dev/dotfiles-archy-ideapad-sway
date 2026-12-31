/* The lock screen's looks, a gtklock module. gtklock reads and checks the password; this only
 * paints over it and knows how many letters are typed. The look is in ~/.local/state/lock-screen
 * (scripts/system/lock-designs.py), the colours and the wallpaper come from the theme, the song,
 * language and battery from `deskctl lock-info` (src/deskctl). Built by build.sh, which also makes a
 * program of it that saves a look as a picture for the menu: lock-preview LOOK FILE WIDTH HEIGHT */
#include <gtk/gtk.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* From gtklock 5.0: include/window.h. lock.sh only uses this module with that version. */
struct GtkLock;
struct Window {
  GdkMonitor *monitor;
  GtkWidget *window, *overlay, *window_box, *body_revealer, *body_grid, *input_label, *input_field, *message_revealer,
      *message_scrolled_window, *message_box, *unlock_button, *error_label, *warning_label, *info_box, *time_box,
      *clock_label, *date_label;
};
G_MODULE_EXPORT const guint module_major_version = 5, module_minor_version = 0;

/* Everything is placed on a page of 880 x 495 that is scaled to the screen */
enum { PAGE_W = 880, PAGE_H = 495, BLOCKS = 12, CELL = 2 };
enum { EVEN, LEFT, LOW }; /* where the wallpaper is dark */
typedef struct {
  const char *name;
  int shade;
  double light; /* of the wallpaper, for EVEN */
  gboolean blur;
  double bracket[4];               /* left, top, right, bottom */
  double clock[3];                 /* size, middle, baseline */
  double date[4];                  /* size, x, baseline, 0 from the left or .5 centred; size 0: at the bottom */
  double blocks[4];                /* x, top, size, 0 or .5 */
  double water, rise, wobble;      /* level, how much typing adds, how much things bend under it */
  gboolean inside;                 /* song and battery in the brackets */
} Look;
static const Look LOOKS[] = {
    {"1a", EVEN, .42, 0, {232, 94, 649, 342}, {118, 440, 219}, {19, 440, 268, .5}, {440, 294, 15, .5}, 0, 0, 0, 0},
    {"1c", LEFT, 1, 0, {44, 138, 349, 262}, {92, 197, 232}, {19, 46, 295, 0}, {46, 318, 15, 0}, 0, 0, 0, 0},
    {"1e", LEFT, 1, 0, {34, 123, 333, 323}, {88, 184, 219}, {18, 184, 260, .5}, {184, 284, 13, .5}, 0, 0, 0, 0},
    {"1f", LOW, 1, 0, {156, 327, 725, 443}, {88, 311, 415}, {19, 453, 376, 0}, {453, 393, 15, 0}, 0, 0, 0, 0},
    {"1h", EVEN, .42, 0, {214, 92, 666, 403}, {122, 440, 221}, {19, 440, 272, .5}, {440, 298, 15, .5}, 0, 0, 0, 1},
    {"4a", EVEN, .7, 0, {0}, {124, 440, 216}, {19, 440, 255, .5}, {0}, .2, 0, 0, 0},
    {"4b", EVEN, .5, 0, {0}, {190, 440, 338}, {19, 440, 110, .5}, {0}, .42, 0, 3, 0},
    {"4c", EVEN, .5, 1, {0}, {124, 440, 216}, {19, 440, 255, .5}, {0}, .1, .72, 0, 0},
    {"4e", EVEN, .72, 0, {0}, {150, 440, 418}, {0}, {0}, .25, 0, 3, 0},
    {"4f", EVEN, .45, 0, {0}, {170, 440, 285}, {19, 440, 325, .5}, {0}, .1, .72, 3, 0},
    {"5c", EVEN, .5, 0, {232, 70, 649, 318}, {118, 440, 195}, {19, 440, 244, .5}, {440, 270, 15, .5}, .2, 0, 0, 0},
    {"5d", LEFT, 1, 0, {36, 248, 392, 426}, {122, 214, 392}, {19, 214, 284, .5}, {0}, .25, 0, 3, 0},
};

typedef struct {
  double r, g, b;
} Colour;
static Colour accent, surface, muted, soft, text, bright, warning, danger, black = {.043, .059, .063};
static char *wallpaper;
static GdkPixbuf *picture, *art; /* the wallpaper, the album cover */
static const Look *look = LOOKS;
static char *song, *artist, *language, *battery;
static int typed;
static gint64 failed, touched; /* when the last wrong password and the last key were */
static GList *screens;
static struct Window *focused; /* the one gtklock types into */

typedef struct {
  double x, y, sideways, down, size;
} Drop;
typedef struct { /* one for each screen */
  struct Window *win;
  GtkWidget *area;
  int width, height, factor;
  double scale, left, top, wide, high; /* of the page: pixels in one unit, its place, the screen in units */
  cairo_surface_t *wall, *above, *under, *foot;
  double shown[BLOCKS], level, time, flow, highest;
  double *up, *speed; /* the water's surface */
  int cells;
  Drop drops[90];
  int n_drops;
  gint64 last;
  guint tick;
} Screen;

/* ---------- colours, words ---------- */

static Colour mix(Colour a, Colour b, double t) {
  return (Colour){a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t};
}

static void ink(cairo_t *cr, Colour c, double alpha) { cairo_set_source_rgba(cr, c.r, c.g, c.b, alpha); }

static char *home_file(const char *path) { return g_build_filename(g_get_home_dir(), path, NULL); }

/* PNGs without GTK's loader, which starts a sandbox for each picture and takes its time */
static GdkPixbuf *read_picture(const char *path) {
  cairo_surface_t *png = cairo_image_surface_create_from_png(path);
  GdkPixbuf *read = NULL;
  if (cairo_surface_status(png) == CAIRO_STATUS_SUCCESS)
    read = gdk_pixbuf_get_from_surface(png, 0, 0, cairo_image_surface_get_width(png), cairo_image_surface_get_height(png));
  cairo_surface_destroy(png);
  return read ? read : gdk_pixbuf_new_from_file(path, NULL);
}

static void read_theme(void) {
  struct {
    const char *name;
    Colour *to;
  } wanted[] = {{"accent", &accent}, {"surface", &surface}, {"muted", &muted},     {"soft", &soft},
                {"text", &text},     {"bright", &bright},   {"warning", &warning}, {"danger", &danger}};
  char *path = home_file(".local/state/theme/colors.sh"), *all = NULL;
  accent = (Colour){.59, .17, .12}, bright = text = (Colour){.98, .95, .78}, soft = muted = surface = (Colour){.4, .37, .33};
  warning = danger = (Colour){.98, .29, .2};
  if (g_file_get_contents(path, &all, NULL, NULL)) {
    char **lines = g_strsplit(all, "\n", -1);
    for (char **line = lines; *line; line++) {
      char *equals = strchr(*line, '='), *value;
      if (!g_str_has_prefix(*line, "theme_") || !equals || !(value = g_shell_unquote(equals + 1, NULL)))
        continue;
      *equals = 0;
      GdkRGBA c;
      for (guint i = 0; i < G_N_ELEMENTS(wanted); i++)
        if (!strcmp(*line + 6, wanted[i].name) && gdk_rgba_parse(&c, value))
          *wanted[i].to = (Colour){c.red, c.green, c.blue};
      if (!strcmp(*line + 6, "wallpaper"))
        g_free(wallpaper), wallpaper = g_strdup(value);
      g_free(value);
    }
    g_strfreev(lines);
  }
  g_free(all), g_free(path);
  if (wallpaper)
    picture = read_picture(wallpaper);
}

static void choose(const char *name) {
  for (guint i = 0; name && i < G_N_ELEMENTS(LOOKS); i++)
    if (!strcmp(name, LOOKS[i].name))
      look = &LOOKS[i];
}

/* Writes in the bar's font; at: 0 starts at x, .5 centred, 1 ends at x. Returns the width.
 * Too long for `most`: smaller, then cut off. Without `draw` it only measures. */
static double write_text(cairo_t *cr, const char *words, double size, gboolean bold, double x, double base, double at,
                         double most, Colour c, gboolean draw) {
  if (!words || !*words)
    return 0;
  PangoLayout *layout = pango_cairo_create_layout(cr);
  PangoFontDescription *font = pango_font_description_from_string("Iosevka Nerd Font");
  pango_font_description_set_weight(font, bold ? PANGO_WEIGHT_SEMIBOLD : PANGO_WEIGHT_NORMAL);
  pango_layout_set_text(layout, words, -1);
  pango_layout_set_single_paragraph_mode(layout, TRUE);
  int w;
  double width;
  for (double smallest = size * .7;; size *= .94) {
    pango_font_description_set_absolute_size(font, size * PANGO_SCALE);
    pango_layout_set_font_description(layout, font);
    pango_layout_get_size(layout, &w, NULL);
    width = (double)w / PANGO_SCALE;
    if (!most || width <= most || size < smallest)
      break;
  }
  if (most && width > most) {
    pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
    pango_layout_set_width(layout, most * PANGO_SCALE);
    width = most;
  }
  if (draw) {
    ink(cr, c, 1);
    cairo_move_to(cr, x - width * at, base - (double)pango_layout_get_baseline(layout) / PANGO_SCALE);
    pango_cairo_show_layout(cr, layout);
  }
  pango_font_description_free(font);
  g_object_unref(layout);
  return width;
}

/* What stands in the date's place: something to know about the password, or the date */
static char *message(Colour *c) {
  *c = text;
  char *said = NULL; /* by the system, such as too many wrong tries */
  gboolean checking = FALSE;
  for (GList *l = screens; l && !said; l = l->next) {
    struct Window *win = ((Screen *)l->data)->win;
    checking |= !gtk_widget_get_sensitive(win->input_field);
    GList *bars = gtk_container_get_children(GTK_CONTAINER(win->message_box));
    if (bars) {
      GtkWidget *area = gtk_info_bar_get_content_area(GTK_INFO_BAR(g_list_last(bars)->data));
      GList *labels = gtk_container_get_children(GTK_CONTAINER(area));
      if (labels && GTK_IS_LABEL(labels->data))
        said = g_strdelimit(g_strdup(gtk_label_get_text(GTK_LABEL(labels->data))), "\n", ' ');
      g_list_free(labels);
    }
    g_list_free(bars);
  }
  if (said)
    return *c = warning, said;
  if (failed && g_get_monotonic_time() - failed < 3 * G_USEC_PER_SEC)
    return *c = danger, g_strdup("Wrong password");
  if (checking)
    return g_strdup("Checking");
  if (screens && gdk_keymap_get_caps_lock_state(gdk_keymap_get_for_display(gdk_display_get_default())))
    return *c = warning, g_strdup("Caps Lock is on");
  GDateTime *now = g_date_time_new_now_local();
  char *date = g_date_time_format(now, "%A %-d %B");
  g_date_time_unref(now);
  return date;
}

/* ---------- the still parts ---------- */

static cairo_t *page(Screen *s, cairo_surface_t **to, gboolean see_through) {
  if (*to)
    cairo_surface_destroy(*to);
  *to = cairo_image_surface_create(see_through ? CAIRO_FORMAT_ARGB32 : CAIRO_FORMAT_RGB24, s->width * s->factor,
                                   s->height * s->factor);
  cairo_surface_set_device_scale(*to, s->factor, s->factor);
  cairo_t *cr = cairo_create(*to);
  cairo_scale(cr, s->scale, s->scale);
  return cr;
}

static GdkPixbuf *blurred(GdkPixbuf *from) {
  int w = MAX(8, gdk_pixbuf_get_width(from) / 8), h = MAX(8, gdk_pixbuf_get_height(from) / 8);
  GdkPixbuf *small = gdk_pixbuf_scale_simple(from, w, h, GDK_INTERP_BILINEAR);
  guchar *p = gdk_pixbuf_get_pixels(small);
  int n = gdk_pixbuf_get_n_channels(small), row = gdk_pixbuf_get_rowstride(small);
  for (int pass = 0; pass < 2; pass++)
    for (int c = 0; c < 3; c++) {
      for (int y = 0; y < h; y++)
        for (int x = 1, before = p[y * row + c]; x < w - 1; x++) {
          guchar *at = p + y * row + x * n + c;
          int now = *at;
          *at = (before + 2 * now + at[n]) / 4, before = now;
        }
      for (int x = 0; x < w; x++)
        for (int y = 1, before = p[x * n + c]; y < h - 1; y++) {
          guchar *at = p + y * row + x * n + c;
          int now = *at;
          *at = (before + 2 * now + at[row]) / 4, before = now;
        }
    }
  return small;
}

static void paint_wall(Screen *s) {
  cairo_t *cr = page(s, &s->wall, FALSE);
  ink(cr, black, 1);
  cairo_paint(cr);
  if (picture) {
    GdkPixbuf *from = look->blur ? blurred(picture) : g_object_ref(picture);
    double w = gdk_pixbuf_get_width(from), h = gdk_pixbuf_get_height(from), zoom = MAX(s->wide / w, s->high / h);
    cairo_save(cr);
    cairo_translate(cr, (s->wide - w * zoom) / 2, (s->high - h * zoom) / 2);
    cairo_scale(cr, zoom, zoom);
    gdk_cairo_set_source_pixbuf(cr, from, 0, 0);
    cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
    cairo_paint(cr);
    cairo_restore(cr);
    g_object_unref(from);
  }
  if (look->shade == EVEN) {
    cairo_set_source_rgba(cr, 0, 0, 0, 1 - look->light);
  } else {
    cairo_pattern_t *dark = look->shade == LEFT ? cairo_pattern_create_linear(s->left, 0, s->left + PAGE_W, 0)
                                                : cairo_pattern_create_linear(0, s->top + PAGE_H, 0, s->top);
    cairo_pattern_add_color_stop_rgba(dark, look->shade == LEFT ? .2 : .22, black.r, black.g, black.b, .92);
    cairo_pattern_add_color_stop_rgba(dark, .62, black.r, black.g, black.b, 0);
    cairo_set_source(cr, dark);
    cairo_pattern_destroy(dark);
  }
  cairo_paint(cr);
  cairo_destroy(cr);
}

static void paint_words(Screen *s, cairo_surface_t **to, gboolean under) {
  cairo_t *cr = page(s, to, TRUE);
  cairo_translate(cr, s->left, s->top);
  const double *b = look->bracket;
  if (b[2]) {
    ink(cr, under ? mix(accent, bright, .5) : failed ? danger : accent, 1);
    cairo_set_line_width(cr, 7);
    for (int side = 0; side < 2; side++) {
      double x = side ? b[2] - 3.5 : b[0] + 3.5, in = side ? b[2] - 30 : b[0] + 30;
      cairo_move_to(cr, in, b[1] + 3.5);
      cairo_line_to(cr, x, b[1] + 3.5);
      cairo_line_to(cr, x, b[3] - 3.5);
      cairo_line_to(cr, in, b[3] - 3.5);
      cairo_stroke(cr);
    }
  }
  GDateTime *now = g_date_time_new_now_local();
  char *time = g_date_time_format(now, "%I:%M");
  write_text(cr, time, look->clock[0], TRUE, look->clock[1], look->clock[2], .5, 0, bright, TRUE);
  g_free(time);
  g_date_time_unref(now);
  if (look->date[0]) {
    Colour c;
    char *words = message(&c);
    const double *d = look->date;
    double most = !b[2] ? 600 : d[3] ? b[2] - b[0] - 60 : b[2] - d[1] - (look->shade == LOW ? 40 : 0);
    write_text(cr, words, d[0], FALSE, d[1], d[2], d[3], most, c, TRUE);
    g_free(words);
  }
  cairo_destroy(cr);
}

/* The cover, the song and who it is by; returns where it ends */
static double paint_song(cairo_t *cr, double x, double base, double size, double most) {
  double side = size * 1.25;
  if (art) {
    double w = gdk_pixbuf_get_width(art), h = gdk_pixbuf_get_height(art), zoom = side / MIN(w, h);
    cairo_save(cr);
    cairo_rectangle(cr, x, base - side * .82, side, side);
    cairo_clip(cr);
    cairo_translate(cr, x + (side - w * zoom) / 2, base - side * .82 + (side - h * zoom) / 2);
    cairo_scale(cr, zoom, zoom);
    gdk_cairo_set_source_pixbuf(cr, art, 0, 0);
    cairo_paint(cr);
    cairo_restore(cr);
    x += side + size * .6;
  }
  x += write_text(cr, song, size, FALSE, x, base, 0, most * .6, text, TRUE);
  if (artist && *artist) {
    x += write_text(cr, " · ", size, FALSE, x, base, 0, 0, soft, TRUE);
    x += write_text(cr, artist, size, FALSE, x, base, 0, most * .3, soft, TRUE);
  }
  return x;
}

static void paint_foot(Screen *s) {
  cairo_t *cr = page(s, &s->foot, TRUE);
  gboolean playing = song && *song;
  if (look->inside) {
    const double *b = look->bracket, size = 14;
    cairo_translate(cr, s->left, s->top);
    if (playing || (battery && *battery)) {
      ink(cr, muted, 1);
      cairo_rectangle(cr, b[0] + 58, 342, b[2] - b[0] - 116, 1);
      cairo_fill(cr);
    }
    if (playing)
      paint_song(cr, b[0] + 58, 371, size, 250);
    write_text(cr, battery, size, FALSE, playing ? b[2] - 58 : 440, 371, playing ? 1 : .5, 0, soft, TRUE);
  } else {
    double size = 11, base = s->high - 14, edge = 16;
    if (playing) {
      double x = edge + write_text(cr, "[ ", size, FALSE, edge, base, 0, 0, text, TRUE);
      x = paint_song(cr, x, base, size, 300);
      write_text(cr, " ]", size, FALSE, x, base, 0, 0, text, TRUE);
    }
    if ((language && *language) || (battery && *battery)) {
      char *words = g_strdup_printf("[ %s%s%s ]", language ? language : "", language && battery ? "  " : "", battery ? battery : "");
      write_text(cr, words, size, FALSE, s->wide - edge, base, 1, 0, text, TRUE);
      g_free(words);
    }
    if (!look->date[0]) {
      Colour c;
      char *words = message(&c);
      write_text(cr, words, 14, FALSE, s->wide / 2, base, .5, 300, c, TRUE);
      g_free(words);
    }
  }
  cairo_destroy(cr);
}

static void repaint(Screen *s) {
  if (!s->width)
    return;
  paint_words(s, &s->above, FALSE);
  if (look->water)
    paint_words(s, &s->under, TRUE);
  paint_foot(s);
  if (s->area)
    gtk_widget_queue_draw(s->area);
}

G_GNUC_UNUSED static void repaint_all(void) { g_list_foreach(screens, (GFunc)(void (*)(void))repaint, NULL); }

static void resize(Screen *s, int width, int height, int factor) {
  if (s->width == width && s->height == height && s->factor == factor)
    return;
  s->width = width, s->height = height, s->factor = factor;
  s->scale = MIN((double)width / PAGE_W, (double)height / PAGE_H);
  s->wide = width / s->scale, s->high = height / s->scale;
  s->left = look->shade == LEFT ? 0 : (s->wide - PAGE_W) / 2, s->top = (s->high - PAGE_H) / 2;
  s->cells = ceil(s->wide / CELL) + 2;
  s->up = g_renew(double, s->up, s->cells), s->speed = g_renew(double, s->speed, s->cells);
  memset(s->up, 0, s->cells * sizeof(double)), memset(s->speed, 0, s->cells * sizeof(double));
  paint_wall(s);
  repaint(s);
}

/* ---------- water ---------- */

static double wanted_level(void) { return look->water + look->rise * MIN(1, typed / (double)BLOCKS); }

static double surface_at(const Screen *s, double x) {
  int i = CLAMP((int)round(x / CELL), 0, s->cells - 1);
  return s->top + PAGE_H * (1 - s->level) + s->up[i] + 2.6 * sin(x / 70 + s->time * 1.1) + 1.6 * sin(x / 31 - s->time * 1.7);
}

static void splash(Screen *s, double where, double power) {
  double x = s->wide * where;
  for (int i = 0; i < s->cells; i++) {
    double far = (i * CELL - x) / 20;
    s->speed[i] -= power * exp(-far * far);
  }
  for (int i = 0; i < 9 && s->n_drops < (int)G_N_ELEMENTS(s->drops); i++)
    s->drops[s->n_drops++] = (Drop){x + g_random_double_range(-8, 8), surface_at(s, x) - 2, g_random_double_range(-75, 75),
                                    -g_random_double_range(120, 310), g_random_double_range(1, 3.2)};
}

static gboolean move_water(Screen *s, double dt) { /* FALSE once it is still */
  double wanted = wanted_level(), most = 0;
  gboolean awake = g_get_monotonic_time() - touched < 20 * G_USEC_PER_SEC;
  s->flow = CLAMP(s->flow + (awake ? dt / .4 : -dt / 3), 0, 1); /* the waves slow down and stop after a while */
  s->time += dt * s->flow;
  s->level += (wanted - s->level) * MIN(1, dt * 7);
  double step = dt / 4;
  for (int k = 0; k < 4; k++) {
    double before = s->up[0];
    for (int i = 0; i < s->cells; i++) {
      double here = s->up[i], after = s->up[MIN(s->cells - 1, i + 1)];
      s->speed[i] = (s->speed[i] + (6800 * (before + after - 2 * here) - 22 * here) * step) * (1 - 1.7 * step);
      before = here;
    }
    for (int i = 0; i < s->cells; i++)
      s->up[i] += s->speed[i] * step;
  }
  for (int i = 0; i < s->cells; i++)
    most = MAX(most, fabs(s->up[i]) + fabs(s->speed[i]) / 40);
  int kept = 0;
  for (int i = 0; i < s->n_drops; i++) {
    Drop d = s->drops[i];
    d.down += 620 * dt, d.x += d.sideways * dt, d.y += d.down * dt;
    if (d.down < 0 || d.y < surface_at(s, d.x))
      s->drops[kept++] = d;
  }
  s->n_drops = kept;
  return s->flow > 0 || most > .05 || kept || fabs(wanted - s->level) > .0005;
}

G_GNUC_UNUSED static double highest(const Screen *s) { /* the top of what moves */
  double y = s->high;
  for (int i = 0; i < s->cells; i++)
    y = MIN(y, surface_at(s, i * CELL));
  for (int i = 0; i < s->n_drops; i++)
    y = MIN(y, s->drops[i].y - s->drops[i].size);
  return y - 2;
}

static void trace_surface(Screen *s, cairo_t *cr) {
  cairo_new_path(cr);
  for (int i = 0; i < s->cells; i++)
    cairo_line_to(cr, i * CELL, surface_at(s, i * CELL));
}

/* A layer in its own pixels; the page's scale is on the context */
static void lay(Screen *s, cairo_t *cr, cairo_surface_t *layer, double sideways) {
  cairo_save(cr);
  cairo_scale(cr, 1 / s->scale, 1 / s->scale);
  cairo_set_source_surface(cr, layer, sideways * s->scale, 0);
  cairo_paint(cr);
  cairo_restore(cr);
}

static void paint_water(Screen *s, cairo_t *cr) {
  double base = s->top + PAGE_H * (1 - s->level), push = 0;
  for (int i = 0; i < s->cells; i++)
    push += fabs(s->speed[i]);
  double bend = look->wobble ? look->wobble + MIN(7, push / s->cells / 9) : 0;
  cairo_save(cr);
  trace_surface(s, cr);
  cairo_line_to(cr, s->cells * CELL, s->high + 1);
  cairo_line_to(cr, -1, s->high + 1);
  cairo_close_path(cr);
  cairo_clip(cr);
  lay(s, cr, s->wall, 0);
  if (!bend) {
    lay(s, cr, s->under, 0);
  } else { /* thin strips, each a little to the side */
    double from = s->high, to = 0, side = look->clock[0] * 1.35;
    from = MIN(look->clock[2] - look->clock[0], look->date[0] ? look->date[2] - 22 : from);
    to = MAX(look->clock[2] + 6, look->date[0] ? look->date[2] + 10 : to);
    if (look->bracket[2])
      from = MIN(from, look->bracket[1]), to = MAX(to, look->bracket[3] + 1), side = MAX(side, (look->bracket[2] - look->bracket[0]) / 2 + 12);
    from = MAX(from + s->top, base - 40), to += s->top;
    for (double y = floor(from); y < to; y++) {
      cairo_save(cr);
      cairo_rectangle(cr, s->left + look->clock[1] - side, y, side * 2, 1);
      cairo_set_antialias(cr, CAIRO_ANTIALIAS_NONE);
      cairo_clip(cr);
      lay(s, cr, s->under, bend * sin(y / 9 + s->time * 2.4));
      cairo_restore(cr);
    }
  }
  Colour deep = mix((Colour){0, 0, 0}, accent, .4);
  cairo_pattern_t *red = cairo_pattern_create_linear(0, base, 0, s->high);
  cairo_pattern_add_color_stop_rgba(red, 0, accent.r, accent.g, accent.b, .69);
  cairo_pattern_add_color_stop_rgba(red, 1, deep.r, deep.g, deep.b, .92);
  cairo_set_source(cr, red);
  cairo_pattern_destroy(red);
  cairo_paint(cr);
  cairo_restore(cr);
  trace_surface(s, cr);
  ink(cr, bright, .53);
  cairo_set_line_width(cr, 1);
  cairo_stroke(cr);
  ink(cr, mix(accent, bright, .3), 1);
  for (int i = 0; i < s->n_drops; i++) {
    cairo_arc(cr, s->drops[i].x, s->drops[i].y, s->drops[i].size, 0, 2 * G_PI);
    cairo_fill(cr);
  }
}

/* ---------- the password's blocks ---------- */

static double block_wanted(int i) { return i < typed; }

static gboolean move_blocks(Screen *s, double dt) {
  gboolean moving = FALSE;
  for (int i = 0; i < BLOCKS; i++) {
    double off = block_wanted(i) - s->shown[i];
    s->shown[i] = fabs(off) < .01 ? block_wanted(i) : s->shown[i] + off * MIN(1, dt * 22);
    moving |= s->shown[i] != block_wanted(i);
  }
  return moving;
}

static double block_left(void) {
  const double *b = look->blocks;
  return b[0] - b[3] * (BLOCKS * b[2] + (BLOCKS - 1) * 4);
}

static void paint_blocks(Screen *s, cairo_t *cr) {
  double size = look->blocks[2];
  for (int i = 0; i < BLOCKS; i++) {
    ink(cr, mix(surface, accent, s->shown[i]), .85 + .15 * s->shown[i]);
    cairo_rectangle(cr, s->left + block_left() + i * (size + 4), s->top + look->blocks[1], size, size);
    cairo_fill(cr);
  }
}

static void paint(Screen *s, cairo_t *cr) {
  cairo_save(cr);
  cairo_scale(cr, s->scale, s->scale);
  lay(s, cr, s->wall, 0);
  lay(s, cr, s->above, 0);
  if (look->water)
    paint_water(s, cr);
  if (look->blocks[2])
    paint_blocks(s, cr);
  lay(s, cr, s->foot, 0);
  cairo_restore(cr);
}

#ifdef PREVIEW
int main(int argc, char **argv) {
  if (argc < 5)
    return 1;
  read_theme();
  choose(argv[1]);
  song = "Still Loving You", artist = "Scorpions", language = "en", battery = "󰁾 57%", typed = 6;
  Screen s = {0};
  s.level = wanted_level();
  resize(&s, atoi(argv[3]), atoi(argv[4]), 1);
  touched = g_get_monotonic_time();
  g_random_set_seed(4);
  if (look->water) {
    s.time = 2;
    splash(&s, .62, 260);
    for (int i = 0; i < 9; i++)
      move_water(&s, .02);
  }
  move_blocks(&s, 1);
  cairo_surface_t *out = cairo_image_surface_create(CAIRO_FORMAT_RGB24, s.width, s.height);
  cairo_t *cr = cairo_create(out);
  paint(&s, cr);
  return cairo_surface_write_to_png(out, argv[2]) != CAIRO_STATUS_SUCCESS;
}
#else

/* ---------- in gtklock ---------- */

static gboolean on_tick(GtkWidget *area, GdkFrameClock *clock, gpointer data) {
  Screen *s = data;
  gint64 now = gdk_frame_clock_get_frame_time(clock);
  if (s->last && now - s->last < 14000) /* 60 times a second is enough, also on a faster screen */
    return G_SOURCE_CONTINUE;
  double dt = s->last ? MIN((now - s->last) / 1e6, .033) : .016;
  s->last = now;
  gboolean moving = !s->cells; /* not on screen yet */
  if (look->blocks[2]) {
    moving |= move_blocks(s, dt);
    gtk_widget_queue_draw_area(area, (s->left + block_left()) * s->scale - 1, (s->top + look->blocks[1]) * s->scale - 1,
                               BLOCKS * (look->blocks[2] + 4) * s->scale + 2, look->blocks[2] * s->scale + 2);
  }
  if (look->water && s->cells) {
    moving |= move_water(s, dt);
    double top = highest(s);
    int y = MAX(0, MIN(top, s->highest) * s->scale);
    s->highest = top;
    gtk_widget_queue_draw_area(area, 0, y, s->width, s->height - y);
  }
  if (!moving)
    s->tick = 0, s->last = 0;
  return moving;
}

static void wake(void) {
  for (GList *l = screens; l; l = l->next) {
    Screen *s = l->data;
    if (!s->tick)
      s->tick = gtk_widget_add_tick_callback(s->area, on_tick, s, NULL);
  }
}

static void on_typed(void) {
  int before = typed;
  typed = 0;
  for (GList *l = screens; l; l = l->next) /* while the focus moves to another screen, two have it */
    typed = MAX(typed, gtk_entry_get_text_length(GTK_ENTRY(((Screen *)l->data)->win->input_field)));
  touched = g_get_monotonic_time();
  if (typed > before && look->water) {
    double where = g_random_double_range(.18, .82);
    for (GList *l = screens; l; l = l->next)
      if (((Screen *)l->data)->cells)
        splash(l->data, where, 260);
  }
  if (typed && failed)
    failed = 0, repaint_all();
  wake();
}

static gboolean forget_failure(G_GNUC_UNUSED gpointer data) {
  if (failed && g_get_monotonic_time() - failed >= 3 * G_USEC_PER_SEC)
    failed = 0, repaint_all();
  return G_SOURCE_REMOVE;
}

static void on_error_label(GtkLabel *label) {
  if (*gtk_label_get_text(label)) {
    failed = g_get_monotonic_time();
    g_timeout_add(3050, forget_failure, NULL);
  }
  repaint_all();
}

static gboolean each_second(G_GNUC_UNUSED gpointer data) {
  static int shown = -1;
  GDateTime *now = g_date_time_new_now_local();
  int minute = g_date_time_get_minute(now);
  g_date_time_unref(now);
  if (minute != shown)
    repaint_all();
  shown = minute;
  return G_SOURCE_CONTINUE;
}

static gboolean on_draw(GtkWidget *area, cairo_t *cr, gpointer data) {
  resize(data, gtk_widget_get_allocated_width(area), gtk_widget_get_allocated_height(area), gtk_widget_get_scale_factor(area));
  paint(data, cr);
  return TRUE;
}

/* A line of deskctl lock-info: what it is about, then its values, with tabs in between */
static gboolean on_info(GIOChannel *from, G_GNUC_UNUSED GIOCondition why, G_GNUC_UNUSED gpointer data) {
  char *line = NULL;
  gsize end;
  if (g_io_channel_read_line(from, &line, NULL, &end, NULL) != G_IO_STATUS_NORMAL)
    return G_SOURCE_REMOVE;
  line[end] = 0;
  char **v = g_strsplit(line, "\t", 4);
  int n = g_strv_length(v);
  if (n == 4 && !strcmp(v[0], "song")) {
    g_free(song), song = g_strdup(v[1]);
    g_free(artist), artist = g_strdup(v[2]);
    g_clear_object(&art);
    if (*v[3])
      art = read_picture(v[3]);
  } else if (n == 2 && !strcmp(v[0], "language"))
    g_free(language), language = g_strdup(v[1]);
  else if (n == 2 && !strcmp(v[0], "battery"))
    g_free(battery), battery = g_strdup(v[1]);
  g_strfreev(v), g_free(line);
  repaint_all();
  return G_SOURCE_CONTINUE;
}

static void forget_child(GPid pid, G_GNUC_UNUSED gint status, G_GNUC_UNUSED gpointer data) { g_spawn_close_pid(pid); }

G_MODULE_EXPORT void on_activation(G_GNUC_UNUSED struct GtkLock *lock, G_GNUC_UNUSED int id) {
  char *path = home_file(".local/state/lock-screen"), *name = NULL;
  g_file_get_contents(path, &name, NULL, NULL);
  choose(name ? g_strstrip(name) : NULL);
  choose(g_getenv("LOCK_DESIGN")); /* for trying one out */
  g_free(path), g_free(name);
  read_theme();
  touched = g_get_monotonic_time();
  g_timeout_add_seconds(1, each_second, NULL);
  char *argv[] = {home_file(".local/bin/deskctl"), "lock-info", NULL};
  int out;
  GPid pid;
  /* Without DO_NOT_REAP_CHILD GLib forks twice, and lock-info could not tell when gtklock ends */
  if (g_spawn_async_with_pipes(NULL, argv, NULL, G_SPAWN_DO_NOT_REAP_CHILD, NULL, NULL, &pid, NULL, &out, NULL, NULL)) {
    g_child_watch_add(pid, forget_child, NULL);
    GIOChannel *from = g_io_channel_unix_new(out);
    g_io_add_watch(from, G_IO_IN | G_IO_HUP, on_info, NULL);
  }
  g_free(argv[0]);
}

/* Sway keeps the keyboard on one screen while gtklock moves its password box to the one the mouse
 * is on, and then typing does nothing. So keys are passed on to the box. This is gtklock's
 * pull request 164; once a release has it, this can go. */
static gboolean on_key(GtkWidget *window, GdkEvent *event, G_GNUC_UNUSED gpointer data) {
  if (!focused || focused->window == window)
    return FALSE;
  gtk_widget_event(focused->window, event);
  return TRUE;
}

G_MODULE_EXPORT void on_focus_change(G_GNUC_UNUSED struct GtkLock *lock, struct Window *win, G_GNUC_UNUSED struct Window *old) {
  focused = win;
}

G_MODULE_EXPORT void on_window_create(G_GNUC_UNUSED struct GtkLock *lock, struct Window *win) {
  Screen *s = g_new0(Screen, 1);
  s->win = win, s->level = look->water, s->flow = 1;
  s->area = gtk_drawing_area_new();
  gtk_widget_add_events(s->area, GDK_BUTTON_PRESS_MASK); /* so clicks don't reach gtklock's own buttons below */
  g_signal_connect(s->area, "button-press-event", G_CALLBACK(gtk_true), NULL);
  g_signal_connect(s->area, "draw", G_CALLBACK(on_draw), s);
  gtk_overlay_add_overlay(GTK_OVERLAY(win->overlay), s->area);
  g_signal_connect(win->window, "key-press-event", G_CALLBACK(on_key), NULL);
  g_signal_connect(win->window, "key-release-event", G_CALLBACK(on_key), NULL);
  g_signal_connect(win->input_field, "changed", G_CALLBACK(on_typed), NULL);
  g_signal_connect_after(win->input_field, "notify::sensitive", G_CALLBACK(repaint_all), NULL);
  g_signal_connect(win->error_label, "notify::label", G_CALLBACK(on_error_label), NULL);
  g_signal_connect_after(win->message_box, "add", G_CALLBACK(repaint_all), NULL);
  if (!screens)
    g_signal_connect(gdk_keymap_get_for_display(gdk_display_get_default()), "state-changed", G_CALLBACK(repaint_all), NULL);
  screens = g_list_append(screens, s);
  wake();
}

G_MODULE_EXPORT void on_window_destroy(G_GNUC_UNUSED struct GtkLock *lock, struct Window *win) {
  if (focused == win)
    focused = NULL;
  for (GList *l = screens; l; l = l->next) {
    Screen *s = l->data;
    if (s->win != win)
      continue;
    screens = g_list_delete_link(screens, l);
    if (s->tick)
      gtk_widget_remove_tick_callback(s->area, s->tick);
    g_signal_handlers_disconnect_by_data(s->area, s);
    g_signal_handlers_disconnect_by_func(win->input_field, on_typed, NULL);
    g_signal_handlers_disconnect_by_func(win->input_field, repaint_all, NULL);
    g_signal_handlers_disconnect_by_func(win->error_label, on_error_label, NULL);
    g_signal_handlers_disconnect_by_func(win->message_box, repaint_all, NULL);
    cairo_surface_t *all[] = {s->wall, s->above, s->under, s->foot};
    for (int i = 0; i < 4; i++)
      if (all[i])
        cairo_surface_destroy(all[i]);
    g_free(s->up), g_free(s->speed), g_free(s);
    return;
  }
}
#endif
