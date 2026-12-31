#include "logic.h"

#include <pango/pango.h>
#include <stdlib.h>
#include <string.h>

#define MONO "Iosevka Nerd Font Mono"

static char *replace(char *text, const char *pattern, const char *with)
{
    GRegex *regex = g_regex_new(pattern, 0, 0, NULL);
    char *out = g_regex_replace_literal(regex, text, -1, 0, with, 0, NULL);
    g_regex_unref(regex);
    if (!out) /* the regex gave up: keep the text, Pango still checks it */
        return text;
    g_free(text);
    return out;
}

static char *strip(char *text)
{
    char *start = text;
    while (*start && g_unichar_isspace(g_utf8_get_char(start)))
        start = g_utf8_next_char(start);
    char *end = start + strlen(start);
    while (end > start) {
        char *prev = g_utf8_prev_char(end);
        if (!g_unichar_isspace(g_utf8_get_char(prev)))
            break;
        end = prev;
    }
    char *out = g_strndup(start, (gsize)(end - start));
    g_free(text);
    return out;
}

char *logic_clean_markup(const char *text)
{
    char *out = g_strdup(text);
    out = replace(out, "<img[^>]*>", "");
    out = replace(out, "<a\\b[^>]*>", "<u>");
    out = replace(out, "</a>", "</u>");
    out = strip(out);
    out = replace(out, "font=([\"'])monospace\\1", "font='" MONO "'");
    if (pango_parse_markup(out, -1, 0, NULL, NULL, NULL, NULL))
        return out;
    char *plain = g_markup_escape_text(out, -1);
    g_free(out);
    return plain;
}

static gboolean is_icon(gunichar c)
{
    return (c >= 0xe000 && c <= 0xf8ff) || (c >= 0xf0000 && c <= 0x10fffd);
}

char *logic_split_title(const char *title, int urgency, char glyph[7])
{
    GString *rest = g_string_new(NULL);
    gunichar found = 0;
    for (const char *p = title; *p; p = g_utf8_next_char(p)) {
        gunichar c = g_utf8_get_char(p);
        if (!is_icon(c))
            g_string_append_unichar(rest, c);
        else if (!found)
            found = c;
    }
    if (!found) {
        if (!strcmp(title, "System"))
            found = 0xf035b;
        else if (!strcmp(title, "Calendar"))
            found = 0xf00ed;
        else
            found = urgency == CRITICAL ? 0xf0026 : 0xf009a;
    }
    glyph[g_unichar_to_utf8(found, glyph)] = '\0';
    return strip(g_string_free(rest, FALSE));
}

char *logic_age(double seconds, int count)
{
    int minutes = (int)(seconds / 60);
    char *age = minutes < 1    ? g_strdup("now")
                : minutes < 60 ? g_strdup_printf("%dm", minutes)
                               : g_strdup_printf("%dh", minutes / 60);
    if (count <= 1)
        return age;
    char *out = g_strdup_printf("×%d %s", count, age);
    g_free(age);
    return out;
}

typedef struct {
    const OrderKey *key;
    size_t index;
} Sortable;

static int compare(const void *a, const void *b)
{
    const Sortable *i = a, *j = b;
    const OrderKey *x = i->key, *y = j->key;
    if (x->has_value != y->has_value)
        return x->has_value ? 1 : -1;
    if ((x->urgency == CRITICAL) != (y->urgency == CRITICAL))
        return x->urgency == CRITICAL ? -1 : 1;
    if (x->id != y->id)
        return x->id > y->id ? -1 : 1;
    return i->index < j->index ? -1 : i->index > j->index; /* keep the order they came in */
}

size_t logic_order(const OrderKey *keys, size_t n, size_t shown, size_t *order, size_t *more)
{
    Sortable *sorted = g_new(Sortable, n);
    for (size_t i = 0; i < n; i++)
        sorted[i] = (Sortable){&keys[i], i};
    if (n > 1)
        qsort(sorted, n, sizeof *sorted, compare);
    size_t kept = 0, staying = 0;
    for (size_t i = 0; i < n; i++)
        if (sorted[i].key->leaving || staying++ < shown)
            order[kept++] = sorted[i].index;
    g_free(sorted);
    *more = staying > shown ? staying - shown : 0;
    return kept;
}

gboolean logic_image_valid(int32_t width, int32_t height, int32_t stride,
                           gboolean alpha, int32_t bits, size_t length)
{
    if (width <= 0 || height <= 0 || width > IMAGE_MAX_SIDE || height > IMAGE_MAX_SIDE || bits != 8)
        return FALSE;
    uint64_t row = (uint64_t)width * (alpha ? 4 : 3);
    if (stride <= 0 || (uint64_t)stride < row)
        return FALSE;
    /* below 2^31 * 2^13, so it can't overflow */
    return (uint64_t)stride * (uint64_t)(height - 1) + row <= length;
}

static void task_clear(void *data)
{
    g_free(((Task *)data)->text);
}

GArray *logic_parse_todo(const char *data)
{
    GArray *open = g_array_new(FALSE, FALSE, sizeof(Task));
    GArray *done = g_array_new(FALSE, FALSE, sizeof(Task));
    g_array_set_clear_func(open, task_clear);
    char *valid = g_utf8_make_valid(data, -1);
    for (const char *p = valid; *p;) {
        size_t length = strcspn(p, "\r\n");
        if (length >= 6 && !memcmp(p, "- [", 3) && p[4] == ']' && p[5] == ' ' &&
            (p[3] == ' ' || p[3] == 'x' || p[3] == 'X')) {
            Task task = {p[3] != ' ', g_strndup(p + 6, length - 6)};
            g_array_append_val(task.done ? done : open, task);
        }
        p += length;
        if (*p == '\r')
            p++;
        if (*p == '\n')
            p++;
    }
    g_free(valid);
    if (done->len)
        g_array_append_vals(open, done->data, done->len);
    g_array_unref(done);
    return open;
}
