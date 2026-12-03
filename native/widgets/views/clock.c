#include "widgets.h"
#include <math.h>

typedef struct {
  GtkWidget *time, *date, *week_canvas;
  int current_dow; /* 1 = Mon .. 7 = Sun */
  int day_numbers[7];
} View;

static void rounded_pill(cairo_t *cr, double x, double y, double w, double h,
                         double r) {
  if (w <= 0 || h <= 0)
    return;
  r = MIN(r, MIN(w / 2.0, h / 2.0));
  cairo_new_sub_path(cr);
  cairo_arc(cr, x + w - r, y + r, r, -G_PI_2, 0);
  cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI_2);
  cairo_arc(cr, x + r, y + h - r, r, G_PI_2, G_PI);
  cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI_2);
  cairo_close_path(cr);
}

static void draw_week_strip(GtkDrawingArea *area, cairo_t *cr, int width,
                            int height, gpointer data) {
  View *v = data;
  if (width <= 20 || height <= 10)
    return;

  GdkRGBA accent;
  gtk_widget_get_color(GTK_WIDGET(area), &accent);
  double glow_r = CLAMP(0.98 * 0.82 + accent.red * 0.18, 0.0, 1.0);
  double glow_g = CLAMP(0.86 * 0.82 + accent.green * 0.18, 0.0, 1.0);
  double glow_b = CLAMP(0.68 * 0.82 + accent.blue * 0.18, 0.0, 1.0);

  const char *labels[7] = {"LUN", "MAR", "MER", "GIO", "VEN", "SAB", "DOM"};
  double step = (double)width / 7.0;

  cairo_select_font_face(cr, "sans-serif", CAIRO_FONT_SLANT_NORMAL,
                         CAIRO_FONT_WEIGHT_BOLD);

  for (int i = 0; i < 7; i++) {
    gboolean is_today = ((i + 1) == v->current_dow);
    double cx = i * step + step * 0.5;
    double pill_w = MIN(step - 4.0, 38.0);
    double pill_h = MIN((double)height - 4.0, 42.0);
    double px = cx - pill_w * 0.5;
    double py = (height - pill_h) * 0.5;

    if (is_today) {
      /* Soft warm Gaussian glow behind today's pill */
      cairo_save(cr);
      cairo_translate(cr, cx, height * 0.5);
      cairo_scale(cr, pill_w * 0.72, pill_h * 0.58);
      cairo_pattern_t *bloom =
          cairo_pattern_create_radial(0, 0, 0.0, 0, 0, 1.0);
      cairo_pattern_add_color_stop_rgba(bloom, 0.0, glow_r, glow_g, glow_b,
                                        0.26);
      cairo_pattern_add_color_stop_rgba(bloom, 0.45, glow_r, glow_g, glow_b,
                                        0.11);
      cairo_pattern_add_color_stop_rgba(bloom, 0.80, glow_r, glow_g, glow_b,
                                        0.02);
      cairo_pattern_add_color_stop_rgba(bloom, 1.0, glow_r, glow_g, glow_b,
                                        0.0);
      cairo_set_source(cr, bloom);
      cairo_arc(cr, 0, 0, 1.0, 0, 2 * G_PI);
      cairo_fill(cr);
      cairo_pattern_destroy(bloom);
      cairo_restore(cr);

      /* Warm champagne-ivory pill for today */
      cairo_save(cr);
      rounded_pill(cr, px, py, pill_w, pill_h, 12.0);
      cairo_pattern_t *fill =
          cairo_pattern_create_linear(px, py, px, py + pill_h);
      cairo_pattern_add_color_stop_rgba(fill, 0.0, 1.0, 0.98, 0.92, 0.95);
      cairo_pattern_add_color_stop_rgba(fill, 1.0, glow_r, glow_g, glow_b,
                                        0.90);
      cairo_set_source(cr, fill);
      cairo_fill(cr);
      cairo_pattern_destroy(fill);
      cairo_restore(cr);
    }

    /* Day of week label (LUN, MAR...) */
    cairo_text_extents_t ext;
    cairo_set_font_size(cr, 9.5);
    cairo_text_extents(cr, labels[i], &ext);
    if (is_today)
      cairo_set_source_rgba(cr, 0.10, 0.11, 0.14, 0.72);
    else
      cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.45);
    cairo_move_to(cr, cx - (ext.width / 2.0 + ext.x_bearing), py + 14.0);
    cairo_show_text(cr, labels[i]);

    /* Day of month number */
    char num[8];
    g_snprintf(num, sizeof(num), "%d", v->day_numbers[i]);
    cairo_set_font_size(cr, 13.5);
    cairo_text_extents(cr, num, &ext);
    if (is_today)
      cairo_set_source_rgba(cr, 0.08, 0.09, 0.12, 0.96);
    else
      cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.86);
    cairo_move_to(cr, cx - (ext.width / 2.0 + ext.x_bearing), py + 32.0);
    cairo_show_text(cr, num);
  }
}

