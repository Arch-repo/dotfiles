#include "widgets.h"

typedef struct {
  WidgetStore *store;
  GtkWidget *track, *artist, *previous, *play, *next, *output;
} View;

static void free_view(gpointer data) {
  View *v = data;
  g_object_unref(v->store);
  g_free(v);
}

static void action(GtkButton *button, gpointer data) {
  View *v = data;
  widget_media_control(v->store,
                       g_object_get_data(G_OBJECT(button), "mpris-method"));
}

static void open_audio(GtkButton *button, gpointer data) {
  (void)button;
  (void)data;
  widget_open_menu("audio");
}

static GtkWidget *control_button(View *v, const char *icon, const char *tip,
                                 const char *method, const char *extra_class) {
  GtkWidget *button = anto_ui_icon_button(icon, tip);
  gtk_widget_set_focusable(button, FALSE);
  gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
  if (extra_class)
    gtk_widget_add_css_class(button, extra_class);
  g_object_set_data(G_OBJECT(button), "mpris-method", (gpointer)method);
  g_signal_connect(button, "clicked", G_CALLBACK(action), v);
  return button;
}

static void update(WidgetStore *s, guint fields, GtkWidget *root) {
  if (!(fields & W_CHANGED_MEDIA))
    return;
  View *v = g_object_get_data(G_OBJECT(root), "view");
  widget_label(v->track, s->track);
  widget_label(v->artist, s->artist);
  GtkWidget *icon = gtk_button_get_child(GTK_BUTTON(v->play));
  if (GTK_IS_IMAGE(icon))
    gtk_image_set_from_icon_name(GTK_IMAGE(icon),
                                 s->playing ? "media-playback-pause-symbolic"
                                            : "media-playback-start-symbolic");
  gtk_widget_set_sensitive(v->previous, s->can_previous);
  gtk_widget_set_sensitive(v->play, s->playing ? s->can_pause : s->can_play);
  gtk_widget_set_sensitive(v->next, s->can_next);
}

GtkWidget *widget_media_new(WidgetStore *s) {
  View *v = g_new0(View, 1);
  v->store = g_object_ref(s);

  GtkWidget *overlay = gtk_overlay_new();
  gtk_widget_set_hexpand(overlay, TRUE);
  gtk_widget_set_vexpand(overlay, TRUE);
  gtk_widget_add_css_class(overlay, "widget-media");

  /* Background layer (`sotto di bg`): Track Thumbnail + Live Audio Visualizer */
  GtkWidget *backdrop = widget_media_backdrop_new(s);
  gtk_overlay_set_child(GTK_OVERLAY(overlay), backdrop);

  /* Foreground layer: ColorOS 17 centered header, glowing bar, circular controls */
  GtkWidget *fg = anto_ui_stack(GTK_ORIENTATION_VERTICAL, ANTO_SPACING_SM,
                                "widget-media-fg");
  gtk_widget_set_hexpand(fg, TRUE);
  gtk_widget_set_vexpand(fg, TRUE);

  /* 1. Top Centered Track Title & Artist (also acts as the drag handle) */
  GtkWidget *header = anto_ui_stack(GTK_ORIENTATION_VERTICAL, 3,
                                    "widget-media-header");
  gtk_widget_set_hexpand(header, TRUE);

  v->track = anto_ui_text(s->track, "widget-media-title", 1);
  gtk_label_set_xalign(GTK_LABEL(v->track), 0.5f);
  gtk_widget_set_halign(v->track, GTK_ALIGN_CENTER);

  v->artist = anto_ui_text(s->artist, "widget-media-artist", 1);
  gtk_label_set_xalign(GTK_LABEL(v->artist), 0.5f);
  gtk_widget_set_halign(v->artist, GTK_ALIGN_CENTER);

  gtk_box_append(GTK_BOX(header), v->track);
  gtk_box_append(GTK_BOX(header), v->artist);
  gtk_box_append(GTK_BOX(fg), header);

  /* Expose the header to widget_view_new so the card uses ColorOS 17's clean top */
  g_object_set_data(G_OBJECT(overlay), "custom-drag-header", header);
  g_object_set_data(G_OBJECT(overlay), "full-bleed-panel", GINT_TO_POINTER(1));

  /* 2. Middle Glowing Progress Bar with Elapsed / Total Time */
  GtkWidget *progress_row = widget_spectrum_new(s);
  gtk_widget_set_vexpand(progress_row, TRUE);
  gtk_widget_set_valign(progress_row, GTK_ALIGN_CENTER);
  gtk_box_append(GTK_BOX(fg), progress_row);

  /* 3. Bottom Transport Row: [Prev] [Play/Pause] [Next] centered + [Output] right */
  GtkWidget *bottom = gtk_center_box_new();
  gtk_widget_add_css_class(bottom, "widget-media-bottom");
  gtk_widget_set_hexpand(bottom, TRUE);
  gtk_widget_set_valign(bottom, GTK_ALIGN_END);

  GtkWidget *transport = anto_ui_stack(GTK_ORIENTATION_HORIZONTAL,
                                       ANTO_SPACING_LG, "widget-controls");
  gtk_widget_set_halign(transport, GTK_ALIGN_CENTER);
  gtk_widget_set_valign(transport, GTK_ALIGN_CENTER);

  v->previous = control_button(v, "media-skip-backward-symbolic",
                               "Traccia precedente", "Previous",
                               "widget-media-transport");
  v->play = control_button(v, "media-playback-start-symbolic", "Play / pausa",
                           "PlayPause", "widget-media-play");
  v->next = control_button(v, "media-skip-forward-symbolic",
                           "Traccia successiva", "Next",
                           "widget-media-transport");

  gtk_box_append(GTK_BOX(transport), v->previous);
  gtk_box_append(GTK_BOX(transport), v->play);
  gtk_box_append(GTK_BOX(transport), v->next);
  gtk_center_box_set_center_widget(GTK_CENTER_BOX(bottom), transport);

  v->output = anto_ui_icon_button("audio-speakers-symbolic", "Uscita audio");
  gtk_widget_set_focusable(v->output, FALSE);
  gtk_widget_set_valign(v->output, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class(v->output, "widget-media-output");
  g_signal_connect(v->output, "clicked", G_CALLBACK(open_audio), NULL);
  gtk_center_box_set_end_widget(GTK_CENTER_BOX(bottom), v->output);

  gtk_box_append(GTK_BOX(fg), bottom);
  gtk_overlay_add_overlay(GTK_OVERLAY(overlay), fg);

  g_object_set_data_full(G_OBJECT(overlay), "view", v, free_view);
  g_signal_connect_object(s, "changed", G_CALLBACK(update), overlay, 0);
  update(s, W_CHANGED_MEDIA, overlay);
  return overlay;
}

WIDGET_DECLARE(media, "Musica", "multimedia-player-symbolic",
               "Controlli musicali e spettro dal vivo", "audio",
               "spotify spectrum", 420, 224, TRUE, TRUE, 360,
               W_CHANGED_MEDIA | W_CHANGED_SPECTRUM, widget_media_new);
