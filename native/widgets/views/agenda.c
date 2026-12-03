#include "widgets.h"
#include <math.h>
#include <string.h>

typedef struct {
  GtkWidget *date, *subtitle, *rows, *month_canvas, *countdown_bar,
      *countdown_row, *countdown_left, *countdown_right;
  char today[11];
  int year, month, today_day;
  int first_dow;     /* 1 = Mon .. 7 = Sun for day 1 of month */
  int days_in_month; /* 28..31 */
  gboolean has_event[32];
  double next_event_fraction;
} View;

static void open_agenda(GtkButton *button, gpointer data) {
  (void)button;
  (void)data;
  widget_open_menu("calendar");
}

static void draw_countdown_bar(GtkDrawingArea *area, cairo_t *cr, int width,
                               int height, gpointer data) {
  View *v = data;
  widget_draw_coloros_bar(GTK_WIDGET(area), cr, width, height,
                          v->next_event_fraction, 0.0);
}

static void draw_mini_month(GtkDrawingArea *area, cairo_t *cr, int width,
                            int height, gpointer data) {
  View *v = data;
  if (width <= 20 || height <= 20 || v->days_in_month <= 0)
    return;

  GdkRGBA accent;
  gtk_widget_get_color(GTK_WIDGET(area), &accent);
  double glow_r = CLAMP(0.98 * 0.82 + accent.red * 0.18, 0.0, 1.0);
  double glow_g = CLAMP(0.86 * 0.82 + accent.green * 0.18, 0.0, 1.0);
  double glow_b = CLAMP(0.68 * 0.82 + accent.blue * 0.18, 0.0, 1.0);

  /* Subtle vertical separator line on the right edge of the mini calendar */
  cairo_save(cr);
  cairo_pattern_t *sep =
      cairo_pattern_create_linear(width - 1.0, 6.0, width - 1.0, height - 6.0);
  cairo_pattern_add_color_stop_rgba(sep, 0.0, 1.0, 1.0, 1.0, 0.0);
  cairo_pattern_add_color_stop_rgba(sep, 0.5, glow_r, glow_g, glow_b, 0.22);
  cairo_pattern_add_color_stop_rgba(sep, 1.0, 1.0, 1.0, 1.0, 0.0);
  cairo_set_source(cr, sep);
  cairo_set_line_width(cr, 1.0);
  cairo_move_to(cr, width - 1.0, 6.0);
  cairo_line_to(cr, width - 1.0, height - 6.0);
  cairo_stroke(cr);
  cairo_pattern_destroy(sep);
  cairo_restore(cr);

  double pad_x = 4.0;
  double pad_top = 4.0;
  double grid_w = width - pad_x * 2.0 - 8.0;
  double col_w = grid_w / 7.0;

  int total_cells = (v->first_dow - 1) + v->days_in_month;
  int num_rows = (total_cells + 6) / 7;
  if (num_rows < 5)
    num_rows = 5;
  double header_h = 15.0;
  double row_h = (height - pad_top - header_h - 4.0) / (double)num_rows;

  cairo_select_font_face(cr, "sans-serif", CAIRO_FONT_SLANT_NORMAL,
                         CAIRO_FONT_WEIGHT_BOLD);

  /* Day-of-week header: L M M G V S D */
  const char *dow[7] = {"L", "M", "M", "G", "V", "S", "D"};
  cairo_set_font_size(cr, 8.5);
  for (int c = 0; c < 7; c++) {
    cairo_text_extents_t ext;
    cairo_text_extents(cr, dow[c], &ext);
    double cx = pad_x + c * col_w + col_w * 0.5;
    if (c >= 5)
      cairo_set_source_rgba(cr, glow_r, glow_g, glow_b, 0.68);
    else
      cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.42);
    cairo_move_to(cr, cx - (ext.width / 2.0 + ext.x_bearing), pad_top + 9.0);
    cairo_show_text(cr, dow[c]);
  }

  /* Days 1..days_in_month floating cleanly without an outer box */
  for (int day = 1; day <= v->days_in_month; day++) {
    int idx = (v->first_dow - 1) + (day - 1);
    int col = idx % 7;
    int row = idx / 7;
    double cx = pad_x + col * col_w + col_w * 0.5;
    double cy = pad_top + header_h + row * row_h + row_h * 0.5;
    gboolean is_today = (day == v->today_day);
    gboolean has_ev = v->has_event[day];

    if (is_today) {
      double pill_r = MIN(col_w, row_h) * 0.46;
      pill_r = CLAMP(pill_r, 7.5, 10.0);

      cairo_save(cr);
      cairo_pattern_t *bloom =
          cairo_pattern_create_radial(cx, cy, 0.0, cx, cy, pill_r * 1.5);
      cairo_pattern_add_color_stop_rgba(bloom, 0.0, glow_r, glow_g, glow_b,
                                        0.28);
      cairo_pattern_add_color_stop_rgba(bloom, 0.55, glow_r, glow_g, glow_b,
                                        0.09);
      cairo_pattern_add_color_stop_rgba(bloom, 1.0, glow_r, glow_g, glow_b,
                                        0.0);
      cairo_set_source(cr, bloom);
      cairo_arc(cr, cx, cy, pill_r * 1.5, 0, 2 * G_PI);
      cairo_fill(cr);
      cairo_pattern_destroy(bloom);
      cairo_restore(cr);

      cairo_save(cr);
      cairo_arc(cr, cx, cy, pill_r, 0, 2 * G_PI);
      cairo_set_source_rgba(cr, glow_r, glow_g, glow_b, 0.94);
      cairo_fill(cr);
      cairo_restore(cr);
    } else if (has_ev) {
      double pill_r = MIN(col_w, row_h) * 0.42;
      pill_r = CLAMP(pill_r, 7.0, 9.2);
      cairo_save(cr);
      cairo_arc(cr, cx, cy, pill_r, 0, 2 * G_PI);
      cairo_set_source_rgba(cr, glow_r, glow_g, glow_b, 0.18);
      cairo_fill(cr);
      cairo_restore(cr);
    }

    char num[8];
    g_snprintf(num, sizeof(num), "%d", day);
    cairo_text_extents_t ext;
    cairo_set_font_size(cr, 9.5);
    cairo_text_extents(cr, num, &ext);
    if (is_today)
      cairo_set_source_rgba(cr, 0.08, 0.09, 0.12, 0.96);
    else if (has_ev)
      cairo_set_source_rgba(cr, 1.0, 0.96, 0.88, 0.96);
    else if (day < v->today_day)
      cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.32);
    else
      cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.78);
    cairo_move_to(cr, cx - (ext.width / 2.0 + ext.x_bearing),
                  cy - (ext.height / 2.0 + ext.y_bearing));
    cairo_show_text(cr, num);

    if (has_ev && !is_today) {
      cairo_save(cr);
      cairo_arc(cr, cx, cy + row_h * 0.38, 1.7, 0, 2 * G_PI);
      cairo_set_source_rgba(cr, glow_r, glow_g, glow_b, 0.92);
      cairo_fill(cr);
      cairo_restore(cr);
    }
  }
}

