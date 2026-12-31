/* Asks sway, over its socket, which monitor is being used. */
#ifndef DESK_SWAY_H
#define DESK_SWAY_H

#include <gdk/gdk.h>

/* The monitor of the focused workspace, or NULL if sway can't say. */
GdkMonitor *sway_focused_monitor(GdkDisplay *display);

#endif
