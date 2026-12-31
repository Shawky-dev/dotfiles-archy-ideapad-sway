#include "card.h"

#include <gtk-layer-shell.h>
#include <gtk/gtk.h>
#include <json-glib/json-glib.h>
#include <string.h>

#include "colors.h"
#include "logic.h"
#include "sway.h"
#include "trim.h"

#define CARD_WIDTH 320
/* Default spot, measured from the monitor's top-right corner. Dragging the
 * card saves a new spot to the state file, used on every monitor. */
#define MARGIN_RIGHT 12
#define MARGIN_TOP 40 /* clears the bar */

static const char CSS[] =
    "#card {"
    "    background-color: alpha(@background, 0.85);"
    "    border: 1px solid @accent;"
    "    border-radius: 2px;"
    "    padding: 8px 12px 12px;"
    "}\n"
    "label { font-family: \"Iosevka Nerd Font\"; font-size: 12pt; color: @text; }\n"
    "#title, #count { color: @bright; font-weight: bold; }\n"
    ".bracket { color: @soft; font-size: 14.5pt; }\n"
    ".box { color: @soft; }\n"
    ".done { color: @faint; }\n"
    ".text.done { text-decoration-line: line-through; }\n"
    "progressbar { margin: 4px 0 8px; }\n"
    "progressbar trough, progressbar progress { min-height: 2px; min-width: 0; border: none; border-radius: 0; "
    "box-shadow: none; }\n"
    "progressbar trough { background: @surface; }\n"
    "progressbar progress { background: @accent; }\n";

static struct {
    GtkWidget *window, *box;
    GdkMonitor *monitor;
    GtkCssProvider *provider;
    gboolean hidden, dragging;
    double drag_x, drag_y; /* pointer at the start of a drag */
    int drag_right, drag_top;
    int right, top;        /* saved offset */
    char *file, *state;
    guint reshow;
} card;

static void set_monitor(GdkMonitor *monitor)
{
    g_set_object(&card.monitor, monitor);
}

/* Monitor of the focused workspace (falls back to the mouse's). */
static GdkMonitor *focused_monitor(void)
{
    GdkDisplay *display = gtk_widget_get_display(card.window);
    GdkMonitor *monitor = sway_focused_monitor(display);
    if (monitor)
        return monitor;
    int x = 0, y = 0;
    gdk_device_get_position(gdk_seat_get_pointer(gdk_display_get_default_seat(display)), NULL, &x, &y);
    return gdk_display_get_monitor_at_point(display, x, y);
}

static void load_offset(void)
{
    card.right = MARGIN_RIGHT;
    card.top = MARGIN_TOP;
    JsonParser *parser = json_parser_new();
    if (json_parser_load_from_file(parser, card.state, NULL)) {
        JsonNode *root = json_parser_get_root(parser);
        if (root && JSON_NODE_HOLDS_OBJECT(root)) {
            JsonObject *object = json_node_get_object(root);
            JsonNode *right = json_object_get_member(object, "right");
            JsonNode *top = json_object_get_member(object, "top");
            if (right && top && JSON_NODE_HOLDS_VALUE(right) && JSON_NODE_HOLDS_VALUE(top)) {
                card.right = (int)CLAMP(json_node_get_int(right), -100000, 100000);
                card.top = (int)CLAMP(json_node_get_int(top), -100000, 100000);
            }
        }
    }
    g_object_unref(parser);
}

static void save_offset(void)
{
    char *folder = g_path_get_dirname(card.state);
    g_mkdir_with_parents(folder, 0755);
    char *text = g_strdup_printf("{\"right\": %d, \"top\": %d}", card.right, card.top);
    GError *error = NULL;
    if (!g_file_set_contents(card.state, text, -1, &error)) {
        g_printerr("desk: %s\n", error->message);
        g_error_free(error);
    }
    g_free(text);
    g_free(folder);
}

/* Keep the whole card on its monitor. */
static void clamp(int right, int top, int *out_right, int *out_top)
{
    GdkRectangle geometry = {0};
    GtkAllocation size;
    if (card.monitor)
        gdk_monitor_get_geometry(card.monitor, &geometry);
    gtk_widget_get_allocation(card.box, &size);
    *out_right = MIN(MAX(right, 0), MAX(geometry.width - MAX(size.width, CARD_WIDTH), 0));
    *out_top = MIN(MAX(top, 0), MAX(geometry.height - size.height, 0));
}

