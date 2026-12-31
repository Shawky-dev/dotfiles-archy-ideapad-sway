#include "sway.h"

#include <json-glib/json-glib.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#define GET_WORKSPACES 1
#define HEADER 14 /* "i3-ipc", length, type */
#define REPLY_MAX (1u << 20)

static gboolean read_all(int fd, void *buffer, size_t length)
{
    char *p = buffer;
    while (length) {
        ssize_t n = recv(fd, p, length, 0);
        if (n <= 0)
            return FALSE;
        p += n;
        length -= (size_t)n;
    }
    return TRUE;
}

static char *ask(uint32_t type, uint32_t *size)
{
    const char *path = g_getenv("SWAYSOCK");
    struct sockaddr_un address = {.sun_family = AF_UNIX};
    if (!path || strlen(path) >= sizeof address.sun_path)
        return NULL;
    memcpy(address.sun_path, path, strlen(path) + 1);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return NULL;
    struct timeval second = {.tv_sec = 1};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &second, sizeof second);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &second, sizeof second);

    char header[HEADER] = "i3-ipc";
    uint32_t length = 0;
    memcpy(header + 6, &length, 4);
    memcpy(header + 10, &type, 4);
    char *reply = NULL;
    if (connect(fd, (struct sockaddr *)&address, sizeof address) == 0 &&
        send(fd, header, HEADER, MSG_NOSIGNAL) == HEADER && read_all(fd, header, HEADER) &&
        !memcmp(header, "i3-ipc", 6)) {
        memcpy(&length, header + 6, 4);
        if (length <= REPLY_MAX) {
            reply = g_malloc(length + 1);
            if (!read_all(fd, reply, length))
                g_clear_pointer(&reply, g_free);
            *size = length;
        }
    }
    close(fd);
    return reply;
}

static gint64 number(JsonObject *object, const char *name)
{
    JsonNode *node = json_object_get_member(object, name);
    return node && JSON_NODE_HOLDS_VALUE(node) ? json_node_get_int(node) : 0;
}

GdkMonitor *sway_focused_monitor(GdkDisplay *display)
{
    uint32_t size = 0;
    char *reply = ask(GET_WORKSPACES, &size);
    if (!reply)
        return NULL;
    GdkMonitor *monitor = NULL;
    JsonParser *parser = json_parser_new();
    if (json_parser_load_from_data(parser, reply, size, NULL)) {
        JsonNode *root = json_parser_get_root(parser);
        if (root && JSON_NODE_HOLDS_ARRAY(root)) {
            JsonArray *list = json_node_get_array(root);
            for (guint i = 0; i < json_array_get_length(list) && !monitor; i++) {
                JsonNode *node = json_array_get_element(list, i);
                if (!JSON_NODE_HOLDS_OBJECT(node))
                    continue;
                JsonObject *workspace = json_node_get_object(node);
                if (!json_object_get_boolean_member_with_default(workspace, "focused", FALSE))
                    continue;
                JsonNode *rect = json_object_get_member(workspace, "rect");
                if (!rect || !JSON_NODE_HOLDS_OBJECT(rect))
                    continue;
                JsonObject *r = json_node_get_object(rect);
                monitor = gdk_display_get_monitor_at_point(
                    display, (int)(number(r, "x") + number(r, "width") / 2),
                    (int)(number(r, "y") + number(r, "height") / 2));
            }
        }
    }
    g_object_unref(parser);
    g_free(reply);
    return monitor;
}
