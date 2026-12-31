/* GTK frees a lot after it starts up and after a redraw, but glibc keeps the
 * pages (about 8 MB here). One timer, only after something happened. */
#include "trim.h"

#include <glib.h>
#include <malloc.h>

static guint pending;

static gboolean trim(gpointer data)
{
    (void)data;
    pending = 0;
    malloc_trim(0);
    return G_SOURCE_REMOVE;
}

void trim_later(void)
{
    if (!pending)
        pending = g_timeout_add_seconds(2, trim, NULL);
}