/* Put the card at the saved offset from its monitor's top-right corner. */
static void place(void)
{
    GtkWindow *window = GTK_WINDOW(card.window);
    if (card.monitor && gtk_layer_get_monitor(window) != card.monitor)
        gtk_layer_set_monitor(window, card.monitor);
    int right, top;
    clamp(card.right, card.top, &right, &top);
    gtk_widget_set_margin_end(card.box, right);
    gtk_widget_set_margin_top(card.box, top);
}

static GtkWidget *label(const char *text, const char *first, const char *second)
{
    GtkWidget *widget = gtk_label_new(text);
    GtkStyleContext *style = gtk_widget_get_style_context(widget);
    if (first)
        gtk_style_context_add_class(style, first);
    if (second)
        gtk_style_context_add_class(style, second);
    return widget;
}

static void pack(GtkWidget *box, GtkWidget *child)
{
    gtk_box_pack_start(GTK_BOX(box), child, FALSE, FALSE, 0);
}

/* [ text ], like the groups in the bar. */
static GtkWidget *bracketed(const char *text, const char *name)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 7);
    GtkWidget *middle = label(text, NULL, NULL);
    gtk_widget_set_name(middle, name);
    pack(box, label("[", "bracket", NULL));
    pack(box, middle);
    pack(box, label("]", "bracket", NULL));
    return box;
}

static void render(void)
{
    GList *children = gtk_container_get_children(GTK_CONTAINER(card.box));
    g_list_free_full(children, (GDestroyNotify)gtk_widget_destroy);

    char *data = NULL;
    GError *error = NULL;
    if (!g_file_get_contents(card.file, &data, NULL, &error)) {
        if (!g_error_matches(error, G_FILE_ERROR, G_FILE_ERROR_NOENT))
            g_printerr("desk: %s\n", error->message);
        g_clear_error(&error);
    }
    GArray *tasks = logic_parse_todo(data ? data : "");
    g_free(data);
    guint finished = 0;
    for (guint i = 0; i < tasks->len; i++)
        finished += g_array_index(tasks, Task, i).done;

    GtkWidget *header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    pack(header, bracketed("Todo", "title"));
    char *count = g_strdup_printf("%u/%u", finished, tasks->len);
    gtk_box_pack_end(GTK_BOX(header), bracketed(count, "count"), FALSE, FALSE, 0);
    g_free(count);
    pack(card.box, header);
    /* A thin line that fills up as tasks get done */
    GtkWidget *progress = gtk_progress_bar_new();
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(progress), (double)finished / MAX(tasks->len, 1));
    pack(card.box, progress);

    for (guint i = 0; i < tasks->len; i++) {
        Task *task = &g_array_index(tasks, Task, i);
        const char *done = task->done ? "done" : NULL;
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
        GtkWidget *mark = label(task->done ? "󰄲" : "󰄱", "box", done);
        gtk_label_set_yalign(GTK_LABEL(mark), 0);
        pack(row, mark);
        GtkWidget *text = label(task->text, "text", done);
        gtk_label_set_xalign(GTK_LABEL(text), 0);
        gtk_label_set_line_wrap(GTK_LABEL(text), TRUE);
        gtk_label_set_line_wrap_mode(GTK_LABEL(text), PANGO_WRAP_WORD_CHAR);
        gtk_label_set_max_width_chars(GTK_LABEL(text), 30);
        gtk_box_pack_start(GTK_BOX(row), text, TRUE, TRUE, 0);
        pack(card.box, row);
    }

    if (tasks->len && !card.hidden) {
        gtk_widget_show_all(card.window);
        place();
    } else {
        gtk_widget_hide(card.window);
    }
    g_array_unref(tasks);
    trim_later();
}

static gboolean clear_background(GtkWidget *widget, cairo_t *cr, gpointer data)
{
    (void)widget;
    (void)data;
    cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
    cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    return FALSE;
}

