/* Waybar plugin (cffi module): an icon dips a little when it is clicked. It adds nothing
 * to the layout. Only the icon moves, the text next to it stays. Built by start.sh. */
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

static const double DEPTH = 0.2, DOWN = 0.05, UP = 0.17; /* how much smaller; seconds there and back */

typedef struct { /* one icon on its way; belongs to its widget */
  gint64 began;
  double size;
  gulong handler;
  guint tick;
} Tap;

typedef struct {
  GtkWidget *root;
  guint start;
} Bar;

static int bars; /* one per screen; they share the hook */
static guint press;
static gulong hook;
static guint32 last_press;

static void stop(GtkWidget *w, Tap *tap) {
  if (tap->tick)
    gtk_widget_remove_tick_callback(w, tap->tick);
  g_signal_handler_disconnect(w, tap->handler);
  g_object_set_data(G_OBJECT(w), "bar-tap", NULL);
  gtk_widget_queue_draw(w);
  g_free(tap);
}

/* Where the icon is: all of a picture, or the first Nerd Font character of a text */
static gboolean icon(GtkWidget *w, double *x, double *y, double *width, double *height) {
  GtkAllocation a;
  gtk_widget_get_allocation(w, &a);
  *x = *y = 0, *width = a.width, *height = a.height;
  if (!GTK_IS_LABEL(w))
    return TRUE;
  PangoLayout *layout = gtk_label_get_layout(GTK_LABEL(w));
  const char *text = pango_layout_get_text(layout);
  PangoLayoutIter *at = pango_layout_get_iter(layout);
  gboolean found = FALSE;
  do {
    gunichar c = g_utf8_get_char(text + pango_layout_iter_get_index(at));
    if (g_unichar_type(c) == G_UNICODE_PRIVATE_USE) {
      PangoRectangle ink;
      int left, top;
      pango_layout_iter_get_cluster_extents(at, &ink, NULL);
      gtk_label_get_layout_offsets(GTK_LABEL(w), &left, &top);
      *x = left - a.x + (double)ink.x / PANGO_SCALE - 1, *y = top - a.y + (double)ink.y / PANGO_SCALE - 1;
      *width = (double)ink.width / PANGO_SCALE + 2, *height = (double)ink.height / PANGO_SCALE + 2;
      found = TRUE;
    }
  } while (!found && pango_layout_iter_next_cluster(at));
  pango_layout_iter_free(at);
  return found;
}

static gboolean draw(GtkWidget *w, cairo_t *cr, gpointer data) {
  Tap *tap = data;
  double x, y, width, height;
  if (!icon(w, &x, &y, &width, &height))
    return FALSE;
  cairo_save(cr); /* everything but the icon, as always */
  cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
  cairo_rectangle(cr, 0, 0, gtk_widget_get_allocated_width(w), gtk_widget_get_allocated_height(w));
  cairo_rectangle(cr, x, y, width, height);
  cairo_clip(cr);
  GTK_WIDGET_GET_CLASS(w)->draw(w, cr);
  cairo_restore(cr);
  cairo_save(cr);
  cairo_translate(cr, x + width / 2, y + height / 2);
  cairo_scale(cr, tap->size, tap->size);
  cairo_translate(cr, -x - width / 2, -y - height / 2);
  cairo_rectangle(cr, x, y, width, height);
  cairo_clip(cr);
  GTK_WIDGET_GET_CLASS(w)->draw(w, cr);
  cairo_restore(cr);
  return TRUE;
}

static gboolean frame(GtkWidget *w, GdkFrameClock *clock, gpointer data) {
  Tap *tap = data;
  gint64 now = gdk_frame_clock_get_frame_time(clock);
  if (!tap->began)
    tap->began = now;
  double t = (now - tap->began) / 1e6;
  if (t >= DOWN + UP) {
    tap->tick = 0;
    stop(w, tap);
    return G_SOURCE_REMOVE;
  }
  double dip = t < DOWN ? t / DOWN : pow(1 - (t - DOWN) / UP, 3);
  tap->size = 1 - DEPTH * dip;
  gtk_widget_queue_draw(w);
  return G_SOURCE_CONTINUE;
}

