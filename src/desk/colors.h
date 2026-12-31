/* The colours of the current theme (~/scripts/display/theme.py writes them). */
#ifndef DESK_COLORS_H
#define DESK_COLORS_H

#include <glib.h>

typedef enum {
    COLOR_BACKGROUND, COLOR_SURFACE, COLOR_MUTED, COLOR_SOFT, COLOR_TEXT, COLOR_BRIGHT,
    COLOR_ACCENT, COLOR_WARNING, COLOR_DANGER, COLOR_DANGER_BACKGROUND, COLOR_COUNT
} ColorName;

typedef struct {
    double rgb[COLOR_COUNT][3];
} Colors;

/* Gruvbox, until a theme says otherwise. */
void colors_defaults(Colors *colors);
/* Reads colors.json; leaves what it can't read as it was. */
void colors_load(Colors *colors);
/* Path of the theme's file of that name. Free it. */
char *colors_path(const char *file);

#endif
