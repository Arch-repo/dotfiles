#include "shell.h"
#include "glass.h"
#include "size_bin.h"
#include "monitor.h"
#include "motion.h"
#include <gtk4-layer-shell.h>

static void outside_pressed(GtkGestureClick *gesture, int count, double x, double y, gpointer data) {
    (void)gesture; (void)count; (void)x; (void)y;
    menu_close(data);
}

#define OPENING_PAINT_KEY "anto-menu-opening-paint"
typedef struct {
    MenuApp *app;
    GdkFrameClock *clock;
    gulong handler;
} OpeningPaint;

static void opening_paint_free(gpointer data) {
    OpeningPaint *paint = data;
    if (paint->handler && g_signal_handler_is_connected(paint->clock, paint->handler))
        g_signal_handler_disconnect(paint->clock, paint->handler);
    g_clear_object(&paint->clock);
    g_free(paint);
}

static void cancel_present(MenuApp *app) {
    if (app->window_motion)
        g_object_set_data(G_OBJECT(app->window_motion), OPENING_PAINT_KEY, NULL);
    if (app->present_source && app->window_motion) {
        gtk_widget_remove_tick_callback(app->window_motion, app->present_source);
        app->present_source = 0;
    }
    app->opening_pending = FALSE;
}

void menu_motion_cancel(MenuApp *app) {
    if (!app) return;
    cancel_present(app);
    if (app->scroll_source) {
        g_source_remove(app->scroll_source);
        app->scroll_source = 0;
    }
    if (app->window_motion) anto_motion_finish(app->window_motion);
    if (app->header_motion) anto_motion_finish(app->header_motion);
    if (app->content_motion) anto_motion_finish(app->content_motion);
}

static gboolean present_frame(GtkWidget *widget, GdkFrameClock *clock, gpointer data) {
    (void)clock;
    MenuApp *app = data;
    app->present_source = 0;
    app->opening_pending = FALSE;
    if (!app->closing && !app->closing_animation)
        anto_motion_animate(widget, 0, 0, 1, 1, 360);
    return G_SOURCE_REMOVE;
}

static void opening_painted(GdkFrameClock *clock, gpointer data) {
    OpeningPaint *paint = data;
    MenuApp *app = paint->app;
    GtkWidget *widget = app->window_motion;
    /* The expensive first render is complete. Start on the following frame so
     * shader setup and the initial Wayland buffer cannot consume the entrance. */
    g_signal_handler_disconnect(clock, paint->handler);
    paint->handler = 0;
    g_object_set_data(G_OBJECT(widget), OPENING_PAINT_KEY, NULL);
    if (app->opening_pending && !app->present_source &&
        !app->closing && !app->closing_animation)
        app->present_source = gtk_widget_add_tick_callback(widget, present_frame, app, NULL);
}

static void motion_mapped(GtkWidget *widget, gpointer data) {
    MenuApp *app = data;
    if (!app->opening_pending || app->present_source ||
        g_object_get_data(G_OBJECT(widget), OPENING_PAINT_KEY)) return;
    GdkFrameClock *clock = gtk_widget_get_frame_clock(widget);
    if (!clock) {
        app->present_source = gtk_widget_add_tick_callback(widget, present_frame, app, NULL);
        return;
    }
    OpeningPaint *paint = g_new0(OpeningPaint, 1);
    paint->app = app;
    paint->clock = g_object_ref(clock);
    paint->handler = g_signal_connect_after(clock, "after-paint", G_CALLBACK(opening_painted), paint);
    g_object_set_data_full(G_OBJECT(widget), OPENING_PAINT_KEY, paint, opening_paint_free);
    gtk_widget_queue_draw(widget);
}

static void motion_unmapped(GtkWidget *widget, gpointer data) {
    (void)widget;
    MenuApp *app = data;
    cancel_present(app);
}

static void motion_finished(GtkWidget *widget, gpointer data) {
    (void)widget;
    MenuApp *app = data;
    if (!app->closing_animation || !app->window) return;
    app->closing_animation = FALSE;
    app->close_ready = TRUE;
    menu_motion_cancel(app);
    if (!app->in_close_request) gtk_window_close(app->window);
}

void menu_motion_present(MenuApp *app) {
    if (!app || !app->window || !app->window_motion || app->closing) return;
    gboolean was_closing = app->closing_animation;
    app->closing_animation = FALSE;
    app->close_ready = FALSE;
    gtk_widget_set_sensitive(app->panel, TRUE);
    if (gtk_layer_is_layer_window(app->window))
        gtk_layer_set_keyboard_mode(app->window, GTK_LAYER_SHELL_KEYBOARD_MODE_EXCLUSIVE);
    if (gtk_widget_get_mapped(app->window_motion)) {
        if (was_closing)
            anto_motion_animate(app->window_motion, 0, 0, 1, 1, 300);
        return;
    }
    cancel_present(app);
    if (!anto_motion_enabled(app->window_motion)) {
        anto_motion_set(app->window_motion, 0, 0, 1, 1);
        return;
    }
    /* A fully empty first render never attaches the initial Wayland buffer.
     * Keep a sub-visible node so the layer maps and its first frame can run. */
    anto_motion_set(app->window_motion, 0, 18, 0.965, 0.001);
    app->opening_pending = TRUE;
}