static void find_icon(GtkWidget *w, gpointer found) {
  if (*(GtkWidget **)found || !gtk_widget_get_mapped(w))
    return;
  if (GTK_IS_LABEL(w) || GTK_IS_IMAGE(w))
    *(GtkWidget **)found = w;
  else if (GTK_IS_CONTAINER(w))
    gtk_container_foreach(GTK_CONTAINER(w), find_icon, found);
}

/* Runs for every click in the bar, also on tray icons that come later */
static gboolean pressed(G_GNUC_UNUSED GSignalInvocationHint *hint, G_GNUC_UNUSED guint n, const GValue *values,
                        G_GNUC_UNUSED gpointer data) {
  GtkWidget *box = g_value_get_object(values), *w = NULL;
  GdkEventButton *event = g_value_get_boxed(values + 1);
  if (!GTK_IS_EVENT_BOX(box) || event->time == last_press) /* the boxes around it get the click too */
    return TRUE;
  last_press = event->time;
  find_icon(box, &w);
  if (!w)
    return TRUE;
  Tap *tap = g_object_get_data(G_OBJECT(w), "bar-tap");
  if (tap) { /* clicked again: start over */
    tap->began = 0;
    return TRUE;
  }
  tap = g_new0(Tap, 1);
  tap->size = 1;
  tap->handler = g_signal_connect(w, "draw", G_CALLBACK(draw), tap);
  tap->tick = gtk_widget_add_tick_callback(w, frame, tap, NULL);
  g_object_set_data(G_OBJECT(w), "bar-tap", tap);
  return TRUE;
}

static void listen(GtkWidget *w, gpointer data) {
  if (GTK_IS_EVENT_BOX(w)) /* not every module asks for clicks */
    gtk_widget_add_events(w, GDK_BUTTON_PRESS_MASK);
  if (GTK_IS_CONTAINER(w))
    gtk_container_foreach(GTK_CONTAINER(w), listen, data);
}

static void stop_all(GtkWidget *w, gpointer data) {
  Tap *tap = g_object_get_data(G_OBJECT(w), "bar-tap");
  if (tap)
    stop(w, tap);
  if (GTK_IS_CONTAINER(w))
    gtk_container_foreach(GTK_CONTAINER(w), stop_all, data);
}

/* Waybar loads the modules one by one, so wait until the bar is on screen */
static gboolean start(gpointer data) {
  Bar *bar = data;
  GtkWidget *window = gtk_widget_get_toplevel(bar->root);
  if (!gtk_widget_get_mapped(window))
    return G_SOURCE_CONTINUE;
  bar->start = 0;
  listen(window, NULL);
  return G_SOURCE_REMOVE;
}

void *wbcffi_init(const wbcffi_init_info *info, G_GNUC_UNUSED const wbcffi_config_entry *config, G_GNUC_UNUSED size_t n) {
  Bar *bar = g_new0(Bar, 1);
  bar->root = GTK_WIDGET(info->get_root_widget(info->obj));
  bar->start = g_timeout_add(50, start, bar);
  if (!bars++) {
    press = g_signal_lookup("button-press-event", GTK_TYPE_WIDGET);
    hook = g_signal_add_emission_hook(press, 0, pressed, NULL, NULL);
  }
  return bar;
}

void wbcffi_deinit(void *data) {
  Bar *bar = data;
  if (bar->start)
    g_source_remove(bar->start);
  if (!--bars)
    g_signal_remove_emission_hook(press, hook);
  GtkWidget *window = gtk_widget_get_toplevel(bar->root);
  if (GTK_IS_CONTAINER(window))
    stop_all(window, NULL);
  g_free(bar);
}
