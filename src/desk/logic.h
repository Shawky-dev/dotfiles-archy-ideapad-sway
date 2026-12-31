/* The parts with no window and no bus, so they can be tested alone. */
#ifndef DESK_LOGIC_H
#define DESK_LOGIC_H

#include <glib.h>
#include <stdint.h>

enum { LOW, NORMAL, CRITICAL };

#define IMAGE_MAX_SIDE 8192

/* The few tags apps may use; anything Pango can't read is shown as plain text. */
char *logic_clean_markup(const char *text);

/* Moves the first icon glyph out of the title. Returns the title to show,
 * and writes the glyph for the brackets (a UTF-8 string) into glyph. */
char *logic_split_title(const char *title, int urgency, char glyph[7]);

/* "now", "5m", "2h", with "×3 " in front when it came more than once. */
char *logic_age(double seconds, int count);

/* What decides where a notification goes on the list. */
typedef struct {
    gboolean has_value; /* volume and the like */
    int urgency;
    uint32_t id;
    gboolean leaving;   /* sliding out: stays on screen, takes no place */
} OrderKey;

/* Fills order with the indexes to show, urgent first, then the newest.
 * Returns how many; more gets the number that don't fit. */
size_t logic_order(const OrderKey *keys, size_t n, size_t shown, size_t *order, size_t *more);

/* Whether an image-data hint describes pixels that are really all there. */
gboolean logic_image_valid(int32_t width, int32_t height, int32_t stride,
                           gboolean alpha, int32_t bits, size_t length);

typedef struct {
    gboolean done;
    char *text;
} Task;

/* The "- [ ] " and "- [x] " lines, open ones first. Free with g_array_unref. */
GArray *logic_parse_todo(const char *data);

#endif