static GtkWidget *make_event_item(const char *badge, const char *title,
                                  const char *detail) {
  GtkWidget *row = anto_ui_stack(GTK_ORIENTATION_HORIZONTAL, ANTO_SPACING_SM,
                                 "widget-event-minimal");
  gtk_widget_set_hexpand(row, TRUE);

  GtkWidget *bar =
      anto_ui_stack(GTK_ORIENTATION_VERTICAL, 0, "widget-event-bar");
  gtk_widget_set_valign(bar, GTK_ALIGN_FILL);
  gtk_box_append(GTK_BOX(row), bar);

  GtkWidget *col = anto_ui_stack(GTK_ORIENTATION_VERTICAL, 2, NULL);
  gtk_widget_set_hexpand(col, TRUE);
  gtk_widget_set_valign(col, GTK_ALIGN_CENTER);

  GtkWidget *b = anto_ui_text(badge, "widget-event-badge", 1);
  GtkWidget *t = anto_ui_text(title, "widget-event-title", 1);
  gtk_box_append(GTK_BOX(col), b);
  gtk_box_append(GTK_BOX(col), t);
  if (detail && *detail) {
    GtkWidget *d = anto_ui_text(detail, "widget-event-detail", 1);
    gtk_box_append(GTK_BOX(col), d);
  }
  gtk_box_append(GTK_BOX(row), col);
  return row;
}

