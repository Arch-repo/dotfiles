#include "widgets.h"
#include <math.h>

typedef struct {
  GtkWidget *machine, *subtitle, *rings_canvas;
  double fractions[3];
} View;

static void draw_rings(GtkDrawingArea *area, cairo_t *cr, int width, int height,
                       gpointer data) {
  View *v = data;
  if (width <= 30 || height <= 30)
    return;

  GdkRGBA accent;
  gtk_widget_get_color(GTK_WIDGET(area), &accent);
  double glow_r = CLAMP(0.98 * 0.82 + accent.red * 0.18, 0.0, 1.0);
  double glow_g = CLAMP(0.86 * 0.82 + accent.green * 0.18, 0.0, 1.0);
  double glow_b = CLAMP(0.68 * 0.82 + accent.blue * 0.18, 0.0, 1.0);

  const char *names[3] = {"CPU", "RAM", "SSD"};
  /* Leave a small margin on the right so the bottom-right button never overlaps */
  double usable_w = MAX(60.0, (double)width - 28.0);
  double step = usable_w / 3.0;
  double radius = MIN(step * 0.36, (double)height * 0.36);
  radius = CLAMP(radius, 24.0, 42.0);
  double stroke = 6.0;
  double cy = height * 0.50;

  /* 240-degree arc from 150 deg to 390 deg */
  double start_angle = 150.0 * (G_PI / 180.0);
  double sweep_angle = 240.0 * (G_PI / 180.0);

  cairo_select_font_face(cr, "sans-serif", CAIRO_FONT_SLANT_NORMAL,
                         CAIRO_FONT_WEIGHT_BOLD);

  for (int i = 0; i < 3; i++) {
    double cx = i * step + step * 0.5 + 6.0;
    double frac = CLAMP(v->fractions[i], 0.0, 1.0);

    /* 1. Subtle inner glass disc */
    cairo_save(cr);
    cairo_arc(cr, cx, cy, radius - stroke * 0.9, 0, 2 * G_PI);
    cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.045);
    cairo_fill(cr);
    cairo_restore(cr);

    /* 2. Background track arc */
    cairo_save(cr);
    cairo_set_line_width(cr, stroke);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.16);
    cairo_arc(cr, cx, cy, radius, start_angle, start_angle + sweep_angle);
    cairo_stroke(cr);
    cairo_restore(cr);

    /* 3. Filled ColorOS 17 warm champagne-ivory arc + soft tip glow */
    double active_frac = MAX(frac, 0.03);
    double end_angle = start_angle + sweep_angle * active_frac;
    double tip_x = cx + cos(end_angle) * radius;
    double tip_y = cy + sin(end_angle) * radius;

    /* Soft Gaussian glow around the arc's leading tip */
    cairo_save(cr);
    cairo_pattern_t *bloom =
        cairo_pattern_create_radial(tip_x, tip_y, 0.0, tip_x, tip_y, 11.0);
    cairo_pattern_add_color_stop_rgba(bloom, 0.00, 1.0, 0.97, 0.88, 0.30);
    cairo_pattern_add_color_stop_rgba(bloom, 0.35, glow_r, glow_g, glow_b,
                                      0.16);
    cairo_pattern_add_color_stop_rgba(bloom, 0.72, glow_r, glow_g, glow_b,
                                      0.03);
    cairo_pattern_add_color_stop_rgba(bloom, 1.00, glow_r, glow_g, glow_b,
                                      0.0);
    cairo_set_source(cr, bloom);
    cairo_arc(cr, tip_x, tip_y, 11.0, 0, 2 * G_PI);
    cairo_fill(cr);
    cairo_pattern_destroy(bloom);
    cairo_restore(cr);

    /* Warm gradient arc */
    cairo_save(cr);
    cairo_set_line_width(cr, stroke);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_pattern_t *grad = cairo_pattern_create_linear(
        cx - radius, cy + radius, cx + radius, cy - radius);
    cairo_pattern_add_color_stop_rgba(grad, 0.0, glow_r * 0.92, glow_g * 0.88,
                                      glow_b * 0.82, 0.90);
    cairo_pattern_add_color_stop_rgba(grad, 0.65, glow_r, glow_g, glow_b, 0.97);
    cairo_pattern_add_color_stop_rgba(grad, 1.0, 1.0, 0.99, 0.95, 1.0);
    cairo_set_source(cr, grad);
    cairo_arc(cr, cx, cy, radius, start_angle, end_angle);
    cairo_stroke(cr);
    cairo_pattern_destroy(grad);
    cairo_restore(cr);

    /* 4. Center percentage text */
    char pct[16];
    g_snprintf(pct, sizeof(pct), "%.0f%%", frac * 100.0);
    cairo_text_extents_t ext;
    cairo_set_font_size(cr, 15.5);
    cairo_text_extents(cr, pct, &ext);
    cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.95);
    cairo_move_to(cr, cx - (ext.width / 2.0 + ext.x_bearing), cy + 3.0);
    cairo_show_text(cr, pct);

    /* 5. Bottom metric label (CPU / RAM / SSD) */
    cairo_set_font_size(cr, 10.5);
    cairo_text_extents(cr, names[i], &ext);
    cairo_set_source_rgba(cr, glow_r, glow_g, glow_b, 0.86);
    cairo_move_to(cr, cx - (ext.width / 2.0 + ext.x_bearing),
                  cy + radius * 0.78 + 4.0);
    cairo_show_text(cr, names[i]);
  }
}

