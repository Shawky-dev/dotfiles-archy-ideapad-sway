/* The window the notifications are drawn in, and the mouse on it. */
#include <gtk-layer-shell.h>
#include <math.h>
#include <string.h>

#include "notify.h"
#include "sway.h"
#include "trim.h"

#define FONT "Iosevka Nerd Font 12"
#define RIGHT 10 /* as far from the screen's edge as the bar */
#define OPACITY 0.85
#define PAD 14   /* edge */
#define SLOT 60  /* width of "[ icon ]" */
#define TEXT 90  /* where the text starts */
#define MORE 30  /* height of "3 more" */
/* A body with a giant font, or hundreds closing at once, would ask for a window
 * too big to make, and GTK crashes on that. */
#define ROW_MAX 600
#define HEIGHT_MAX 4096

/* A layout with the list's font; size 0 keeps 12. With a width, it wraps and ends in … */
static PangoLayout *layout_new(Daemon *d, const char *markup, int width, int lines, int size)
{
    PangoLayout *layout = gtk_widget_create_pango_layout(d->area, "");
    PangoFontDescription *font = pango_font_description_from_string(FONT);
    if (size)
        pango_font_description_set_size(font, size * PANGO_SCALE);
    pango_layout_set_font_description(layout, font);
    pango_font_description_free(font);
    pango_layout_set_markup(layout, markup, -1);
    if (width > 0) {
        pango_layout_set_width(layout, width * PANGO_SCALE);
        pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
        pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
        pango_layout_set_height(layout, -lines);
    }
    return layout;
}

static PangoLayout *age_layout(Daemon *d, Row *row)
{
    char *age = logic_age((double)(g_get_real_time() - row->born) / 1e6, row->count);
    PangoLayout *layout = layout_new(d, age, 0, 1, 10);
    g_free(age);
    return layout;
}

void list_forget(Row *row)
{
    g_clear_object(&row->head);
    g_clear_object(&row->text);
    for (size_t i = 0; i < row->button_count; i++)
        g_clear_object(&row->buttons[i].layout);
    row->button_count = 0;
}

void list_measure(Daemon *d, Row *row)
{
    list_forget(row);
    if (row->has_value) {
        row->height = 42;
        return;
    }
    PangoLayout *age = age_layout(d, row);
    int age_width;
    pango_layout_get_pixel_size(age, &age_width, NULL);
    g_object_unref(age);

    int width = WIDTH - TEXT - PAD;
    char *title = g_markup_printf_escaped("<b>%s</b>", row->title[0] ? row->title : row->app);
    row->head = layout_new(d, title, width - age_width - 10, 1, 0);
    g_free(title);
    /* Long details like the calendar are sent as low; the rest shouldn't cover the screen */
    row->text = row->body[0] ? layout_new(d, row->body, width, row->urgency == LOW ? 18 : 4, 0) : NULL;
    int height, text = 0;
    pango_layout_get_pixel_size(row->head, NULL, &height);
    if (row->text)
        pango_layout_get_pixel_size(row->text, NULL, &text);
    height += text;

    int x = TEXT;
    for (size_t i = 0; i < row->action_count && row->button_count < BUTTONS_MAX; i++) {
        Action *action = &row->actions[i];
        if (!strcmp(action->key, "default") || !action->label[0])
            continue;
        char *label = g_markup_printf_escaped("[ %s ]", action->label);
        Button button = {.key = action->key, .layout = layout_new(d, label, 0, 1, 0), .x = x, .y = height + 4};
        g_free(label);
        pango_layout_get_pixel_size(button.layout, &button.width, &button.height);
        if (x + button.width > WIDTH - PAD) {
            g_object_unref(button.layout);
            break;
        }
        row->buttons[row->button_count++] = button;
        x += button.width + 12;
    }
    if (row->button_count)
        height += 4 + row->buttons[0].height;
    row->height = CLAMP(height + 17, 60, ROW_MAX);
    row->top = MAX((row->height - 1 - height) / 2, 8);
}

static void set_color(Daemon *d, cairo_t *cr, ColorName color)
{
    const double *c = d->colors.rgb[color];
    cairo_set_source_rgb(cr, c[0], c[1], c[2]);
}

static void put(Daemon *d, cairo_t *cr, PangoLayout *layout, double x, double y, ColorName color)
{
    set_color(d, cr, color);
    cairo_move_to(cr, x, y);
    pango_cairo_show_layout(cr, layout);
}

