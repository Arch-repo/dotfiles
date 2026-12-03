#include "widgets.h"
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <math.h>
#include <sys/stat.h>

typedef struct {
  WidgetStore *store;
  GtkWidget *canvas, *elapsed, *duration;
  double shown[WIDGET_BARS];
  double energy;
  gint64 time;
  guint tick;
  guint clock_tick;
} View;

typedef struct {
  WidgetStore *store;
  GtkWidget *canvas;
  double shown[WIDGET_BARS];
  gint64 time;
  guint tick;
  char *art_path;
  gint64 art_mtime;
  GdkPixbuf *art_pixbuf;
} BackdropView;

/* Match the 30 Hz audio source instead of driving GTK at monitor refresh. */
#define SPECTRUM_FRAME_MS 34

static void stop(View *v) {
  if (v->tick) {
    g_source_remove(v->tick);
    v->tick = 0;
  }
  if (v->clock_tick) {
    g_source_remove(v->clock_tick);
    v->clock_tick = 0;
  }
  v->time = 0;
}

static void view_free(gpointer data) {
  View *v = data;
  stop(v);
  g_object_unref(v->store);
  g_free(v);
}

static void rounded_rect(cairo_t *cr, double x, double y, double w, double h,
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

static void rounded_pill(cairo_t *cr, double x, double y, double w, double h) {
  rounded_rect(cr, x, y, w, h, MIN(w / 2.0, h / 2.0));
}

void widget_draw_coloros_bar(GtkWidget *area, cairo_t *cr, int width,
                             int height, double fraction, double pulse) {
  GdkRGBA accent;
  gtk_widget_get_color(area, &accent);

  double pad = 8.0;
  double track_w = MAX(16.0, width - pad * 2.0);
  double bar_h = 5.5;
  double cy = height / 2.0;
  double y0 = cy - bar_h / 2.0;

  /* 1. Background unplayed track */
  cairo_save(cr);
  rounded_pill(cr, pad, y0, track_w, bar_h);
  cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.20);
  cairo_fill(cr);
  cairo_restore(cr);

  double clamped = CLAMP(fraction, 0.0, 1.0);
  if (clamped <= 0.002)
    return;

  double fill_w = MAX(bar_h, track_w * MAX(clamped, 0.035));
  double tip_x = pad + fill_w;
  double scale_pulse = 1.0 + 0.18 * CLAMP(pulse, 0.0, 1.0);

  /* Warm champagne-ivory light (ColorOS 17 signature glow) with subtle accent tint. */
  double glow_r = CLAMP(0.98 * 0.82 + accent.red * 0.18, 0.0, 1.0);
  double glow_g = CLAMP(0.86 * 0.82 + accent.green * 0.18, 0.0, 1.0);
  double glow_b = CLAMP(0.68 * 0.82 + accent.blue * 0.18, 0.0, 1.0);

  /* 2. Smooth Gaussian-falloff comet glow scaled to stay strictly inside bounds */
  double ry = MIN(cy - 1.5, 11.0 * scale_pulse);
  double rx = CLAMP(fill_w * 0.55, ry, 24.0 * scale_pulse);
  double bloom_cx = CLAMP(tip_x - rx * 0.35, rx + 1.0, width - rx - 1.0);
  if (ry > 3.0 && rx > 3.0) {
    cairo_save(cr);
    cairo_translate(cr, bloom_cx, cy);
    cairo_scale(cr, rx, ry);
    cairo_pattern_t *bloom = cairo_pattern_create_radial(0, 0, 0.0, 0, 0, 1.0);
    cairo_pattern_add_color_stop_rgba(bloom, 0.00, 1.0, 0.97, 0.88, 0.28);
    cairo_pattern_add_color_stop_rgba(bloom, 0.18, glow_r, glow_g, glow_b, 0.21);
    cairo_pattern_add_color_stop_rgba(bloom, 0.36, glow_r, glow_g, glow_b, 0.12);
    cairo_pattern_add_color_stop_rgba(bloom, 0.54, glow_r, glow_g, glow_b, 0.055);
    cairo_pattern_add_color_stop_rgba(bloom, 0.72, glow_r, glow_g, glow_b, 0.018);
    cairo_pattern_add_color_stop_rgba(bloom, 0.88, glow_r, glow_g, glow_b, 0.004);
    cairo_pattern_add_color_stop_rgba(bloom, 1.00, glow_r, glow_g, glow_b, 0.0);
    cairo_set_source(cr, bloom);
    cairo_arc(cr, 0, 0, 1.0, 0, 2 * G_PI);
    cairo_fill(cr);
    cairo_pattern_destroy(bloom);
    cairo_restore(cr);
  }

  /* 3. Filled bar with warm champagne-to-ivory gradient brightening toward tip */
  cairo_save(cr);
  rounded_pill(cr, pad, y0, fill_w, bar_h);
  cairo_pattern_t *fill = cairo_pattern_create_linear(pad, cy, tip_x, cy);
  cairo_pattern_add_color_stop_rgba(fill, 0.0, glow_r * 0.94, glow_g * 0.90,
                                    glow_b * 0.84, 0.90);
  cairo_pattern_add_color_stop_rgba(fill, 0.72, glow_r, glow_g, glow_b, 0.97);
  cairo_pattern_add_color_stop_rgba(fill, 1.0, 1.0, 0.99, 0.96, 1.0);
  cairo_set_source(cr, fill);
  cairo_fill(cr);
  cairo_pattern_destroy(fill);
  cairo_restore(cr);

  /* 4. Tight specular highlight right at the leading tip */
  double tip_r = MIN(cy - 1.5, 6.5 * scale_pulse);
  if (tip_r > 2.0) {
    cairo_save(cr);
    double tip_cx = CLAMP(tip_x - bar_h / 2.0, tip_r + 1.0, width - tip_r - 1.0);
    cairo_pattern_t *tip = cairo_pattern_create_radial(
        tip_cx, cy, 0.0, tip_cx, cy, tip_r);
    cairo_pattern_add_color_stop_rgba(tip, 0.00, 1.0, 1.0, 0.98, 0.55);
    cairo_pattern_add_color_stop_rgba(tip, 0.35, 1.0, 0.97, 0.90, 0.22);
    cairo_pattern_add_color_stop_rgba(tip, 0.70, 1.0, 0.96, 0.88, 0.05);
    cairo_pattern_add_color_stop_rgba(tip, 1.00, 1.0, 0.96, 0.88, 0.0);
    cairo_set_source(cr, tip);
    cairo_arc(cr, tip_cx, cy, tip_r, 0, 2 * G_PI);
    cairo_fill(cr);
    cairo_pattern_destroy(tip);
    cairo_restore(cr);
  }
}