/* Only the card takes clicks. */
static void click_area(GtkWidget *box, GdkRectangle *a, gpointer data)
{
    (void)box;
    (void)data;
    cairo_rectangle_int_t rectangle = {a->x, a->y, a->width, a->height};
    cairo_region_t *region = cairo_region_create_rectangle(&rectangle);
    gtk_widget_input_shape_combine_region(card.window, region);
    cairo_region_destroy(region);
}

static void set_cursor(const char *name)
{
    GdkCursor *cursor = gdk_cursor_new_from_name(gtk_widget_get_display(card.window), name);
    gdk_window_set_cursor(gtk_widget_get_window(card.window), cursor);
    g_clear_object(&cursor);
}

static void on_realize(GtkWidget *widget, gpointer data)
{
    (void)widget;
    (void)data;
    set_cursor("grab");
}

static gboolean drag_start(GtkWidget *widget, GdkEventButton *event, gpointer data)
{
    (void)widget;
    (void)data;
    if (event->button == 1) {
        card.dragging = TRUE;
        card.drag_x = event->x;
        card.drag_y = event->y;
        clamp(card.right, card.top, &card.drag_right, &card.drag_top);
        set_cursor("grabbing");
    }
    return TRUE;
}

static gboolean drag_move(GtkWidget *widget, GdkEventMotion *event, gpointer data)
{
    (void)widget;
    (void)data;
    if (card.dragging) {
        card.right = (int)(card.drag_right - event->x + card.drag_x);
        card.top = (int)(card.drag_top + event->y - card.drag_y);
        place();
    }
    return TRUE;
}

static gboolean drag_end(GtkWidget *widget, GdkEventButton *event, gpointer data)
{
    (void)widget;
    (void)event;
    (void)data;
    if (!card.dragging || !card.monitor)
        return TRUE;
    card.dragging = FALSE;
    set_cursor("grab");
    /* Dropped past the edge: move to the monitor under the card's centre */
    GdkRectangle geometry;
    GtkAllocation size;
    gdk_monitor_get_geometry(card.monitor, &geometry);
    gtk_widget_get_allocation(card.box, &size);
    int x = geometry.x + geometry.width - card.right - size.width, y = geometry.y + card.top;
    set_monitor(gdk_display_get_monitor_at_point(gtk_widget_get_display(card.window), x + size.width / 2,
                                                 y + size.height / 2));
    gdk_monitor_get_geometry(card.monitor, &geometry);
    clamp(geometry.x + geometry.width - x - size.width, y - geometry.y, &card.right, &card.top);
    place();
    save_offset();
    return TRUE;
}

static gboolean reshow(gpointer data)
{
    (void)data;
    card.reshow = 0;
    if (!card.monitor)
        set_monitor(focused_monitor());
    render();
    return G_SOURCE_REMOVE;
}

/* Unplugging a monitor kills what was on it: make the window again. */
static void on_unplug(GdkDisplay *display, GdkMonitor *monitor, gpointer data)
{
    (void)display;
    (void)data;
    if (card.monitor == monitor) {
        set_monitor(NULL);
        gtk_layer_set_monitor(GTK_WINDOW(card.window), NULL);
    }
    card.dragging = FALSE;
    gtk_widget_hide(card.window);
    if (!card.reshow)
        card.reshow = g_timeout_add(500, reshow, NULL);
}

void card_toggle(void)
{
    GdkMonitor *here = focused_monitor();
    if (card.hidden || !gtk_widget_get_visible(card.window))
        card.hidden = FALSE; /* show it on the focused monitor */
    else if (here == card.monitor)
        card.hidden = TRUE; /* visible on another monitor, it comes here instead */
    set_monitor(here);
    render();
}

void card_come_here(void)
{
    set_monitor(focused_monitor());
    place();
}

static void load_css(void)
{
    char *path = colors_path("gtk.css"), *colors = NULL;
    GError *error = NULL;
    if (g_file_get_contents(path, &colors, NULL, &error)) {
        char *css = g_strconcat(colors, CSS, NULL);
        gtk_css_provider_load_from_data(card.provider, css, -1, &error);
        g_free(css);
    }
    if (error) {
        g_printerr("desk: colours not loaded: %s\n", error->message);
        g_error_free(error);
    }
    g_free(colors);
    g_free(path);
}

