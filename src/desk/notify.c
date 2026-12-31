/* What is on the list, its timers, and the messages from apps and dunstctl. */
#include <math.h>
#include <string.h>

#include "notify.h"

#define BUS "org.freedesktop.Notifications"
#define PATH "/org/freedesktop/Notifications"
#define DUNST "org.dunstproject.cmd0"

#define OPEN 0.16 /* seconds, like the Crisp style of the menus */
#define CLOSE 0.11
#define HISTORY 20
#define ROWS_MAX 200     /* so a program gone wild can't eat the memory */
#define WAITING_MAX 500
#define TEXT_MAX 32768   /* bytes of a title or body */

static const double SECONDS[] = {10, 10, 0}; /* low, normal, critical; 0 stays until closed */

static const char API[] =
    "<node>"
    "<interface name='org.freedesktop.Notifications'>"
    "  <method name='Notify'><arg type='s' direction='in'/><arg type='u' direction='in'/>"
    "    <arg type='s' direction='in'/><arg type='s' direction='in'/><arg type='s' direction='in'/>"
    "    <arg type='as' direction='in'/><arg type='a{sv}' direction='in'/><arg type='i' direction='in'/>"
    "    <arg type='u' direction='out'/></method>"
    "  <method name='CloseNotification'><arg type='u' direction='in'/></method>"
    "  <method name='GetCapabilities'><arg type='as' direction='out'/></method>"
    "  <method name='GetServerInformation'><arg type='s' direction='out'/><arg type='s' direction='out'/>"
    "    <arg type='s' direction='out'/><arg type='s' direction='out'/></method>"
    "  <signal name='NotificationClosed'><arg type='u'/><arg type='u'/></signal>"
    "  <signal name='ActionInvoked'><arg type='u'/><arg type='s'/></signal>"
    "  <signal name='ActivationToken'><arg type='u'/><arg type='s'/></signal>"
    "</interface>"
    "<interface name='org.dunstproject.cmd0'>"
    "  <method name='NotificationAction'><arg type='u' direction='in'/></method>"
    "  <method name='NotificationCloseLast'/><method name='NotificationCloseAll'/>"
    "  <method name='NotificationShow'/><method name='NotificationClearHistory'/>"
    "  <method name='NotificationListHistory'><arg type='aa{sv}' direction='out'/></method>"
    "  <method name='ConfigReload'><arg type='as' direction='in'/></method>"
    "  <method name='Ping'/>"
    "  <property name='paused' type='b' access='readwrite'/>"
    "  <property name='displayedLength' type='u' access='read'/>"
    "  <property name='historyLength' type='u' access='read'/>"
    "  <property name='waitingLength' type='u' access='read'/>"
    "</interface></node>";

/* ---- one notification ---- */

static Row *row_ref(Row *row)
{
    row->refs++;
    return row;
}

static void row_unref(gpointer data)
{
    Row *row = data;
    if (--row->refs)
        return;
    list_forget(row);
    for (size_t i = 0; i < row->action_count; i++) {
        g_free(row->actions[i].key);
        g_free(row->actions[i].label);
    }
    g_free(row->actions);
    g_clear_object(&row->picture);
    g_free(row->app);
    g_free(row->title);
    g_free(row->body);
    g_free(row->tag);
    g_free(row);
}

static gboolean leaving(const Row *row)
{
    return row->moving && row->to == 0;
}

static void slide(Row *row, double to, double seconds)
{
    row->moving = TRUE;
    row->from = row->open;
    row->to = to;
    row->since = g_get_monotonic_time();
    row->seconds = seconds;
}

