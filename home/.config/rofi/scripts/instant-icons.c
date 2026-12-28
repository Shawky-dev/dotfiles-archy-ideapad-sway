/* Makes rofi open with its icons and pictures already in place.
 *
 * On Wayland rofi shows the window first, loads images in background threads, and
 * redraws about 90 ms later, which looks like a flash. This waits for each image to
 * load (100 ms at most) before going on. Built and loaded by launcher.sh.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <glib.h>
#include <stdlib.h>

static GFunc work;
static GMutex lock;
static GCond finished;
static guint64 pushed, done;

/* Apps started from rofi must not inherit this */
__attribute__((constructor)) static void init(void) { unsetenv("LD_PRELOAD"); }

static void run(gpointer data, gpointer user_data) {
  work(data, user_data);
  g_mutex_lock(&lock);
  done++;
  g_cond_broadcast(&finished);
  g_mutex_unlock(&lock);
}

GThreadPool *g_thread_pool_new_full(GFunc func, gpointer user_data, GDestroyNotify free_item, gint max,
                                    gboolean exclusive, GError **error) {
  GThreadPool *(*real)(GFunc, gpointer, GDestroyNotify, gint, gboolean, GError **) =
      dlsym(RTLD_NEXT, "g_thread_pool_new_full");
  if (work) /* only rofi's own (first) pool */
    return real(func, user_data, free_item, max, exclusive, error);
  work = func;
  return real(run, user_data, free_item, max, exclusive, error);
}

gboolean g_thread_pool_push(GThreadPool *pool, gpointer data, GError **error) {
  gboolean (*real)(GThreadPool *, gpointer, GError **) = dlsym(RTLD_NEXT, "g_thread_pool_push");
  if (pool->func != run)
    return real(pool, data, error);
  gint64 until = g_get_monotonic_time() + 100 * G_TIME_SPAN_MILLISECOND;
  g_mutex_lock(&lock);
  guint64 ticket = ++pushed;
  g_mutex_unlock(&lock);
  gboolean ok = real(pool, data, error);
  g_mutex_lock(&lock);
  while (done < ticket && g_cond_wait_until(&finished, &lock, until))
    ;
  g_mutex_unlock(&lock);
  return ok;
}
