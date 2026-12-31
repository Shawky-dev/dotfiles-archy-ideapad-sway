/* desk: the notification list and the to-do card in one small program. */
#include <fcntl.h>
#include <glib-unix.h>
#include <gtk/gtk.h>
#include <signal.h>
#include <string.h>
#include <unistd.h>

#include "card.h"
#include "notify.h"

static const char USAGE[] =
    "usage: desk [--no-card | --no-notifications]\n"
    "       desk todo toggle    show or hide the card (starts it if needed)\n"
    "       desk todo here      move the card to the focused monitor\n";

static gboolean with_card = TRUE, with_notifications = TRUE;

/* The running card holds a lock on this file, so its pid is never stale. */
static int open_pidfile(void)
{
    char *path = g_build_filename(g_get_user_runtime_dir(), "desk-card.pid", NULL);
    int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0)
        g_printerr("desk: can't open %s\n", path);
    g_free(path);
    return fd;
}

static pid_t card_pid(int fd)
{
    struct flock lock = {.l_type = F_WRLCK, .l_whence = SEEK_SET};
    return fd >= 0 && fcntl(fd, F_GETLK, &lock) == 0 && lock.l_type != F_UNLCK ? lock.l_pid : 0;
}

static gboolean claim_card(int fd)
{
    struct flock lock = {.l_type = F_WRLCK, .l_whence = SEEK_SET};
    if (fd < 0 || fcntl(fd, F_SETLK, &lock) != 0)
        return FALSE;
    char text[32];
    int length = g_snprintf(text, sizeof text, "%ld\n", (long)getpid());
    if (ftruncate(fd, 0) != 0 || write(fd, text, (size_t)length) != length)
        g_printerr("desk: can't write the pid file\n");
    return TRUE;
}

static gboolean on_usr1(gpointer data)
{
    (void)data;
    if (with_card)
        card_toggle();
    return G_SOURCE_CONTINUE;
}

static gboolean on_usr2(gpointer data)
{
    (void)data;
    if (with_card)
        card_come_here();
    return G_SOURCE_CONTINUE;
}

static void no_notifications(void)
{
    if (!with_card) {
        with_notifications = FALSE;
        gtk_main_quit();
    }
}

int main(int argc, char **argv)
{
    int pidfile = open_pidfile();
    if (argc == 3 && !strcmp(argv[1], "todo") && (!strcmp(argv[2], "toggle") || !strcmp(argv[2], "here"))) {
        gboolean toggle = !strcmp(argv[2], "toggle");
        pid_t pid = card_pid(pidfile);
        if (pid > 0)
            return kill(pid, toggle ? SIGUSR1 : SIGUSR2) ? 1 : 0;
        if (!toggle)
            return 0;
        with_notifications = FALSE;
    } else {
        for (int i = 1; i < argc; i++) {
            if (!strcmp(argv[i], "--no-card")) {
                with_card = FALSE;
            } else if (!strcmp(argv[i], "--no-notifications")) {
                with_notifications = FALSE;
            } else {
                gboolean help = !strcmp(argv[i], "--help") || !strcmp(argv[i], "-h");
                (help ? g_print : g_printerr)("%s", USAGE);
                return help ? 0 : 2;
            }
        }
    }
    if (!with_card && !with_notifications) {
        g_printerr("desk: nothing to run\n");
        return 2;
    }

    /* Nothing here is for screen readers or remote files; both cost memory. */
    g_setenv("NO_AT_BRIDGE", "1", FALSE);
    g_setenv("GIO_USE_VFS", "local", FALSE);
    if (!gtk_init_check(NULL, NULL)) {
        g_printerr("desk: no display\n");
        return 1;
    }
    /* before the pid is published: an unhandled SIGUSR1 kills */
    g_unix_signal_add(SIGUSR1, on_usr1, NULL);
    g_unix_signal_add(SIGUSR2, on_usr2, NULL);

    if (with_card && !claim_card(pidfile)) {
        g_printerr("desk: the card is already running\n");
        with_card = FALSE;
        if (!with_notifications)
            return 0;
    }
    if (with_card)
        card_start();
    gboolean wanted_only_notifications = !with_card;
    if (with_notifications)
        notify_start(no_notifications);
    gtk_main();
    return wanted_only_notifications && !with_notifications ? 1 : 0;
}