static void draw_row(Daemon *d, cairo_t *cr, Row *row)
{
    int height = row->height;
    double middle = !row->has_value ? (MIN(height, 60) - 1) / 2.0 : (height - 1) / 2.0;
    ColorName line = row->urgency == LOW ? COLOR_MUTED : row->urgency == NORMAL ? COLOR_ACCENT : COLOR_DANGER;
    ColorName strong = row->urgency == LOW ? COLOR_SOFT : row->urgency == NORMAL ? COLOR_BRIGHT : COLOR_DANGER;
    if (row->has_value)
        strong = COLOR_BRIGHT;
    if (row->urgency == CRITICAL) {
        const double *c = d->colors.rgb[COLOR_DANGER_BACKGROUND];
        cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
        cairo_set_source_rgba(cr, c[0], c[1], c[2], OPACITY + 0.1);
        cairo_rectangle(cr, 0, 0, WIDTH, height);
        cairo_fill(cr);
        cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    }

    PangoLayout *open = layout_new(d, "[", 0, 1, 14), *close = layout_new(d, "]", 0, 1, 14);
    int w, h;
    pango_layout_get_pixel_size(open, &w, &h);
    put(d, cr, open, PAD, middle - h / 2.0, COLOR_SOFT);
    put(d, cr, close, PAD + SLOT - w, middle - h / 2.0, COLOR_SOFT);
    g_object_unref(open);
    g_object_unref(close);

    if (row->picture) {
        int pw = gdk_pixbuf_get_width(row->picture), ph = gdk_pixbuf_get_height(row->picture);
        gdk_cairo_set_source_pixbuf(cr, row->picture, nearbyint(PAD + (SLOT - pw) / 2.0),
                                    nearbyint(middle - ph / 2.0));
        cairo_paint(cr);
    } else {
        PangoLayout *glyph = layout_new(d, row->glyph, 0, 1, 18);
        PangoRectangle ink;
        pango_layout_get_pixel_extents(glyph, &ink, NULL);
        put(d, cr, glyph, PAD + SLOT / 2.0 - ink.x - ink.width / 2.0, middle - ink.y - ink.height / 2.0, strong);
        g_object_unref(glyph);
    }

    if (row->has_value) { /* 20 blocks are 100%; above that they turn the warning colour */
        char *percent = g_strdup_printf("%.0f%%", nearbyint(row->value));
        PangoLayout *label = layout_new(d, percent, 0, 1, 0);
        g_free(percent);
        pango_layout_get_pixel_size(label, &w, &h);
        put(d, cr, label, WIDTH - PAD - w, middle - h / 2.0, COLOR_SOFT);
        g_object_unref(label);
        double step = (WIDTH - PAD - 48 - TEXT) / 20.0;
        double on = nearbyint(row->value / 5), over = nearbyint((row->value - 100) / 5);
        for (int i = 0; i < 20; i++) {
            set_color(d, cr, i < over ? COLOR_WARNING : i < on ? COLOR_ACCENT : COLOR_SURFACE);
            cairo_rectangle(cr, nearbyint(TEXT + i * step), nearbyint(middle - 5), nearbyint(step) - 3, 10);
            cairo_fill(cr);
        }
        return;
    }

    put(d, cr, row->head, TEXT, row->top, strong);
    if (row->text) {
        pango_layout_get_pixel_size(row->head, NULL, &h);
        put(d, cr, row->text, TEXT, row->top + h, row->urgency == CRITICAL ? COLOR_TEXT : COLOR_SOFT);
    }
    for (size_t i = 0; i < row->button_count; i++)
        put(d, cr, row->buttons[i].layout, row->buttons[i].x, row->top + row->buttons[i].y, COLOR_TEXT);
    PangoLayout *age = age_layout(d, row);
    pango_layout_get_pixel_size(age, &w, NULL);
    put(d, cr, age, WIDTH - PAD - w, row->top + 2, COLOR_SOFT);
    g_object_unref(age);

    set_color(d, cr, COLOR_SURFACE);
    cairo_rectangle(cr, 0, height - 1, WIDTH, 1);
    cairo_fill(cr);
    set_color(d, cr, line);
    double length = WIDTH * (row->total ? row->left / row->total : 1);
    row->drawn = (int)length;
    cairo_rectangle(cr, 0, height - 2, length, 2);
    cairo_fill(cr);
}