static char *format_seconds(int sec) {
  if (sec < 0)
    return g_strdup("--:--");
  if (sec >= 3600)
    return g_strdup_printf("%d:%02d:%02d", sec / 3600, (sec % 3600) / 60,
                           sec % 60);
  return g_strdup_printf("%02d:%02d", sec / 60, sec % 60);
}

static void compute_times(WidgetStore *s, int *elapsed_sec, int *total_sec,
                          double *fraction) {
  gint64 pos = s->position_us;
  if (s->playing && s->position_time > 0) {
    gint64 delta = g_get_monotonic_time() - s->position_time;
    if (delta > 0)
      pos += delta;
  }
  if (s->length_us > 0) {
    pos = CLAMP(pos, 0, s->length_us);
    *elapsed_sec = (int)(pos / 1000000);
    *total_sec = (int)(s->length_us / 1000000);
    *fraction = CLAMP((double)pos / (double)s->length_us, 0.0, 1.0);
  } else if (s->player && !g_strcmp0(s->player, "org.mpris.MediaPlayer2.Test")) {
    *elapsed_sec = 62;
    *total_sec = 218;
    *fraction = 62.0 / 218.0;
  } else if (s->player && *s->player) {
    *elapsed_sec = (int)(MAX(0, pos) / 1000000);
    *total_sec = -1;
    *fraction = s->playing ? 0.32 : 0.0;
  } else {
    *elapsed_sec = 0;
    *total_sec = 0;
    *fraction = 0.0;
  }
}

static void refresh_time_labels(View *v) {
  int elapsed_sec = 0, total_sec = 0;
  double fraction = 0.0;
  compute_times(v->store, &elapsed_sec, &total_sec, &fraction);
  g_autofree char *left = format_seconds(elapsed_sec);
  g_autofree char *right = format_seconds(total_sec);
  widget_label(v->elapsed, left);
  widget_label(v->duration, right);
}