/* A hint that should be a number, whatever type it was sent as. */
static gboolean number_hint(GVariant *hints, const char *name, double *out)
{
    GVariant *v = g_variant_lookup_value(hints, name, NULL);
    if (!v)
        return FALSE;
    gboolean found = TRUE;
    switch (g_variant_classify(v)) {
    case G_VARIANT_CLASS_BOOLEAN: *out = g_variant_get_boolean(v); break;
    case G_VARIANT_CLASS_BYTE: *out = g_variant_get_byte(v); break;
    case G_VARIANT_CLASS_INT16: *out = g_variant_get_int16(v); break;
    case G_VARIANT_CLASS_UINT16: *out = g_variant_get_uint16(v); break;
    case G_VARIANT_CLASS_INT32: *out = g_variant_get_int32(v); break;
    case G_VARIANT_CLASS_UINT32: *out = g_variant_get_uint32(v); break;
    case G_VARIANT_CLASS_INT64: *out = (double)g_variant_get_int64(v); break;
    case G_VARIANT_CLASS_UINT64: *out = (double)g_variant_get_uint64(v); break;
    case G_VARIANT_CLASS_DOUBLE: *out = g_variant_get_double(v); break;
    default: found = FALSE;
    }
    g_variant_unref(v);
    return found && isfinite(*out);
}

/* The hint as text, or NULL if it says nothing. */
static char *tag_hint(GVariant *hints, const char *name)
{
    GVariant *v = g_variant_lookup_value(hints, name, NULL);
    if (!v)
        return NULL;
    char *out;
    if (g_variant_is_of_type(v, G_VARIANT_TYPE_STRING))
        out = g_variant_get_string(v, NULL)[0] ? g_variant_dup_string(v, NULL) : NULL;
    else
        out = g_variant_print(v, FALSE);
    g_variant_unref(v);
    return out;
}

static char *clip(const char *text)
{
    size_t length = strlen(text);
    if (length <= TEXT_MAX)
        return g_strdup(text);
    const char *end = g_utf8_find_prev_char(text, text + TEXT_MAX + 1);
    return g_strndup(text, (gsize)(end - text));
}

static Row *row_new(guint32 id, const char *app, const char *icon, const char *title, const char *body,
                    GVariant *actions, GVariant *hints, gint32 timeout)
{
    Row *row = g_new0(Row, 1);
    row->refs = 1;
    row->id = id;
    row->app = clip(app);

    double number;
    row->urgency = NORMAL;
    if (number_hint(hints, "urgency", &number))
        row->urgency = (int)CLAMP(number, LOW, CRITICAL);
    if (number_hint(hints, "value", &number)) {
        row->has_value = TRUE;
        row->value = CLAMP(number, -1e9, 1e9);
    }
    if (number_hint(hints, "resident", &number))
        row->keep = number != 0;

    size_t pairs = MIN(g_variant_n_children(actions) / 2, 64);
    row->actions = g_new0(Action, pairs);
    row->action_count = pairs;
    for (size_t i = 0; i < pairs; i++) {
        g_variant_get_child(actions, 2 * i, "s", &row->actions[i].key);
        const char *label;
        g_variant_get_child(actions, 2 * i + 1, "&s", &label);
        row->actions[i].label = clip(label);
    }

    row->tag = tag_hint(hints, "x-dunst-stack-tag");
    if (!row->tag)
        row->tag = tag_hint(hints, "x-canonical-private-synchronous");
    if (!strcmp(app, "Sessions")) { /* one at a time */
        g_free(row->tag);
        row->tag = g_strdup("sessions");
    }
    row->picture = picture_for(icon, hints);

    /* Our own scripts put an icon in the title: move it into the brackets */
    char *short_title = clip(title), *short_body = clip(body);
    row->title = logic_split_title(short_title, row->urgency, row->glyph);
    row->body = logic_clean_markup(short_body);
    g_free(short_title);
    g_free(short_body);

    row->total = timeout > 0 ? timeout / 1000.0 : timeout == 0 ? 0 : SECONDS[row->urgency];
    row->left = row->total;
    row->born = g_get_real_time();
    row->count = 1;
    return row;
}

static gboolean same_message(const Row *a, const Row *b)
{
    if (strcmp(a->app, b->app) || strcmp(a->title, b->title) || strcmp(a->body, b->body) ||
        a->action_count != b->action_count)
        return FALSE;
    for (size_t i = 0; i < a->action_count; i++)
        if (strcmp(a->actions[i].key, b->actions[i].key) || strcmp(a->actions[i].label, b->actions[i].label))
            return FALSE;
    return TRUE;
}

