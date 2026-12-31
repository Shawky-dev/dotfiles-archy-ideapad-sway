#include "colors.h"

#include <json-glib/json-glib.h>
#include <stdlib.h>
#include <string.h>

static const struct {
    const char *name, *value;
} NAMES[COLOR_COUNT] = {
    {"background", "#1d2021"}, {"surface", "#3c3836"}, {"muted", "#665c54"},
    {"soft", "#a89984"},       {"text", "#d5c4a1"},    {"bright", "#fbf1c7"},
    {"accent", "#962b1f"},     {"warning", "#fe8019"}, {"danger", "#fb4934"},
    {"danger_background", "#2a1d1c"},
};

static void parse(const char *hex, double rgb[3])
{
    if (hex[0] != '#' || strlen(hex) < 7)
        return;
    for (int i = 0; i < 3; i++) {
        char pair[3] = {hex[1 + 2 * i], hex[2 + 2 * i], '\0'};
        if (!g_ascii_isxdigit(pair[0]) || !g_ascii_isxdigit(pair[1]))
            return;
        rgb[i] = (double)strtol(pair, NULL, 16) / 255;
    }
}

void colors_defaults(Colors *colors)
{
    for (int i = 0; i < COLOR_COUNT; i++)
        parse(NAMES[i].value, colors->rgb[i]);
}

char *colors_path(const char *file)
{
    return g_build_filename(g_get_user_state_dir(), "theme", file, NULL);
}

void colors_load(Colors *colors)
{
    char *path = colors_path("colors.json");
    JsonParser *parser = json_parser_new();
    GError *error = NULL;
    if (!json_parser_load_from_file(parser, path, &error)) {
        g_printerr("Colours not loaded: %s\n", error->message);
        g_error_free(error);
    } else {
        JsonNode *root = json_parser_get_root(parser);
        if (root && JSON_NODE_HOLDS_OBJECT(root)) {
            JsonObject *object = json_node_get_object(root);
            for (int i = 0; i < COLOR_COUNT; i++) {
                JsonNode *node = json_object_get_member(object, NAMES[i].name);
                if (node && JSON_NODE_HOLDS_VALUE(node) && json_node_get_value_type(node) == G_TYPE_STRING)
                    parse(json_node_get_string(node), colors->rgb[i]);
            }
        }
    }
    g_object_unref(parser);
    g_free(path);
}