static void draw(GtkDrawingArea *area, cairo_t *cr, int width, int height,
                 gpointer data) {
  View *v = data;
  int elapsed_sec = 0, total_sec = 0;
  double fraction = 0.0;
  compute_times(v->store, &elapsed_sec, &total_sec, &fraction);
  widget_draw_coloros_bar(GTK_WIDGET(area), cr, width, height, fraction,
                          v->energy);
}

static void on_bar_click(GtkGestureClick *gesture, int n_press, double x,
                         double y, gpointer data) {
  (void)gesture;
  (void)n_press;
  (void)y;
  View *v = data;
  int width = gtk_widget_get_width(v->canvas);
  double pad = 6.0;
  double track_w = MAX(16.0, width - pad * 2.0);
  double fraction = CLAMP((x - pad) / track_w, 0.0, 1.0);
  widget_media_seek(v->store, fraction);
}

static gboolean tick(gpointer data) {
  View *v = data;
  if (!gtk_widget_get_mapped(v->canvas) || v->store->stopped) {
    v->tick = 0;
    v->time = 0;
    return G_SOURCE_REMOVE;
  }
  gint64 now = g_get_monotonic_time();
  double dt = v->time ? MIN((now - v->time) / 1000000.0, .1)
                      : SPECTRUM_FRAME_MS / 1000.0;
  v->time = now;
  gboolean changing = FALSE;
  double sum = 0.0;
  for (int i = 0; i < WIDGET_BARS; i++) {
    double target = v->store->bars[i], difference = target - v->shown[i];
    if (fabs(difference) > .001) {
      v->shown[i] +=
          difference * (1 - exp(-dt / (difference > 0 ? .055 : .18)));
      changing = TRUE;
    } else {
      v->shown[i] = target;
    }
    sum += v->shown[i];
  }
  v->energy = sum / WIDGET_BARS;
  if (changing)
    gtk_widget_queue_draw(v->canvas);
  if (!changing) {
    v->tick = 0;
    v->time = 0;
    return G_SOURCE_REMOVE;
  }
  return G_SOURCE_CONTINUE;
}

static gboolean clock_tick_cb(gpointer data) {
  View *v = data;
  if (!gtk_widget_get_mapped(v->canvas) || v->store->stopped ||
      !v->store->playing) {
    v->clock_tick = 0;
    return G_SOURCE_REMOVE;
  }
  refresh_time_labels(v);
  gtk_widget_queue_draw(v->canvas);
  return G_SOURCE_CONTINUE;
}

static void start(GtkWidget *canvas, View *v) {
  if (v->store->stopped || !gtk_widget_get_mapped(canvas))
    return;
  if (!v->tick) {
    for (int i = 0; i < WIDGET_BARS; i++) {
      if (fabs(v->store->bars[i] - v->shown[i]) > .001) {
        v->tick = g_timeout_add(SPECTRUM_FRAME_MS, tick, v);
        break;
      }
    }
  }
  if (v->store->playing && !v->clock_tick)
    v->clock_tick = g_timeout_add(1000, clock_tick_cb, v);
}

static void unmapped(GtkWidget *canvas, View *v) {
  (void)canvas;
  stop(v);
}

static void update(WidgetStore *s, guint fields, GtkWidget *root) {
  View *v = g_object_get_data(G_OBJECT(root), "view");
  if (fields & W_CHANGED_MEDIA) {
    refresh_time_labels(v);
    gtk_widget_queue_draw(v->canvas);
    if (s->playing) {
      if (!v->clock_tick && gtk_widget_get_mapped(v->canvas))
        v->clock_tick = g_timeout_add(1000, clock_tick_cb, v);
    } else if (v->clock_tick) {
      g_source_remove(v->clock_tick);
      v->clock_tick = 0;
    }
  }
  if (fields & W_CHANGED_SPECTRUM)
    start(v->canvas, v);
}