/* ---- messages out ---- */

static void emit(Daemon *d, const char *interface, const char *name, GVariant *values)
{
    g_dbus_connection_emit_signal(d->bus, NULL, PATH, interface, name, values, NULL);
}

static GVariant *property(Daemon *d, const char *name)
{
    if (!strcmp(name, "paused"))
        return g_variant_new_boolean(d->paused);
    GPtrArray *list = !strcmp(name, "displayedLength") ? d->rows
                      : !strcmp(name, "historyLength") ? d->history
                                                       : d->waiting;
    return g_variant_new_uint32(list->len);
}

static void tell(Daemon *d, const char *first, const char *second)
{
    GVariantBuilder changed;
    g_variant_builder_init(&changed, G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(&changed, "{sv}", first, property(d, first));
    if (second)
        g_variant_builder_add(&changed, "{sv}", second, property(d, second));
    emit(d, "org.freedesktop.DBus.Properties", "PropertiesChanged",
         g_variant_new("(sa{sv}as)", DUNST, &changed, NULL));
}

/* The bar's do not disturb button changes at once instead of asking again and again. */
static void tell_bar(void)
{
    if (g_getenv("DESK_NO_BAR_SIGNAL")) /* for tests, so they leave the real bar alone */
        return;
    char *argv[] = {"pkill", "-RTMIN+9", "-x", "waybar", NULL};
    g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL);
}

/* ---- time ---- */

size_t notify_visible(Daemon *d, Row ***rows, size_t *more)
{
    size_t n = d->rows->len;
    OrderKey *keys = g_new(OrderKey, n);
    size_t *order = g_new(size_t, n);
    for (size_t i = 0; i < n; i++) {
        Row *row = g_ptr_array_index(d->rows, i);
        keys[i] = (OrderKey){row->has_value, row->urgency, row->id, leaving(row)};
    }
    size_t shown = logic_order(keys, n, SHOWN, order, more);
    *rows = g_new(Row *, shown);
    for (size_t i = 0; i < shown; i++)
        (*rows)[i] = g_ptr_array_index(d->rows, order[i]);
    g_free(keys);
    g_free(order);
    return shown;
}

static gboolean counting(Daemon *d, const Row *row)
{
    return row->total > 0 && !row->moving && !d->hover;
}

/* Takes the time that has passed off the timers. Call before changing the list. */
static void settle(Daemon *d)
{
    gint64 now = g_get_monotonic_time();
    double passed = (double)(now - d->last) / 1e6;
    d->last = now;
    Row **rows;
    size_t more, n = notify_visible(d, &rows, &more);
    for (size_t i = 0; i < n; i++)
        if (counting(d, rows[i]))
            rows[i]->left = MAX(rows[i]->left - passed, 0);
    g_free(rows);
}

static gboolean on_timer(gpointer data);

void notify_schedule(Daemon *d)
{
    if (d->timer) {
        g_source_remove(d->timer);
        d->timer = 0;
    }
    Row **rows;
    size_t more, n = notify_visible(d, &rows, &more);
    double wait = -1;
    for (size_t i = 0; i < n; i++) {
        if (!counting(d, rows[i]))
            continue;
        /* until the line is a pixel shorter, but never more than 20 times a second */
        double step = rows[i]->has_value ? rows[i]->left : MAX(rows[i]->total / WIDTH, 0.05);
        double next = MIN(rows[i]->left, step);
        if (wait < 0 || next < wait)
            wait = next;
    }
    g_free(rows);
    if (wait >= 0)
        d->timer = g_timeout_add((guint)ceil(MIN(wait, 3600) * 1000), on_timer, d);
}

static gboolean on_timer(gpointer data)
{
    Daemon *d = data;
    d->timer = 0;
    settle(d);
    Row **rows;
    size_t more, n = notify_visible(d, &rows, &more);
    double y = 0;
    for (size_t i = 0; i < n; i++) {
        Row *row = rows[i];
        y += row->height * row->open;
        if (!counting(d, row))
            continue;
        if (row->left <= 0)
            notify_close(d, row, EXPIRED);
        else if (!row->has_value && (int)(WIDTH * (row->left / row->total)) != row->drawn)
            gtk_widget_queue_draw_area(d->area, 0, (int)y - 3, WIDTH, 5);
    }
    g_free(rows);
    notify_schedule(d);
    return G_SOURCE_REMOVE;
}