static void open_calendar(GtkButton *button, gpointer data) {
  (void)button;
  (void)data;
  widget_open_menu("calendar");
}

static void update(WidgetStore *store, guint fields, GtkWidget *root) {
  (void)store;
  if (!(fields & W_CHANGED_CLOCK))
    return;
  View *v = g_object_get_data(G_OBJECT(root), "view");
  g_autoptr(GDateTime) now = g_date_time_new_now_local();
  g_autofree char *time = g_date_time_format(now, "%H:%M");
  g_autofree char *date = g_strdup_printf(
      "%s · %d %s %d",
      anto_calendar_italian_days[g_date_time_get_day_of_week(now)],
      g_date_time_get_day_of_month(now),
      anto_calendar_italian_months[g_date_time_get_month(now)],
      g_date_time_get_year(now));
  widget_label(v->time, time);
  widget_label(v->date, date);

  int dow = g_date_time_get_day_of_week(now); /* 1..7 */
  v->current_dow = dow;
  for (int i = 0; i < 7; i++) {
    g_autoptr(GDateTime) d = g_date_time_add_days(now, (i + 1) - dow);
    v->day_numbers[i] = d ? g_date_time_get_day_of_month(d) : (i + 1);
  }
  gtk_widget_queue_draw(v->week_canvas);
}

GtkWidget *widget_clock_new(WidgetStore *s) {
  View *v = g_new0(View, 1);
  GtkWidget *root =
      anto_ui_stack(GTK_ORIENTATION_VERTICAL, ANTO_SPACING_SM, "widget-clock");
  gtk_widget_set_vexpand(root, TRUE);

  GtkWidget *header = anto_ui_stack(GTK_ORIENTATION_VERTICAL, 2,
                                    "widget-media-header");
  v->time = anto_ui_label("", "widget-time");
  gtk_label_set_xalign(GTK_LABEL(v->time), 0.5f);
  gtk_widget_set_halign(v->time, GTK_ALIGN_CENTER);

  v->date = anto_ui_text("", "widget-media-artist", 1);
  gtk_label_set_xalign(GTK_LABEL(v->date), 0.5f);
  gtk_widget_set_halign(v->date, GTK_ALIGN_CENTER);

  gtk_box_append(GTK_BOX(header), v->time);
  gtk_box_append(GTK_BOX(header), v->date);
  gtk_box_append(GTK_BOX(root), header);
  g_object_set_data(G_OBJECT(root), "custom-drag-header", header);

  GtkWidget *bottom = anto_ui_stack(GTK_ORIENTATION_HORIZONTAL, ANTO_SPACING_SM,
                                    "widget-clock-bottom");
  gtk_widget_set_vexpand(bottom, TRUE);
  gtk_widget_set_valign(bottom, GTK_ALIGN_END);

  v->week_canvas = gtk_drawing_area_new();
  gtk_widget_add_css_class(v->week_canvas, "widget-spectrum-bars");
  gtk_widget_set_hexpand(v->week_canvas, TRUE);
  gtk_widget_set_valign(v->week_canvas, GTK_ALIGN_CENTER);
  gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(v->week_canvas), 48);
  gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(v->week_canvas),
                                 draw_week_strip, v, NULL);
  gtk_box_append(GTK_BOX(bottom), v->week_canvas);

  GtkWidget *open = anto_ui_icon_button("preferences-system-time-symbolic",
                                        "Apri calendario");
  gtk_widget_set_focusable(open, FALSE);
  gtk_widget_set_valign(open, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class(open, "widget-media-output");
  g_signal_connect(open, "clicked", G_CALLBACK(open_calendar), NULL);
  gtk_box_append(GTK_BOX(bottom), open);

  gtk_box_append(GTK_BOX(root), bottom);

  g_object_set_data_full(G_OBJECT(root), "view", v, g_free);
  g_signal_connect_object(s, "changed", G_CALLBACK(update), root, 0);
  update(s, W_CHANGED_CLOCK, root);
  return root;
}

WIDGET_DECLARE(clock, "Orologio", "preferences-system-time-symbolic",
               "Ora e data", "calendar", "", 380, 204, FALSE, FALSE, 80,
               W_CHANGED_CLOCK, widget_clock_new);