static gboolean on_draw(GtkWidget *area, cairo_t *cr, gpointer data)
{
    (void)area;
    Daemon *d = data;
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(cr, 0, 0, 0, 0);
    cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

    Row **rows;
    size_t more, n = notify_visible(d, &rows, &more);
    double total = more ? MORE : 0;
    for (size_t i = 0; i < n; i++)
        total += rows[i]->height * rows[i]->open;
    if (total < 1) {
        g_free(rows);
        return FALSE;
    }
    cairo_rectangle(cr, 0, 0, WIDTH, total + 1);
    cairo_clip(cr);
    const double *c = d->colors.rgb[COLOR_BACKGROUND];
    cairo_set_source_rgba(cr, c[0], c[1], c[2], OPACITY);
    cairo_paint(cr);

    double y = 0;
    for (size_t i = 0; i < n; i++) {
        double room = rows[i]->height * rows[i]->open;
        cairo_save(cr);
        cairo_rectangle(cr, 0, y, WIDTH, room);
        cairo_clip(cr);
        cairo_translate(cr, 0, nearbyint(y + room - rows[i]->height)); /* slides out from under the one above */
        draw_row(d, cr, rows[i]);
        cairo_restore(cr);
        y += room;
    }
    g_free(rows);
    if (more) {
        char *text = g_strdup_printf("%zu more", more);
        PangoLayout *layout = layout_new(d, text, 0, 1, 11);
        put(d, cr, layout, TEXT, y + 6, COLOR_SOFT);
        g_object_unref(layout);
        g_free(text);
    }
    /* The outline, open at the top where the bar's own line is */
    set_color(d, cr, COLOR_ACCENT);
    cairo_set_line_width(cr, 1);
    cairo_move_to(cr, 0.5, 0);
    cairo_line_to(cr, 0.5, total + 0.5);
    cairo_line_to(cr, WIDTH - 0.5, total + 0.5);
    cairo_line_to(cr, WIDTH - 0.5, 0);
    cairo_stroke(cr);
    return FALSE;
}

static gboolean on_frame(GtkWidget *area, GdkFrameClock *clock, gpointer data)
{
    (void)clock;
    Daemon *d = data;
    notify_moved(d);
    gint64 now = g_get_monotonic_time();
    gboolean moving = FALSE, finished = FALSE;
    for (guint i = d->rows->len; i-- > 0;) {
        Row *row = g_ptr_array_index(d->rows, i);
        if (!row->moving)
            continue;
        double t = (double)(now - row->since) / 1e6 / row->seconds;
        double eased = 1 - pow(1 - CLAMP(t, 0, 1), 3);
        row->open = row->from + (row->to - row->from) * eased;
        if (t >= 1) {
            row->open = row->to;
            row->moving = FALSE;
            finished = TRUE;
            if (row->to == 0)
                g_ptr_array_remove_index(d->rows, i);
        } else {
            moving = TRUE;
        }
    }
    gtk_widget_queue_draw(area);
    if (moving) {
        if (finished) /* its timer starts now */
            notify_schedule(d);
        return G_SOURCE_CONTINUE;
    }
    d->tick = 0;
    if (d->rows->len) {
        notify_refresh(d);
    } else {
        gtk_widget_hide(d->window);
        d->hover = FALSE;
        notify_schedule(d);
        trim_later();
    }
    return G_SOURCE_REMOVE;
}

void list_layout(Daemon *d)
{
    Row **rows;
    size_t more, n = notify_visible(d, &rows, &more);
    int height = (more ? MORE : 0) + 1;
    for (size_t i = 0; i < n; i++) {
        list_measure(d, rows[i]);
        height += rows[i]->height;
    }
    g_free(rows);
    height = MIN(height, HEIGHT_MAX);
    gtk_widget_set_size_request(d->area, WIDTH, height);
    gtk_window_resize(GTK_WINDOW(d->window), WIDTH, height);
    if (n && !gtk_widget_get_visible(d->window))
        gtk_widget_show(d->window);
    gtk_widget_queue_draw(d->area);
    for (guint i = 0; i < d->rows->len && !d->tick; i++)
        if (((Row *)g_ptr_array_index(d->rows, i))->moving)
            d->tick = gtk_widget_add_tick_callback(d->area, on_frame, d, NULL);
}