void menu_motion_close(MenuApp *app) {
    if (!app || !app->window || app->closing || app->closing_animation || app->close_ready) return;
    cancel_present(app);
    if (!app->window_motion || !gtk_widget_get_mapped(app->window_motion) ||
        !anto_motion_enabled(app->window_motion)) {
        app->close_ready = TRUE;
        if (!app->in_close_request) gtk_window_close(app->window);
        return;
    }
    app->closing_animation = TRUE;
    gtk_widget_set_sensitive(app->panel, FALSE);
    if (gtk_layer_is_layer_window(app->window))
        gtk_layer_set_keyboard_mode(app->window, GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
    anto_motion_animate(app->window_motion, 0, 8, 0.98, 0, 180);
}

void menu_build_window(MenuApp *app) {
    load_css();
    app->rail_buttons = g_ptr_array_new();
    app->window = GTK_WINDOW(gtk_application_window_new(app->application));
    gtk_window_set_title(app->window, "Anto Desktop");
    gtk_window_set_decorated(app->window, FALSE);
    gtk_window_set_resizable(app->window, TRUE);
    gtk_widget_add_css_class(GTK_WIDGET(app->window), "anto-menu-window");
    if (anto_layer_shell_supported(gdk_display_get_default())) {
        gtk_layer_init_for_window(app->window);
        gtk_layer_set_namespace(app->window, "anto426-menu");
        gtk_layer_set_layer(app->window, GTK_LAYER_SHELL_LAYER_OVERLAY);
        gtk_layer_set_keyboard_mode(app->window, GTK_LAYER_SHELL_KEYBOARD_MODE_EXCLUSIVE);
        gtk_layer_set_exclusive_zone(app->window, -1);
        for (int edge = 0; edge < GTK_LAYER_SHELL_EDGE_ENTRY_NUMBER; edge++)
            gtk_layer_set_anchor(app->window, edge, TRUE);
    } else gtk_window_fullscreen(app->window);

    app->overlay = gtk_overlay_new();
    gtk_window_set_child(app->window, app->overlay);
    GtkWidget *backdrop = anto_ui_stack(GTK_ORIENTATION_VERTICAL, 0, "menu-backdrop");
    gtk_widget_set_hexpand(backdrop, TRUE);
    gtk_widget_set_vexpand(backdrop, TRUE);
    gtk_overlay_set_child(GTK_OVERLAY(app->overlay), backdrop);
    GtkGesture *outside = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(outside), 0);
    g_signal_connect(outside, "pressed", G_CALLBACK(outside_pressed), app);
    gtk_widget_add_controller(backdrop, GTK_EVENT_CONTROLLER(outside));

    app->deck = gtk_overlay_new();
    gtk_widget_set_size_request(app->deck, ANTO_SIZE_MENU_WIDTH, ANTO_SIZE_MENU_HEIGHT);
    gtk_widget_set_halign(app->deck, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(app->deck, GTK_ALIGN_CENTER);
    gtk_widget_set_overflow(app->deck, GTK_OVERFLOW_HIDDEN);
    gtk_overlay_set_child(GTK_OVERLAY(app->deck), anto_ui_stack(GTK_ORIENTATION_VERTICAL, 0, NULL));
    gtk_overlay_add_overlay(GTK_OVERLAY(app->overlay), app->deck);
    app->panel = anto_ui_stack(GTK_ORIENTATION_HORIZONTAL, 0, "anto-menu-panel");
    gtk_widget_set_overflow(app->panel, GTK_OVERFLOW_HIDDEN);
    gtk_widget_set_size_request(app->panel, ANTO_SIZE_MENU_WIDTH - 2 * ANTO_SIZE_PANEL_INSET,
                               ANTO_SIZE_MENU_HEIGHT - 2 * ANTO_SIZE_PANEL_INSET);
    GtkWidget *bounds = anto_size_bin_new(app->panel, ANTO_SIZE_MENU_WIDTH, ANTO_SIZE_MENU_HEIGHT);
    g_object_set_data(G_OBJECT(app->deck), "panel-bounds", bounds);
    app->window_motion = anto_motion_bin_new(bounds);
    gtk_overlay_add_overlay(GTK_OVERLAY(app->deck), app->window_motion);
    g_signal_connect(app->window_motion, "map", G_CALLBACK(motion_mapped), app);
    g_signal_connect(app->window_motion, "unmap", G_CALLBACK(motion_unmapped), app);
    g_signal_connect(app->window_motion, "finished", G_CALLBACK(motion_finished), app);
    app->nav_rail = menu_ui_sidebar(app);
    GtkWidget *rail_bounds = anto_size_bin_new(app->nav_rail, ANTO_SIZE_SIDEBAR_WIDTH, 0);
    gtk_widget_set_hexpand(rail_bounds, FALSE);
    g_object_set_data(G_OBJECT(app->deck), "rail-bounds", rail_bounds);
    gtk_box_append(GTK_BOX(app->panel), rail_bounds);
    GtkWidget *main = anto_ui_stack(GTK_ORIENTATION_VERTICAL, ANTO_SPACING_LG, "menu-main");
    gtk_widget_set_hexpand(main, TRUE);
    gtk_widget_set_overflow(main, GTK_OVERFLOW_HIDDEN);
    gtk_box_append(GTK_BOX(app->panel), main);
    app->header_motion = anto_motion_bin_new(menu_ui_header(app));
    gtk_box_append(GTK_BOX(main), app->header_motion);
    app->content_motion = anto_motion_bin_new(menu_ui_content(app));
    GtkWidget *content = anto_size_bin_new(app->content_motion, 0, 0);
    gtk_widget_set_vexpand(content, TRUE);
    gtk_box_append(GTK_BOX(main), content);
    app->context_rail = menu_ui_status(app);
    gtk_box_append(GTK_BOX(main), app->context_rail);
    app->footer = anto_ui_text("", "menu-footer", 1);
    gtk_box_append(GTK_BOX(main), app->footer);
    menu_context_start(app);
    anto_glass_bind(app->window, app->panel, ANTO_RADIUS_PANEL);
    GtkEventController *keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(key_pressed), app);
    gtk_widget_add_controller(GTK_WIDGET(app->window), keys);
}
