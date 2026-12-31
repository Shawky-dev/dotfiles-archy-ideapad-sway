#include <string.h>

#include "logic.h"

static void check_markup(const char *in, const char *out)
{
    char *got = logic_clean_markup(in);
    g_assert_cmpstr(got, ==, out);
    g_free(got);
}

static void markup(void)
{
    check_markup("  plain  \n", "plain");
    check_markup("<b>bold</b> <i>it</i>", "<b>bold</b> <i>it</i>");
    check_markup("<img src='a'/>text", "text");
    check_markup("<a href=\"x\">link</a>", "<u>link</u>");
    check_markup("<span font='monospace'>x</span>", "<span font='Iosevka Nerd Font Mono'>x</span>");
    check_markup("<span font=\"monospace\">x</span>", "<span font='Iosevka Nerd Font Mono'>x</span>");
    check_markup("a < b & c", "a &lt; b &amp; c");
    check_markup("<b>unclosed", "&lt;b&gt;unclosed");
    check_markup("", "");
}

static void check_title(const char *in, int urgency, const char *title, const char *glyph)
{
    char found[7];
    char *got = logic_split_title(in, urgency, found);
    g_assert_cmpstr(got, ==, title);
    g_assert_cmpstr(found, ==, glyph);
    g_free(got);
}

static void titles(void)
{
    check_title("\U000f057e volume", LOW, "volume", "\U000f057e");
    check_title("\uf001 two \uf002", NORMAL, "two", "\uf001");
    check_title("System", NORMAL, "System", "\U000f035b");
    check_title("Calendar", LOW, "Calendar", "\U000f00ed");
    check_title(" hello ", NORMAL, "hello", "\U000f009a");
    check_title("", CRITICAL, "", "\U000f0026");
}

static void check_age(double seconds, int count, const char *out)
{
    char *got = logic_age(seconds, count);
    g_assert_cmpstr(got, ==, out);
    g_free(got);
}

static void ages(void)
{
    check_age(0, 1, "now");
    check_age(59.9, 1, "now");
    check_age(60, 1, "1m");
    check_age(3599, 1, "59m");
    check_age(7300, 1, "2h");
    check_age(130, 3, "×3 2m");
}

static void ordering(void)
{
    const OrderKey keys[] = {
        {FALSE, NORMAL, 1, FALSE}, {TRUE, LOW, 9, FALSE},     {FALSE, CRITICAL, 2, FALSE},
        {FALSE, NORMAL, 3, FALSE}, {FALSE, NORMAL, 4, FALSE}, {FALSE, LOW, 5, FALSE},
        {FALSE, NORMAL, 6, TRUE},  {FALSE, NORMAL, 7, FALSE},
    };
    size_t order[8], more;
    size_t n = logic_order(keys, 8, 5, order, &more);
    const size_t want[] = {2, 7, 6, 5, 4, 3};
    g_assert_cmpuint(n, ==, 6);
    g_assert_cmpuint(more, ==, 2);
    for (size_t i = 0; i < n; i++)
        g_assert_cmpuint(order[i], ==, want[i]);
    g_assert_cmpuint(logic_order(keys, 0, 5, order, &more), ==, 0);
    g_assert_cmpuint(more, ==, 0);
}

static void images(void)
{
    g_assert_true(logic_image_valid(2, 2, 8, TRUE, 8, 16));
    g_assert_true(logic_image_valid(2, 2, 8, FALSE, 8, 14)); /* last row may be short */
    g_assert_false(logic_image_valid(2, 2, 8, TRUE, 8, 15));
    g_assert_false(logic_image_valid(0, 2, 8, TRUE, 8, 16));
    g_assert_false(logic_image_valid(2, -1, 8, TRUE, 8, 16));
    g_assert_false(logic_image_valid(2, 2, -8, TRUE, 8, 16));
    g_assert_false(logic_image_valid(2, 2, 4, TRUE, 8, 16)); /* rows overlap */
    g_assert_false(logic_image_valid(2, 2, 8, TRUE, 16, 16));
    g_assert_false(logic_image_valid(G_MAXINT32, G_MAXINT32, G_MAXINT32, TRUE, 8, 16));
    g_assert_false(logic_image_valid(8192, 8192, G_MAXINT32, TRUE, 8, 1 << 20));
    g_assert_false(logic_image_valid(1, 8192, 1 << 19, TRUE, 8, 100)); /* would wrap in 32 bits */
}

static void todo(void)
{
    GArray *tasks = logic_parse_todo("# Todo\r\n- [x] done one\r\n- [ ] first\n- [X] done two\n"
                                     "  - [ ] indented\n- [-] no\n- [ ]no space\n- [ ] \n- [ ] last");
    const char *text[] = {"first", "", "last", "done one", "done two"};
    g_assert_cmpuint(tasks->len, ==, 5);
    for (guint i = 0; i < tasks->len; i++) {
        g_assert_cmpstr(g_array_index(tasks, Task, i).text, ==, text[i]);
        g_assert_cmpint(g_array_index(tasks, Task, i).done, ==, i >= 3);
    }
    g_array_unref(tasks);
    tasks = logic_parse_todo("- [ ] bad \xff byte\n");
    g_assert_cmpuint(tasks->len, ==, 1);
    g_assert_true(g_utf8_validate(g_array_index(tasks, Task, 0).text, -1, NULL));
    g_array_unref(tasks);
    tasks = logic_parse_todo("");
    g_assert_cmpuint(tasks->len, ==, 0);
    g_array_unref(tasks);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/markup", markup);
    g_test_add_func("/title", titles);
    g_test_add_func("/age", ages);
    g_test_add_func("/order", ordering);
    g_test_add_func("/image", images);
    g_test_add_func("/todo", todo);
    return g_test_run();
}