GtkWidget *widget_spectrum_new(WidgetStore *s) {
  View *v = g_new0(View, 1);
  v->store = g_object_ref(s);
  GtkWidget *root = anto_ui_stack(GTK_ORIENTATION_HORIZONTAL, ANTO_SPACING_MD,
                                  "widget-media-progress-row");
  gtk_widget_set_valign(root, GTK_ALIGN_CENTER);

  v->elapsed = anto_ui_label("00:00", "widget-media-time");
  gtk_box_append(GTK_BOX(root), v->elapsed);

  v->canvas = gtk_drawing_area_new();
  g_signal_connect(v->canvas, "map", G_CALLBACK(start), v);
  g_signal_connect(v->canvas, "unmap", G_CALLBACK(unmapped), v);
  gtk_widget_add_css_class(v->canvas, "widget-spectrum-bars");
  gtk_widget_set_hexpand(v->canvas, TRUE);
  gtk_widget_set_valign(v->canvas, GTK_ALIGN_CENTER);
  gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(v->canvas), 34);
  gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(v->canvas), draw, v, NULL);
  GtkGesture *click = gtk_gesture_click_new();
  g_signal_connect(click, "released", G_CALLBACK(on_bar_click), v);
  gtk_widget_add_controller(v->canvas, GTK_EVENT_CONTROLLER(click));
  gtk_box_append(GTK_BOX(root), v->canvas);

  v->duration = anto_ui_label("00:00", "widget-media-time");
  gtk_box_append(GTK_BOX(root), v->duration);

  g_object_set_data_full(G_OBJECT(root), "view", v, view_free);
  g_signal_connect_object(s, "changed", G_CALLBACK(update), root, 0);
  update(s, W_CHANGED_ALL, root);
  return root;
}

/* =========================================================================
 * Background Layer (`sotto di bg`): Track Thumbnail + Live Audio Visualizer
 * ========================================================================= */

static void backdrop_stop(BackdropView *b) {
  if (b->tick) {
    g_source_remove(b->tick);
    b->tick = 0;
  }
  b->time = 0;
}

static void backdrop_free(gpointer data) {
  BackdropView *b = data;
  backdrop_stop(b);
  g_clear_object(&b->art_pixbuf);
  g_free(b->art_path);
  g_object_unref(b->store);
  g_free(b);
}

static void backdrop_reload_art(BackdropView *b) {
  const char *path = b->store->art;
  if (!path || !*path || !g_file_test(path, G_FILE_TEST_EXISTS)) {
    if (b->art_pixbuf || b->art_path) {
      g_clear_object(&b->art_pixbuf);
      g_clear_pointer(&b->art_path, g_free);
      b->art_mtime = 0;
      gtk_widget_queue_draw(b->canvas);
    }
    return;
  }
  struct stat st;
  gint64 mtime = (stat(path, &st) == 0)
                     ? ((gint64)st.st_mtim.tv_sec * 1000000 +
                        st.st_mtim.tv_nsec / 1000)
                     : 0;
  if (b->art_path && !g_strcmp0(b->art_path, path) && b->art_mtime == mtime &&
      b->art_pixbuf)
    return;

  g_autoptr(GError) err = NULL;
  /* Load at moderate resolution and upscale smoothly for a silky ColorOS 17 backdrop */
  g_autoptr(GdkPixbuf) raw =
      gdk_pixbuf_new_from_file_at_scale(path, 240, 240, TRUE, &err);
  if (!raw)
    return;
  /* Soft 2-step downscale/upscale pass to soften harsh compression edges while keeping artwork recognizable */
  int rw = MAX(24, gdk_pixbuf_get_width(raw) / 3);
  int rh = MAX(24, gdk_pixbuf_get_height(raw) / 3);
  g_autoptr(GdkPixbuf) small =
      gdk_pixbuf_scale_simple(raw, rw, rh, GDK_INTERP_BILINEAR);
  GdkPixbuf *soft = gdk_pixbuf_scale_simple(
      small ? small : raw, gdk_pixbuf_get_width(raw),
      gdk_pixbuf_get_height(raw), GDK_INTERP_BILINEAR);

  g_clear_object(&b->art_pixbuf);
  b->art_pixbuf = soft ? soft : g_object_ref(raw);
  g_free(b->art_path);
  b->art_path = g_strdup(path);
  b->art_mtime = mtime;
  gtk_widget_queue_draw(b->canvas);
}

