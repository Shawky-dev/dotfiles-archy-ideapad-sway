/* Notifications as a list that hangs from the bar. Takes the place of dunst.
 *
 * Urgent ones on top, then the newest. The line under each one is its timer; it
 * waits while the mouse is on the list.
 * Left click opens, right click closes, middle click closes all.
 * Low ones are grey; urgent ones are red, stay until closed and ignore do not disturb.
 * A number (notify-send -h int:value:51) is drawn as a row of blocks: see osd.sh.
 *
 * Answers dunst's commands too, so "dunstctl set-paused toggle" and the like keep working.
 *
 * notify.c keeps the list and talks on the bus; list.c draws it. */
#ifndef DESK_NOTIFY_H
#define DESK_NOTIFY_H

#include <gtk/gtk.h>

#include "colors.h"
#include "logic.h"

#define WIDTH 430
#define SHOWN 5 /* more than this wait under "3 more" */

/* reasons, from the notification standard */
enum { EXPIRED = 1, DISMISSED, CLOSED };

#define BUTTONS_MAX 16

typedef struct {
    char *key, *label;
} Action;

typedef struct {
    char *key;
    PangoLayout *layout;
    int x, y, width, height;
} Button;

typedef struct {
    int refs;
    guint32 id;
    char *app, *title, *body, *tag;
    char glyph[7];
    int urgency, count;
    gboolean has_value, keep;
    double value;
    Action *actions;
    size_t action_count;
    GdkPixbuf *picture;
    double total, left;  /* seconds; total 0 stays until closed */
    gint64 born;         /* wall clock, microseconds */
    double open;         /* how far it has slid out */
    gboolean moving;
    double from, to, seconds;
    gint64 since;

    /* laid out by list.c */
    int height, top, drawn;
    PangoLayout *head, *text;
    Button buttons[BUTTONS_MAX];
    size_t button_count;
} Row;

typedef struct {
    GDBusConnection *bus;
    GPtrArray *rows, *waiting, *history; /* of Row */
    guint32 last_id;
    gboolean paused, hover;
    guint tick, timer, reshow;
    gint64 last; /* when the timers were last counted */
    Colors colors;
    GtkWidget *window, *area;
} Daemon;

/* Claims the notification name. lost is called if another program has it. */
void notify_start(void (*lost)(void));

/* notify.c, used by list.c */
size_t notify_visible(Daemon *daemon, Row ***rows, size_t *more); /* free *rows */
void notify_close(Daemon *daemon, Row *row, int reason);
void notify_close_all(Daemon *daemon);
void notify_act(Daemon *daemon, Row *row, const char *key);
void notify_hover(Daemon *daemon, gboolean on);
void notify_refresh(Daemon *daemon);
void notify_moved(Daemon *daemon);    /* one step of the slide is about to happen */
void notify_schedule(Daemon *daemon); /* sleeps until a timer line next changes */

/* list.c */
void list_init(Daemon *daemon);
void list_free(Daemon *daemon);
void list_measure(Daemon *daemon, Row *row);
void list_forget(Row *row);
void list_layout(Daemon *daemon); /* lay the list out again and keep it moving */
void list_go_to_focused_screen(Daemon *daemon);
GdkPixbuf *picture_for(const char *app_icon, GVariant *hints);

#endif
