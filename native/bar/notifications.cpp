#include "bar.hpp"
#include <glib/gstdio.h>
#include <sys/stat.h>

static constexpr const char *path="/org/freedesktop/Notifications";
static constexpr const char *interface="org.freedesktop.Notifications";
static constexpr const char *control_path="/org/anto426/Bar";
static constexpr const char *control_interface="org.anto426.Bar";
static const char notification_xml[]=R"(<node><interface name="org.freedesktop.Notifications">
<method name="GetCapabilities"><arg type="as" direction="out"/></method>
<method name="GetServerInformation"><arg type="s" direction="out"/><arg type="s" direction="out"/><arg type="s" direction="out"/><arg type="s" direction="out"/></method>
<method name="Notify"><arg type="s" direction="in"/><arg type="u" direction="in"/><arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="as" direction="in"/><arg type="a{sv}" direction="in"/><arg type="i" direction="in"/><arg type="u" direction="out"/></method>
<method name="CloseNotification"><arg type="u" direction="in"/></method>
<signal name="NotificationClosed"><arg type="u"/><arg type="u"/></signal>
<signal name="ActionInvoked"><arg type="u"/><arg type="s"/></signal>
<signal name="NotificationReplied"><arg type="u"/><arg type="s"/></signal>
</interface></node>)";
static const char control_xml[]=R"(<node><interface name="org.anto426.Bar">
<method name="GetDnd"><arg type="b" direction="out"/></method>
<method name="SetDnd"><arg type="b" direction="in"/></method>
<method name="ToggleDnd"><arg type="b" direction="out"/></method>
<method name="Snooze"><arg type="u" direction="in"/></method>
<method name="NotificationCount"><arg type="u" direction="out"/></method>
<method name="SetVisibility"><arg type="b" direction="in"/></method>
<method name="ToggleVisibility"/>
<method name="CloseAllNotifications"/>
<method name="ClearArchive"/>
<method name="CloseNotification"><arg type="u" direction="in"/></method>
<method name="ReloadCss"/>
<method name="Snapshot"><arg type="s" direction="out"/></method>
<method name="History"><arg type="s" direction="out"/></method>
<signal name="Changed"><arg type="u"/><arg type="b"/><arg type="x"/></signal>
</interface></node>)";