void notify_moved(Daemon *d)
{
    settle(d);
}

void notify_hover(Daemon *d, gboolean on)
{
    settle(d);
    d->hover = on;
    notify_schedule(d);
}

/* Something changed: lay the list out again and keep it moving. */
void notify_refresh(Daemon *d)
{
    list_layout(d);
    notify_schedule(d);
    tell(d, "displayedLength", "historyLength");
}

/* ---- what is on the list ---- */

/* Takes over the reference to row. */
static void add(Daemon *d, Row *row)
{
    settle(d);
    for (guint i = 0; i < d->rows->len; i++) {
        Row *old = g_ptr_array_index(d->rows, i);
        if (leaving(old))
            continue;
        gboolean same = !row->has_value && same_message(old, row);
        if (old->id == row->id || (row->tag && !g_strcmp0(old->tag, row->tag)) || same) {
            row->count = same && old->id != row->id ? old->count + 1 : 1;
            /* takes over its place */
            row->open = old->open;
            row->moving = old->moving;
            row->from = old->from;
            row->to = old->to;
            row->seconds = old->seconds;
            row->since = old->since;
            guint32 replaced = old->id;
            d->rows->pdata[i] = row;
            row_unref(old);
            if (replaced != row->id)
                emit(d, BUS, "NotificationClosed", g_variant_new("(uu)", replaced, CLOSED));
            notify_refresh(d);
            return;
        }
    }
    if (!d->rows->len)
        list_go_to_focused_screen(d);
    g_ptr_array_add(d->rows, row);
    slide(row, 1, OPEN);
    for (guint i = 0; d->rows->len > ROWS_MAX && i < d->rows->len; i++) {
        Row *old = g_ptr_array_index(d->rows, i);
        if (old != row) {
            emit(d, BUS, "NotificationClosed", g_variant_new("(uu)", old->id, EXPIRED));
            g_ptr_array_remove_index(d->rows, i);
            break;
        }
    }
    notify_refresh(d);
}

void notify_close(Daemon *d, Row *row, int reason)
{
    if (leaving(row))
        return;
    settle(d);
    slide(row, 0, CLOSE);
    if (!row->has_value) {
        g_ptr_array_add(d->history, row_ref(row));
        if (d->history->len > HISTORY)
            g_ptr_array_remove_index(d->history, 0);
    }
    emit(d, BUS, "NotificationClosed", g_variant_new("(uu)", row->id, reason));
    notify_refresh(d);
}

void notify_close_all(Daemon *d)
{
    for (guint i = 0; i < d->rows->len; i++)
        notify_close(d, g_ptr_array_index(d->rows, i), DISMISSED);
}

void notify_act(Daemon *d, Row *row, const char *key)
{
    for (size_t i = 0; i < row->action_count; i++) {
        if (strcmp(row->actions[i].key, key))
            continue;
        /* Lets the app bring its window to the front */
        GdkAppLaunchContext *context = gdk_display_get_app_launch_context(gdk_display_get_default());
        GAppInfo *info = g_app_info_create_from_commandline("true", NULL,
                                                            G_APP_INFO_CREATE_SUPPORTS_STARTUP_NOTIFICATION, NULL);
        char *token = info ? g_app_launch_context_get_startup_notify_id(G_APP_LAUNCH_CONTEXT(context), info, NULL)
                           : NULL;
        if (token && token[0])
            emit(d, BUS, "ActivationToken", g_variant_new("(us)", row->id, token));
        g_free(token);
        g_clear_object(&info);
        g_object_unref(context);
        emit(d, BUS, "ActionInvoked", g_variant_new("(us)", row->id, key));
        break;
    }
    if (!row->keep)
        notify_close(d, row, DISMISSED);
}