static void open_hardware(GtkButton *button, gpointer data) {
  (void)button;
  (void)data;
  widget_open_menu("hardware");
}

static void update(WidgetStore *s, guint fields, GtkWidget *root) {
  if (!(fields & W_CHANGED_HARDWARE))
    return;
  View *v = g_object_get_data(G_OBJECT(root), "view");
  widget_label(v->machine, s->machine);
  g_autofree char *sub = g_strdup_printf(
      "%s  ·  %s", s->memory_text ? s->memory_text : "—",
      s->battery_text ? s->battery_text : "—");
  widget_label(v->subtitle, sub);

  v->fractions[0] = CLAMP(s->cpu, 0.0, 1.0);
  v->fractions[1] = CLAMP(s->memory, 0.0, 1.0);
  v->fractions[2] = CLAMP(s->disk, 0.0, 1.0);
  gtk_widget_queue_draw(v->rings_canvas);
}

GtkWidget *widget_system_new(WidgetStore *s) {
  View *v = g_new0(View, 1);
  GtkWidget *overlay = gtk_overlay_new();
  gtk_widget_set_hexpand(overlay, TRUE);
  gtk_widget_set_vexpand(overlay, TRUE);

  GtkWidget *root =
      anto_ui_stack(GTK_ORIENTATION_VERTICAL, ANTO_SPACING_XS, "widget-system");
  gtk_widget_set_hexpand(root, TRUE);
  gtk_widget_set_vexpand(root, TRUE);

  GtkWidget *header = anto_ui_stack(GTK_ORIENTATION_VERTICAL, 2,
                                    "widget-media-header");
  v->machine = anto_ui_text(s->machine, "widget-media-title", 1);
  gtk_label_set_xalign(GTK_LABEL(v->machine), 0.5f);
  gtk_widget_set_halign(v->machine, GTK_ALIGN_CENTER);

  v->subtitle = anto_ui_text("", "widget-media-artist", 1);
  gtk_label_set_xalign(GTK_LABEL(v->subtitle), 0.5f);
  gtk_widget_set_halign(v->subtitle, GTK_ALIGN_CENTER);

  gtk_box_append(GTK_BOX(header), v->machine);
  gtk_box_append(GTK_BOX(header), v->subtitle);
  gtk_box_append(GTK_BOX(root), header);
  g_object_set_data(G_OBJECT(overlay), "custom-drag-header", header);

  v->rings_canvas = gtk_drawing_area_new();
  gtk_widget_add_css_class(v->rings_canvas, "widget-spectrum-bars");
  gtk_widget_set_hexpand(v->rings_canvas, TRUE);
  gtk_widget_set_vexpand(v->rings_canvas, TRUE);
  gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(v->rings_canvas), 108);
  gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(v->rings_canvas), draw_rings,
                                 v, NULL);
  gtk_box_append(GTK_BOX(root), v->rings_canvas);
  gtk_overlay_set_child(GTK_OVERLAY(overlay), root);

  /* Consistent bottom-right action button */
  GtkWidget *open =
      anto_ui_icon_button("computer-symbolic", "Apri risorse di sistema");
  gtk_widget_set_focusable(open, FALSE);
  gtk_widget_set_halign(open, GTK_ALIGN_END);
  gtk_widget_set_valign(open, GTK_ALIGN_END);
  gtk_widget_add_css_class(open, "widget-media-output");
  g_signal_connect(open, "clicked", G_CALLBACK(open_hardware), NULL);
  gtk_overlay_add_overlay(GTK_OVERLAY(overlay), open);

  g_object_set_data_full(G_OBJECT(overlay), "view", v, g_free);
  g_signal_connect_object(s, "changed", G_CALLBACK(update), overlay, 0);
  update(s, W_CHANGED_HARDWARE, overlay);
  return overlay;
}

WIDGET_DECLARE(system, "Il tuo computer", "computer-symbolic",
               "CPU, memoria, disco e batteria", "hardware", "scheda_macchina",
               440, 232, TRUE, FALSE, 80, W_CHANGED_HARDWARE,
               widget_system_new);