static void update(WidgetStore *s, guint fields, GtkWidget *root) {
  if (!(fields & (W_CHANGED_AGENDA | W_CHANGED_CLOCK)))
    return;
  View *v = g_object_get_data(G_OBJECT(root), "view");
  g_autoptr(GDateTime) now = g_date_time_new_now_local();
  g_autofree char *today = g_date_time_format(now, "%Y-%m-%d");
  if (!(fields & W_CHANGED_AGENDA) && !strcmp(v->today, today))
    return;
  g_strlcpy(v->today, today, sizeof(v->today));

  v->year = g_date_time_get_year(now);
  v->month = g_date_time_get_month(now);
  v->today_day = g_date_time_get_day_of_month(now);
  v->days_in_month = g_date_get_days_in_month(v->month, v->year);
  g_autoptr(GDateTime) first =
      g_date_time_new_local(v->year, v->month, 1, 0, 0, 0);
  v->first_dow = first ? g_date_time_get_day_of_week(first) : 1;
  memset(v->has_event, 0, sizeof(v->has_event));

  g_autofree char *month_prefix =
      g_strdup_printf("%04d-%02d-", v->year, v->month);
  for (guint i = 0; i < s->events->len; i++) {
    CalendarEvent *e = g_ptr_array_index(s->events, i);
    if (e->date && g_str_has_prefix(e->date, month_prefix)) {
      int d = (int)g_ascii_strtoll(e->date + 8, NULL, 10);
      if (d >= 1 && d <= 31)
        v->has_event[d] = TRUE;
    }
  }
  gtk_widget_queue_draw(v->month_canvas);

  g_autofree char *header_title = g_strdup_printf(
      "Agenda · %s", anto_calendar_italian_months[v->month]);
  widget_label(v->date, header_title);

  GtkWidget *child;
  while ((child = gtk_widget_get_first_child(v->rows)))
    gtk_box_remove(GTK_BOX(v->rows), child);

  g_autoptr(GDateTime) tomorrow_dt = g_date_time_add_days(now, 1);
  g_autofree char *tomorrow =
      tomorrow_dt ? g_date_time_format(tomorrow_dt, "%Y-%m-%d") : g_strdup("");
  g_autoptr(GDateTime) horizon = g_date_time_add_days(now, 30);
  g_autofree char *last = g_date_time_format(horizon, "%Y-%m-%d");
  g_autofree char *time = g_date_time_format(now, "%H:%M");

  guint count = 0;
  int first_days_away = 0;
  char first_short_date[32] = {0};

  for (guint i = 0; i < s->events->len && count < 3; i++) {
    CalendarEvent *e = g_ptr_array_index(s->events, i);
    if (strcmp(e->date, today) < 0 || strcmp(e->date, last) > 0)
      continue;
    if (!strcmp(e->date, today) && !e->all_day && e->end && *e->end &&
        strcmp(e->end, time) < 0)
      continue;
    const char *when = e->all_day ? "Tutto il giorno" : e->start;
    g_autofree char *iso = g_strconcat(e->date, "T00:00:00", NULL);
    g_autoptr(GTimeZone) zone = g_time_zone_new_local();
    g_autoptr(GDateTime) event_date = g_date_time_new_from_iso8601(iso, zone);

    int d_num = event_date ? g_date_time_get_day_of_month(event_date) : 1;
    int m_num = event_date ? g_date_time_get_month(event_date) : 1;
    g_autofree char *day =
        event_date ? g_strdup_printf("%d %s", d_num,
                                     anto_calendar_italian_months[m_num])
                   : g_strdup(e->date);

    const char *prefix = !strcmp(e->date, today)      ? "OGGI"
                         : !strcmp(e->date, tomorrow) ? "DOMANI"
                                                      : day;
    g_autofree char *badge =
        !strcmp(e->date, today) || !strcmp(e->date, tomorrow)
            ? g_strdup_printf("%s · %s", prefix, day)
            : g_strdup(day);

    gtk_box_append(GTK_BOX(v->rows),
                   make_event_item(badge, e->title,
                                   when && *when ? when : "Senza orario"));
    if (count == 0) {
      if (event_date) {
        GTimeSpan diff = g_date_time_difference(event_date, now);
        first_days_away = MAX(0, (int)((diff + G_TIME_SPAN_DAY / 2) / G_TIME_SPAN_DAY));
      }
      g_snprintf(first_short_date, sizeof(first_short_date), "%02d/%02d", d_num,
                 m_num);
    }
    count++;
  }

  g_autofree char *sub =
      count == 0   ? g_strdup("Nessun impegno in programma")
      : count == 1 ? g_strdup("1 impegno in programma")
                   : g_strdup_printf("%u impegni in programma", count);
  widget_label(v->subtitle, sub);

  if (count == 0) {
    gtk_box_append(GTK_BOX(v->rows),
                   make_event_item("OGGI", "Nessun impegno",
                                   "Prossimi giorni liberi"));
    v->next_event_fraction = 1.0;
    widget_label(v->countdown_left, "Oggi");
    widget_label(v->countdown_right, "Libero");
    gtk_widget_set_visible(v->countdown_row, TRUE);
    gtk_widget_queue_draw(v->countdown_bar);
  } else if (count == 1) {
    v->next_event_fraction =
        first_days_away == 0
            ? 0.88
            : CLAMP(1.0 - (double)first_days_away / 14.0, 0.22, 0.82);
    widget_label(v->countdown_left, "Oggi");
    widget_label(v->countdown_right, first_short_date);
    gtk_widget_set_visible(v->countdown_row, TRUE);
    gtk_widget_queue_draw(v->countdown_bar);
  } else {
    gtk_widget_set_visible(v->countdown_row, FALSE);
  }
}

