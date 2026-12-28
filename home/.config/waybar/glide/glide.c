/* Waybar plugin (cffi module): the red behind the current workspace slides to the next
 * one. It adds nothing to the layout, it draws behind the workspace buttons. The colour is
 * the theme's accent. Built by start.sh. */
#include <gtk/gtk.h>
#include <math.h>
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

typedef struct {
  double at, speed;
} Spring;

typedef struct { /* one bar; there is one per screen */
  GtkWidget *root, *spaces, *box; /* box: the middle of the bar */
  gulong handler;
  guint start, tick;
  gint64 last;
  Spring left, right, red; /* edges and opacity */
} Bar;

static gboolean spring(Spring *s, double to, double seconds, double dt, double near) {
  double w = 2 * G_PI / seconds;
  for (; dt > 0; dt -= 0.002) {
    double step = MIN(dt, 0.002);
    s->speed += (w * w * (to - s->at) - 2 * w * s->speed) * step;
    s->at += s->speed * step;
  }
  if (fabs(s->at - to) > near || fabs(s->speed) > near * 40)
    return TRUE;
  *s = (Spring){to, 0};
  return FALSE;
}

static void find_focused(GtkWidget *w, gpointer found) {
  if (gtk_style_context_has_class(gtk_widget_get_style_context(w), "focused"))
    *(GtkWidget **)found = w;
}

/* Where the red belongs, or FALSE when this screen isn't the focused one */
static gboolean target(Bar *bar, double *left, double *right) {
  GtkWidget *w = NULL;
  int x, y;
  if (bar->spaces)
    gtk_container_foreach(GTK_CONTAINER(bar->spaces), find_focused, &w);
  if (!w || !gtk_widget_get_mapped(w) || !gtk_widget_translate_coordinates(w, bar->box, 0, 0, &x, &y))
    return FALSE;
  *left = x;
  *right = x + gtk_widget_get_allocated_width(w);
  return TRUE;
}

static gboolean frame(GtkWidget *box, GdkFrameClock *clock, gpointer data) {
  Bar *bar = data;
  gint64 now = gdk_frame_clock_get_frame_time(clock);
  double dt = bar->last ? CLAMP((now - bar->last) / 1e6, 0, 0.05) : 0.016, left, right;
  gboolean on = target(bar, &left, &right), moving = FALSE;
  bar->last = now;
  if (on) { /* the front edge leads and the back edge catches up */
    gboolean rightwards = left > bar->left.at;
    moving |= spring(&bar->left, left, rightwards ? 0.34 : 0.2, dt, 0.2);
    moving |= spring(&bar->right, right, rightwards ? 0.2 : 0.34, dt, 0.2);
  }
  moving |= spring(&bar->red, on, 0.2, dt, 0.01);
  gtk_widget_queue_draw(box);
  if (!moving)
    bar->tick = 0, bar->last = 0;
  return moving;
}

static gboolean draw(GtkWidget *box, cairo_t *cr, gpointer data) {
  Bar *bar = data;
  double left = 0, right = 0;
  gboolean on = target(bar, &left, &right);
  if (on && bar->red.at < 0.05) /* coming from another screen: fade in where it belongs */
    bar->left = (Spring){left, 0}, bar->right = (Spring){right, 0};
  if (!bar->tick && (on ? bar->left.at != left || bar->right.at != right || bar->red.at != 1 : bar->red.at > 0))
    bar->tick = gtk_widget_add_tick_callback(box, frame, bar, NULL);
  GdkRGBA c = {0.6, 0.2, 0.1, 1};
  gtk_style_context_lookup_color(gtk_widget_get_style_context(box), "accent", &c);
  cairo_set_source_rgba(cr, c.red, c.green, c.blue, CLAMP(bar->red.at, 0, 1));
  cairo_rectangle(cr, bar->left.at, 0, bar->right.at - bar->left.at, gtk_widget_get_allocated_height(box));
  cairo_fill(cr);
  cairo_new_path(cr);
  return FALSE; /* the buttons draw themselves on top */
}

static void find_spaces(GtkWidget *w, gpointer data) {
  Bar *bar = data;
  if (!strcmp(gtk_widget_get_name(w), "workspaces"))
    bar->spaces = w;
  else if (GTK_IS_CONTAINER(w))
    gtk_container_foreach(GTK_CONTAINER(w), find_spaces, bar);
}

/* Waybar loads the modules one by one, so wait until the bar is on screen */
static gboolean start(gpointer data) {
  Bar *bar = data;
  GtkWidget *window = gtk_widget_get_toplevel(bar->root);
  if (!gtk_widget_get_mapped(window))
    return G_SOURCE_CONTINUE;
  bar->start = 0;
  find_spaces(window, bar);
  if (!bar->spaces)
    return G_SOURCE_REMOVE;
  for (bar->box = bar->spaces; gtk_widget_get_parent(bar->box); bar->box = gtk_widget_get_parent(bar->box))
    if (gtk_style_context_has_class(gtk_widget_get_style_context(bar->box), "modules-center"))
      break;
  g_object_add_weak_pointer(G_OBJECT(bar->spaces), (gpointer *)&bar->spaces);
  g_object_add_weak_pointer(G_OBJECT(bar->box), (gpointer *)&bar->box);
  bar->handler = g_signal_connect(bar->box, "draw", G_CALLBACK(draw), bar);
  gtk_style_context_add_class(gtk_widget_get_style_context(bar->spaces), "glide"); /* see style.css */
  gtk_widget_queue_draw(bar->box);
  return G_SOURCE_REMOVE;
}

void *wbcffi_init(const wbcffi_init_info *info, G_GNUC_UNUSED const wbcffi_config_entry *config, G_GNUC_UNUSED size_t n) {
  Bar *bar = g_new0(Bar, 1);
  bar->root = GTK_WIDGET(info->get_root_widget(info->obj));
  bar->start = g_timeout_add(50, start, bar);
  return bar;
}

void wbcffi_deinit(void *data) {
  Bar *bar = data;
  if (bar->start)
    g_source_remove(bar->start);
  if (bar->box) {
    if (bar->tick)
      gtk_widget_remove_tick_callback(bar->box, bar->tick);
    g_signal_handler_disconnect(bar->box, bar->handler);
    g_object_remove_weak_pointer(G_OBJECT(bar->box), (gpointer *)&bar->box);
  }
  if (bar->spaces)
    g_object_remove_weak_pointer(G_OBJECT(bar->spaces), (gpointer *)&bar->spaces);
  g_free(bar);
}