static void on_colors(GFileMonitor *monitor, GFile *file, GFile *other, GFileMonitorEvent event, gpointer data)
{
    (void)monitor;
    (void)file;
    (void)other;
    (void)event;
    (void)data;
    load_css();
}

static void on_tasks(GFileMonitor *monitor, GFile *file, GFile *other, GFileMonitorEvent event, gpointer data)
{
    (void)monitor;
    (void)file;
    (void)other;
    (void)event;
    (void)data;
    render();
}

static void watch(const char *path, GFileMonitorFlags flags, GCallback changed)
{
    GFile *file = g_file_new_for_path(path);
    GFileMonitor *monitor = g_file_monitor_file(file, flags, NULL, NULL); /* kept for good */
    if (monitor)
        g_signal_connect(monitor, "changed", changed, NULL);
    g_object_unref(file);
}

/* Creates the to-do file if there is none. */
static void touch(const char *path)
{
    char *folder = g_path_get_dirname(path);
    g_mkdir_with_parents(folder, 0755);
    g_free(folder);
    GFile *file = g_file_new_for_path(path);
    GFileOutputStream *out = g_file_append_to(file, G_FILE_CREATE_NONE, NULL, NULL);
    g_clear_object(&out);
    g_object_unref(file);
}

void card_start(void)
{
    card.file = g_build_filename(g_get_home_dir(), "notes", "todo.md", NULL);
    card.state = g_build_filename(g_get_user_state_dir(), "todo-card.json", NULL);

    card.provider = gtk_css_provider_new();
    load_css();
    char *colors = colors_path("gtk.css");
    watch(colors, G_FILE_MONITOR_WATCH_MOVES, G_CALLBACK(on_colors));
    g_free(colors);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(card.provider),
                                              GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    touch(card.file);

    /* Wayland windows can't place themselves, so this is a transparent layer
     * over the whole screen with the card inside it. */
    card.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    GtkWindow *window = GTK_WINDOW(card.window);
    gtk_layer_init_for_window(window);
    gtk_layer_set_namespace(window, "todo-card");
    gtk_layer_set_layer(window, GTK_LAYER_SHELL_LAYER_TOP);
    gtk_layer_set_exclusive_zone(window, -1); /* measure from the screen edge, not the bar */
    for (int edge = 0; edge < GTK_LAYER_SHELL_EDGE_ENTRY_NUMBER; edge++)
        gtk_layer_set_anchor(window, edge, TRUE);
    load_offset();
    set_monitor(focused_monitor());
    gtk_widget_set_app_paintable(card.window, TRUE);
    GdkVisual *visual = gdk_screen_get_rgba_visual(gtk_widget_get_screen(card.window));
    if (visual)
        gtk_widget_set_visual(card.window, visual);
    g_signal_connect(card.window, "draw", G_CALLBACK(clear_background), NULL);

    gtk_widget_add_events(card.window,
                          GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK);
    g_signal_connect(card.window, "realize", G_CALLBACK(on_realize), NULL);
    g_signal_connect(card.window, "button-press-event", G_CALLBACK(drag_start), NULL);
    g_signal_connect(card.window, "motion-notify-event", G_CALLBACK(drag_move), NULL);
    g_signal_connect(card.window, "button-release-event", G_CALLBACK(drag_end), NULL);
    g_signal_connect(card.window, "delete-event", G_CALLBACK(gtk_widget_hide_on_delete), NULL);
    g_signal_connect(gtk_widget_get_display(card.window), "monitor-removed", G_CALLBACK(on_unplug), NULL);

    card.box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_set_name(card.box, "card");
    gtk_widget_set_size_request(card.box, CARD_WIDTH, -1);
    gtk_container_add(GTK_CONTAINER(card.window), card.box);
    gtk_widget_set_halign(card.box, GTK_ALIGN_END);
    gtk_widget_set_valign(card.box, GTK_ALIGN_START);
    g_signal_connect(card.box, "size-allocate", G_CALLBACK(click_area), NULL);

    watch(card.file, G_FILE_MONITOR_NONE, G_CALLBACK(on_tasks));
    render();
}
