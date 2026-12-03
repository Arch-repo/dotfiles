#include "bar.hpp"
#include "space.hpp"
#include <locale.h>

void bar_spawn(const char *const argv[]) {
  g_autoptr(GError) error=nullptr;
  GSubprocess *process=g_subprocess_newv(argv,static_cast<GSubprocessFlags>(G_SUBPROCESS_FLAGS_STDOUT_SILENCE|G_SUBPROCESS_FLAGS_STDERR_SILENCE),&error);
  if(process)g_object_unref(process); else g_warning("%s",error->message);
}
void bar_menu(const char *page) {
  g_autofree char *path=g_build_filename(g_get_home_dir(),".local/bin/anto-menu",nullptr);
  const char *argv[]={path,page,nullptr};bar_spawn(argv);
}
BarView::~BarView() {
  if(animation){gtk_widget_remove_tick_callback(bounds,animation);animation=0;}
  if(fx_tick){gtk_widget_remove_tick_callback(bounds,fx_tick);fx_tick=0;}
  if(collapse){g_source_remove(collapse);collapse=0;}
  bar_space_stop(this);
  for(auto *window:{island,left,right,reserve})if(window)gtk_window_destroy(window);
  g_clear_object(&art_texture);
  g_clear_object(&monitor);
}
Bar::~Bar() {
  stopping=true;
  if(media_store)widget_store_stop(media_store);
  if(cancel)g_cancellable_cancel(cancel);
  for(guint source:{clock_tick,refresh_tick,snooze_timer,hypr_retry,audio_retry,model_refresh})if(source)g_source_remove(source);
  views.clear();
  g_clear_object(&media_store);
  if(audio_process)g_subprocess_force_exit(audio_process);
  for(auto *query:{monitors_query,workspaces_query,window_query,volume_query}){anto_query_close(query);if(query)g_object_unref(query);}
  if(bus){if(mpris_subscription)g_dbus_connection_signal_unsubscribe(bus,mpris_subscription);if(frontend_subscription)g_dbus_connection_signal_unsubscribe(bus,frontend_subscription);if(notification_registration)g_dbus_connection_unregister_object(bus,notification_registration);if(control_registration)g_dbus_connection_unregister_object(bus,control_registration);}
  if(notification_owner)g_bus_unown_name(notification_owner);
  if(control_owner)g_bus_unown_name(control_owner);
  players.clear();notices.clear();
  g_clear_object(&audio_stream);g_clear_object(&audio_process);g_clear_object(&hypr_stream);g_clear_object(&hypr_connection);
  g_clear_object(&network);g_clear_object(&battery);g_clear_object(&bus);g_clear_object(&system);g_clear_object(&cancel);g_clear_object(&monitors);
  if(workspace_state)json_object_put(workspace_state);
  if(monitor_state)json_object_put(monitor_state);
  if(notification_info)g_dbus_node_info_unref(notification_info);
  if(control_info)g_dbus_node_info_unref(control_info);
  if(database)sqlite3_close(database);
}
static void activate(GApplication *application,gpointer data) {
  Bar *bar=static_cast<Bar*>(data);
  if(bar->ready)return;
  bar->application=GTK_APPLICATION(application);
  bar->cancel=g_cancellable_new();
  bar->media_store=widget_store_new();
  bar_style(bar);bar_sync_monitors(bar);bar_notifications_start(bar);bar_model_start(bar);
  bar->ready=true;g_application_hold(application);
}
static int command_line(GApplication *application,GApplicationCommandLine *command,gpointer data) {
  Bar *bar=static_cast<Bar*>(data);g_application_activate(application);
  int argc=0;g_auto(GStrv) argv=g_application_command_line_get_arguments(command,&argc);
  if(argc>1) {
    std::string operation=argv[1];
    if(operation=="media") {
      if(!bar->views.empty())bar_island_media(bar->views.front().get());
    } else if(operation=="close") {
      for(auto &v:bar->views)bar_island_close(v.get());
    } else if(operation=="toggle"||operation=="notifications") {
      if(!bar->views.empty()) {auto *v=bar->views.front().get();if(v->expanded&&operation=="toggle")bar_island_close(v);else bar_island_open(v,true);}
    } else if(operation=="dnd")bar_dnd_set(bar,!bar->dnd);
    else if(operation=="resume")bar_dnd_set(bar,false);
    else if(operation=="reload")bar_style(bar);
    else if(operation=="quit")g_application_quit(application);
    else if(operation=="status")g_application_command_line_print(command,"{\"notifications\":%zu,\"dnd\":%s,\"monitors\":%zu}\n",bar->notices.size(),bar->dnd?"true":"false",bar->views.size());
  }
  return 0;
}
int main(int argc,char **argv) {
  setlocale(LC_ALL,"");g_setenv("GDK_BACKEND","wayland",TRUE);g_setenv("GTK_THEME","Adwaita:dark",FALSE);
  GtkApplication *application=gtk_application_new("com.anto426.Bar",G_APPLICATION_HANDLES_COMMAND_LINE);
  int result;
  {
    Bar bar;
    g_signal_connect(application,"activate",G_CALLBACK(activate),&bar);
    g_signal_connect(application,"command-line",G_CALLBACK(command_line),&bar);
    result=g_application_run(G_APPLICATION(application),argc,argv);
    bar.stopping=true;
  }
  g_object_unref(application);return result;
}