GtkWidget *widget_agenda_new(WidgetStore *s) {
  View *v = g_new0(View, 1);
  GtkWidget *overlay = gtk_overlay_new();
  gtk_widget_set_hexpand(overlay, TRUE);
  gtk_widget_set_vexpand(overlay, TRUE);

  GtkWidget *root =
      anto_ui_stack(GTK_ORIENTATION_VERTICAL, ANTO_SPACING_SM, "widget-agenda");
  gtk_widget_set_hexpand(root, TRUE);
  gtk_widget_set_vexpand(root, TRUE);

  GtkWidget *header = anto_ui_stack(GTK_ORIENTATION_VERTICAL, 2,
                                    "widget-media-header");
  v->date = anto_ui_text("Agenda", "widget-media-title", 1);
  gtk_label_set_xalign(GTK_LABEL(v->date), 0.5f);
  gtk_widget_set_halign(v->date, GTK_ALIGN_CENTER);

  v->subtitle = anto_ui_text("Agenda", "widget-media-artist", 1);
  gtk_label_set_xalign(GTK_LABEL(v->subtitle), 0.5f);
  gtk_widget_set_halign(v->subtitle, GTK_ALIGN_CENTER);

  gtk_box_append(GTK_BOX(header), v->date);
  gtk_box_append(GTK_BOX(header), v->subtitle);
  gtk_box_append(GTK_BOX(root), header);
  g_object_set_data(G_OBJECT(overlay), "custom-drag-header", header);

  /* Split body: Borderless Mini Month Calendar on left + Event details + glowing bar on right */
  GtkWidget *body = anto_ui_stack(GTK_ORIENTATION_HORIZONTAL, ANTO_SPACING_MD,
                                  "widget-agenda-body");
  gtk_widget_set_hexpand(body, TRUE);
  gtk_widget_set_vexpand(body, TRUE);

  v->month_canvas = gtk_drawing_area_new();
  gtk_widget_add_css_class(v->month_canvas, "widget-spectrum-bars");
  gtk_widget_set_vexpand(v->month_canvas, TRUE);
  gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(v->month_canvas), 152);
  gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(v->month_canvas), 116);
  gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(v->month_canvas),
                                 draw_mini_month, v, NULL);
  gtk_box_append(GTK_BOX(body), v->month_canvas);

  GtkWidget *right_col =
      anto_ui_stack(GTK_ORIENTATION_VERTICAL, ANTO_SPACING_SM, "widget-events");
  gtk_widget_set_hexpand(right_col, TRUE);
  gtk_widget_set_vexpand(right_col, TRUE);
  gtk_widget_set_valign(right_col, GTK_ALIGN_CENTER);

  v->rows = anto_ui_stack(GTK_ORIENTATION_VERTICAL, ANTO_SPACING_XS, NULL);
  gtk_widget_set_hexpand(v->rows, TRUE);
  gtk_box_append(GTK_BOX(right_col), v->rows);

  /* Minimal ColorOS 17 timeline bar under single event */
  v->countdown_row = anto_ui_stack(GTK_ORIENTATION_HORIZONTAL, ANTO_SPACING_XS,
                                   "widget-media-progress-row");
  v->countdown_left = anto_ui_label("Oggi", "widget-media-time");
  v->countdown_bar = gtk_drawing_area_new();
  gtk_widget_add_css_class(v->countdown_bar, "widget-spectrum-bars");
  gtk_widget_set_hexpand(v->countdown_bar, TRUE);
  gtk_widget_set_valign(v->countdown_bar, GTK_ALIGN_CENTER);
  gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(v->countdown_bar), 24);
  gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(v->countdown_bar),
                                 draw_countdown_bar, v, NULL);
  v->countdown_right = anto_ui_label("11/11", "widget-media-time");
  gtk_label_set_xalign(GTK_LABEL(v->countdown_right), 1.0f);
  gtk_box_append(GTK_BOX(v->countdown_row), v->countdown_left);
  gtk_box_append(GTK_BOX(v->countdown_row), v->countdown_bar);
  gtk_box_append(GTK_BOX(v->countdown_row), v->countdown_right);
  gtk_box_append(GTK_BOX(right_col), v->countdown_row);

  gtk_box_append(GTK_BOX(body), right_col);
  gtk_box_append(GTK_BOX(root), body);
  gtk_overlay_set_child(GTK_OVERLAY(overlay), root);

  /* Consistent bottom-right action button */
  GtkWidget *open = anto_ui_icon_button("x-office-calendar-symbolic",
                                        "Apri agenda");
  gtk_widget_set_focusable(open, FALSE);
  gtk_widget_set_halign(open, GTK_ALIGN_END);
  gtk_widget_set_valign(open, GTK_ALIGN_END);
  gtk_widget_add_css_class(open, "widget-media-output");
  g_signal_connect(open, "clicked", G_CALLBACK(open_agenda), NULL);
  gtk_overlay_add_overlay(GTK_OVERLAY(overlay), open);

  g_object_set_data_full(G_OBJECT(overlay), "view", v, g_free);
  g_signal_connect_object(s, "changed", G_CALLBACK(update), overlay, 0);
  update(s, W_CHANGED_AGENDA, overlay);
  return overlay;
}

WIDGET_DECLARE(calendar, "Agenda", "x-office-calendar-symbolic",
               "Impegni locali e Google", "calendar", "calendario", 420, 224,
               FALSE, FALSE, 304, W_CHANGED_CLOCK | W_CHANGED_AGENDA,
               widget_agenda_new);