static void set_paused(Daemon *d, gboolean on)
{
    d->paused = on;
    if (!on) {
        GPtrArray *waiting = d->waiting;
        d->waiting = g_ptr_array_new_with_free_func(row_unref);
        for (guint i = 0; i < waiting->len; i++) {
            Row *row = g_ptr_array_index(waiting, i);
            row->born = g_get_real_time();
            add(d, row_ref(row));
        }
        g_ptr_array_unref(waiting);
    }
    tell(d, "paused", "waitingLength");
    tell_bar();
}

static void drop_waiting(Daemon *d, guint32 id)
{
    for (guint i = d->waiting->len; i-- > 0;)
        if (((Row *)g_ptr_array_index(d->waiting, i))->id == id)
            g_ptr_array_remove_index(d->waiting, i);
}

static guint32 notify(Daemon *d, GVariant *args)
{
    const char *app, *icon, *title, *body;
    guint32 replaces;
    gint32 timeout;
    GVariant *actions, *hints;
    g_variant_get(args, "(&su&s&s&s@as@a{sv}i)", &app, &replaces, &icon, &title, &body, &actions, &hints, &timeout);
    if (!++d->last_id)
        d->last_id = 1;
    guint32 id = replaces ? replaces : d->last_id;
    Row *row = row_new(id, app, icon, title, body, actions, hints, timeout);
    g_variant_unref(actions);
    g_variant_unref(hints);
    if (replaces > d->last_id)
        d->last_id = replaces;
    if (d->paused && !row->has_value && row->urgency != CRITICAL) {
        drop_waiting(d, id);
        g_ptr_array_add(d->waiting, row);
        if (d->waiting->len > WAITING_MAX)
            g_ptr_array_remove_index(d->waiting, 0);
        tell(d, "waitingLength", NULL);
    } else {
        add(d, row);
    }
    return id;
}

/* brings back the last one that closed */
static void show_again(Daemon *d)
{
    if (!d->history->len)
        return;
    Row *row = row_ref(g_ptr_array_index(d->history, d->history->len - 1));
    g_ptr_array_remove_index(d->history, d->history->len - 1);
    row->left = row->total;
    if (g_ptr_array_find(d->rows, row, NULL)) {
        row_unref(row);
        return;
    }
    row->open = 0;
    row->moving = FALSE;
    add(d, row);
}

static GVariant *history_list(Daemon *d)
{
    GVariantBuilder list;
    g_variant_builder_init(&list, G_VARIANT_TYPE("aa{sv}"));
    for (guint i = d->history->len; i-- > 0;) {
        Row *row = g_ptr_array_index(d->history, i);
        g_variant_builder_open(&list, G_VARIANT_TYPE("a{sv}"));
        g_variant_builder_add(&list, "{sv}", "id", g_variant_new_int32((gint32)row->id));
        g_variant_builder_add(&list, "{sv}", "appname", g_variant_new_string(row->app));
        g_variant_builder_add(&list, "{sv}", "summary", g_variant_new_string(row->title));
        g_variant_builder_add(&list, "{sv}", "body", g_variant_new_string(row->body));
        g_variant_builder_close(&list);
    }
    return g_variant_new("(aa{sv})", &list);
}

