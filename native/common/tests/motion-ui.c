#include "motion.h"
#include <gtk/gtk.h>
#include <string.h>

/* Exercise the production motion widget on rendered GTK frames. */
typedef struct { double r, g, b; } Paint;
static void paint(GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data) {
    (void)area;
    Paint *colour = data;
    cairo_set_source_rgb(cr, colour->r, colour->g, colour->b);
    cairo_rectangle(cr, 0, 0, width, height);
    cairo_fill(cr);
}
static void settle(guint milliseconds) {
    gint64 until = g_get_monotonic_time() + milliseconds * 1000;
    do {
        while (g_main_context_iteration(NULL, FALSE));
        g_usleep(1000);
    } while (g_get_monotonic_time() < until);
}
static void pixel(GtkWidget *widget, GtkWindow *window, guchar rgba[4]) {
    GdkPaintable *paintable = gtk_widget_paintable_new(widget);
    GtkSnapshot *snapshot = gtk_snapshot_new();
    int width = gtk_widget_get_width(widget), height = gtk_widget_get_height(widget);
    g_assert_cmpint(width, >, 0); g_assert_cmpint(height, >, 0);
    gdk_paintable_snapshot(paintable, snapshot, width, height);
    GskRenderNode *node = gtk_snapshot_free_to_node(snapshot);
    if (!node) {
        memset(rgba, 0, 4);
        g_object_unref(paintable);
        return;
    }
    graphene_rect_t viewport = GRAPHENE_RECT_INIT(0, 0, width, height);
    GdkTexture *texture = gsk_renderer_render_texture(gtk_native_get_renderer(GTK_NATIVE(window)), node, &viewport);
    g_assert_nonnull(texture);
    GdkTextureDownloader *download = gdk_texture_downloader_new(texture);
    gdk_texture_downloader_set_format(download, GDK_MEMORY_R8G8B8A8);
    gsize stride = 0;
    GBytes *bytes = gdk_texture_downloader_download_bytes(download, &stride);
    const guchar *pixels = g_bytes_get_data(bytes, NULL);
    memcpy(rgba, pixels + (height / 2) * stride + (width / 2) * 4, 4);
    g_bytes_unref(bytes); gdk_texture_downloader_free(download);
    g_object_unref(texture); gsk_render_node_unref(node); g_object_unref(paintable);
}
static void finished(GtkWidget *widget, gpointer data) {
    (void)widget;
    ++*(guint *)data;
}
int main(void) {
    if (!gtk_init_check()) return 77;
    g_log_set_always_fatal(G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL);
    GtkSettings *settings = gtk_settings_get_default();
    g_object_set(settings, "gtk-enable-animations", TRUE, NULL);
    Paint colour = {1, 0, 0};
    GtkWidget *area = gtk_drawing_area_new();
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(area), paint, &colour, NULL);
    gtk_widget_set_size_request(area, 400, 240);
    GtkWidget *motion = anto_motion_bin_new(area);
    GtkWidget *window = gtk_window_new();
    g_object_ref(window);
    gtk_window_set_default_size(GTK_WINDOW(window), 400, 240);
    gtk_window_set_child(GTK_WINDOW(window), motion);
    g_object_ref(motion);
    guint completions = 0;
    g_signal_connect(motion, "finished", G_CALLBACK(finished), &completions);
    gtk_window_present(GTK_WINDOW(window));
    settle(150);
    guchar rgba[4]; pixel(motion, GTK_WINDOW(window), rgba);
    g_assert_cmpint(rgba[0], >, 245); g_assert_cmpint(rgba[2], <, 5);
    /* Picking and compositor-facing geometry must follow the displayed
     * transform, rather than retain an invisible untransformed hit target. */
    anto_motion_set(motion, 20, 10, .9, 1); settle(50);
    graphene_rect_t child_bounds;
    g_assert_true(gtk_widget_compute_bounds(area, motion, &child_bounds));
    double allocated_width = gtk_widget_get_width(motion);
    double allocated_height = gtk_widget_get_height(motion);
    g_assert_cmpfloat_with_epsilon(child_bounds.origin.x, 20 + .05 * allocated_width, .5);
    g_assert_cmpfloat_with_epsilon(child_bounds.origin.y, 10 + .05 * allocated_height, .5);
    g_assert_cmpfloat_with_epsilon(child_bounds.size.width, .9 * allocated_width, .5);
    g_assert_cmpfloat_with_epsilon(child_bounds.size.height, .9 * allocated_height, .5);
    anto_motion_set(motion, 0, 0, 1, 1); settle(30);

    /* The rendered alpha must pass through intermediate values, not jump. */
    anto_motion_set(motion, 0, 0, 1, 0);
    anto_motion_animate(motion, 0, 0, 1, 1, 600);
    g_assert_true(anto_motion_running(motion));
    settle(80); pixel(motion, GTK_WINDOW(window), rgba);
    g_assert_cmpint(rgba[3], >, 0); g_assert_cmpint(rgba[3], <, 255);
    /* Retarget while the original entrance is in flight. */
    anto_motion_animate(motion, 0, 0, 1, 0.25, 160);
    settle(350);
    g_assert_false(anto_motion_running(motion));
    pixel(motion, GTK_WINDOW(window), rgba);
    g_assert_cmpint(rgba[3], >=, 61); g_assert_cmpint(rgba[3], <=, 66);
    guint settled = completions; settle(100); g_assert_cmpuint(completions, ==, settled);

    /* Old content remains available while the live child becomes a new page. */
    anto_motion_set(motion, 0, 0, 1, 1); settle(60);
    anto_motion_capture(motion);
    colour.r = 0; colour.b = 1; gtk_widget_queue_draw(area);
    anto_motion_reveal(motion, 1);
    g_assert_true(anto_motion_running(motion));
    settle(45); pixel(motion, GTK_WINDOW(window), rgba);
    g_assert_cmpint(rgba[0], >, 5); g_assert_cmpint(rgba[2], >, 5);
    settle(650); g_assert_false(anto_motion_running(motion));
    pixel(motion, GTK_WINDOW(window), rgba);
    g_assert_cmpint(rgba[0], <, 5); g_assert_cmpint(rgba[2], >, 245);

    /* Reduced motion finishes synchronously and leaves no pending ticks. */
    g_object_set(settings, "gtk-enable-animations", FALSE, NULL);
    g_assert_false(anto_motion_enabled(motion));
    anto_motion_set(motion, 10, 8, .9, 0);
    anto_motion_animate(motion, 0, 0, 1, 1, 1000);
    g_assert_false(anto_motion_running(motion));
    settle(30); pixel(motion, GTK_WINDOW(window), rgba);
    g_assert_cmpint(rgba[2], >, 245); g_assert_cmpint(rgba[3], >, 245);
    settled = completions; settle(100); g_assert_cmpuint(completions, ==, settled);

    /* Unmapping/destroying in the middle of an animation must stop work. */
    g_object_set(settings, "gtk-enable-animations", TRUE, NULL);
    anto_motion_animate(motion, 30, 20, .9, .1, 1000);
    g_assert_true(anto_motion_running(motion));
    gtk_widget_set_visible(window, FALSE); settle(30);
    g_assert_false(anto_motion_running(motion));
    settled = completions; settle(100); g_assert_cmpuint(completions, ==, settled);
    gtk_window_destroy(GTK_WINDOW(window));
    g_object_unref(motion); g_object_unref(window); settle(100);
    /* Use a fresh native surface. GTK 4.24's nested-Wayland frame timing can
     * warn while remapping the same window, independently of the wrapper. */
    area = gtk_drawing_area_new();
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(area), paint, &colour, NULL);
    gtk_widget_set_size_request(area, 400, 240);
    motion = anto_motion_bin_new(area);
    window = gtk_window_new(); g_object_ref(window);
    gtk_window_set_child(GTK_WINDOW(window), motion); g_object_ref(motion);
    gtk_window_present(GTK_WINDOW(window)); settle(100);
    anto_motion_set(motion, 0, 0, 1, 1);
    anto_motion_animate(motion, 0, 0, 1, 0, 1000);
    gtk_window_destroy(GTK_WINDOW(window)); settle(100);
    g_assert_false(anto_motion_running(motion));
    g_object_unref(motion); g_object_unref(window);
    g_print("motion UI: rendered interpolation, retarget, cached page crossfade, reduced motion, finite completion, unmap and destroy passed\n");
    return 0;
}
