#include "bar.hpp"
#include <cerrno>
#include <cstring>

namespace {
const char *tool(const char *variable, const char *fallback) {
  const char *value=g_getenv(variable);
  return value&&*value?value:fallback;
}

bool set_json(json_object **slot,const char *output) {
  json_object *next=json_tokener_parse(output?output:"");
  if(!next)return false;
  if(!json_object_is_type(next,json_type_array)){json_object_put(next);return false;}
  if(*slot)json_object_put(*slot);
  *slot=next;
  return true;
}

void monitor_snapshot(const char *output,const GError *error,gboolean changed,gpointer data) {
  auto *bar=static_cast<Bar*>(data);
  if(bar->stopping||error||!changed)return;
  if(!set_json(&bar->monitor_state,output))return;
  bar_sync_monitors(bar);
  bar_render(bar);
}
void workspace_snapshot(const char *output,const GError *error,gboolean changed,gpointer data) {
  auto *bar=static_cast<Bar*>(data);
  if(bar->stopping||error||!changed)return;
  if(!set_json(&bar->workspace_state,output))return;
  bar_render(bar);
}
void window_snapshot(const char *output,const GError *error,gboolean changed,gpointer data) {
  auto *bar=static_cast<Bar*>(data);
  if(bar->stopping||error||!changed)return;
  json_object *value=json_tokener_parse(output?output:"");
  if(!value)return;
  json_object *title=nullptr,*fs=nullptr;
  bar->window_name=json_object_object_get_ex(value,"title",&title)&&json_object_is_type(title,json_type_string)?json_object_get_string(title):"";
  bar->window_fullscreen=json_object_object_get_ex(value,"fullscreen",&fs)?json_object_get_int(fs):0;
  json_object_put(value);
  bar_render(bar);
}
void volume_snapshot(const char *output,const GError *error,gboolean changed,gpointer data) {
  auto *bar=static_cast<Bar*>(data);
  if(bar->stopping||error||!changed)return;
  const char *number=output?strstr(output,"Volume:"):nullptr;
  if(!number)return;
  char *end=nullptr;
  double volume=g_ascii_strtod(number+7,&end);
  if(end==number+7||!std::isfinite(volume))return;
  bar->volume=std::clamp(volume,0.0,1.5);
  bar->muted=strstr(output,"MUTED")!=nullptr;
  g_autofree char *text=g_strdup_printf("%d%%",static_cast<int>(std::round(bar->volume*100)));
  bar->volume_text=text;
  bar_render(bar);
}

void hypr_start(Bar *bar);
void audio_start(Bar *bar);

bool cancelled(const GError *error) {
  return error&&g_error_matches(error,G_IO_ERROR,G_IO_ERROR_CANCELLED);
}

gboolean hypr_retry(gpointer data) {
  auto *bar=static_cast<Bar*>(data);bar->hypr_retry=0;
  if(!bar->stopping)hypr_start(bar);
  return G_SOURCE_REMOVE;
}
void schedule_hypr_retry(Bar *bar) {
  if(bar->stopping||bar->hypr_retry)return;
  bar->hypr_retry=g_timeout_add_seconds(bar->hypr_retry_seconds,hypr_retry,bar);
  bar->hypr_retry_seconds=std::min(30u,bar->hypr_retry_seconds*2);
}

gboolean flush_hypr_events(gpointer data) {
  auto *bar=static_cast<Bar*>(data);bar->model_refresh=0;
  if(bar->stopping)return G_SOURCE_REMOVE;
  anto_query_request(bar->monitors_query);
  anto_query_request(bar->workspaces_query);
  anto_query_request(bar->window_query);
  return G_SOURCE_REMOVE;
}
void queue_hypr_refresh(Bar *bar) {
  if(!bar->stopping&&!bar->model_refresh)
    bar->model_refresh=g_timeout_add(100,flush_hypr_events,bar);
}
void hypr_read(Bar *bar);
void hypr_line(GObject *object,GAsyncResult *result,gpointer data) {
  auto *bar=static_cast<Bar*>(data);
  g_autoptr(GError) error=nullptr;
  gsize length=0;
  g_autofree char *line=g_data_input_stream_read_line_finish(G_DATA_INPUT_STREAM(object),result,&length,&error);
  if(bar->stopping||cancelled(error))return;
  if(G_DATA_INPUT_STREAM(object)!=bar->hypr_stream)return;
  if(!line) {
    g_clear_object(&bar->hypr_stream);
    g_clear_object(&bar->hypr_connection);
    schedule_hypr_retry(bar);
    return;
  }
  if(g_str_has_prefix(line,"workspace")||g_str_has_prefix(line,"focusedmon")||
     g_str_has_prefix(line,"activewindow")||g_str_has_prefix(line,"openwindow")||
     g_str_has_prefix(line,"closewindow")||g_str_has_prefix(line,"movewindow")||
     g_str_has_prefix(line,"fullscreen")||
     g_str_has_prefix(line,"monitor")||g_str_has_prefix(line,"createworkspace")||
     g_str_has_prefix(line,"destroyworkspace")||g_str_has_prefix(line,"renameworkspace"))
    queue_hypr_refresh(bar);
  hypr_read(bar);
}
void hypr_read(Bar *bar) {
  if(bar->hypr_stream&&!bar->stopping)
    g_data_input_stream_read_line_async(bar->hypr_stream,G_PRIORITY_DEFAULT,bar->cancel,hypr_line,bar);
}
void hypr_connected(GObject *object,GAsyncResult *result,gpointer data) {
  auto *bar=static_cast<Bar*>(data);
  g_autoptr(GError) error=nullptr;
  GSocketConnection *connection=g_socket_client_connect_finish(G_SOCKET_CLIENT(object),result,&error);
  if(bar->stopping||!connection) {
    g_clear_object(&connection);
    if(!cancelled(error))schedule_hypr_retry(bar);
    return;
  }
  bar->hypr_connection=connection;
  GInputStream *input=g_io_stream_get_input_stream(G_IO_STREAM(connection));
  bar->hypr_stream=g_data_input_stream_new(input);
  bar->hypr_retry_seconds=1;
  queue_hypr_refresh(bar);
  hypr_read(bar);
}
void hypr_start(Bar *bar) {
  const char *signature=g_getenv("HYPRLAND_INSTANCE_SIGNATURE");
  const char *runtime=g_get_user_runtime_dir();
  if(!signature||!*signature||!runtime)return;
  g_autofree char *path=g_build_filename(runtime,"hypr",signature,".socket2.sock",nullptr);
  g_autoptr(GSocketAddress) address=g_unix_socket_address_new(path);
  GSocketClient *client=g_socket_client_new();
  g_socket_client_set_timeout(client,3);
  g_socket_client_connect_async(client,G_SOCKET_CONNECTABLE(address),bar->cancel,hypr_connected,bar);
  g_object_unref(client);
}

gboolean audio_retry(gpointer data) {
  auto *bar=static_cast<Bar*>(data);bar->audio_retry=0;
  if(!bar->stopping)audio_start(bar);
  return G_SOURCE_REMOVE;
}
void schedule_audio_retry(Bar *bar) {
  if(bar->stopping||bar->audio_retry)return;
  bar->audio_retry=g_timeout_add_seconds(bar->audio_retry_seconds,audio_retry,bar);
  bar->audio_retry_seconds=std::min(30u,bar->audio_retry_seconds*2);
}
void audio_read(Bar *bar);
void audio_line(GObject *object,GAsyncResult *result,gpointer data) {
  auto *bar=static_cast<Bar*>(data);
  g_autoptr(GError) error=nullptr;
  g_autofree char *line=g_data_input_stream_read_line_finish(G_DATA_INPUT_STREAM(object),result,nullptr,&error);
  if(bar->stopping||cancelled(error))return;
  if(G_DATA_INPUT_STREAM(object)!=bar->audio_stream)return;
  if(!line) {
    g_clear_object(&bar->audio_stream);
    g_clear_object(&bar->audio_process);
    schedule_audio_retry(bar);
    return;
  }
  bar->audio_retry_seconds=1;
  if(strstr(line,"sink")||strstr(line,"server"))anto_query_request(bar->volume_query);
  audio_read(bar);
}
void audio_read(Bar *bar) {
  if(bar->audio_stream&&!bar->stopping)
    g_data_input_stream_read_line_async(bar->audio_stream,G_PRIORITY_DEFAULT,bar->cancel,audio_line,bar);
}
void audio_start(Bar *bar) {
  g_autoptr(GError) error=nullptr;
  const char *argv[]={tool("ANTO_BAR_PACTL","pactl"),"subscribe",nullptr};
  bar->audio_process=g_subprocess_newv(argv,static_cast<GSubprocessFlags>(G_SUBPROCESS_FLAGS_STDOUT_PIPE|G_SUBPROCESS_FLAGS_STDERR_SILENCE),&error);
  if(!bar->audio_process){schedule_audio_retry(bar);return;}
  bar->audio_stream=g_data_input_stream_new(g_subprocess_get_stdout_pipe(bar->audio_process));
  audio_read(bar);
}

void refresh_network(Bar *bar) {
  if(!bar->network)return;
  g_autoptr(GVariant) state=g_dbus_proxy_get_cached_property(bar->network,"State");
  bool connected=state&&g_variant_is_of_type(state,G_VARIANT_TYPE_UINT32)&&g_variant_get_uint32(state)>=60;
  if(connected!=bar->connected){bar->connected=connected;bar_render(bar);}
}
void refresh_battery(Bar *bar) {
  if(!bar->battery)return;
  g_autoptr(GVariant) present=g_dbus_proxy_get_cached_property(bar->battery,"IsPresent");
  g_autoptr(GVariant) percentage=g_dbus_proxy_get_cached_property(bar->battery,"Percentage");
  g_autoptr(GVariant) state=g_dbus_proxy_get_cached_property(bar->battery,"State");
  bar->battery_present=present&&g_variant_get_boolean(present);
  bar->battery_level=percentage?std::clamp(g_variant_get_double(percentage),0.0,100.0):0;
  guint status=state?g_variant_get_uint32(state):0;
  bar->charging=status==1||status==4;
  bar_render(bar);
}
void network_changed(GDBusProxy *,GVariant *,const gchar *const *,gpointer data) {
  auto *bar=static_cast<Bar*>(data);if(!bar->stopping)refresh_network(bar);
}
void battery_changed(GDBusProxy *,GVariant *,const gchar *const *,gpointer data) {
  auto *bar=static_cast<Bar*>(data);if(!bar->stopping)refresh_battery(bar);
}
void network_ready(GObject *,GAsyncResult *result,gpointer data) {
  auto *bar=static_cast<Bar*>(data);
  g_autoptr(GError) error=nullptr;
  GDBusProxy *proxy=g_dbus_proxy_new_for_bus_finish(result,&error);
  if(bar->stopping||!proxy){g_clear_object(&proxy);return;}
  bar->network=proxy;
  g_signal_connect(proxy,"g-properties-changed",G_CALLBACK(network_changed),bar);
  refresh_network(bar);
}
void battery_ready(GObject *,GAsyncResult *result,gpointer data) {
  auto *bar=static_cast<Bar*>(data);
  g_autoptr(GError) error=nullptr;
  GDBusProxy *proxy=g_dbus_proxy_new_for_bus_finish(result,&error);
  if(bar->stopping||!proxy){g_clear_object(&proxy);return;}
  bar->battery=proxy;
  g_signal_connect(proxy,"g-properties-changed",G_CALLBACK(battery_changed),bar);
  refresh_battery(bar);
}

void media_changed(WidgetStore *,guint fields,gpointer data) {
  auto *bar=static_cast<Bar*>(data);
  if(bar->stopping||!(fields&W_CHANGED_MEDIA))return;
  bar_media_visibility(bar);
  bar_render(bar);
}

// The bar uses the widget's spectrum data only while its media card is visible.
// Its reader is independently cancellable; closing the island must not cancel
// the shared MPRIS, cover or seek subscriptions.
struct BarSpectrum {
  GWeakRef store{};
  GCancellable *cancel{g_cancellable_new()}, *store_cancel{};
  GSubprocess *process{};
  GDataInputStream *stream{};
  gulong cancel_handler{};
  bool active{true};
  explicit BarSpectrum(WidgetStore *source) {
    g_weak_ref_init(&store,source);
    store_cancel=G_CANCELLABLE(g_object_ref(source->cancel));
    cancel_handler=g_cancellable_connect(store_cancel,G_CALLBACK(+[](GCancellable *,gpointer data){static_cast<BarSpectrum*>(data)->stop();}),this,nullptr);
  }
  void stop() {
    if(!active)return;
    active=false;
    g_cancellable_cancel(cancel);
    if(process)g_subprocess_force_exit(process);
    auto *source=static_cast<WidgetStore*>(g_weak_ref_get(&store));
    if(source) {
      source->audio_available=FALSE;
      std::fill(std::begin(source->bars),std::end(source->bars),0.0);
      widget_store_changed(source,W_CHANGED_SPECTRUM);
      g_object_unref(source);
    }
  }
  ~BarSpectrum() {
    stop();
    if(cancel_handler)g_cancellable_disconnect(store_cancel,cancel_handler);
    g_clear_object(&store_cancel);g_clear_object(&cancel);
    g_clear_object(&stream);g_clear_object(&process);
    g_weak_ref_clear(&store);
  }
};
using SpectrumSession=std::shared_ptr<BarSpectrum>;
const char *spectrum_key="anto-bar-spectrum-session";
void spectrum_read(const SpectrumSession &session);
void spectrum_line(GObject *object,GAsyncResult *result,gpointer data) {
  std::unique_ptr<SpectrumSession> holder(static_cast<SpectrumSession*>(data));
  const auto &session=*holder;
  g_autoptr(GError) error=nullptr;
  g_autofree char *line=g_data_input_stream_read_line_finish(G_DATA_INPUT_STREAM(object),result,nullptr,&error);
  if(!session->active)return;
  auto *source=static_cast<WidgetStore*>(g_weak_ref_get(&session->store));
  if(!source)return;
  if(line&&!source->stopped) {
    widget_spectrum_parse(source,line);
    spectrum_read(session);
  } else session->stop();
  g_object_unref(source);
}
void spectrum_read(const SpectrumSession &session) {
  if(session->active&&session->stream)
    g_data_input_stream_read_line_async(session->stream,G_PRIORITY_DEFAULT,session->cancel,spectrum_line,new SpectrumSession(session));
}
SpectrumSession spectrum_start(WidgetStore *source) {
  g_autofree char *cava=g_find_program_in_path("cava");
  if(!cava)return {};
  g_autofree char *directory=g_build_filename(g_get_user_runtime_dir(),"anto426-bar",nullptr);
  if(g_mkdir_with_parents(directory,0700))return {};
  g_autofree char *path=g_build_filename(directory,"spectrum.conf",nullptr);
  const char *config="[general]\nbars=32\nframerate=30\nautosens=1\nsleep_timer=2\n[input]\nmethod=pipewire\nsource=auto\n[output]\nmethod=raw\nraw_target=/dev/stdout\ndata_format=ascii\nascii_max_range=1000\nchannels=mono\nbar_delimiter=59\nframe_delimiter=10\n[smoothing]\nnoise_reduction=77\n";
  if(!g_file_set_contents_full(path,config,-1,G_FILE_SET_CONTENTS_CONSISTENT,0600,nullptr))return {};
  auto session=std::make_shared<BarSpectrum>(source);
  const char *argv[]={cava,"-p",path,nullptr};
  session->process=g_subprocess_newv(argv,static_cast<GSubprocessFlags>(G_SUBPROCESS_FLAGS_STDOUT_PIPE|G_SUBPROCESS_FLAGS_STDERR_SILENCE),nullptr);
  if(!session->process)return {};
  session->stream=g_data_input_stream_new(g_subprocess_get_stdout_pipe(session->process));
  source->audio_available=TRUE;
  widget_store_changed(source,W_CHANGED_SPECTRUM);
  spectrum_read(session);
  return session;
}

gboolean clock_tick(gpointer data) {
  auto *bar=static_cast<Bar*>(data);
  if(bar->stopping)return G_SOURCE_REMOVE;
  bar_render(bar);return G_SOURCE_CONTINUE;
}
gboolean clock_boundary(gpointer data) {
  auto *bar=static_cast<Bar*>(data);bar->clock_tick=0;
  if(!bar->stopping){bar_render(bar);bar->clock_tick=g_timeout_add_seconds(60,clock_tick,bar);}
  return G_SOURCE_REMOVE;
}
gboolean fallback_tick(gpointer data) {
  auto *bar=static_cast<Bar*>(data);
  if(bar->stopping)return G_SOURCE_REMOVE;
  // Local tools have event listeners; this bounded fallback recovers missed events.
  if(!bar->hypr_stream){anto_query_request(bar->monitors_query);anto_query_request(bar->workspaces_query);anto_query_request(bar->window_query);}
  if(!bar->audio_stream)anto_query_request(bar->volume_query);
  return G_SOURCE_CONTINUE;
}
} // namespace