/* GDBus has already checked the types against API. */
static void on_call(GDBusConnection *bus, const char *sender, const char *path, const char *interface,
                    const char *method, GVariant *args, GDBusMethodInvocation *reply, gpointer data)
{
    (void)bus;
    (void)sender;
    (void)path;
    (void)interface;
    Daemon *d = data;
    GVariant *out = NULL;
    if (!strcmp(method, "Notify")) {
        out = g_variant_new("(u)", notify(d, args));
    } else if (!strcmp(method, "GetCapabilities")) {
        static const char *const CAPABILITIES[] = {"body", "body-markup", "actions", "icon-static",
                                                   "x-dunst-stack-tag", NULL};
        out = g_variant_new("(^as)", CAPABILITIES);
    } else if (!strcmp(method, "GetServerInformation")) {
        out = g_variant_new("(ssss)", "bar-notifications", "dotfiles", "1", "1.2");
    } else if (!strcmp(method, "CloseNotification")) {
        guint32 id;
        g_variant_get(args, "(u)", &id);
        drop_waiting(d, id);
        for (guint i = 0; i < d->rows->len; i++) {
            Row *row = g_ptr_array_index(d->rows, i);
            if (row->id == id && !leaving(row)) {
                notify_close(d, row, CLOSED);
                break;
            }
        }
    } else if (!strcmp(method, "NotificationAction") || !strcmp(method, "NotificationCloseLast")) {
        gboolean act = !strcmp(method, "NotificationAction");
        guint32 position = 0;
        if (act)
            g_variant_get(args, "(u)", &position);
        Row **rows;
        size_t more, n = notify_visible(d, &rows, &more);
        if (position < n) {
            if (act)
                notify_act(d, rows[position], "default");
            else
                notify_close(d, rows[position], DISMISSED);
        }
        g_free(rows);
    } else if (!strcmp(method, "NotificationCloseAll")) {
        notify_close_all(d);
    } else if (!strcmp(method, "NotificationClearHistory")) {
        g_ptr_array_set_size(d->history, 0);
        tell(d, "historyLength", NULL);
    } else if (!strcmp(method, "NotificationShow")) {
        show_again(d);
    } else if (!strcmp(method, "NotificationListHistory")) {
        out = history_list(d);
    } else if (!strcmp(method, "ConfigReload")) {
        colors_load(&d->colors);
        gtk_widget_queue_draw(d->area);
    }
    g_dbus_method_invocation_return_value(reply, out);
}

static GVariant *on_get(GDBusConnection *bus, const char *sender, const char *path, const char *interface,
                        const char *name, GError **error, gpointer data)
{
    (void)bus;
    (void)sender;
    (void)path;
    (void)interface;
    (void)error;
    return property(data, name);
}

static gboolean on_set(GDBusConnection *bus, const char *sender, const char *path, const char *interface,
                       const char *name, GVariant *value, GError **error, gpointer data)
{
    (void)bus;
    (void)sender;
    (void)path;
    (void)interface;
    (void)error;
    if (!strcmp(name, "paused"))
        set_paused(data, g_variant_get_boolean(value));
    return TRUE;
}

/* ---- the bus ---- */

static Daemon *running;
static void (*on_lost_name)(void);

static void on_bus(GDBusConnection *bus, const char *name, gpointer data)
{
    (void)name;
    (void)data;
    Daemon *d = running = g_new0(Daemon, 1);
    d->bus = g_object_ref(bus);
    d->rows = g_ptr_array_new_with_free_func(row_unref);
    d->waiting = g_ptr_array_new_with_free_func(row_unref);
    d->history = g_ptr_array_new_with_free_func(row_unref);
    d->last = g_get_monotonic_time();
    colors_defaults(&d->colors);
    colors_load(&d->colors);
    list_init(d);

    static const GDBusInterfaceVTable VTABLE = {on_call, on_get, on_set, {0}};
    GDBusNodeInfo *node = g_dbus_node_info_new_for_xml(API, NULL);
    for (int i = 0; node->interfaces[i]; i++)
        g_dbus_connection_register_object(bus, PATH, node->interfaces[i], &VTABLE, d, NULL, NULL);
    g_dbus_node_info_unref(node);
}

static void on_name(GDBusConnection *bus, const char *name, gpointer data)
{
    (void)bus;
    (void)name;
    (void)data;
    tell_bar();
}

static void on_lost(GDBusConnection *bus, const char *name, gpointer data)
{
    (void)name;
    (void)data;
    g_printerr(bus ? "desk: another notification program is running (dunst?), so no notifications from here\n"
                   : "desk: no session bus, so no notifications\n");
    on_lost_name();
}

void notify_start(void (*lost)(void))
{
    on_lost_name = lost;
    g_bus_own_name(G_BUS_TYPE_SESSION, BUS, G_BUS_NAME_OWNER_FLAGS_DO_NOT_QUEUE, on_bus, on_name, on_lost, NULL,
                   NULL);
}
