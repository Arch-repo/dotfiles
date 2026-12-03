#include "internal.h"
#include <json-c/json.h>

static const char *history_string(json_object *record, const char *key, const char *fallback) {
    json_object *value = NULL;
    return json_object_object_get_ex(record, key, &value) && json_object_is_type(value, json_type_string)
        ? json_object_get_string(value) : fallback;
}

static void history_copied(GObject *object, GAsyncResult *result, gpointer data) {
    g_autofree char *text = data;
    g_autoptr(GError) error = NULL;
    int choice = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(object), result, &error);
    if (choice == 1) {
        GdkDisplay *display = gdk_display_get_default();
        if (display) gdk_clipboard_set_text(gdk_display_get_clipboard(display), text);
    }
}

static void history_open(MenuApp *app, gpointer data) {
    const char *text = data;
    g_autoptr(GtkAlertDialog) dialog = gtk_alert_dialog_new("Notifica archiviata");
    gtk_alert_dialog_set_detail(dialog, text);
    const char *buttons[] = {"Chiudi", "Copia testo", NULL};
    gtk_alert_dialog_set_buttons(dialog, buttons);
    gtk_alert_dialog_set_cancel_button(dialog, 0);
    gtk_alert_dialog_set_default_button(dialog, 0);
    gtk_alert_dialog_choose(dialog, app->window, NULL, history_copied, g_strdup(text));
}

static void history_received(const char *output, const GError *error,
                             gboolean changed, gpointer data) {
    NotificationsLive *live = data;
    MenuApp *app = live->app;
    if (app->closing || !live->mounted ||
        g_strcmp0(app->current_page, "notifications") || (!changed && !error)) return;
    /* Controls stay mounted. Only the archive rows change on a bus event. */
    for (GtkWidget *row = gtk_widget_get_first_child(app->list); row;) {
        GtkWidget *next = gtk_widget_get_next_sibling(row);
        if (g_object_get_data(G_OBJECT(row), "notification-history"))
            gtk_list_box_remove(GTK_LIST_BOX(app->list), row);
        row = next;
    }
    json_object *records = !error && output ? json_tokener_parse(output) : NULL;
    if (!records || !json_object_is_type(records, json_type_array) || !json_object_array_length(records)) {
        menu_add_item(app, "mail-read-symbolic", error ? "Archivio non disponibile" : "Nessuna notifica salvata",
            error ? "Controlla il servizio della cronologia notifiche" : "Le nuove notifiche restano qui anche dopo la chiusura", NULL, NULL, NULL, NULL);
        g_object_set_data(G_OBJECT(gtk_widget_get_last_child(app->list)), "notification-history", GINT_TO_POINTER(1));
        if (records) json_object_put(records);
        return;
    }
    for (size_t i = 0; i < json_object_array_length(records); i++) {
        json_object *record = json_object_array_get_idx(records, i);
        const char *name = history_string(record, "app", "App");
        const char *summary = history_string(record, "summary", "Notifica");
        const char *body = history_string(record, "body", "");
        json_object *value = NULL;
        json_object_object_get_ex(record, "time", &value);
        g_autoptr(GDateTime) when = g_date_time_new_from_unix_local(json_object_get_int64(value));
        g_autofree char *date = when ? g_date_time_format(when, "%d/%m %H:%M") : g_strdup("");
        g_autofree char *detail = g_strdup_printf("%s · %s\n%s", name, date, body);
        g_autofree char *full = g_strdup_printf("%s · %s\n\n%s\n\n%s", name, date, summary, body);
        g_autofree char *search = g_strdup_printf("%s %s %s %s", name, date, summary, body);
        json_object_object_get_ex(record, "urgency", &value);
        gboolean critical = json_object_get_int(value) == 2;
        menu_add_item(app, critical ? "dialog-warning-symbolic" : "mail-unread-symbolic",
            *summary ? summary : name, detail, critical ? "URGENTE" : NULL,
            history_open, g_strdup(full), g_free);
        GtkWidget *row = gtk_widget_get_last_child(app->list);
        anto_notifications_set_search(row, search);
        g_object_set_data(G_OBJECT(row), "notification-history", GINT_TO_POINTER(1));
    }
    gtk_list_box_invalidate_filter(GTK_LIST_BOX(app->list));
    json_object_put(records);
}

void anto_notifications_history_start(NotificationsLive *live) {
    if (!live->history_query) {
        g_autofree char *backend = menu_backend_path();
        const char *argv[] = {backend, "notifications", "history", NULL};
        live->history_query = anto_query_new(G_OBJECT(live->app->window), argv, 5, history_received, live);
    }
    anto_query_request(live->history_query);
}