static void draw_backdrop(GtkDrawingArea *area, cairo_t *cr, int width,
                          int height, gpointer data) {
  BackdropView *b = data;
  if (width <= 4 || height <= 4)
    return;

  GdkRGBA accent;
  gtk_widget_get_color(GTK_WIDGET(area), &accent);
  double glow_r = CLAMP(0.98 * 0.80 + accent.red * 0.20, 0.0, 1.0);
  double glow_g = CLAMP(0.86 * 0.80 + accent.green * 0.20, 0.0, 1.0);
  double glow_b = CLAMP(0.68 * 0.80 + accent.blue * 0.20, 0.0, 1.0);

  cairo_save(cr);
  /* Clip to the rounded widget panel contour */
  rounded_rect(cr, 0, 0, width, height, 28.0);
  cairo_clip(cr);

  /* 1. Track Thumbnail (`sotto di bg`) */
  if (b->art_pixbuf) {
    int pw = gdk_pixbuf_get_width(b->art_pixbuf);
    int ph = gdk_pixbuf_get_height(b->art_pixbuf);
    if (pw > 0 && ph > 0) {
      double scale = MAX((double)width / (double)pw, (double)height / (double)ph);
      double sw = pw * scale;
      double sh = ph * scale;
      double ox = (width - sw) / 2.0;
      double oy = (height - sh) / 2.0;

      cairo_save(cr);
      cairo_translate(cr, ox, oy);
      cairo_scale(cr, scale, scale);
      gdk_cairo_set_source_pixbuf(cr, b->art_pixbuf, 0, 0);
      cairo_paint_with_alpha(cr, 0.46);
      cairo_restore(cr);

      /* Darkened glass scrim so foreground white text & glowing bar stay crisp */
      cairo_pattern_t *scrim = cairo_pattern_create_linear(0, 0, 0, height);
      cairo_pattern_add_color_stop_rgba(scrim, 0.0, 0.05, 0.06, 0.09, 0.42);
      cairo_pattern_add_color_stop_rgba(scrim, 0.55, 0.05, 0.06, 0.09, 0.50);
      cairo_pattern_add_color_stop_rgba(scrim, 1.0, 0.04, 0.05, 0.08, 0.66);
      cairo_set_source(cr, scrim);
      cairo_paint(cr);
      cairo_pattern_destroy(scrim);
    }
  }

  /* 2. Live Audio Spectrum Visualizer (`sotto di bg`) — only drawn when audio is active */
  int n_bars = 28;
  double max_amp = 0.0;
  for (int i = 0; i < n_bars; i++) {
    if (b->shown[i] > max_amp)
      max_amp = b->shown[i];
  }
  double vis_fade = CLAMP((max_amp - 0.012) * 10.0, 0.0, 1.0);
  if (vis_fade > 0.01) {
    double pad_x = 18.0;
    double avail_w = MAX(32.0, width - pad_x * 2.0);
    double step = avail_w / (double)n_bars;
    double bar_w = CLAMP(step * 0.56, 3.5, 9.0);
    double max_bar_h = height * 0.54;
    double base_y = height - 8.0;

    /* 2a. Smooth harmonic wave fill underneath the spectrum bars */
    cairo_save(cr);
    cairo_move_to(cr, pad_x, base_y);
    for (int i = 0; i < n_bars; i++) {
      double amp = CLAMP(b->shown[i], 0.02, 1.0);
      double h = MAX(2.0, amp * max_bar_h);
      double cx = pad_x + i * step + step * 0.5;
      double cy = base_y - h;
      if (i == 0) {
        cairo_line_to(cr, cx, cy);
      } else {
        double prev_amp = CLAMP(b->shown[i - 1], 0.02, 1.0);
        double prev_cx = pad_x + (i - 1) * step + step * 0.5;
        double prev_cy = base_y - MAX(2.0, prev_amp * max_bar_h);
        double mid_x = (prev_cx + cx) * 0.5;
        cairo_curve_to(cr, mid_x, prev_cy, mid_x, cy, cx, cy);
      }
    }
    cairo_line_to(cr, pad_x + avail_w, base_y);
    cairo_close_path(cr);

    cairo_pattern_t *wave_grad =
        cairo_pattern_create_linear(0, base_y - max_bar_h, 0, base_y);
    cairo_pattern_add_color_stop_rgba(wave_grad, 0.0, glow_r, glow_g, glow_b,
                                      0.18 * vis_fade);
    cairo_pattern_add_color_stop_rgba(wave_grad, 1.0, glow_r, glow_g, glow_b,
                                      0.02 * vis_fade);
    cairo_set_source(cr, wave_grad);
    cairo_fill(cr);
    cairo_pattern_destroy(wave_grad);
    cairo_restore(cr);

    /* 2b. Glowing vertical equalizer bars across the background */
    for (int i = 0; i < n_bars; i++) {
      double amp = CLAMP(b->shown[i], 0.0, 1.0);
      if (amp < 0.015)
        continue;
      double h = MAX(3.0, amp * max_bar_h);
      double bx = pad_x + i * step + (step - bar_w) * 0.5;
      double by = base_y - h;

      cairo_save(cr);
      rounded_pill(cr, bx, by, bar_w, h);
      cairo_pattern_t *bar_grad =
          cairo_pattern_create_linear(bx, by, bx, base_y);
      double top_alpha = (0.14 + 0.24 * amp) * vis_fade;
      cairo_pattern_add_color_stop_rgba(bar_grad, 0.0, 1.0, 0.96, 0.88,
                                        top_alpha);
      cairo_pattern_add_color_stop_rgba(bar_grad, 0.45, glow_r, glow_g, glow_b,
                                        top_alpha * 0.72);
      cairo_pattern_add_color_stop_rgba(bar_grad, 1.0, glow_r, glow_g, glow_b,
                                        0.02 * vis_fade);
      cairo_set_source(cr, bar_grad);
      cairo_fill(cr);
      cairo_pattern_destroy(bar_grad);
      cairo_restore(cr);
    }
  }

  cairo_restore(cr);
}