static std::string plain(const char *text) {
  if(!text)return {};
  g_autofree char *parsed=nullptr;
  if(pango_parse_markup(text,-1,0,nullptr,&parsed,nullptr,nullptr))return parsed;
  return text;
}
static std::string bounded(std::string value,size_t maximum) {
  if(value.size()>maximum)value.resize(maximum);
  while(!value.empty()&&!g_utf8_validate(value.c_str(),value.size(),nullptr))value.pop_back();
  return value;
}
static guint count(Bar *bar) {
  return std::count_if(bar->notices.begin(),bar->notices.end(),[](auto &n){return !n->closed;});
}
Notice *bar_notice_find(Bar *bar,guint id) {
  if(!id)return nullptr;
  for(auto &n:bar->notices)if(n->id==id)return n.get();
  return nullptr;
}
void bar_emit_state(Bar *bar) {
  if(bar->bus)g_dbus_connection_emit_signal(bar->bus,nullptr,control_path,control_interface,"Changed",g_variant_new("(ubx)",count(bar),bar->dnd,bar->dnd_until),nullptr);
  bar_render(bar);
}
static void archive(Bar *bar,Notice *n) {
  if(!bar->database||n->transient)return;
  sqlite3_stmt *statement=nullptr;
  if(sqlite3_prepare_v2(bar->database,"INSERT OR REPLACE INTO history VALUES (?,?,?,?,?,?,?)",-1,&statement,nullptr)!=SQLITE_OK)return;
  sqlite3_bind_text(statement,1,bar->scope.c_str(),-1,SQLITE_TRANSIENT);sqlite3_bind_int64(statement,2,n->id);sqlite3_bind_int64(statement,3,n->time);
  sqlite3_bind_text(statement,4,n->app.c_str(),-1,SQLITE_TRANSIENT);sqlite3_bind_text(statement,5,n->summary.c_str(),-1,SQLITE_TRANSIENT);sqlite3_bind_text(statement,6,n->body.c_str(),-1,SQLITE_TRANSIENT);sqlite3_bind_int(statement,7,n->urgency);
  if(sqlite3_step(statement)!=SQLITE_DONE)g_warning("Notification archive: %s",sqlite3_errmsg(bar->database));
  sqlite3_finalize(statement);
  sqlite3_exec(bar->database,"DELETE FROM history WHERE time < strftime('%s','now') - 2592000; DELETE FROM history WHERE rowid NOT IN (SELECT rowid FROM history ORDER BY time DESC LIMIT 500)",nullptr,nullptr,nullptr);
}
static void archive_open(Bar *bar) {
  g_autofree char *directory=g_build_filename(g_get_user_data_dir(),"anto426/notifications",nullptr);
  g_mkdir_with_parents(directory,0700);
  g_autofree char *file=g_build_filename(directory,"history.sqlite3",nullptr);
  if(sqlite3_open_v2(file,&bar->database,SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE,nullptr)!=SQLITE_OK){g_warning("Cannot open notification archive");if(bar->database)sqlite3_close(bar->database);bar->database=nullptr;return;}
  g_chmod(file,0600);sqlite3_busy_timeout(bar->database,1500);
  sqlite3_exec(bar->database,"CREATE TABLE IF NOT EXISTS history (scope TEXT, id INTEGER, time REAL, app TEXT, summary TEXT, body TEXT, urgency INTEGER, PRIMARY KEY(scope,id)); CREATE TABLE IF NOT EXISTS metadata (key TEXT PRIMARY KEY,value TEXT); DELETE FROM history WHERE time < strftime('%s','now') - 2592000",nullptr,nullptr,nullptr);
  sqlite3_stmt *query=nullptr;
  if(sqlite3_prepare_v2(bar->database,"SELECT time,app,summary,body,urgency FROM history ORDER BY time DESC LIMIT 500",-1,&query,nullptr)==SQLITE_OK) {
    while(sqlite3_step(query)==SQLITE_ROW) {
      auto n=std::make_unique<Notice>();n->bar=bar;n->closed=true;n->time=sqlite3_column_int64(query,0);
      auto text=[&](int col){const auto *s=sqlite3_column_text(query,col);return std::string(s?reinterpret_cast<const char*>(s):"");};
      n->app=text(1);n->summary=text(2);n->body=text(3);n->urgency=sqlite3_column_int(query,4);bar->notices.push_back(std::move(n));
    }
  }
  sqlite3_finalize(query);
}
void bar_notice_close(Bar *bar,guint id,guint reason) {
  Notice *n=bar_notice_find(bar,id);if(!n||n->closed)return;
  if(n->timer){g_source_remove(n->timer);n->timer=0;}
  n->closed=true;
  g_dbus_connection_emit_signal(bar->bus,n->sender.c_str(),path,interface,"NotificationClosed",g_variant_new("(uu)",id,reason),nullptr);
  for(auto &v:bar->views)if(v->shown==id&&!v->center)bar_island_close(v.get());
  bar_emit_state(bar);
}
void bar_notice_action(Bar *bar,guint id,const char *action,const char *reply) {
  Notice *n=bar_notice_find(bar,id);if(!n||n->closed||!action)return;
  bool valid=false;
  for(size_t i=0;i+1<n->actions.size();i+=2)if(n->actions[i]==action)valid=true;
  if(!valid)return;
  if(reply&&n->reply)g_dbus_connection_emit_signal(bar->bus,n->sender.c_str(),path,interface,"NotificationReplied",g_variant_new("(us)",id,reply),nullptr);
  else g_dbus_connection_emit_signal(bar->bus,n->sender.c_str(),path,interface,"ActionInvoked",g_variant_new("(us)",id,action),nullptr);
  if(!n->resident)bar_notice_close(bar,id,2);
}
static gboolean expired(gpointer data) {
  Notice *n=static_cast<Notice*>(data);
  for(auto &view:n->bar->views)if(view->expanded&&view->shown==n->id) {
    GtkWidget *focus=gtk_window_get_focus(view->island);
    if(view->hovered||(focus&&GTK_IS_EDITABLE(focus)))return G_SOURCE_CONTINUE;
  }
  n->timer=0;bar_notice_close(n->bar,n->id,1);return G_SOURCE_REMOVE;
}
static void state_save(Bar *bar) {
  g_autoptr(GKeyFile) config=g_key_file_new();g_key_file_set_boolean(config,"notifications","dnd",bar->dnd);g_key_file_set_int64(config,"notifications","until",bar->dnd_until);
  gsize length=0;g_autofree char *text=g_key_file_to_data(config,&length,nullptr);
  g_file_set_contents_full(bar->state_path.c_str(),text,length,G_FILE_SET_CONTENTS_CONSISTENT,0600,nullptr);
}
void bar_dnd_set(Bar *bar,bool enabled,guint minutes) {
  if(bar->snooze_timer){g_source_remove(bar->snooze_timer);bar->snooze_timer=0;}
  bar->dnd=enabled;bar->dnd_until=enabled&&minutes?g_get_real_time()/G_USEC_PER_SEC+minutes*60:0;
  if(bar->dnd_until)bar->snooze_timer=g_timeout_add_seconds(minutes*60,[](gpointer data)->gboolean{auto *b=static_cast<Bar*>(data);b->snooze_timer=0;bar_dnd_set(b,false);return G_SOURCE_REMOVE;},bar);
  if(enabled)for(auto &v:bar->views)if(!v->center)bar_island_close(v.get());
  state_save(bar);bar_emit_state(bar);
}
void bar_archive_clear(Bar *bar) {
  for(auto &n:bar->notices)if(!n->closed)bar_notice_close(bar,n->id,2);
  for(auto &v:bar->views){v->shown=0;if(!v->center)bar_island_close(v.get());}
  if(bar->database)sqlite3_exec(bar->database,"DELETE FROM history",nullptr,nullptr,nullptr);
  bar->notices.clear();bar_emit_state(bar);
}
static void texture_hint(Notice *n,GVariant *hints) {
  g_autoptr(GVariant) image=g_variant_lookup_value(hints,"image-data",G_VARIANT_TYPE("(iiibiiay)"));
  if(!image)image=g_variant_lookup_value(hints,"image_data",G_VARIANT_TYPE("(iiibiiay)"));
  if(!image)return;
  int width,height,stride,bits,channels;gboolean alpha;GVariant *pixels=nullptr;
  g_variant_get(image,"(iiibii@ay)",&width,&height,&stride,&alpha,&bits,&channels,&pixels);
  gsize length=0;const auto *data=static_cast<const guint8*>(g_variant_get_fixed_array(pixels,&length,1));
  if(width>0&&height>0&&width<=2048&&height<=2048&&bits==8&&channels==(alpha?4:3)&&stride>=width*channels&&length>=static_cast<gsize>(stride)*(height-1)+width*channels&&length<=32*1024*1024) {
    GBytes *bytes=g_bytes_new(data,length);n->texture=gdk_memory_texture_new(width,height,alpha?GDK_MEMORY_R8G8B8A8:GDK_MEMORY_R8G8B8,bytes,stride);g_bytes_unref(bytes);
  }
  g_variant_unref(pixels);
}
static void notification_call(GDBusConnection*,const char *sender,const char*,const char*,const char *method,GVariant *parameters,GDBusMethodInvocation *invocation,gpointer data) {
  Bar *bar=static_cast<Bar*>(data);
  if(!strcmp(method,"GetCapabilities")) {
    const char *capabilities[]={"actions","body","icon-static","persistence","inline-reply",nullptr};
    g_dbus_method_invocation_return_value(invocation,g_variant_new("(^as)",capabilities));
  } else if(!strcmp(method,"GetServerInformation"))g_dbus_method_invocation_return_value(invocation,g_variant_new("(ssss)","Anto Island","Anto Desktop","1.0","1.2"));
  else if(!strcmp(method,"CloseNotification")) {
    guint id;g_variant_get(parameters,"(u)",&id);Notice *n=bar_notice_find(bar,id);
    if(n&&n->sender==sender)bar_notice_close(bar,id,3);
    g_dbus_method_invocation_return_value(invocation,nullptr);
  } else if(!strcmp(method,"Notify")) {
    const char *app,*icon,*summary,*body;guint replaces;int timeout;GVariant *actions,*hints;
    g_variant_get(parameters,"(&su&s&s&s@as@a{sv}i)",&app,&replaces,&icon,&summary,&body,&actions,&hints,&timeout);
    Notice *n=bar_notice_find(bar,replaces);
    if(n&&(n->sender!=sender||n->closed))n=nullptr;
    if(!n) {
      auto record=std::make_unique<Notice>();n=record.get();n->bar=bar;
      do{n->id=bar->next_id++;}while(!n->id||bar_notice_find(bar,n->id));
      bar->notices.insert(bar->notices.begin(),std::move(record));
    } else {
      if(n->timer)g_source_remove(n->timer);
      n->timer=0;g_clear_object(&n->texture);
      auto at=std::find_if(bar->notices.begin(),bar->notices.end(),[n](auto &item){return item.get()==n;});std::rotate(bar->notices.begin(),at,at+1);
    }
    n->sender=sender;n->app=bounded(app,256);n->summary=bounded(plain(summary),2048);n->body=bounded(plain(body),16384);n->icon=bounded(icon,4096);n->time=g_get_real_time()/G_USEC_PER_SEC;
    if(n->icon.empty()) {
      const char *hint_icon=nullptr;
      if(g_variant_lookup(hints,"image-path","&s",&hint_icon)&&hint_icon&&*hint_icon)n->icon=bounded(hint_icon,4096);
      else if(g_variant_lookup(hints,"image_path","&s",&hint_icon)&&hint_icon&&*hint_icon)n->icon=bounded(hint_icon,4096);
      else if(g_variant_lookup(hints,"desktop-entry","&s",&hint_icon)&&hint_icon&&*hint_icon)n->icon=bounded(hint_icon,4096);
    }
    n->actions.clear();GVariantIter iterator;g_variant_iter_init(&iterator,actions);const char *value;
    while(g_variant_iter_next(&iterator,"&s",&value)&&n->actions.size()<32)n->actions.emplace_back(bounded(value,256));
    if(n->actions.size()%2)n->actions.pop_back();
    guint8 urgency=1;g_variant_lookup(hints,"urgency","y",&urgency);n->urgency=CLAMP(urgency,0,2);
    gboolean flag=FALSE;g_variant_lookup(hints,"transient","b",&flag);n->transient=flag;flag=FALSE;g_variant_lookup(hints,"resident","b",&flag);n->resident=flag;
    n->reply=std::find(n->actions.begin(),n->actions.end(),"inline-reply")!=n->actions.end();
    int progress=-1;g_variant_lookup(hints,"value","i",&progress);n->progress=CLAMP(progress,-1,100);
    texture_hint(n,hints);g_variant_unref(actions);g_variant_unref(hints);archive(bar,n);
    int duration=timeout<0?(n->urgency==2?0:n->urgency==0?5000:9000):timeout;
    if(duration>0)n->timer=g_timeout_add(std::max(100,duration),expired,n);
    g_dbus_method_invocation_return_value(invocation,g_variant_new("(u)",n->id));
    if(!bar->dnd)bar_show_notification(bar,n);
    // Bound the memory archive too; active records are never evicted.
    for(size_t i=bar->notices.size();i>500;--i)if(bar->notices[i-1]->closed)bar->notices.erase(bar->notices.begin()+i-1);
    bar_emit_state(bar);
  }
}
static void control_call(GDBusConnection*,const char*,const char*,const char*,const char *method,GVariant *parameters,GDBusMethodInvocation *invocation,gpointer data) {
  Bar *bar=static_cast<Bar*>(data);
  if(!strcmp(method,"GetDnd")) {g_dbus_method_invocation_return_value(invocation,g_variant_new("(b)",bar->dnd));return;}
  if(!strcmp(method,"ToggleDnd")){bar_dnd_set(bar,!bar->dnd);g_dbus_method_invocation_return_value(invocation,g_variant_new("(b)",bar->dnd));return;}
  if(!strcmp(method,"NotificationCount")){g_dbus_method_invocation_return_value(invocation,g_variant_new("(u)",count(bar)));return;}
  if(!strcmp(method,"Snapshot")) {
    size_t saved=std::count_if(bar->notices.begin(),bar->notices.end(),[](auto &notice){return !notice->transient;});
    g_autofree char *snapshot=g_strdup_printf("{\"dnd\":%s,\"count\":%u,\"until\":%" G_GINT64_FORMAT ",\"archived\":%zu}",bar->dnd?"true":"false",count(bar),bar->dnd_until,saved);
    g_dbus_method_invocation_return_value(invocation,g_variant_new("(s)",snapshot));return;
  }
  if(!strcmp(method,"History")) {
    json_object *records=json_object_new_array();
    for(auto &n:bar->notices)if(!n->transient) {
      json_object *record=json_object_new_object();
      json_object_object_add(record,"time",json_object_new_int64(n->time));
      json_object_object_add(record,"app",json_object_new_string(n->app.c_str()));
      json_object_object_add(record,"summary",json_object_new_string(n->summary.c_str()));
      json_object_object_add(record,"body",json_object_new_string(n->body.c_str()));
      json_object_object_add(record,"urgency",json_object_new_int(n->urgency));
      json_object_array_add(records,record);
    }
    g_dbus_method_invocation_return_value(invocation,g_variant_new("(s)",json_object_to_json_string_ext(records,JSON_C_TO_STRING_PLAIN)));
    json_object_put(records);return;
  }
  if(!strcmp(method,"SetDnd")){gboolean state;g_variant_get(parameters,"(b)",&state);bar_dnd_set(bar,state);}
  else if(!strcmp(method,"Snooze")) {
    guint minutes;g_variant_get(parameters,"(u)",&minutes);
    if(minutes!=15&&minutes!=30&&minutes!=60&&minutes!=120){g_dbus_method_invocation_return_error_literal(invocation,G_DBUS_ERROR,G_DBUS_ERROR_INVALID_ARGS,"Durata non valida");return;}
    bar_dnd_set(bar,true,minutes);
  } else if(!strcmp(method,"SetVisibility")||!strcmp(method,"ToggleVisibility")) {
    if(!bar->views.empty()) {
      BarView *view=bar->views.front().get();
      if(bar->monitor_state)for(size_t i=0;i<json_object_array_length(bar->monitor_state);i++) {
        json_object *monitor=json_object_array_get_idx(bar->monitor_state,i),*focused=nullptr,*name=nullptr;
        if(json_object_object_get_ex(monitor,"focused",&focused)&&json_object_get_boolean(focused)&&json_object_object_get_ex(monitor,"name",&name))
          for(auto &v:bar->views)if(v->output==json_object_get_string(name))view=v.get();
      }
      gboolean visible=!view->expanded;
      if(!strcmp(method,"SetVisibility"))g_variant_get(parameters,"(b)",&visible);
      if(visible)bar_island_open(view,true);else bar_island_close(view);
    }
  } else if(!strcmp(method,"CloseAllNotifications")){for(auto &n:bar->notices)if(!n->closed)bar_notice_close(bar,n->id,2);}
  else if(!strcmp(method,"ClearArchive"))bar_archive_clear(bar);
  else if(!strcmp(method,"CloseNotification")){guint id;g_variant_get(parameters,"(u)",&id);bar_notice_close(bar,id,2);}
  else if(!strcmp(method,"ReloadCss"))bar_style(bar);
  g_dbus_method_invocation_return_value(invocation,nullptr);
}
void bar_notifications_start(Bar *bar) {
  g_autoptr(GError) error=nullptr;bar->bus=g_bus_get_sync(G_BUS_TYPE_SESSION,nullptr,&error);
  if(!bar->bus){g_warning("Notifications unavailable: %s",error->message);g_application_quit(G_APPLICATION(bar->application));return;}
  g_autoptr(GVariant) id=g_dbus_connection_call_sync(bar->bus,"org.freedesktop.DBus","/org/freedesktop/DBus","org.freedesktop.DBus","GetId",nullptr,G_VARIANT_TYPE("(s)"),G_DBUS_CALL_FLAGS_NONE,1000,nullptr,nullptr);
  const char *bus_id="";if(id)g_variant_get(id,"(&s)",&bus_id);bar->scope=std::string(bus_id)+g_dbus_connection_get_unique_name(bar->bus);
  g_autofree char *state_dir=g_build_filename(g_get_user_state_dir(),"anto426/notifications",nullptr);g_mkdir_with_parents(state_dir,0700);g_autofree char *state=g_build_filename(state_dir,"island.ini",nullptr);bar->state_path=state;
  g_autoptr(GKeyFile) settings=g_key_file_new();g_key_file_load_from_file(settings,state,G_KEY_FILE_NONE,nullptr);bar->dnd=g_key_file_get_boolean(settings,"notifications","dnd",nullptr);bar->dnd_until=g_key_file_get_int64(settings,"notifications","until",nullptr);
  if(bar->dnd_until){gint64 remaining=bar->dnd_until-g_get_real_time()/G_USEC_PER_SEC;if(remaining<=0)bar->dnd=false;else bar->snooze_timer=g_timeout_add_seconds(remaining,[](gpointer b)->gboolean{auto *app=static_cast<Bar*>(b);app->snooze_timer=0;bar_dnd_set(app,false);return G_SOURCE_REMOVE;},bar);}
  if(!bar->dnd)bar->dnd_until=0;
  archive_open(bar);
  bar->notification_info=g_dbus_node_info_new_for_xml(notification_xml,nullptr);bar->control_info=g_dbus_node_info_new_for_xml(control_xml,nullptr);
  static const GDBusInterfaceVTable notification_vtable={notification_call,nullptr,nullptr,{}};
  static const GDBusInterfaceVTable control_vtable={control_call,nullptr,nullptr,{}};
  bar->notification_registration=g_dbus_connection_register_object(bar->bus,path,bar->notification_info->interfaces[0],&notification_vtable,bar,nullptr,nullptr);
  bar->control_registration=g_dbus_connection_register_object(bar->bus,control_path,bar->control_info->interfaces[0],&control_vtable,bar,nullptr,nullptr);
  auto lost=[](GDBusConnection*,const char*,gpointer data){auto *b=static_cast<Bar*>(data);if(!b->stopping){g_warning("Another notification server owns the session; stop it before starting Anto Island");g_application_quit(G_APPLICATION(b->application));}};
  bar->notification_owner=g_bus_own_name_on_connection(bar->bus,interface,G_BUS_NAME_OWNER_FLAGS_DO_NOT_QUEUE,nullptr,lost,bar,nullptr);
  bar->control_owner=g_bus_own_name_on_connection(bar->bus,control_interface,G_BUS_NAME_OWNER_FLAGS_DO_NOT_QUEUE,nullptr,nullptr,bar,nullptr);
}