void bar_model_refresh(Bar *bar) {
  if(!bar||bar->stopping)return;
  for(auto *query:{bar->monitors_query,bar->workspaces_query,bar->window_query,bar->volume_query})anto_query_request(query);
}
void bar_model_start(Bar *bar) {
  const char *hypr=tool("ANTO_BAR_HYPRCTL","hyprctl");
  const char *monitors[]={hypr,"-j","monitors",nullptr};
  const char *workspaces[]={hypr,"-j","workspaces",nullptr};
  const char *window[]={hypr,"-j","activewindow",nullptr};
  const char *volume[]={tool("ANTO_BAR_WPCTL","wpctl"),"get-volume","@DEFAULT_AUDIO_SINK@",nullptr};
  bar->monitors_query=anto_query_new(G_OBJECT(bar->application),monitors,3,monitor_snapshot,bar);
  bar->workspaces_query=anto_query_new(G_OBJECT(bar->application),workspaces,3,workspace_snapshot,bar);
  bar->window_query=anto_query_new(G_OBJECT(bar->application),window,3,window_snapshot,bar);
  bar->volume_query=anto_query_new(G_OBJECT(bar->application),volume,3,volume_snapshot,bar);
  bar_model_refresh(bar);hypr_start(bar);audio_start(bar);
  g_dbus_proxy_new_for_bus(G_BUS_TYPE_SYSTEM,G_DBUS_PROXY_FLAGS_DO_NOT_AUTO_START,nullptr,
    "org.freedesktop.NetworkManager","/org/freedesktop/NetworkManager","org.freedesktop.NetworkManager",bar->cancel,network_ready,bar);
  g_dbus_proxy_new_for_bus(G_BUS_TYPE_SYSTEM,G_DBUS_PROXY_FLAGS_DO_NOT_AUTO_START,nullptr,
    "org.freedesktop.UPower","/org/freedesktop/UPower/devices/DisplayDevice","org.freedesktop.UPower.Device",bar->cancel,battery_ready,bar);
  if(bar->media_store) {
    // Use the shared widget store for MPRIS/cover/seek, agenda, hardware and clock.
    g_signal_connect(bar->media_store,"changed",G_CALLBACK(media_changed),bar);
    gboolean visible[WIDGET_LIMIT]={};
    for(guint i=0;i<widget_definition_count;++i) {
      if(g_strcmp0(widget_definitions[i]->id,"media")==0 ||
         g_strcmp0(widget_definitions[i]->id,"calendar")==0 ||
         g_strcmp0(widget_definitions[i]->id,"system")==0 ||
         g_strcmp0(widget_definitions[i]->id,"clock")==0)
        visible[i]=TRUE;
    }
    widget_store_start(bar->media_store,visible);
  }
  g_autoptr(GDateTime) now=g_date_time_new_now_local();
  bar->clock_tick=g_timeout_add_seconds(60-g_date_time_get_second(now),clock_boundary,bar);
  bar->refresh_tick=g_timeout_add_seconds(30,fallback_tick,bar);
}
void bar_player_action(Bar *bar,const char *action) {
  if(!bar||bar->stopping||!bar->media_store)return;
  widget_media_control(bar->media_store,action);
}

