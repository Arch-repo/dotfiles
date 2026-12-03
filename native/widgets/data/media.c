#include "widgets.h"
#include <string.h>
#define PLAYER_PATH "/org/mpris/MediaPlayer2"
#define PLAYER_INTERFACE "org.mpris.MediaPlayer2.Player"
typedef struct {
  WidgetStore *store;
  guint pending;
  int score;
  char *name, *track, *artist, *art, *track_id;
  gint64 position_us, length_us;
  gboolean playing, play, pause, next, previous;
} Scan;
typedef struct {
  Scan *scan;
  char *name;
} Request;
static gboolean flag(GVariant *dict, const char *key) {
  gboolean value = FALSE;
  g_variant_lookup(dict, key, "b", &value);
  return value;
}
static gint64 variant_int64(GVariant *dict, const char *key) {
  if (!dict)
    return 0;
  g_autoptr(GVariant) val = g_variant_lookup_value(dict, key, NULL);
  while (val && g_variant_is_of_type(val, G_VARIANT_TYPE_VARIANT)) {
    GVariant *inner = g_variant_get_variant(val);
    g_variant_unref(val);
    val = inner;
  }
  if (!val)
    return 0;
  if (g_variant_is_of_type(val, G_VARIANT_TYPE_INT64))
    return g_variant_get_int64(val);
  if (g_variant_is_of_type(val, G_VARIANT_TYPE_UINT64))
    return (gint64)g_variant_get_uint64(val);
  if (g_variant_is_of_type(val, G_VARIANT_TYPE_INT32))
    return g_variant_get_int32(val);
  if (g_variant_is_of_type(val, G_VARIANT_TYPE_UINT32))
    return g_variant_get_uint32(val);
  if (g_variant_is_of_type(val, G_VARIANT_TYPE_DOUBLE))
    return (gint64)g_variant_get_double(val);
  return 0;
}
static char *variant_string_or_path(GVariant *dict, const char *key) {
  if (!dict)
    return NULL;
  g_autoptr(GVariant) val = g_variant_lookup_value(dict, key, NULL);
  while (val && g_variant_is_of_type(val, G_VARIANT_TYPE_VARIANT)) {
    GVariant *inner = g_variant_get_variant(val);
    g_variant_unref(val);
    val = inner;
  }
  if (!val)
    return NULL;
  if (g_variant_is_of_type(val, G_VARIANT_TYPE_STRING) ||
      g_variant_is_of_type(val, G_VARIANT_TYPE_OBJECT_PATH))
    return g_strdup(g_variant_get_string(val, NULL));
  return NULL;
}
typedef struct {
  WidgetStore *store;
  char *url;
  char *dest;
} ArtFetch;
static void art_fetch_done(GObject *source, GAsyncResult *res, gpointer data) {
  ArtFetch *f = data;
  g_autoptr(GError) err = NULL;
  if (g_subprocess_wait_check_finish(G_SUBPROCESS(source), res, &err) &&
      !f->store->stopped && g_file_test(f->dest, G_FILE_TEST_EXISTS)) {
    g_free(f->store->art);
    f->store->art = g_strdup(f->dest);
    widget_store_changed(f->store, W_CHANGED_MEDIA);
  }
  g_object_unref(f->store);
  g_free(f->url);
  g_free(f->dest);
  g_free(f);
}
static void fetch_remote_art(WidgetStore *s, const char *url) {
  static char *last_url = NULL;
  static char *last_dest = NULL;
  if (last_url && !g_strcmp0(last_url, url) && last_dest &&
      g_file_test(last_dest, G_FILE_TEST_EXISTS)) {
    g_free(s->art);
    s->art = g_strdup(last_dest);
    return;
  }
  const char *runtime = g_get_user_runtime_dir();
  guint hash = g_str_hash(url);
  char *dest = g_strdup_printf("%s/anto426-art-%08x.img",
                               runtime ? runtime : "/tmp", hash);
  g_free(last_url);
  last_url = g_strdup(url);
  g_free(last_dest);
  last_dest = g_strdup(dest);
  if (g_file_test(dest, G_FILE_TEST_EXISTS)) {
    g_free(s->art);
    s->art = dest;
    return;
  }
  g_autoptr(GError) err = NULL;
  const char *argv[] = {"curl", "-fsSL", "--max-time", "4",
                        "-o",   dest,    url,          NULL};
  GSubprocess *proc =
      g_subprocess_newv(argv, G_SUBPROCESS_FLAGS_STDERR_SILENCE, &err);
  if (!proc) {
    g_free(dest);
    return;
  }
  ArtFetch *f = g_new0(ArtFetch, 1);
  f->store = g_object_ref(s);
  f->url = g_strdup(url);
  f->dest = dest;
  g_subprocess_wait_check_async(proc, s->cancel, art_fetch_done, f);
  g_object_unref(proc);
}
static void scan_done(Scan *scan) {
  WidgetStore *s = scan->store;
  s->media_busy = FALSE;
  if (!s->stopped) {
    g_free(s->player);
    s->player = g_steal_pointer(&scan->name);
    g_free(s->track);
    s->track = scan->track ? g_steal_pointer(&scan->track)
                           : g_strdup("Nessuna riproduzione");
    g_free(s->artist);
    s->artist = scan->artist ? g_steal_pointer(&scan->artist)
                             : g_strdup("Apri la tua app musicale");
    g_free(s->track_id);
    s->track_id = g_steal_pointer(&scan->track_id);
    if (scan->art && (g_str_has_prefix(scan->art, "http://") ||
                      g_str_has_prefix(scan->art, "https://"))) {
      fetch_remote_art(s, scan->art);
    } else {
      g_free(s->art);
      s->art = g_steal_pointer(&scan->art);
    }
    s->position_us = scan->position_us;
    s->length_us = scan->length_us;
    s->position_time = g_get_monotonic_time();
    s->playing = scan->playing;
    s->remote_media =
        s->player &&
        g_str_has_prefix(s->player, "org.mpris.MediaPlayer2.kdeconnect.");
    s->can_play = scan->play;
    s->can_pause = scan->pause;
    s->can_next = scan->next;
    s->can_previous = scan->previous;
    widget_store_changed(s, W_CHANGED_MEDIA);
    if (s->media_pending) {
      s->media_pending = FALSE;
      widget_media_refresh(s);
    }
  }
  g_free(scan->name);
  g_free(scan->track);
  g_free(scan->artist);
  g_free(scan->art);
  g_free(scan->track_id);
  g_object_unref(s);
  g_free(scan);
}
static void properties_ready(GObject *object, GAsyncResult *result,
                             gpointer data) {
  Request *r = data;
  Scan *scan = r->scan;
  WidgetStore *s = scan->store;
  g_autoptr(GError) error = NULL;
  g_autoptr(GVariant) reply =
      g_dbus_connection_call_finish(G_DBUS_CONNECTION(object), result, &error);
  if (reply && !s->stopped) {
    g_autoptr(GVariant) properties = g_variant_get_child_value(reply, 0);
    const char *status = "Stopped";
    g_variant_lookup(properties, "PlaybackStatus", "&s", &status);
    gboolean playing = !g_strcmp0(status, "Playing");
    int score =
        (playing ? 100 : 10) +
        (!g_str_has_prefix(r->name, "org.mpris.MediaPlayer2.kdeconnect.") ? 2
                                                                          : 0) +
        (g_strcmp0(s->player, r->name) == 0 ? 1 : 0);
    if (score > scan->score) {
      scan->score = score;
      g_free(scan->name);
      scan->name = g_strdup(r->name);
      scan->playing = playing;
      gboolean control = flag(properties, "CanControl");
      scan->play = control && flag(properties, "CanPlay");
      scan->pause = control && flag(properties, "CanPause");
      scan->next = control && flag(properties, "CanGoNext");
      scan->previous = control && flag(properties, "CanGoPrevious");
      scan->position_us = MAX(0, variant_int64(properties, "Position"));
      scan->length_us = 0;
      g_free(scan->track);
      scan->track = NULL;
      g_free(scan->artist);
      scan->artist = NULL;
      g_free(scan->art);
      scan->art = NULL;
      g_free(scan->track_id);
      scan->track_id = NULL;
      g_autoptr(GVariant) metadata = g_variant_lookup_value(
          properties, "Metadata", G_VARIANT_TYPE_VARDICT);
      if (metadata) {
        const char *title = NULL, *art = NULL;
        g_variant_lookup(metadata, "xesam:title", "&s", &title);
        g_variant_lookup(metadata, "mpris:artUrl", "&s", &art);
        scan->track_id = variant_string_or_path(metadata, "mpris:trackid");
        scan->length_us = MAX(0, variant_int64(metadata, "mpris:length"));
        scan->track = g_strdup(title && *title ? title : "La tua musica");
        g_auto(GStrv) artists = NULL;
        g_variant_lookup(metadata, "xesam:artist", "^as", &artists);
        scan->artist =
            artists && artists[0]
                ? g_strjoinv(", ", artists)
                : g_strdup(r->name + strlen("org.mpris.MediaPlayer2."));
        if (art && g_str_has_prefix(art, "file://"))
          scan->art = g_filename_from_uri(art, NULL, NULL);
        else if (art && *art)
          scan->art = g_strdup(art);
      }
    }
  }
  g_free(r->name);
  g_free(r);
  if (--scan->pending == 0)
    scan_done(scan);
}
static void names_ready(GObject *object, GAsyncResult *result, gpointer data) {
  Scan *scan = data;
  WidgetStore *s = scan->store;
  g_autoptr(GError) error = NULL;
  g_autoptr(GVariant) reply =
      g_dbus_connection_call_finish(G_DBUS_CONNECTION(object), result, &error);
  if (reply && !s->stopped) {
    g_auto(GStrv) names = NULL;
    g_variant_get(reply, "(^as)", &names);
    gboolean concrete = FALSE;
    for (guint i = 0; names[i]; i++)
      if (g_str_has_prefix(names[i], "org.mpris.MediaPlayer2.") &&
          strcmp(names[i], "org.mpris.MediaPlayer2.playerctld"))
        concrete = TRUE;
    for (guint i = 0; names[i]; i++)
      if (g_str_has_prefix(names[i], "org.mpris.MediaPlayer2.") &&
          !(concrete &&
            !strcmp(names[i], "org.mpris.MediaPlayer2.playerctld")) &&
          scan->pending < 32) {
        Request *r = g_new0(Request, 1);
        r->scan = scan;
        r->name = g_strdup(names[i]);
        scan->pending++;
        g_dbus_connection_call(
            s->bus, r->name, PLAYER_PATH, "org.freedesktop.DBus.Properties",
            "GetAll", g_variant_new("(s)", PLAYER_INTERFACE),
            G_VARIANT_TYPE("(a{sv})"), G_DBUS_CALL_FLAGS_NONE, 1500, s->cancel,
            properties_ready, r);
      }
  }
  if (!scan->pending)
    scan_done(scan);
}
void widget_media_refresh(WidgetStore *s) {
  if (s->stopped || !s->bus)
    return;
  if (s->media_busy) {
    s->media_pending = TRUE;
    return;
  }
  s->media_busy = TRUE;
  Scan *scan = g_new0(Scan, 1);
  scan->store = g_object_ref(s);
  g_dbus_connection_call(
      s->bus, "org.freedesktop.DBus", "/org/freedesktop/DBus",
      "org.freedesktop.DBus", "ListNames", NULL, G_VARIANT_TYPE("(as)"),
      G_DBUS_CALL_FLAGS_NONE, 1500, s->cancel, names_ready, scan);
}
static void media_signal(GDBusConnection *bus, const char *sender,
                         const char *path, const char *interface,
                         const char *signal, GVariant *parameters,
                         gpointer data) {
  (void)bus;
  (void)sender;
  (void)path;
  (void)interface;
  WidgetStore *s = data;
  if (!g_strcmp0(signal, "NameOwnerChanged")) {
    const char *name, *old, *next;
    g_variant_get(parameters, "(&s&s&s)", &name, &old, &next);
    if (!g_str_has_prefix(name, "org.mpris.MediaPlayer2."))
      return;
  } else if (!g_strcmp0(signal, "Seeked") && parameters &&
             g_variant_is_of_type(parameters, G_VARIANT_TYPE("(x)"))) {
    gint64 pos = 0;
    g_variant_get(parameters, "(x)", &pos);
    s->position_us = MAX(0, pos);
    s->position_time = g_get_monotonic_time();
    widget_store_changed(s, W_CHANGED_MEDIA);
  }
  widget_media_refresh(s);
}
static void bus_ready(GObject *object, GAsyncResult *result, gpointer data) {
  (void)object;
  WidgetStore *s = data;
  g_autoptr(GError) error = NULL;
  GDBusConnection *bus = g_bus_get_finish(result, &error);
  if (bus && !s->stopped) {
    s->bus = bus;
    s->media_subscription = g_dbus_connection_signal_subscribe(
        bus, NULL, "org.freedesktop.DBus.Properties", "PropertiesChanged",
        PLAYER_PATH, NULL, G_DBUS_SIGNAL_FLAGS_NONE, media_signal, s, NULL);
    s->seek_subscription = g_dbus_connection_signal_subscribe(
        bus, NULL, PLAYER_INTERFACE, "Seeked", PLAYER_PATH, NULL,
        G_DBUS_SIGNAL_FLAGS_NONE, media_signal, s, NULL);
    s->owner_subscription = g_dbus_connection_signal_subscribe(
        bus, "org.freedesktop.DBus", "org.freedesktop.DBus", "NameOwnerChanged",
        "/org/freedesktop/DBus", NULL, G_DBUS_SIGNAL_FLAGS_NONE, media_signal,
        s, NULL);
    widget_media_refresh(s);
  } else if (bus)
    g_object_unref(bus);
  g_object_unref(s);
}
void widget_media_start(WidgetStore *s) {
  g_bus_get(G_BUS_TYPE_SESSION, s->cancel, bus_ready, g_object_ref(s));
}
static void control_done(GObject *object, GAsyncResult *result, gpointer data) {
  WidgetStore *s = data;
  g_autoptr(GError) error = NULL;
  g_autoptr(GVariant) reply =
      g_dbus_connection_call_finish(G_DBUS_CONNECTION(object), result, &error);
  if (!s->stopped)
    widget_media_refresh(s);
  g_object_unref(s);
}
void widget_media_control(WidgetStore *s, const char *method) {
  if (!s->bus || !s->player || s->stopped)
    return;
  gboolean allowed = (!g_strcmp0(method, "Next") && s->can_next) ||
                     (!g_strcmp0(method, "Previous") && s->can_previous) ||
                     (!g_strcmp0(method, "PlayPause") &&
                      (s->playing ? s->can_pause : s->can_play));
  if (allowed)
    g_dbus_connection_call(s->bus, s->player, PLAYER_PATH, PLAYER_INTERFACE,
                           method, NULL, NULL, G_DBUS_CALL_FLAGS_NONE, 1500,
                           s->cancel, control_done, g_object_ref(s));
}
void widget_media_seek(WidgetStore *s, double fraction) {
  if (!s->bus || !s->player || s->stopped || s->length_us <= 0)
    return;
  gint64 target =
      (gint64)(CLAMP(fraction, 0.0, 1.0) * (double)s->length_us);
  gint64 current = s->position_us;
  if (s->playing && s->position_time > 0) {
    gint64 delta = g_get_monotonic_time() - s->position_time;
    if (delta > 0)
      current += delta;
  }
  s->position_us = target;
  s->position_time = g_get_monotonic_time();
  widget_store_changed(s, W_CHANGED_MEDIA);
  if (s->track_id && g_variant_is_object_path(s->track_id)) {
    g_dbus_connection_call(s->bus, s->player, PLAYER_PATH, PLAYER_INTERFACE,
                           "SetPosition",
                           g_variant_new("(ox)", s->track_id, target), NULL,
                           G_DBUS_CALL_FLAGS_NONE, 1500, s->cancel,
                           control_done, g_object_ref(s));
  } else {
    g_dbus_connection_call(s->bus, s->player, PLAYER_PATH, PLAYER_INTERFACE,
                           "Seek", g_variant_new("(x)", target - current),
                           NULL, G_DBUS_CALL_FLAGS_NONE, 1500, s->cancel,
                           control_done, g_object_ref(s));
  }
}
