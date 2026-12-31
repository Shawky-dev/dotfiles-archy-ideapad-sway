/* The picture sent along with a notification, else the app's icon. */
#include <gio/gdesktopappinfo.h>
#include <math.h>

#include "notify.h"

#define ICONS "breeze-dark"

static GdkPixbuf *fit(GdkPixbuf *pixbuf)
{
    if (!pixbuf)
        return NULL;
    int width = gdk_pixbuf_get_width(pixbuf), height = gdk_pixbuf_get_height(pixbuf);
    double scale = MIN(MIN(38.0 / width, 32.0 / height), 1);
    GdkPixbuf *out = gdk_pixbuf_scale_simple(pixbuf, MAX(1, (int)nearbyint(width * scale)),
                                             MAX(1, (int)nearbyint(height * scale)), GDK_INTERP_BILINEAR);
    g_object_unref(pixbuf);
    return out;
}

static GdkPixbuf *from_data(GVariant *data)
{
    gint32 width, height, stride, bits, channels;
    gboolean alpha;
    GVariant *array;
    g_variant_get(data, "(iiibii@ay)", &width, &height, &stride, &alpha, &bits, &channels, &array);
    gsize length;
    const guchar *pixels = g_variant_get_fixed_array(array, &length, 1);
    GdkPixbuf *out = NULL;
    if (logic_image_valid(width, height, stride, alpha, bits, length)) {
        GBytes *bytes = g_bytes_new_static(pixels, length); /* fit() makes a copy */
        out = fit(gdk_pixbuf_new_from_bytes(bytes, GDK_COLORSPACE_RGB, alpha, 8, width, height, stride));
        g_bytes_unref(bytes);
    }
    g_variant_unref(array);
    return out;
}

static GdkPixbuf *from_name(const char *name)
{
    static GtkIconTheme *theme;
    char *path = NULL;
    if (g_str_has_prefix(name, "file://")) {
        GFile *file = g_file_new_for_uri(name);
        path = g_file_get_path(file);
        g_object_unref(file);
        name = path ? path : "";
    }
    GdkPixbuf *out = NULL;
    if (name[0] == '/') {
        /* a pipe or a device would hang the whole list */
        if (g_file_test(name, G_FILE_TEST_IS_REGULAR))
            out = fit(gdk_pixbuf_new_from_file_at_size(name, 76, 64, NULL));
    } else if (name[0]) {
        if (!theme) {
            theme = gtk_icon_theme_new();
            gtk_icon_theme_set_custom_theme(theme, ICONS);
        }
        if (gtk_icon_theme_has_icon(theme, name))
            out = fit(gtk_icon_theme_load_icon(theme, name, 28, GTK_ICON_LOOKUP_FORCE_SIZE, NULL));
    }
    g_free(path);
    return out;
}

static const char *string_hint(GVariant *hints, const char *name)
{
    const char *value = NULL;
    g_variant_lookup(hints, name, "&s", &value);
    return value;
}

GdkPixbuf *picture_for(const char *app_icon, GVariant *hints)
{
    static const char *const DATA[] = {"image-data", "image_data", "icon_data"};
    for (size_t i = 0; i < G_N_ELEMENTS(DATA); i++) {
        GVariant *data = g_variant_lookup_value(hints, DATA[i], G_VARIANT_TYPE("(iiibiiay)"));
        if (data) {
            GdkPixbuf *out = from_data(data);
            g_variant_unref(data);
            if (out)
                return out;
            break;
        }
    }
    const char *names[] = {string_hint(hints, "image-path"), string_hint(hints, "image_path"), app_icon};
    GdkPixbuf *out = NULL;
    for (size_t i = 0; i < G_N_ELEMENTS(names) && !out; i++)
        if (names[i])
            out = from_name(names[i]);
    const char *entry = string_hint(hints, "desktop-entry");
    if (!out && entry && entry[0]) {
        char *id = g_strconcat(entry, ".desktop", NULL);
        GDesktopAppInfo *app = g_desktop_app_info_new(id);
        if (app) {
            GIcon *icon = g_app_info_get_icon(G_APP_INFO(app));
            char *name = icon ? g_icon_to_string(icon) : NULL;
            if (name)
                out = from_name(name);
            g_free(name);
            g_object_unref(app);
        }
        g_free(id);
        if (!out)
            out = from_name(entry);
    }
    return out;
}