void bar_workspace(Bar *bar,int id) {
  if(!bar||id<=0)return;
  g_autofree char *number=g_strdup_printf("%d",id);
  const char *argv[]={tool("ANTO_BAR_HYPRCTL","hyprctl"),"dispatch","workspace",number,nullptr};
  bar_spawn(argv);
}

void bar_media_visibility(Bar *bar) {
  if(!bar||!bar->media_store)return;
  WidgetStore *store=bar->media_store;
  bool visible=false;
  if(!bar->stopping&&!store->stopped&&store->playing&&!store->remote_media)
    for(const auto &view:bar->views)
      if(view->expanded&&view->media){visible=true;break;}
  auto *session=static_cast<SpectrumSession*>(g_object_get_data(G_OBJECT(store),spectrum_key));
  if(!visible) {
    if(session)(*session)->stop();
    g_object_set_data(G_OBJECT(store),spectrum_key,nullptr);
  } else if(!session) {
    auto next=spectrum_start(store);
    if(next)g_object_set_data_full(G_OBJECT(store),spectrum_key,new SpectrumSession(std::move(next)),+[](gpointer data){auto *value=static_cast<SpectrumSession*>(data);(*value)->stop();delete value;});
  }
}
void bar_media_visible(Bar *bar,bool) {
  // Visibility is derived from all outputs, rather than the last caller.
  bar_media_visibility(bar);
}