void list_go_to_focused_screen(Daemon *d)
{
    GdkMonitor *monitor = sway_focused_monitor(gtk_widget_get_display(d->window));
    if (monitor) /* else sway picks one */
        gtk_layer_set_monitor(GTK_WINDOW(d->window), monitor);
}

static gboolean on_click(GtkWidget *area, GdkEventButton *event, gpointer data)
{
    (void)area;
    Daemon *d = data;
    if (event->button == 2) {
        notify_close_all(d);
        return FALSE;
    }
    Row **rows;
    size_t more, n = notify_visible(d, &rows, &more);
    double y = 0;
    for (size_t i = 0; i < n; i++) {
        Row *row = rows[i];
        double room = row->height * row->open;
        if (y <= event->y && event->y < y + room) {
            if (event->button == 3) {
                notify_close(d, row, DISMISSED);
            } else if (event->button == 1) {
                const char *key = "default";
                for (size_t b = 0; b < row->button_count; b++) {
                    Button *button = &row->buttons[b];
                    double down = event->y - y - row->top - button->y;
                    if (button->x <= event->x && event->x <= button->x + button->width && down >= 0 &&
                        down <= button->height) {
                        key = button->key;
                        break;
                    }
                }
                notify_act(d, row, key);
            }
            break;
        }
        y += room;
    }
    g_free(rows);
    return FALSE;
}

static gboolean on_enter(GtkWidget *area, GdkEventCrossing *event, gpointer data)
{
    (void)area;
    (void)event;
    notify_hover(data, TRUE);
    return FALSE;
}

static gboolean on_leave(GtkWidget *area, GdkEventCrossing *event, gpointer data)
{
    (void)area;
    (void)event;
    notify_hover(data, FALSE);
    return FALSE;
}

static gboolean reshow(gpointer data)
{
    Daemon *d = data;
    d->reshow = 0;
    if (d->rows->len) {
        list_go_to_focused_screen(d);
        notify_refresh(d);
    }
    return G_SOURCE_REMOVE;
}

/* Unplugging a monitor kills what was on it: make the window again. */
static void on_unplug(GdkDisplay *display, GdkMonitor *monitor, gpointer data)
{
    (void)display;
    Daemon *d = data;
    if (gtk_layer_get_monitor(GTK_WINDOW(d->window)) == monitor)
        gtk_layer_set_monitor(GTK_WINDOW(d->window), NULL);
    gtk_widget_hide(d->window);
    d->hover = FALSE;
    if (!d->reshow)
        d->reshow = g_timeout_add(500, reshow, d);
}

void list_init(Daemon *d)
{
    d->window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    GtkWindow *window = GTK_WINDOW(d->window);
    gtk_widget_set_app_paintable(d->window, TRUE);
    GdkVisual *visual = gdk_screen_get_rgba_visual(gtk_widget_get_screen(d->window));
    if (visual)
        gtk_widget_set_visual(d->window, visual);
    gtk_layer_init_for_window(window);
    gtk_layer_set_namespace(window, "notifications");
    gtk_layer_set_layer(window, GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_anchor(window, GTK_LAYER_SHELL_EDGE_TOP, TRUE);
    gtk_layer_set_anchor(window, GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
    gtk_layer_set_margin(window, GTK_LAYER_SHELL_EDGE_RIGHT, RIGHT);
    d->area = gtk_drawing_area_new();
    gtk_widget_add_events(d->area, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_ENTER_NOTIFY_MASK |
                                       GDK_LEAVE_NOTIFY_MASK);
    g_signal_connect(d->area, "draw", G_CALLBACK(on_draw), d);
    g_signal_connect(d->area, "button-release-event", G_CALLBACK(on_click), d);
    g_signal_connect(d->area, "enter-notify-event", G_CALLBACK(on_enter), d);
    g_signal_connect(d->area, "leave-notify-event", G_CALLBACK(on_leave), d);
    g_signal_connect(d->window, "delete-event", G_CALLBACK(gtk_widget_hide_on_delete), NULL);
    g_signal_connect(gtk_widget_get_display(d->window), "monitor-removed", G_CALLBACK(on_unplug), d);
    gtk_container_add(GTK_CONTAINER(d->window), d->area);
    gtk_widget_show(d->area);
}