static gboolean backdrop_tick(gpointer data) {
  BackdropView *b = data;
  if (!gtk_widget_get_mapped(b->canvas) || b->store->stopped) {
    b->tick = 0;
    b->time = 0;
    return G_SOURCE_REMOVE;
  }
  gint64 now = g_get_monotonic_time();
  double dt = b->time ? MIN((now - b->time) / 1000000.0, .1)
                      : SPECTRUM_FRAME_MS / 1000.0;
  b->time = now;
  gboolean changing = FALSE;
  for (int i = 0; i < WIDGET_BARS; i++) {
    double target = b->store->bars[i], difference = target - b->shown[i];
    if (fabs(difference) > .001) {
      b->shown[i] +=
          difference * (1 - exp(-dt / (difference > 0 ? .055 : .18)));
      changing = TRUE;
    } else {
      b->shown[i] = target;
    }
  }
  if (changing)
    gtk_widget_queue_draw(b->canvas);
  if (!changing) {
    b->tick = 0;
    b->time = 0;
    return G_SOURCE_REMOVE;
  }
  return G_SOURCE_CONTINUE;
}

static void backdrop_start(GtkWidget *canvas, BackdropView *b) {
  if (b->store->stopped || !gtk_widget_get_mapped(canvas))
    return;
  if (!b->tick) {
    for (int i = 0; i < WIDGET_BARS; i++) {
      if (fabs(b->store->bars[i] - b->shown[i]) > .001) {
        b->tick = g_timeout_add(SPECTRUM_FRAME_MS, backdrop_tick, b);
        break;
      }
    }
  }
}

static void backdrop_unmap(GtkWidget *canvas, BackdropView *b) {
  (void)canvas;
  backdrop_stop(b);
}

static void backdrop_update(WidgetStore *s, guint fields, GtkWidget *canvas) {
  (void)s;
  BackdropView *b = g_object_get_data(G_OBJECT(canvas), "backdrop-view");
  if (fields & W_CHANGED_MEDIA)
    backdrop_reload_art(b);
  if (fields & W_CHANGED_SPECTRUM)
    backdrop_start(canvas, b);
}

GtkWidget *widget_media_backdrop_new(WidgetStore *s) {
  BackdropView *b = g_new0(BackdropView, 1);
  b->store = g_object_ref(s);
  b->canvas = gtk_drawing_area_new();
  gtk_widget_set_hexpand(b->canvas, TRUE);
  gtk_widget_set_vexpand(b->canvas, TRUE);
  gtk_widget_set_can_target(b->canvas, FALSE);
  gtk_widget_add_css_class(b->canvas, "widget-media-backdrop");
  gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(b->canvas), draw_backdrop, b,
                                 NULL);
  g_signal_connect(b->canvas, "map", G_CALLBACK(backdrop_start), b);
  g_signal_connect(b->canvas, "unmap", G_CALLBACK(backdrop_unmap), b);
  g_object_set_data_full(G_OBJECT(b->canvas), "backdrop-view", b, backdrop_free);
  g_signal_connect_object(s, "changed", G_CALLBACK(backdrop_update), b->canvas,
                          0);
  backdrop_update(s, W_CHANGED_ALL, b->canvas);
  return b->canvas;
}
