#include "bar.hpp"
#include "space.hpp"
#include <set>
#include <glib/gstdio.h>

typedef void (*AntoGpuDrawFn)(GtkWidget *widget, GtkSnapshot *snapshot, float width, float height, gpointer data);
typedef struct {
  GtkWidget parent;
  int content_w, content_h;
  AntoGpuDrawFn draw;
  gpointer data;
} AntoGpuLayer;
typedef struct {
  GtkWidgetClass parent_class;
} AntoGpuLayerClass;
G_DEFINE_TYPE(AntoGpuLayer, anto_gpu_layer, GTK_TYPE_WIDGET)

static void anto_gpu_layer_measure(GtkWidget *widget, GtkOrientation orientation, int,
                                   int *minimum, int *natural, int *min_base, int *nat_base) {
  auto *self = reinterpret_cast<AntoGpuLayer *>(widget);
  int val = orientation == GTK_ORIENTATION_HORIZONTAL ? self->content_w : self->content_h;
  *minimum = *natural = std::max(0, val);
  *min_base = *nat_base = -1;
}
static void anto_gpu_layer_snapshot(GtkWidget *widget, GtkSnapshot *snapshot) {
  auto *self = reinterpret_cast<AntoGpuLayer *>(widget);
  float w = static_cast<float>(gtk_widget_get_width(widget));
  float h = static_cast<float>(gtk_widget_get_height(widget));
  if (self->draw && w > 0.0f && h > 0.0f)
    self->draw(widget, snapshot, w, h, self->data);
}
static void anto_gpu_layer_class_init(AntoGpuLayerClass *klass) {
  auto *wclass = GTK_WIDGET_CLASS(klass);
  wclass->measure = anto_gpu_layer_measure;
  wclass->snapshot = anto_gpu_layer_snapshot;
}
static void anto_gpu_layer_init(AntoGpuLayer *) {}
static GtkWidget *anto_gpu_layer_new(int width, int height, AntoGpuDrawFn draw, gpointer data) {
  auto *layer = static_cast<AntoGpuLayer *>(g_object_new(anto_gpu_layer_get_type(), nullptr));
  layer->content_w = width;
  layer->content_h = height;
  layer->draw = draw;
  layer->data = data;
  return GTK_WIDGET(layer);
}

namespace {
struct Action { BarView *view; guint id{}; std::string key, text; };
static void action_free(gpointer data,GClosure *) { delete static_cast<Action*>(data); }
static GtkWidget *box(GtkOrientation orientation,int spacing,const char *css=nullptr) {
  return anto_ui_stack(orientation,spacing,css);
}
static GtkWidget *text(const char *value,const char *css,int lines=1) {
  GtkWidget *label=anto_ui_text(value,css,lines);
  gtk_label_set_max_width_chars(GTK_LABEL(label),-1);
  return label;
}
static void clear_box(GtkWidget *widget) {
  while(GtkWidget *child=gtk_widget_get_first_child(widget))gtk_box_remove(GTK_BOX(widget),child);
}
static const char *json_string(json_object *object,const char *key,const char *fallback="") {
  json_object *value=nullptr;
  return object&&json_object_object_get_ex(object,key,&value)?json_object_get_string(value):fallback;
}
static int json_int(json_object *object,const char *key,int fallback=0) {
  json_object *value=nullptr;
  return object&&json_object_object_get_ex(object,key,&value)?json_object_get_int(value):fallback;
}
static int workspace_current(BarView *view) {
  json_object *monitors=view->bar->monitor_state;
  if(!monitors||!json_object_is_type(monitors,json_type_array))return 0;
  for(size_t i=0;i<json_object_array_length(monitors);++i) {
    json_object *monitor=json_object_array_get_idx(monitors,i),*workspace=nullptr;
    if(view->output!=json_string(monitor,"name"))continue;
    if(json_object_object_get_ex(monitor,"activeWorkspace",&workspace))return json_int(workspace,"id");
  }
  return 0;
}
static bool workspace_fullscreen(BarView *view,bool output_focused) {
  int current=workspace_current(view);
  if(current<=0)return false;
  json_object *workspaces=view->bar->workspace_state;
  if(!workspaces||!json_object_is_type(workspaces,json_type_array))return false;
  for(size_t i=0;i<json_object_array_length(workspaces);++i) {
    json_object *ws=json_object_array_get_idx(workspaces,i);
    if(json_int(ws,"id")!=current)continue;
    json_object *has_fs=nullptr;
    if(!json_object_object_get_ex(ws,"hasfullscreen",&has_fs)||!json_object_get_boolean(has_fs))return false;
    // On the focused monitor, distinguish true fullscreen (mode 2) from maximize (mode 1).
    if(output_focused&&view->bar->window_fullscreen==1)return false;
    return true;
  }
  return false;
}
static void menu_clicked(GtkButton *,gpointer data) {
  auto *action=static_cast<Action*>(data);
  for(auto &view:action->view->bar->views)bar_island_close(view.get());
  bar_menu(action->key.c_str());
}
static GtkWidget *menu_button(BarView *view,const char *icon,const char *tooltip,const char *page) {
  GtkWidget *button=anto_ui_icon_button(icon,tooltip);
  gtk_widget_add_css_class(button,"bar-button");
  auto *action=new Action{view,0,page,{}};
  g_signal_connect_data(button,"clicked",G_CALLBACK(menu_clicked),action,action_free,G_CONNECT_DEFAULT);
  return button;
}
static GtkWidget *icon_button(const char *icon,const char *tooltip) {
  GtkWidget *button=anto_ui_icon_button(icon,tooltip);
  gtk_widget_add_css_class(button,"bar-button");return button;
}
static GtkWidget *named_action(const char *label,const char *icon=nullptr) {
  GtkWidget *button=anto_ui_action(label,icon,"island-action");return button;
}
static void set_image(GtkWidget *image,const char *icon) { gtk_image_set_from_icon_name(GTK_IMAGE(image),icon); }
static void set_label(GtkWidget *label,const std::string &value) {
  if(value!=gtk_label_get_text(GTK_LABEL(label)))gtk_label_set_text(GTK_LABEL(label),value.c_str());
}
static void empty_input(GtkWidget *widget,gpointer) {
  GdkSurface *surface=gtk_native_get_surface(GTK_NATIVE(widget));
  cairo_region_t *region=cairo_region_create();gdk_surface_set_input_region(surface,region);cairo_region_destroy(region);
}
static GtkWindow *window(BarView *view,const char *name,GtkLayerShellLayer layer,int edge,bool reserve=false) {
  GtkWindow *result=GTK_WINDOW(gtk_application_window_new(view->bar->application));
  gtk_window_set_title(result,name);gtk_window_set_decorated(result,FALSE);gtk_window_set_resizable(result,TRUE);
  gtk_widget_add_css_class(GTK_WIDGET(result),"bar-window");
  gtk_layer_init_for_window(result);gtk_layer_set_namespace(result,name);gtk_layer_set_monitor(result,view->monitor);
  gtk_layer_set_layer(result,layer);gtk_layer_set_keyboard_mode(result,GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
  gtk_layer_set_anchor(result,GTK_LAYER_SHELL_EDGE_TOP,TRUE);
  gtk_layer_set_margin(result,GTK_LAYER_SHELL_EDGE_TOP,reserve?0:(edge>=0?6:8));
  gtk_layer_set_exclusive_zone(result,reserve?60:-1);
  if(edge>=0) { gtk_layer_set_anchor(result,static_cast<GtkLayerShellEdge>(edge),TRUE);gtk_layer_set_margin(result,static_cast<GtkLayerShellEdge>(edge),12); }
  if(reserve) {
    gtk_layer_set_anchor(result,GTK_LAYER_SHELL_EDGE_LEFT,TRUE);gtk_layer_set_anchor(result,GTK_LAYER_SHELL_EDGE_RIGHT,TRUE);
    GtkWidget *pixel=gtk_drawing_area_new();
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(pixel),1);gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(pixel),1);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(pixel),+[](GtkDrawingArea *,cairo_t *cr,int,int,gpointer){cairo_set_source_rgba(cr,0,0,0,1.0/255.0);cairo_rectangle(cr,0,0,1,1);cairo_fill(cr);},nullptr,nullptr);
    gtk_window_set_child(result,pixel);gtk_window_set_default_size(result,1,1);
    g_signal_connect(result,"realize",G_CALLBACK(empty_input),nullptr);
  }
  g_signal_connect(result,"close-request",G_CALLBACK(+[](GtkWindow *,gpointer)->gboolean{return TRUE;}),nullptr);
  return result;
}
enum MorphKind {
  MORPH_COMPACT = 0,
  MORPH_EXPAND = 1,
  MORPH_COLLAPSE = 2,
  MORPH_RETARGET = 3,
};
static int compact_width(BarView *view);
static bool has_media(Bar *bar);
static void ensure_wave_tick(BarView *view);
static double smoothstep(double edge0,double edge1,double x) {
  double t=std::clamp((x-edge0)/std::max(1e-6,edge1-edge0),0.0,1.0);
  return t*t*(3.0-2.0*t);
}
static int compact_target_width(BarView *view) {
  return compact_width(view)+(view->hovered&&!view->expanded?10:0);
}
static double compact_target_height(BarView *view) {
  return view->hovered&&!view->expanded?42.0:40.0;
}
static void size_island(BarView *view,double width,double height) {
  view->width=width;view->height=height;
  int w=std::max(1,static_cast<int>(std::lround(width)));
  int h=std::max(1,static_cast<int>(std::lround(height)));
  anto_size_bin_set_size(view->bounds,w,h);
  gtk_window_set_default_size(view->island,w,h);

  int hw=std::max(1,(view->expanded?compact_width(view):w)-12);
  int hh=view->expanded?40:std::clamp(h,40,44);
  gtk_widget_set_size_request(view->header_motion,hw,hh);
  gtk_fixed_move(GTK_FIXED(view->pane),view->header_motion,(w-hw)/2,0);

  int cw=std::max(1,static_cast<int>(std::lround(view->expanded_width)));
  int ch=std::max(1,static_cast<int>(std::lround(view->expanded_height)));
  gtk_widget_set_size_request(view->content_motion,cw,ch);
  gtk_fixed_move(GTK_FIXED(view->pane),view->content_motion,(w-cw)/2,0);

  if(view->toast_bar) {
    int bw=std::max(1,w-48);
    gtk_widget_set_size_request(view->toast_bar,bw,8);
    gtk_fixed_move(GTK_FIXED(view->pane),view->toast_bar,(w-bw)/2,std::max(0,h-9));
  }
  if(view->sheen) {
    gtk_widget_set_size_request(view->sheen,w,h);
    gtk_fixed_move(GTK_FIXED(view->pane),view->sheen,0,0);
  }
}
static void trigger_shimmer(BarView *view) {
  if(!anto_motion_enabled(view->bounds)||view->fullscreen_hidden)return;
  view->shimmer_start_us=g_get_monotonic_time();
  view->shimmer_progress=0.0;
  ensure_wave_tick(view);
  if(view->sheen)gtk_widget_queue_draw(view->sheen);
}
static void motion_apply(BarView *view) {
  double limit=bar_space_limit(view);
  double w=std::clamp(view->width_motion.value,1.0,limit);
  double h=std::max(1.0,view->height_motion.value);
  double p=std::clamp(view->opacity_motion.value,0.0,1.0);
  size_island(view,w,h);

  float radius=static_cast<float>(std::min(std::min(w,h)*0.5,20.0+8.0*p));
  anto_glass_set_radius(view->island,radius);

  double content_opacity=0.0;
  double content_scale=1.0;
  if(view->expanded) {
    double eased_p=smoothstep(0.0,1.0,p);
    content_opacity=smoothstep(0.12,0.86,p);
    content_scale=0.87+0.13*eased_p;
  } else {
    double fade=std::clamp((p-0.26)/0.74,0.0,1.0);
    content_opacity=fade*fade;
    content_scale=0.85+0.15*p;
  }
  double content_y=-(1.0-content_scale)*(view->expanded_height*0.34)-5.0*(1.0-p);
  anto_motion_set(view->content_motion,0.0,content_y,content_scale,content_opacity);
  gtk_widget_set_opacity(view->content_motion,1.0);
  gtk_widget_set_visible(view->content_motion,view->expanded||p>0.01);

  double header_t=std::min(1.0,p*1.55);
  double header_opacity=std::clamp(1.0-p*2.55,0.0,1.0);
  double header_scale=1.0-0.12*header_t;
  double header_y=-4.0*header_t;
  anto_motion_set(view->header_motion,0.0,header_y,header_scale,header_opacity);
  gtk_widget_set_visible(view->header_motion,!view->expanded||header_opacity>0.01);
  if(view->sheen)gtk_widget_queue_draw(view->sheen);
  bar_space_update(view);
}
static void motion_finish(BarView *view) {
  anto_spring_init(&view->width_motion,view->target_width);
  anto_spring_init(&view->height_motion,view->target_height);
  anto_spring_init(&view->opacity_motion,view->expanded?1.0:0.0);
  motion_apply(view);
}
static gboolean animate(GtkWidget *,GdkFrameClock *clock,gpointer data) {
  auto *view=static_cast<BarView*>(data);
  if(!anto_motion_enabled(view->bounds)) {
    view->animation=0;motion_finish(view);return G_SOURCE_REMOVE;
  }
  gint64 now=gdk_frame_clock_get_frame_time(clock);
  double dt=view->animation_time?std::clamp((now-view->animation_time)/1000000.0,0.0,0.064):1.0/120.0;
  view->animation_time=now;
  // Expressive Apple Dynamic Island spring profiles: fluid elastic bloom on
  // expand, swift vertical tuck on collapse, rubbery retarget and hover swell.
  double freq_w=5.2,damp_w=0.73,freq_h=4.6,damp_h=0.76,freq_p=6.2,damp_p=0.94;
  if(view->morph_kind==MORPH_COLLAPSE) {
    freq_w=6.5;damp_w=0.85;freq_h=7.4;damp_h=0.87;freq_p=8.2;damp_p=0.96;
  } else if(view->morph_kind==MORPH_RETARGET) {
    freq_w=5.6;damp_w=0.77;freq_h=5.1;damp_h=0.79;freq_p=6.8;damp_p=0.95;
  } else if(view->morph_kind==MORPH_COMPACT) {
    freq_w=6.2;damp_w=0.74;freq_h=6.6;damp_h=0.78;freq_p=7.4;damp_p=0.96;
  }
  gboolean moving_width=anto_spring_step(&view->width_motion,dt,freq_w,damp_w);
  gboolean moving_height=anto_spring_step(&view->height_motion,dt,freq_h,damp_h);
  gboolean moving_opacity=anto_spring_step(&view->opacity_motion,dt,freq_p,damp_p);
  motion_apply(view);
  if(moving_width||moving_height||moving_opacity)return G_SOURCE_CONTINUE;
  view->animation=0;
  motion_finish(view);
  return G_SOURCE_REMOVE;
}
static void morph(BarView *view,double width,double height,int kind=-1,double vx=0.0,double vy=0.0) {
  width=bar_space_claim(view,std::max(1.0,width));height=std::max(1.0,height);
  if(view->motion_initialized&&!view->animation&&view->target_width==width&&view->target_height==height&&
      view->opacity_motion.value==(view->expanded?1.0:0.0)&&vx==0.0&&vy==0.0) {
    bar_space_update(view);
    return;
  }
  if(view->expanded) {
    view->expanded_width=width;
    view->expanded_height=height;
  }
  if(!view->motion_initialized) {
    anto_spring_init(&view->width_motion,view->width);
    anto_spring_init(&view->height_motion,view->height);
    anto_spring_init(&view->opacity_motion,view->expanded?1.0:0.0);
    view->motion_initialized=true;
  }
  if(kind<0) {
    if(!view->expanded)kind=view->opacity_motion.value>0.05?MORPH_COLLAPSE:MORPH_COMPACT;
    else kind=view->opacity_motion.value>0.5?MORPH_RETARGET:MORPH_EXPAND;
  }
  view->morph_kind=kind;
  view->target_width=width;view->target_height=height;
  bar_space_update(view);
  anto_spring_retarget(&view->width_motion,width);
  anto_spring_retarget(&view->height_motion,height);
  anto_spring_retarget(&view->opacity_motion,view->expanded?1.0:0.0);
  if(anto_motion_enabled(view->bounds)) {
    view->width_motion.velocity+=vx;
    view->height_motion.velocity+=vy;
  }
  if(!anto_motion_enabled(view->bounds)) {
    if(view->animation){gtk_widget_remove_tick_callback(view->bounds,view->animation);view->animation=0;}
    motion_finish(view);return;
  }
  if(!view->animation) {
    view->animation_time=0;
    view->animation=gtk_widget_add_tick_callback(view->bounds,animate,view,nullptr);
  }
}
static void pulse_island(BarView *view,double vx,double vy) {
  if(!view->motion_initialized||!anto_motion_enabled(view->bounds))return;
  view->width_motion.velocity+=vx;
  view->height_motion.velocity+=vy;
  if(!view->animation) {
    view->animation_time=0;
    view->animation=gtk_widget_add_tick_callback(view->bounds,animate,view,nullptr);
  }
}
static void content_capture(BarView *view,bool should_transition) {
  if(should_transition&&view->motion_initialized&&view->opacity_motion.value>0.12)
    anto_motion_capture(view->content_motion);
}
static void content_reveal(BarView *view,bool should_transition,int direction) {
  if(should_transition&&view->motion_initialized&&view->opacity_motion.value>0.12)
    anto_motion_reveal(view->content_motion,direction);
}
static void clear_content_state(BarView *view) {
  clear_box(view->content);
  view->dnd_button=nullptr;
  for(const char *key:{"notice-list","media-holder","reply-entry","history-summary","focus-status","notice-search-entry","notice-clear-btn","dnd-chip","media-switch-btn"})
    g_object_set_data(G_OBJECT(view->content),key,nullptr);
}
static void cancel_collapse(BarView *view,bool reset_bar=true) {
  if(view->collapse) {g_source_remove(view->collapse);view->collapse=0;}
  if(reset_bar) {
    view->collapse_duration_ms=0;
    view->collapse_start_us=0;
    view->collapse_remaining=1.0;
    if(view->toast_bar)gtk_widget_set_visible(view->toast_bar,FALSE);
  }
}
static void pause_collapse(BarView *view) {
  if(view->collapse&&view->collapse_duration_ms>0&&view->collapse_start_us>0) {
    double elapsed=(g_get_monotonic_time()-view->collapse_start_us)/1000.0;
    view->collapse_remaining=std::clamp(1.0-elapsed/static_cast<double>(view->collapse_duration_ms),0.0,1.0);
    g_source_remove(view->collapse);
    view->collapse=0;
    if(view->toast_bar)gtk_widget_queue_draw(view->toast_bar);
  }
}
static gboolean collapse_later(gpointer data) {
  auto *view=static_cast<BarView*>(data);view->collapse=0;
  view->collapse_remaining=0.0;
  if(view->toast_bar)gtk_widget_set_visible(view->toast_bar,FALSE);
  if(!view->hovered&&!view->center&&!view->media)bar_island_close(view);
  return G_SOURCE_REMOVE;
}
static void arm_collapse(BarView *view,guint milliseconds=7500,bool reset_bar=true) {
  cancel_collapse(view,reset_bar);
  if(!view->center&&!view->media) {
    view->collapse_duration_ms=milliseconds;
    if(reset_bar)view->collapse_remaining=1.0;
    if(view->toast_bar)gtk_widget_set_visible(view->toast_bar,TRUE);
    if(!view->hovered) {
      view->collapse_start_us=g_get_monotonic_time();
      view->collapse=g_timeout_add(milliseconds,collapse_later,view);
      ensure_wave_tick(view);
    }
    if(view->toast_bar)gtk_widget_queue_draw(view->toast_bar);
  }
}
static void notice_close(GtkButton *,gpointer data) {
  auto *action=static_cast<Action*>(data);bar_notice_close(action->view->bar,action->id,2);
}
static void notice_action(GtkButton *,gpointer data) {
  auto *action=static_cast<Action*>(data);bar_notice_action(action->view->bar,action->id,action->key.c_str());
}
static void reply_send(GtkWidget *widget,gpointer data) {
  auto *action=static_cast<Action*>(data);
  GtkWidget *entry=GTK_WIDGET(g_object_get_data(G_OBJECT(widget),"reply-entry"));
  if(!entry)entry=widget;
  const char *value=gtk_editable_get_text(GTK_EDITABLE(entry));
  if(value&&*value) {std::string reply=value;Bar *bar=action->view->bar;guint id=action->id;gtk_editable_set_text(GTK_EDITABLE(entry),"");bar_notice_action(bar,id,"inline-reply",reply.c_str());}
}
static bool notice_has_buttons(const Notice *notice) {
  if(!notice||notice->closed)return false;
  for(size_t i=0;i+1<notice->actions.size();i+=2) {
    if(notice->actions[i]!="inline-reply")return true;
  }
  return false;
}
static const char *infer_notice_icon(const Notice *notice) {
  if(!notice->icon.empty())return notice->icon.c_str();
  g_autofree char *haystack=g_utf8_casefold((notice->app+" "+notice->summary).c_str(),-1);
  if(strstr(haystack,"screen")||strstr(haystack,"cattura")||strstr(haystack,"foto"))return "camera-photo-symbolic";
  if(strstr(haystack,"wall")||strstr(haystack,"theme")||strstr(haystack,"sfondo")||strstr(haystack,"palette"))return "preferences-desktop-wallpaper-symbolic";
  if(strstr(haystack,"network")||strstr(haystack,"wifi")||strstr(haystack,"wi-fi")||strstr(haystack,"connection"))return "network-wireless-signal-excellent-symbolic";
  if(strstr(haystack,"blue"))return "bluetooth-symbolic";
  if(strstr(haystack,"audio")||strstr(haystack,"volume")||strstr(haystack,"music"))return "audio-volume-high-symbolic";
  if(strstr(haystack,"batter"))return "battery-good-symbolic";
  return "preferences-system-notifications-symbolic";
}
static GtkWidget *notice_card(BarView *view,Notice *notice,bool toast) {
  GtkWidget *card=box(GTK_ORIENTATION_VERTICAL,toast?10:8,"island-notice");
  if(toast) {
    gtk_widget_set_hexpand(card,TRUE);
    gtk_widget_set_vexpand(card,TRUE);
  }
  if(notice->urgency==2)gtk_widget_add_css_class(card,"critical");
  if(notice->closed)gtk_widget_add_css_class(card,"archived");

  GtkWidget *top=box(GTK_ORIENTATION_HORIZONTAL,12,"notice-heading");
  if(toast)gtk_widget_set_vexpand(top,TRUE);

  /* Single Apple-style rounded squircle icon on the left */
  int icon_px=toast?22:20;
  int box_px=toast?38:34;
  const char *icon_name=infer_notice_icon(notice);
  GtkWidget *image=notice->texture?gtk_picture_new_for_paintable(GDK_PAINTABLE(notice->texture)):
    anto_ui_icon(icon_name,icon_px,"notice-icon");
  if(notice->texture) {gtk_picture_set_can_shrink(GTK_PICTURE(image),TRUE);gtk_picture_set_content_fit(GTK_PICTURE(image),GTK_CONTENT_FIT_COVER);}
  if(!notice->texture&&!notice->icon.empty()&&g_path_is_absolute(notice->icon.c_str()))gtk_image_set_from_file(GTK_IMAGE(image),notice->icon.c_str());
  if(GTK_IS_IMAGE(image))gtk_image_set_pixel_size(GTK_IMAGE(image),icon_px);
  gtk_widget_add_css_class(image,"notice-icon");
  GtkWidget *icon_bounds=anto_size_bin_new(image,box_px,box_px);
  gtk_widget_add_css_class(icon_bounds,"notice-icon-wrap");
  gtk_widget_set_valign(icon_bounds,GTK_ALIGN_CENTER);
  gtk_box_append(GTK_BOX(top),icon_bounds);

  /* Right column: App/Time/Close row + Title + Body */
  GtkWidget *copy=box(GTK_ORIENTATION_VERTICAL,2,"notice-copy");
  gtk_widget_set_hexpand(copy,TRUE);
  gtk_widget_set_valign(copy,GTK_ALIGN_CENTER);

  GtkWidget *meta_row=box(GTK_ORIENTATION_HORIZONTAL,6,"notice-meta-row");
  GtkWidget *source=text(notice->app.empty()?"Notifica":notice->app.c_str(),"notice-source");
  gtk_widget_set_hexpand(source,TRUE);
  gtk_box_append(GTK_BOX(meta_row),source);

  gint64 now_sec=g_get_real_time()/G_USEC_PER_SEC;
  gint64 delta=now_sec-notice->time;
  g_autofree char *stamp=nullptr;
  if(delta>=0&&delta<45)stamp=g_strdup("Ora");
  else if(delta>=45&&delta<3600)stamp=g_strdup_printf("%" G_GINT64_FORMAT "m fa",delta/60);
  else if(delta>=3600&&delta<21600)stamp=g_strdup_printf("%" G_GINT64_FORMAT "h fa",delta/3600);
  else {
    g_autoptr(GDateTime) date=g_date_time_new_from_unix_local(notice->time);
    stamp=date?g_date_time_format(date,"%H:%M"):g_strdup("");
  }
  GtkWidget *time=text(stamp,"notice-time");
  gtk_label_set_ellipsize(GTK_LABEL(time),PANGO_ELLIPSIZE_NONE);
  gtk_label_set_width_chars(GTK_LABEL(time),-1);
  gtk_widget_set_valign(time,GTK_ALIGN_CENTER);
  gtk_box_append(GTK_BOX(meta_row),time);

  if(!notice->closed&&notice->id) {
    GtkWidget *close=icon_button("window-close-symbolic","Chiudi notifica");
    gtk_widget_add_css_class(close,"notice-close");
    gtk_widget_set_valign(close,GTK_ALIGN_CENTER);
    g_signal_connect_data(close,"clicked",G_CALLBACK(notice_close),new Action{view,notice->id,{},{}},action_free,G_CONNECT_DEFAULT);
    gtk_box_append(GTK_BOX(meta_row),close);
  }
  gtk_box_append(GTK_BOX(copy),meta_row);

  GtkWidget *title_lbl=text(notice->summary.c_str(),"notice-title",2);
  gtk_label_set_wrap(GTK_LABEL(title_lbl),TRUE);
  gtk_label_set_wrap_mode(GTK_LABEL(title_lbl),PANGO_WRAP_WORD_CHAR);
  gtk_box_append(GTK_BOX(copy),title_lbl);

  if(!notice->body.empty()) {
    GtkWidget *body=text(notice->body.c_str(),"notice-body",toast?4:4);
    gtk_label_set_wrap(GTK_LABEL(body),TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(body),PANGO_WRAP_WORD_CHAR);
    gtk_label_set_ellipsize(GTK_LABEL(body),PANGO_ELLIPSIZE_END);
    gtk_label_set_selectable(GTK_LABEL(body),!toast);
    gtk_box_append(GTK_BOX(copy),body);

    size_t body_chars=g_utf8_strlen(notice->body.c_str(),-1);
    size_t newlines=std::count(notice->body.begin(),notice->body.end(),'\n');
    if(!toast&&(body_chars>125||newlines>=3)) {
      GtkWidget *expand=gtk_button_new_with_label("Mostra tutto");
      gtk_widget_add_css_class(expand,"notice-expand");
      gtk_widget_set_halign(expand,GTK_ALIGN_START);
      g_object_set_data(G_OBJECT(expand),"body-label",body);
      g_signal_connect_data(expand,"clicked",G_CALLBACK(+[](GtkButton *btn,gpointer data){
        auto *a=static_cast<Action*>(data);
        GtkWidget *lbl=GTK_WIDGET(g_object_get_data(G_OBJECT(btn),"body-label"));
        bool full=gtk_label_get_lines(GTK_LABEL(lbl))<0;
        gtk_label_set_lines(GTK_LABEL(lbl),full?4:-1);
        gtk_label_set_ellipsize(GTK_LABEL(lbl),full?PANGO_ELLIPSIZE_END:PANGO_ELLIPSIZE_NONE);
        gtk_button_set_label(btn,full?"Mostra tutto":"Mostra meno");
        if(a->view->expanded&&a->view->center)bar_view_render(a->view);
      }),new Action{view,notice->id,{},{}},action_free,G_CONNECT_DEFAULT);
      gtk_box_append(GTK_BOX(copy),expand);
    }
  }

  gtk_box_append(GTK_BOX(top),copy);
  gtk_box_append(GTK_BOX(card),top);

  if(notice->progress>=0) {
    GtkWidget *progress=anto_ui_progress();gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(progress),std::clamp(notice->progress/100.0,0.0,1.0));
    gtk_box_append(GTK_BOX(card),progress);
  }
  if(!notice->closed) {
    GtkWidget *actions=box(GTK_ORIENTATION_HORIZONTAL,6,"notice-actions");int buttons=0;
    for(size_t i=0;i+1<notice->actions.size();i+=2) {
      const auto &key=notice->actions[i];if(key=="inline-reply")continue;
      GtkWidget *button=named_action(notice->actions[i+1].c_str());gtk_widget_set_hexpand(button,TRUE);
      g_signal_connect_data(button,"clicked",G_CALLBACK(notice_action),new Action{view,notice->id,key,{}},action_free,G_CONNECT_DEFAULT);
      gtk_box_append(GTK_BOX(actions),button);if(++buttons==3)break;
    }
    if(buttons)gtk_box_append(GTK_BOX(card),actions);
    if(notice->reply) {
      GtkWidget *row=box(GTK_ORIENTATION_HORIZONTAL,6,"notice-reply");GtkWidget *entry=gtk_entry_new();
      gtk_entry_set_placeholder_text(GTK_ENTRY(entry),"Rispondi…");gtk_widget_set_hexpand(entry,TRUE);gtk_widget_add_css_class(entry,"ui-entry");
      GtkWidget *send=icon_button("mail-send-symbolic","Invia risposta");
      GtkGesture *typing=gtk_gesture_click_new();gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(typing),GTK_PHASE_CAPTURE);
      g_signal_connect(typing,"pressed",G_CALLBACK(+[](GtkGestureClick *,int,double,double,gpointer data){auto *v=static_cast<BarView*>(data);gtk_layer_set_keyboard_mode(v->island,GTK_LAYER_SHELL_KEYBOARD_MODE_ON_DEMAND);cancel_collapse(v);}),view);
      gtk_widget_add_controller(entry,GTK_EVENT_CONTROLLER(typing));
      if(toast)g_object_set_data(G_OBJECT(view->content),"reply-entry",entry);
      g_object_set_data(G_OBJECT(send),"reply-entry",entry);
      g_signal_connect_data(entry,"activate",G_CALLBACK(reply_send),new Action{view,notice->id,{},{}},action_free,G_CONNECT_DEFAULT);
      g_signal_connect_data(send,"clicked",G_CALLBACK(reply_send),new Action{view,notice->id,{},{}},action_free,G_CONNECT_DEFAULT);
      gtk_box_append(GTK_BOX(row),entry);gtk_box_append(GTK_BOX(row),send);gtk_box_append(GTK_BOX(card),row);
    }
  }
  return card;
}
static gboolean history_filter(GtkListBoxRow *row,gpointer data) {
  const char *query=gtk_editable_get_text(GTK_EDITABLE(data));if(!query||!*query)return TRUE;
  g_autofree char *folded=g_utf8_casefold(query,-1);
  const char *search=static_cast<const char*>(g_object_get_data(G_OBJECT(row),"notice-search"));
  return search&&g_strstr_len(search,-1,folded);
}
static std::string notice_signature(BarView *view) {
  std::string result;
  for(auto &notice:view->bar->notices) {
    result+=std::to_string(notice->id)+":"+std::to_string(notice->time)+":"+notice->summary+notice->body;
    result+=std::to_string(notice->closed)+std::to_string(notice->progress);
    for(auto &action:notice->actions)result+=action;
    result+='\n';
  }
  return result;
}
static std::string toast_signature(const Notice *notice) {
  std::string signature=notice->app+'\x1f'+notice->summary+'\x1f'+notice->body+'\x1f'+notice->icon;
  signature+='\x1f'+std::to_string(notice->progress)+':'+std::to_string(notice->urgency)+':'+std::to_string(notice->reply);
  for(const auto &action:notice->actions)signature+='\x1f'+action;
  return signature;
}
static int estimate_wrapped_lines(const std::string &str,int chars_per_line,int max_lines) {
  if(str.empty())return 0;
  int lines=0;
  size_t pos=0;
  while(pos<=str.size()) {
    size_t next=str.find('\n',pos);
    std::string seg=next==std::string::npos?str.substr(pos):str.substr(pos,next-pos);
    int len=static_cast<int>(g_utf8_strlen(seg.c_str(),-1));
    lines+=std::max(1,(len+chars_per_line-1)/std::max(1,chars_per_line));
    if(next==std::string::npos)break;
    pos=next+1;
  }
  return std::clamp(lines,1,max_lines);
}
static void measure_toast_size(BarView *view,const Notice *notice,const GdkRectangle &screen,int *out_w,int *out_h) {
  bool interactive=notice&&(notice_has_buttons(notice)||notice->reply);
  int title_len=notice?static_cast<int>(g_utf8_strlen(notice->summary.c_str(),-1)):0;
  int body_len=notice?static_cast<int>(g_utf8_strlen(notice->body.c_str(),-1)):0;

  int w=384;
  if(interactive)w=396;
  else if(body_len==0)w=std::clamp(236+title_len*6,308,380);
  else if(body_len<=34&&title_len<=24)w=356;
  else if(body_len<=78)w=388;
  else w=416;
  w=std::min(w,screen.width-28);

  int chars_per_line=std::max(22,(w-92)/7);
  int title_lines=notice?estimate_wrapped_lines(notice->summary,chars_per_line-4,2):1;
  int body_lines=notice?estimate_wrapped_lines(notice->body,chars_per_line,4):0;

  int est_h=52+title_lines*19+(body_lines>0?4+body_lines*17:0);
  if(notice&&notice->progress>=0)est_h+=18;
  if(interactive)est_h=std::max(est_h+44,172);

  int min_h=0,nat_h=0;
  if(view&&view->content)gtk_widget_measure(view->content,GTK_ORIENTATION_VERTICAL,w,&min_h,&nat_h,nullptr,nullptr);
  int h=std::max(est_h,nat_h);
  if(interactive)h=std::clamp(h,172,220);
  else if(body_len==0&&(!notice||notice->progress<0))h=std::clamp(h,74,96);
  else h=std::clamp(h,88,162);

  *out_w=w;
  *out_h=std::min(h,screen.height-86);
}
static int center_target_height(BarView *view,const GdkRectangle &screen) {
  GtkWidget *list=GTK_WIDGET(g_object_get_data(G_OBJECT(view->content),"notice-list"));
  guint count=0;
  int est_rows_h=0;
  for(auto &item:view->bar->notices) {
    Notice *n=item.get();if(n->transient&&n->closed)continue;
    ++count;
    int title_lines=estimate_wrapped_lines(n->summary,34,2);
    int body_lines=estimate_wrapped_lines(n->body,38,4);
    int text_h=18+title_lines*20+(body_lines>0?4+body_lines*18:0);
    int content_h=std::max(38,text_h);
    int row_h=34+content_h+(n->progress>=0?18:0)+(notice_has_buttons(n)?36:0)+(n->reply?38:0);
    est_rows_h+=row_h;
  }
  if(!count)return std::min(188,screen.height-86);
  int min_l=0,nat_l=0;
  if(list)gtk_widget_measure(list,GTK_ORIENTATION_VERTICAL,364,&min_l,&nat_l,nullptr,nullptr);
  int list_h=std::max(nat_l,est_rows_h);
  int chrome_h=(count>1)?122:76;
  int total_h=chrome_h+list_h;
  return std::clamp(total_h,188,std::min(464,screen.height-86));
}
static void refresh_notices(BarView *view,bool force=false) {
  GtkWidget *list=GTK_WIDGET(g_object_get_data(G_OBJECT(view->content),"notice-list"));if(!list)return;
  std::string signature=notice_signature(view);
  const char *previous=static_cast<const char*>(g_object_get_data(G_OBJECT(list),"signature"));
  if(!force&&previous&&signature==previous)return;
  g_object_set_data_full(G_OBJECT(list),"signature",g_strdup(signature.c_str()),g_free);
  GtkAdjustment *adjustment=GTK_ADJUSTMENT(g_object_get_data(G_OBJECT(list),"scroll-adjustment"));
  double scroll=gtk_adjustment_get_value(adjustment);
  while(GtkWidget *child=gtk_widget_get_first_child(list))gtk_list_box_remove(GTK_LIST_BOX(list),child);
  guint count=0;std::set<std::string> apps;
  for(auto &item:view->bar->notices) {
    Notice *notice=item.get();if(notice->transient&&notice->closed)continue;
    GtkWidget *card=notice_card(view,notice,false);gtk_list_box_append(GTK_LIST_BOX(list),card);
    GtkWidget *row=gtk_widget_get_parent(card);
    std::string searchable=notice->app+" "+notice->summary+" "+notice->body;
    g_object_set_data_full(G_OBJECT(row),"notice-search",g_utf8_casefold(searchable.c_str(),-1),g_free);++count;apps.insert(notice->app);
  }
  if(!count) {
    GtkWidget *empty=box(GTK_ORIENTATION_VERTICAL,6,"island-empty");
    gtk_widget_set_halign(empty,GTK_ALIGN_CENTER);
    gtk_widget_set_valign(empty,GTK_ALIGN_CENTER);
    GtkWidget *empty_icon=anto_ui_icon("mail-read-symbolic",24,"empty-icon");
    GtkWidget *icon_wrap=anto_size_bin_new(empty_icon,46,46);
    gtk_widget_add_css_class(icon_wrap,"empty-icon-wrap");
    gtk_widget_set_halign(icon_wrap,GTK_ALIGN_CENTER);
    GtkWidget *empty_lbl=text("Nessuna notifica","empty-title");
    gtk_label_set_ellipsize(GTK_LABEL(empty_lbl),PANGO_ELLIPSIZE_NONE);
    gtk_label_set_width_chars(GTK_LABEL(empty_lbl),-1);
    gtk_label_set_xalign(GTK_LABEL(empty_lbl),0.5f);
    gtk_widget_set_halign(empty_lbl,GTK_ALIGN_CENTER);
    GtkWidget *empty_sub=text("Tutto tranquillo","empty-subtitle");
    gtk_label_set_ellipsize(GTK_LABEL(empty_sub),PANGO_ELLIPSIZE_NONE);
    gtk_label_set_width_chars(GTK_LABEL(empty_sub),-1);
    gtk_label_set_xalign(GTK_LABEL(empty_sub),0.5f);
    gtk_widget_set_halign(empty_sub,GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(empty),icon_wrap);
    gtk_box_append(GTK_BOX(empty),empty_lbl);
    gtk_box_append(GTK_BOX(empty),empty_sub);
    gtk_list_box_append(GTK_LIST_BOX(list),empty);
  }
  gtk_adjustment_set_value(adjustment,scroll);
  GtkWidget *summary=GTK_WIDGET(g_object_get_data(G_OBJECT(view->content),"history-summary"));
  if(summary) {
    g_autofree char *value=count?g_strdup_printf("%u",count):g_strdup("");
    set_label(summary,value);
    gtk_widget_set_visible(summary,count>0);
  }
  GtkWidget *search=GTK_WIDGET(g_object_get_data(G_OBJECT(view->content),"notice-search-entry"));
  if(search)gtk_widget_set_visible(search,count>1);
  GtkWidget *clear_btn=GTK_WIDGET(g_object_get_data(G_OBJECT(view->content),"notice-clear-btn"));
  if(clear_btn)gtk_widget_set_visible(clear_btn,count>0);
}

static void populate_center(BarView *view,bool should_transition=false,int direction=1) {
  content_capture(view,should_transition);
  clear_content_state(view);

  GtkWidget *inner=box(GTK_ORIENTATION_VERTICAL,10,"island-center-inner");
  gtk_widget_set_hexpand(inner,TRUE);gtk_widget_set_vexpand(inner,TRUE);

  /* Apple Notification Center Header */
  GtkWidget *top_bar=box(GTK_ORIENTATION_HORIZONTAL,6,"island-center-header");
  GtkWidget *title_box=box(GTK_ORIENTATION_HORIZONTAL,8);
  gtk_widget_set_hexpand(title_box,TRUE);
  gtk_widget_set_valign(title_box,GTK_ALIGN_CENTER);
  GtkWidget *heading=text("Notifiche","island-heading");
  gtk_label_set_ellipsize(GTK_LABEL(heading),PANGO_ELLIPSIZE_NONE);
  gtk_label_set_width_chars(GTK_LABEL(heading),-1);
  GtkWidget *badge=text("","island-count-badge");
  gtk_label_set_ellipsize(GTK_LABEL(badge),PANGO_ELLIPSIZE_NONE);
  gtk_label_set_width_chars(GTK_LABEL(badge),-1);
  gtk_label_set_xalign(GTK_LABEL(badge),0.5f);
  gtk_widget_set_valign(badge,GTK_ALIGN_CENTER);
  gtk_box_append(GTK_BOX(title_box),heading);
  gtk_box_append(GTK_BOX(title_box),badge);
  g_object_set_data(G_OBJECT(view->content),"history-summary",badge);

  GtkWidget *dnd_chip=gtk_button_new_with_label("Non disturbare");
  gtk_widget_add_css_class(dnd_chip,"island-dnd-chip");
  gtk_widget_set_tooltip_text(dnd_chip,"Clicca per disattivare Non disturbare");
  gtk_widget_set_valign(dnd_chip,GTK_ALIGN_CENTER);
  g_signal_connect(dnd_chip,"clicked",G_CALLBACK(+[](GtkButton *,gpointer data){bar_dnd_set(static_cast<BarView*>(data)->bar,false);}),view);
  gtk_widget_set_visible(dnd_chip,view->bar->dnd);
  g_object_set_data(G_OBJECT(view->content),"dnd-chip",dnd_chip);
  gtk_box_append(GTK_BOX(title_box),dnd_chip);
  gtk_box_append(GTK_BOX(top_bar),title_box);

  /* Quick switch to Media Player when audio is active */
  GtkWidget *media_btn=icon_button("audio-x-generic-symbolic","Apri player musicale");
  gtk_widget_add_css_class(media_btn,"island-header-icon-btn");
  gtk_widget_add_css_class(media_btn,"island-mode-pill");
  g_signal_connect(media_btn,"clicked",G_CALLBACK(+[](GtkButton *,gpointer data){bar_island_media(static_cast<BarView*>(data));}),view);
  gtk_widget_set_visible(media_btn,has_media(view->bar));
  g_object_set_data(G_OBJECT(view->content),"media-switch-btn",media_btn);
  gtk_box_append(GTK_BOX(top_bar),media_btn);

  /* Quick Clear & Options menu on the right */
  GtkWidget *clear_btn=icon_button("edit-clear-all-symbolic","Svuota cronologia");
  gtk_widget_add_css_class(clear_btn,"island-header-icon-btn");
  g_signal_connect(clear_btn,"clicked",G_CALLBACK(+[](GtkButton *,gpointer data){bar_archive_clear(static_cast<BarView*>(data)->bar);}),view);
  g_object_set_data(G_OBJECT(view->content),"notice-clear-btn",clear_btn);
  gtk_box_append(GTK_BOX(top_bar),clear_btn);

  GtkWidget *options=gtk_menu_button_new();
  gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(options),"view-more-symbolic");
  gtk_widget_add_css_class(options,"bar-button");
  gtk_widget_add_css_class(options,"island-header-icon-btn");
  gtk_widget_set_tooltip_text(options,"Opzioni Non disturbare");
  GtkWidget *popover=gtk_popover_new(),*items=box(GTK_ORIENTATION_VERTICAL,5,"island-options");
  GtkWidget *dnd=named_action(view->bar->dnd?"Disattiva Non disturbare":"Non disturbare","notifications-disabled-symbolic");
  view->dnd_button=dnd;
  g_signal_connect(dnd,"clicked",G_CALLBACK(+[](GtkButton *,gpointer data){auto *v=static_cast<BarView*>(data);bar_dnd_set(v->bar,!v->bar->dnd);}),view);
  gtk_box_append(GTK_BOX(items),dnd);
  for(guint minutes:{30u,60u}) {
    GtkWidget *pause=named_action(minutes==30?"Pausa per 30 minuti":"Pausa per un’ora","alarm-symbolic");
    g_signal_connect_data(pause,"clicked",G_CALLBACK(+[](GtkButton *,gpointer data){auto *a=static_cast<Action*>(data);bar_dnd_set(a->view->bar,true,a->id);}),new Action{view,minutes,{},{}},action_free,G_CONNECT_DEFAULT);
    gtk_box_append(GTK_BOX(items),pause);
  }
  gtk_popover_set_child(GTK_POPOVER(popover),items);
  gtk_menu_button_set_popover(GTK_MENU_BUTTON(options),popover);
  gtk_box_append(GTK_BOX(top_bar),options);

  gtk_box_append(GTK_BOX(inner),top_bar);

  GtkWidget *search=anto_ui_search("Cerca notifiche…");
  g_object_set_data(G_OBJECT(view->content),"notice-search-entry",search);
  gtk_box_append(GTK_BOX(inner),search);

  GtkWidget *list=gtk_list_box_new();
  gtk_widget_add_css_class(list,"island-history");
  gtk_list_box_set_selection_mode(GTK_LIST_BOX(list),GTK_SELECTION_NONE);
  gtk_list_box_set_filter_func(GTK_LIST_BOX(list),history_filter,search,nullptr);
  g_signal_connect(search,"search-changed",G_CALLBACK(+[](GtkSearchEntry *,gpointer data){gtk_list_box_invalidate_filter(GTK_LIST_BOX(data));}),list);
  GtkWidget *scroll=anto_ui_scroller(list);
  gtk_widget_set_vexpand(scroll,TRUE);
  g_object_set_data(G_OBJECT(list),"scroll-adjustment",gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll)));
  gtk_box_append(GTK_BOX(inner),scroll);
  gtk_box_append(GTK_BOX(view->content),inner);
  g_object_set_data(G_OBJECT(view->content),"notice-list",list);
  refresh_notices(view,true);
  content_reveal(view,should_transition,direction);
}
static void populate_toast(BarView *view,Notice *notice,bool transition=true,int direction=0) {
  content_capture(view,transition);
  clear_content_state(view);
  GtkWidget *card=notice_card(view,notice,true);
  gtk_box_append(GTK_BOX(view->content),card);
  content_reveal(view,transition,direction);
}
static void populate_media(BarView *view,bool should_transition=false,int direction=-1) {
  content_capture(view,should_transition);
  clear_content_state(view);
  if(!view->bar->media_store)return;

  GtkWidget *wrap=gtk_overlay_new();
  gtk_widget_set_hexpand(wrap,TRUE);
  gtk_widget_set_vexpand(wrap,TRUE);

  GtkWidget *player=widget_media_new(view->bar->media_store);
  gtk_widget_add_css_class(player,"island-adapted-media");
  gtk_widget_set_hexpand(player,TRUE);
  gtk_widget_set_vexpand(player,TRUE);
  gtk_overlay_set_child(GTK_OVERLAY(wrap),player);

  GtkWidget *to_notices=icon_button("preferences-system-notifications-symbolic","Apri notifiche");
  gtk_widget_add_css_class(to_notices,"island-media-switch");
  gtk_widget_set_halign(to_notices,GTK_ALIGN_END);
  gtk_widget_set_valign(to_notices,GTK_ALIGN_START);
  g_signal_connect(to_notices,"clicked",G_CALLBACK(+[](GtkButton *,gpointer data){bar_island_open(static_cast<BarView*>(data),true);}),view);
  g_object_set_data(G_OBJECT(view->content),"media-switch-btn",to_notices);
  gtk_overlay_add_overlay(GTK_OVERLAY(wrap),to_notices);

  gtk_box_append(GTK_BOX(view->content),wrap);
  content_reveal(view,should_transition,direction);
}
static void workspace_render(BarView *view) {
  int current=workspace_current(view);std::vector<int> ids;
  json_object *workspaces=view->bar->workspace_state;
  if(workspaces&&json_object_is_type(workspaces,json_type_array))for(size_t i=0;i<json_object_array_length(workspaces);++i) {
    json_object *workspace=json_object_array_get_idx(workspaces,i);int id=json_int(workspace,"id");
    if(id>0&&view->output==json_string(workspace,"monitor"))ids.push_back(id);
  }
  if(current>0)ids.push_back(current);
  GdkRectangle geometry;gdk_monitor_get_geometry(view->monitor,&geometry);
  if(geometry.width<1000&&current>0)ids={current};
  std::sort(ids.begin(),ids.end());ids.erase(std::unique(ids.begin(),ids.end()),ids.end());
  if(ids.size()>3)ids={ids.front(),current?current:ids[ids.size()/2],ids.back()};
  ids.erase(std::unique(ids.begin(),ids.end()),ids.end());
  std::string signature=std::to_string(current);for(int id:ids)signature+="/"+std::to_string(id);
  const char *old=static_cast<const char*>(g_object_get_data(G_OBJECT(view->workspaces),"signature"));if(old&&signature==old)return;
  g_object_set_data_full(G_OBJECT(view->workspaces),"signature",g_strdup(signature.c_str()),g_free);clear_box(view->workspaces);
  for(int id:ids) {
    std::string value=std::to_string(id);
    GtkWidget *button=gtk_button_new_with_label(value.c_str());gtk_widget_add_css_class(button,"workspace");
    if(id==current)gtk_widget_add_css_class(button,"active");
    gtk_widget_set_tooltip_text(button,("Spazio di lavoro "+value).c_str());
    g_signal_connect_data(button,"clicked",G_CALLBACK(+[](GtkButton *,gpointer data){auto *a=static_cast<Action*>(data);bar_workspace(a->view->bar,static_cast<int>(a->id));}),new Action{view,static_cast<guint>(id),{},{}},action_free,G_CONNECT_DEFAULT);
    gtk_box_append(GTK_BOX(view->workspaces),button);
  }
}
static GtkWidget *capsule(const char *role=nullptr) {
  GtkWidget *widget=box(GTK_ORIENTATION_HORIZONTAL,2,"bar-capsule");
  gtk_widget_add_css_class(widget,"ui-glass");
  if(role)gtk_widget_add_css_class(widget,role);
  return widget;
}
static bool has_media(Bar *bar) { return bar->media_store&&bar->media_store->player&&*bar->media_store->player; }
static int compact_width(BarView *view) {
  GdkRectangle geometry;gdk_monitor_get_geometry(view->monitor,&geometry);
  guint active=0;for(auto &notice:view->bar->notices)if(!notice->closed)++active;
  if(has_media(view->bar)) {
    int base=geometry.width>=1400?284:geometry.width>=1000?252:208;
    return base+(active>0?22:0);
  }
  return active||view->bar->dnd?(geometry.width>=1000?196:176):132;
}
static void input_capsules(GtkWidget *root) {
  if(!gtk_widget_get_mapped(root)||g_object_get_data(G_OBJECT(root),"input-pending"))return;
  g_object_set_data(G_OBJECT(root),"input-pending",GINT_TO_POINTER(1));
  gtk_widget_add_tick_callback(root,+[](GtkWidget *widget,GdkFrameClock *,gpointer)->gboolean {
    g_object_set_data(G_OBJECT(widget),"input-pending",nullptr);
    GtkNative *native=gtk_widget_get_native(widget);
    GdkSurface *surface=gtk_native_get_surface(native);if(!surface)return G_SOURCE_REMOVE;
    cairo_region_t *region=cairo_region_create();
    for(GtkWidget *child=gtk_widget_get_first_child(widget);child;child=gtk_widget_get_next_sibling(child)) {
      graphene_rect_t bounds;if(!gtk_widget_get_visible(child)||!gtk_widget_compute_bounds(child,GTK_WIDGET(native),&bounds))continue;
      cairo_rectangle_int_t rect{static_cast<int>(std::floor(bounds.origin.x)),static_cast<int>(std::floor(bounds.origin.y)),static_cast<int>(std::ceil(bounds.size.width)),static_cast<int>(std::ceil(bounds.size.height))};
      if(rect.width>0&&rect.height>0)cairo_region_union_rectangle(region,&rect);
    }
    cairo_rectangle_int_t viewport{0,0,gdk_surface_get_width(surface),gdk_surface_get_height(surface)};
    cairo_region_intersect_rectangle(region,&viewport);gdk_surface_set_input_region(surface,region);cairo_region_destroy(region);return G_SOURCE_REMOVE;
  },nullptr,nullptr);
}
static void snapshot_toast_bar(GtkWidget *widget,GtkSnapshot *snapshot,float width,float height,gpointer data) {
  auto *view=static_cast<BarView*>(data);
  if(width<=4.0f||height<=0.0f||view->collapse_duration_ms==0)return;
  double frac=view->collapse_remaining;
  if(view->collapse&&view->collapse_start_us>0) {
    double elapsed=(g_get_monotonic_time()-view->collapse_start_us)/1000.0;
    frac=std::clamp(1.0-elapsed/static_cast<double>(view->collapse_duration_ms),0.0,1.0);
  }
  if(frac<=0.005)return;
  GdkRGBA fg;gtk_widget_get_color(widget,&fg);
  float r=static_cast<float>(std::clamp(0.98*0.78+fg.red*0.22,0.0,1.0));
  float g=static_cast<float>(std::clamp(0.86*0.78+fg.green*0.22,0.0,1.0));
  float b=static_cast<float>(std::clamp(0.68*0.78+fg.blue*0.22,0.0,1.0));
  float bar_w=std::max(6.0f,static_cast<float>(width*frac));
  float bar_h=2.5f;
  float x0=(width-bar_w)*0.5f;
  float cy=height*0.5f;
  float alpha=view->hovered?0.34f:0.74f;

  // Soft GPU radial ambient bloom behind the glowing hairline
  graphene_rect_t glow_rect=GRAPHENE_RECT_INIT(std::max(0.0f,x0-10.0f),0.0f,std::min(width,bar_w+20.0f),height);
  graphene_point_t glow_center=GRAPHENE_POINT_INIT(width*0.5f,cy);
  GskColorStop glow_stops[]={
    {0.0f,{1.0f,0.97f,0.90f,alpha*0.32f}},
    {0.55f,{r,g,b,alpha*0.12f}},
    {1.0f,{r,g,b,0.0f}},
  };
  gtk_snapshot_append_radial_gradient(snapshot,&glow_rect,&glow_center,bar_w*0.52f,height*0.5f,0.0f,1.0f,glow_stops,3);

  // Analytical GPU rounded pill hairline
  graphene_rect_t pill=GRAPHENE_RECT_INIT(x0,cy-bar_h*0.5f,bar_w,bar_h);
  GskRoundedRect rr;gsk_rounded_rect_init_from_rect(&rr,&pill,bar_h*0.5f);
  gtk_snapshot_push_rounded_clip(snapshot,&rr);
  graphene_point_t p0=GRAPHENE_POINT_INIT(x0,cy),p1=GRAPHENE_POINT_INIT(x0+bar_w,cy);
  GskColorStop stops[]={
    {0.0f,{r,g,b,alpha*0.35f}},
    {0.5f,{1.0f,0.98f,0.92f,alpha}},
    {1.0f,{r,g,b,alpha*0.35f}},
  };
  gtk_snapshot_append_linear_gradient(snapshot,&pill,&p0,&p1,stops,3);
  gtk_snapshot_pop(snapshot);
}
static void snapshot_island_sheen(GtkWidget *,GtkSnapshot *snapshot,float width,float height,gpointer data) {
  auto *view=static_cast<BarView*>(data);
  if(width<=4.0f||height<=4.0f)return;
  double p=std::clamp(view->opacity_motion.value,0.0,1.0);
  float radius=static_cast<float>(std::min(static_cast<double>(std::min(width,height))*0.5,20.0+8.0*p));
  graphene_rect_t full=GRAPHENE_RECT_INIT(0.0f,0.0f,width,height);
  GskRoundedRect clip_rr;gsk_rounded_rect_init_from_rect(&clip_rr,&full,radius);
  gtk_snapshot_push_rounded_clip(snapshot,&clip_rr);

  // 1. Subtle GPU ambient top aura tinted by album art (or crimson for critical toast)
  bool critical=gtk_widget_has_css_class(view->pane,"critical-toast");
  bool music=has_media(view->bar);
  if(critical||(music&&view->has_art_accent)) {
    float ar=critical?0.96f:static_cast<float>(view->art_r);
    float ag=critical?0.28f:static_cast<float>(view->art_g);
    float ab=critical?0.34f:static_cast<float>(view->art_b);
    float aa=critical?0.16f:(view->expanded?0.11f:0.13f);
    graphene_rect_t aura_rect=GRAPHENE_RECT_INIT(0.0f,0.0f,width,std::min(height,84.0f));
    graphene_point_t aura_center=GRAPHENE_POINT_INIT(width*0.5f,0.0f);
    GskColorStop aura_stops[]={
      {0.0f,{ar,ag,ab,aa}},
      {0.55f,{ar,ag,ab,aa*0.35f}},
      {1.0f,{ar,ag,ab,0.0f}},
    };
    gtk_snapshot_append_radial_gradient(snapshot,&aura_rect,&aura_center,width*0.48f,std::min(height*0.85f,78.0f),0.0f,1.0f,aura_stops,3);
  }

  // 2. Curved liquid-glass top specular edge highlight (strictly inside contour)
  float rim_alpha=view->hovered?0.24f:(view->expanded?0.19f:0.15f);
  graphene_rect_t rim_rect=GRAPHENE_RECT_INIT(0.0f,0.0f,width,2.0f);
  graphene_point_t r0=GRAPHENE_POINT_INIT(width*0.08f,0.5f),r1=GRAPHENE_POINT_INIT(width*0.92f,0.5f);
  GskColorStop rim_stops[]={
    {0.0f,{1.0f,1.0f,1.0f,0.0f}},
    {0.25f,{1.0f,0.98f,0.94f,rim_alpha*0.75f}},
    {0.50f,{1.0f,1.0f,1.0f,rim_alpha}},
    {0.75f,{1.0f,0.98f,0.94f,rim_alpha*0.75f}},
    {1.0f,{1.0f,1.0f,1.0f,0.0f}},
  };
  gtk_snapshot_append_linear_gradient(snapshot,&rim_rect,&r0,&r1,rim_stops,5);

  // 3. Diagonal pearlescent Liquid Glass Shimmer Sweep on open / switch / alert
  if(view->shimmer_progress<1.0) {
    double inv=1.0-view->shimmer_progress;
    double eased=1.0-inv*inv*inv*inv;
    float env=static_cast<float>(std::sin(view->shimmer_progress*G_PI));
    float cx=static_cast<float>(-0.35*width+eased*1.70*width);
    float band=std::max(54.0f,width*0.32f);
    graphene_point_t s0=GRAPHENE_POINT_INIT(cx-band,0.0f);
    graphene_point_t s1=GRAPHENE_POINT_INIT(cx+band,height*0.55f);
    float sa=0.14f*env;
    GskColorStop s_stops[]={
      {0.0f,{1.0f,1.0f,1.0f,0.0f}},
      {0.42f,{1.0f,0.98f,0.93f,sa*0.65f}},
      {0.50f,{1.0f,1.0f,1.0f,sa}},
      {0.58f,{1.0f,0.98f,0.93f,sa*0.65f}},
      {1.0f,{1.0f,1.0f,1.0f,0.0f}},
    };
    gtk_snapshot_append_linear_gradient(snapshot,&full,&s0,&s1,s_stops,5);
  }

  gtk_snapshot_pop(snapshot);
}
static void snapshot_idle_orb(GtkWidget *widget,GtkSnapshot *snapshot,float width,float height,gpointer data) {
  auto *view=static_cast<BarView*>(data);
  GdkRGBA fg;gtk_widget_get_color(widget,&fg);
  float r=static_cast<float>(std::clamp(0.98*0.80+fg.red*0.20,0.0,1.0));
  float g=static_cast<float>(std::clamp(0.86*0.80+fg.green*0.20,0.0,1.0));
  float b=static_cast<float>(std::clamp(0.68*0.80+fg.blue*0.20,0.0,1.0));
  double breath=anto_motion_enabled(widget)?(0.5+0.5*std::sin(view->orb_phase)):0.65;
  float cx=width*0.5f,cy=height*0.5f;
  float halo_r=static_cast<float>(5.0+1.6*breath);
  graphene_rect_t bounds=GRAPHENE_RECT_INIT(0.0f,0.0f,width,height);
  graphene_point_t center=GRAPHENE_POINT_INIT(cx,cy);
  GskColorStop halo_stops[]={
    {0.0f,{1.0f,0.97f,0.90f,static_cast<float>(0.28+0.18*breath)}},
    {0.55f,{r,g,b,static_cast<float>(0.14+0.10*breath)}},
    {1.0f,{r,g,b,0.0f}},
  };
  gtk_snapshot_append_radial_gradient(snapshot,&bounds,&center,halo_r,halo_r,0.0f,1.0f,halo_stops,3);

  float core_r=static_cast<float>(2.7+0.35*breath);
  GskColorStop core_stops[]={
    {0.0f,{1.0f,0.99f,0.96f,0.96f}},
    {0.75f,{r,g,b,0.92f}},
    {1.0f,{r,g,b,0.0f}},
  };
  gtk_snapshot_append_radial_gradient(snapshot,&bounds,&center,core_r,core_r,0.0f,1.0f,core_stops,3);
}
static gboolean fx_step(GtkWidget *,GdkFrameClock *clock,gpointer data) {
  auto *view=static_cast<BarView*>(data);
  if(view->bar->stopping||view->fullscreen_hidden||!gtk_widget_get_mapped(view->bounds)||!anto_motion_enabled(view->bounds)) {
    view->fx_tick=0;view->fx_time=0;
    return G_SOURCE_REMOVE;
  }
  gint64 now=gdk_frame_clock_get_frame_time(clock);
  double dt=view->fx_time?std::clamp((now-view->fx_time)/1000000.0,0.0,0.064):1.0/60.0;
  view->fx_time=now;

  WidgetStore *store=view->bar->media_store;
  bool compact_music=!view->expanded&&has_media(view->bar);
  bool idle_orb_active=!view->expanded&&view->idle_orb&&gtk_widget_get_visible(view->idle_orb);
  bool toast_countdown=view->expanded&&!view->center&&!view->media&&view->collapse!=0;
  bool keep_running=false;

  if(view->shimmer_progress<1.0) {
    view->shimmer_progress=std::clamp((g_get_monotonic_time()-view->shimmer_start_us)/540000.0,0.0,1.0);
    if(view->sheen)gtk_widget_queue_draw(view->sheen);
    if(view->shimmer_progress<1.0)keep_running=true;
  }

  if(compact_music) {
    bool playing=store&&store->playing;
    if(playing)view->wave_phase+=dt*4.5;
    static constexpr double freqs[6]={1.15,1.72,2.18,1.54,1.96,1.34};
    static constexpr double offsets[6]={0.0,1.3,2.5,3.8,4.9,5.7};
    static constexpr double weights[6]={0.62,0.88,1.0,0.92,0.80,0.58};
    bool wave_moving=false;
    for(int i=0;i<6;++i) {
      double target=0.14;
      if(playing) {
        if(store&&store->audio_available) {
          target=0.18+0.82*std::clamp(store->bars[i*4+1],0.0,1.0);
        } else {
          double primary=0.5+0.5*std::sin(view->wave_phase*freqs[i]+offsets[i]);
          double harmonic=0.5+0.5*std::sin(view->wave_phase*(freqs[i]*1.83)+offsets[i]*0.7);
          target=0.20+0.78*weights[i]*(0.62*primary+0.38*harmonic);
        }
        wave_moving=true;
      }
      double diff=target-view->wave_bars[i];
      double k=1.0-std::exp(-dt/(diff>0?0.065:0.155));
      if(std::fabs(diff)>0.003) {
        view->wave_bars[i]+=diff*k;
        wave_moving=true;
      } else {
        view->wave_bars[i]=target;
      }
    }
    double color_diff=std::fabs(view->target_art_r-view->art_r)+std::fabs(view->target_art_g-view->art_g)+std::fabs(view->target_art_b-view->art_b);
    if(color_diff>0.003) {
      double ck=1.0-std::exp(-dt/0.18);
      view->art_r+=(view->target_art_r-view->art_r)*ck;
      view->art_g+=(view->target_art_g-view->art_g)*ck;
      view->art_b+=(view->target_art_b-view->art_b)*ck;
      if(view->sheen)gtk_widget_queue_draw(view->sheen);
      wave_moving=true;
    } else {
      view->art_r=view->target_art_r;
      view->art_g=view->target_art_g;
      view->art_b=view->target_art_b;
    }
    GtkWidget *wave=GTK_WIDGET(g_object_get_data(G_OBJECT(view->pane),"header-wave"));
    if(wave&&gtk_widget_get_visible(wave))gtk_widget_queue_draw(wave);
    if(wave_moving)keep_running=true;
  }

  if(idle_orb_active) {
    view->orb_phase+=dt*1.75;
    if(view->orb_phase>2.0*G_PI)view->orb_phase-=2.0*G_PI;
    gtk_widget_queue_draw(view->idle_orb);
    keep_running=true;
  }

  if(toast_countdown&&view->toast_bar&&gtk_widget_get_visible(view->toast_bar)) {
    gtk_widget_queue_draw(view->toast_bar);
    keep_running=true;
  }

  if(!keep_running) {
    view->fx_tick=0;view->fx_time=0;
    return G_SOURCE_REMOVE;
  }
  return G_SOURCE_CONTINUE;
}
static void ensure_wave_tick(BarView *view) {
  if(view->fx_tick||view->bar->stopping||view->fullscreen_hidden||!anto_motion_enabled(view->bounds))return;
  if(!gtk_widget_get_mapped(view->bounds))return;
  bool idle_orb_active=!view->expanded&&view->idle_orb&&gtk_widget_get_visible(view->idle_orb);
  bool need=(!view->expanded&&has_media(view->bar))||
            idle_orb_active||
            (view->shimmer_progress<1.0)||
            (view->expanded&&!view->center&&!view->media&&view->collapse!=0);
  if(need) {
    view->fx_time=0;
    view->fx_tick=gtk_widget_add_tick_callback(view->bounds,fx_step,view,nullptr);
  }
}
static void snapshot_compact_wave(GtkWidget *widget,GtkSnapshot *snapshot,float width,float height,gpointer data) {
  auto *view=static_cast<BarView*>(data);WidgetStore *store=view->bar->media_store;
  GdkRGBA color;gtk_widget_get_color(widget,&color);
  float r=view->has_art_accent?static_cast<float>(view->art_r):static_cast<float>(std::clamp(0.98*0.80+color.red*0.20,0.0,1.0));
  float g=view->has_art_accent?static_cast<float>(view->art_g):static_cast<float>(std::clamp(0.86*0.80+color.green*0.20,0.0,1.0));
  float b=view->has_art_accent?static_cast<float>(view->art_b):static_cast<float>(std::clamp(0.68*0.80+color.blue*0.20,0.0,1.0));
  bool playing=store&&store->playing;
  float base_alpha=playing?0.96f:0.42f;
  const double fallback[]={.28,.62,.96,.72,.44,.26};
  bool animated=anto_motion_enabled(widget);
  float bar_w=2.4f;
  for(int i=0;i<6;++i) {
    double level=animated?view->wave_bars[i]:(playing?fallback[i]:0.16);
    if(!animated&&store&&store->audio_available&&playing)level=0.18+0.82*std::clamp(store->bars[i*4+1],0.0,1.0);
    float bar_h=static_cast<float>(std::max(3.0,level*(height-5.0)));
    float cx=width*0.5f+(i-2.5f)*4.0f;
    float y0=(height-bar_h)*0.5f;
    graphene_rect_t pill=GRAPHENE_RECT_INIT(cx-bar_w*0.5f,y0,bar_w,bar_h);
    GskRoundedRect rr;gsk_rounded_rect_init_from_rect(&rr,&pill,bar_w*0.5f);
    gtk_snapshot_push_rounded_clip(snapshot,&rr);
    graphene_point_t p0=GRAPHENE_POINT_INIT(cx,y0),p1=GRAPHENE_POINT_INIT(cx,y0+bar_h);
    GskColorStop stops[]={
      {0.0f,{std::min(1.0f,r*0.65f+0.35f),std::min(1.0f,g*0.65f+0.35f),std::min(1.0f,b*0.65f+0.35f),base_alpha}},
      {0.55f,{r,g,b,base_alpha}},
      {1.0f,{r*0.82f,g*0.82f,b*0.82f,base_alpha*0.78f}},
    };
    gtk_snapshot_append_linear_gradient(snapshot,&pill,&p0,&p1,stops,3);
    gtk_snapshot_pop(snapshot);
  }
}
static void snapshot_compact_art(GtkWidget *,GtkSnapshot *snapshot,float width,float height,gpointer data) {
  auto *view=static_cast<BarView*>(data);
  if(!view->art_texture)return;
  int tw=gdk_texture_get_width(view->art_texture);
  int th=gdk_texture_get_height(view->art_texture);
  if(tw<=0||th<=0)return;
  graphene_rect_t box_rect=GRAPHENE_RECT_INIT(0.0f,0.0f,width,height);
  GskRoundedRect rr;gsk_rounded_rect_init_from_rect(&rr,&box_rect,7.0f);
  gtk_snapshot_push_rounded_clip(snapshot,&rr);
  float scale=std::max(width/static_cast<float>(tw),height/static_cast<float>(th));
  float sw=tw*scale,sh=th*scale;
  graphene_rect_t img_rect=GRAPHENE_RECT_INIT((width-sw)*0.5f,(height-sh)*0.5f,sw,sh);
  // Hardware-accelerated GPU trilinear mipmap smoothing for crisp album art at any DPI
  gtk_snapshot_append_scaled_texture(snapshot,view->art_texture,GSK_SCALING_FILTER_TRILINEAR,&img_rect);
  gtk_snapshot_pop(snapshot);
  // Crisp GPU-antialiased inner specular border around the squircle cover art
  float widths[4]={1.0f,1.0f,1.0f,1.0f};
  GdkRGBA border_col={1.0f,1.0f,1.0f,0.22f};
  GdkRGBA colors[4]={border_col,border_col,border_col,border_col};
  gtk_snapshot_append_border(snapshot,&rr,widths,colors);
}
static void extract_art_accent(GdkPixbuf *raw,double *out_r,double *out_g,double *out_b,bool *found) {
  *found=false;
  if(!raw)return;
  g_autoptr(GdkPixbuf) sample=gdk_pixbuf_scale_simple(raw,16,16,GDK_INTERP_BILINEAR);
  if(!sample)return;
  int n_channels=gdk_pixbuf_get_n_channels(sample);
  int stride=gdk_pixbuf_get_rowstride(sample);
  int sw=gdk_pixbuf_get_width(sample),sh=gdk_pixbuf_get_height(sample);
  const guchar *pixels=gdk_pixbuf_get_pixels(sample);
  double sum_r=0,sum_g=0,sum_b=0,weight_sum=0;
  for(int y=0;y<sh;++y) {
    const guchar *row=pixels+y*stride;
    for(int x=0;x<sw;++x) {
      double pr=row[x*n_channels]/255.0;
      double pg=row[x*n_channels+1]/255.0;
      double pb=row[x*n_channels+2]/255.0;
      double cmax=std::max({pr,pg,pb}),cmin=std::min({pr,pg,pb});
      double sat=cmax>0.01?(cmax-cmin)/cmax:0.0;
      double luma=0.299*pr+0.587*pg+0.114*pb;
      if(luma<0.12||luma>0.94)continue;
      double w=0.15+sat*sat*2.2*(1.0-std::fabs(luma-0.55));
      sum_r+=pr*w;sum_g+=pg*w;sum_b+=pb*w;weight_sum+=w;
    }
  }
  if(weight_sum>0.01) {
    double r=sum_r/weight_sum,g=sum_g/weight_sum,b=sum_b/weight_sum;
    // Lift into a luminous, legible pastel-vibrant range for dark glass.
    double cmax=std::max({r,g,b,0.001});
    double lift=std::clamp(0.92/cmax,1.0,2.2);
    *out_r=std::clamp(r*lift*0.84+0.16,0.38,1.0);
    *out_g=std::clamp(g*lift*0.84+0.16,0.38,1.0);
    *out_b=std::clamp(b*lift*0.84+0.16,0.38,1.0);
    *found=true;
  }
}
static void compact_art(BarView *view,bool media) {
  GtkWidget *image=view->header_icon;WidgetStore *store=view->bar->media_store;
  std::string path=media&&store->art?store->art:"";
  std::string key=std::to_string(media)+":"+path;
  const char *previous=static_cast<const char*>(g_object_get_data(G_OBJECT(image),"art-path"));
  if(previous&&key==previous)return;
  g_object_set_data_full(G_OBJECT(image),"art-path",g_strdup(key.c_str()),g_free);
  g_clear_object(&view->art_texture);
  view->has_art_accent=false;
  if(media&&!path.empty()) {
    view->art_texture=gdk_texture_new_from_filename(path.c_str(),nullptr);
    g_autoptr(GdkPixbuf) raw=gdk_pixbuf_new_from_file_at_scale(path.c_str(),32,32,TRUE,nullptr);
    if(raw)extract_art_accent(raw,&view->target_art_r,&view->target_art_g,&view->target_art_b,&view->has_art_accent);
    if(!view->has_art_accent) {view->target_art_r=0.98;view->target_art_g=0.86;view->target_art_b=0.68;}
  } else {
    view->target_art_r=0.98;view->target_art_g=0.86;view->target_art_b=0.68;
  }
  if(view->header_art)gtk_widget_queue_draw(view->header_art);
  if(!view->art_texture)set_image(image,media?"audio-x-generic-symbolic":"media-record-symbolic");
}
static std::unique_ptr<BarView> create_view(Bar *bar,GdkMonitor *monitor) {
  auto owner=std::make_unique<BarView>();BarView *view=owner.get();view->bar=bar;view->monitor=GDK_MONITOR(g_object_ref(monitor));
  const char *connector=gdk_monitor_get_connector(monitor);view->output=connector?connector:"";
  view->reserve=window(view,"anto426-bar-reserve",GTK_LAYER_SHELL_LAYER_TOP,-1,true);
  view->left=window(view,"anto426-bar-left",GTK_LAYER_SHELL_LAYER_TOP,GTK_LAYER_SHELL_EDGE_LEFT);
  view->left_panel=box(GTK_ORIENTATION_HORIZONTAL,6,"bar-capsule-group");
  GtkWidget *brand=capsule("bar-launcher");GtkWidget *launcher=menu_button(view,"view-app-grid-symbolic","Applicazioni","apps");
  GtkWidget *brand_label=text("󰣇","bar-brand");gtk_label_set_ellipsize(GTK_LABEL(brand_label),PANGO_ELLIPSIZE_NONE);gtk_label_set_width_chars(GTK_LABEL(brand_label),-1);gtk_label_set_xalign(GTK_LABEL(brand_label),0.5f);gtk_widget_set_halign(brand_label,GTK_ALIGN_CENTER);
  gtk_button_set_child(GTK_BUTTON(launcher),brand_label);gtk_box_append(GTK_BOX(brand),launcher);gtk_box_append(GTK_BOX(view->left_panel),brand);
  view->workspaces=capsule("bar-workspaces");gtk_box_append(GTK_BOX(view->left_panel),view->workspaces);
  GtkWidget *window_card=capsule("bar-window-capsule");
  GtkWidget *window_button=menu_button(view,"focus-windows-symbolic","Finestre e applicazioni aperte","background");
  GtkWidget *window_row=box(GTK_ORIENTATION_HORIZONTAL,6);
  view->window_title=text("","bar-window-title");gtk_label_set_ellipsize(GTK_LABEL(view->window_title),PANGO_ELLIPSIZE_NONE);gtk_label_set_width_chars(GTK_LABEL(view->window_title),-1);gtk_box_append(GTK_BOX(window_row),view->window_title);gtk_button_set_child(GTK_BUTTON(window_button),window_row);gtk_box_append(GTK_BOX(window_card),window_button);gtk_box_append(GTK_BOX(view->left_panel),window_card);
  g_object_set_data(G_OBJECT(view->left_panel),"window-card",window_card);
  gtk_window_set_child(view->left,view->left_panel);

  view->right=window(view,"anto426-bar-right",GTK_LAYER_SHELL_LAYER_TOP,GTK_LAYER_SHELL_EDGE_RIGHT);
  view->right_panel=box(GTK_ORIENTATION_HORIZONTAL,6,"bar-capsule-group");
  GtkWidget *quick=capsule("bar-quick");
  GtkWidget *capture=menu_button(view,"camera-photo-symbolic","Screenshot e registrazione","capture");gtk_box_append(GTK_BOX(quick),capture);
  GtkWidget *notifications=icon_button("preferences-system-notifications-symbolic","Notifiche");g_object_set_data(G_OBJECT(view->right_panel),"notification-button",notifications);
  g_signal_connect(notifications,"clicked",G_CALLBACK(+[](GtkButton *,gpointer data){auto *v=static_cast<BarView*>(data);if(v->expanded&&v->center)bar_island_close(v);else bar_island_open(v,true);}),view);gtk_box_append(GTK_BOX(quick),notifications);
  GtkWidget *control=menu_button(view,"emblem-system-symbolic","Centro di controllo","system");g_object_set_data(G_OBJECT(view->right_panel),"control-button",control);gtk_box_append(GTK_BOX(quick),control);gtk_box_append(GTK_BOX(view->right_panel),quick);

  GtkWidget *status=capsule("bar-status");
  GtkWidget *wifi=menu_button(view,"network-wireless-symbolic","Rete Wi-Fi","wifi");view->network_icon=gtk_button_get_child(GTK_BUTTON(wifi));gtk_box_append(GTK_BOX(status),wifi);
  GtkWidget *bluetooth=menu_button(view,"bluetooth-symbolic","Bluetooth","bluetooth");g_object_set_data(G_OBJECT(view->right_panel),"bluetooth-button",bluetooth);gtk_box_append(GTK_BOX(status),bluetooth);
  GtkWidget *audio=menu_button(view,"audio-volume-high-symbolic","Audio · scorri per il volume","audio");GtkWidget *audio_content=box(GTK_ORIENTATION_HORIZONTAL,4);
  view->volume_icon=anto_ui_icon("audio-volume-high-symbolic",15,nullptr);view->volume=text("—","bar-metric");gtk_label_set_ellipsize(GTK_LABEL(view->volume),PANGO_ELLIPSIZE_NONE);gtk_label_set_width_chars(GTK_LABEL(view->volume),-1);gtk_box_append(GTK_BOX(audio_content),view->volume_icon);gtk_box_append(GTK_BOX(audio_content),view->volume);gtk_button_set_child(GTK_BUTTON(audio),audio_content);
  GtkEventController *scroll=gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
  g_signal_connect(scroll,"scroll",G_CALLBACK((+[](GtkEventControllerScroll *,double,double dy,gpointer)->gboolean{const char *argv[]={"wpctl","set-volume","-l","1.2","@DEFAULT_AUDIO_SINK@",dy<0?"5%+":"5%-",nullptr};bar_spawn(argv);return TRUE;})),view);gtk_widget_add_controller(audio,scroll);
  GtkGesture *mute=gtk_gesture_click_new();gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(mute),GDK_BUTTON_MIDDLE);
  g_signal_connect(mute,"pressed",G_CALLBACK((+[](GtkGestureClick *,int,double,double,gpointer){const char *argv[]={"wpctl","set-mute","@DEFAULT_AUDIO_SINK@","toggle",nullptr};bar_spawn(argv);})),view);gtk_widget_add_controller(audio,GTK_EVENT_CONTROLLER(mute));gtk_box_append(GTK_BOX(status),audio);

  GtkWidget *battery=menu_button(view,"battery-good-symbolic","Risorse di sistema e batteria","hardware");GtkWidget *battery_content=box(GTK_ORIENTATION_HORIZONTAL,4);
  view->battery_icon=anto_ui_icon("battery-good-symbolic",15,nullptr);view->battery=text("—","bar-metric");gtk_label_set_ellipsize(GTK_LABEL(view->battery),PANGO_ELLIPSIZE_NONE);gtk_label_set_width_chars(GTK_LABEL(view->battery),-1);gtk_box_append(GTK_BOX(battery_content),view->battery_icon);gtk_box_append(GTK_BOX(battery_content),view->battery);gtk_button_set_child(GTK_BUTTON(battery),battery_content);
  g_object_set_data(G_OBJECT(view->right_panel),"battery-button",battery);gtk_box_append(GTK_BOX(status),battery);gtk_box_append(GTK_BOX(view->right_panel),status);

  GtkWidget *calendar=capsule("bar-calendar");GtkWidget *date=menu_button(view,"x-office-calendar-symbolic","Agenda e calendario","calendar");GtkWidget *date_label=text("","bar-date");gtk_label_set_ellipsize(GTK_LABEL(date_label),PANGO_ELLIPSIZE_NONE);gtk_label_set_width_chars(GTK_LABEL(date_label),-1);gtk_button_set_child(GTK_BUTTON(date),date_label);
  gtk_box_append(GTK_BOX(calendar),date);gtk_box_append(GTK_BOX(view->right_panel),calendar);g_object_set_data(G_OBJECT(view->right_panel),"calendar-card",calendar);g_object_set_data(G_OBJECT(view->right_panel),"date-label",date_label);

  GtkWidget *power_card=capsule("bar-power-capsule");GtkWidget *power=menu_button(view,"system-shutdown-symbolic","Sessione","power");gtk_widget_add_css_class(power,"bar-power");gtk_box_append(GTK_BOX(power_card),power);gtk_box_append(GTK_BOX(view->right_panel),power_card);
  gtk_window_set_child(view->right,view->right_panel);

  // LAYER_TOP stays above all tiled/floating/maximized windows while natively
  // hiding behind true fullscreen (mode 2) videos, apps, and games in Hyprland.
  view->island=window(view,"anto426-island",GTK_LAYER_SHELL_LAYER_TOP,-1);gtk_widget_add_css_class(GTK_WIDGET(view->island),"island-window");
  view->pane=gtk_fixed_new();gtk_widget_add_css_class(view->pane,"dynamic-island");gtk_widget_add_css_class(view->pane,"ui-glass");gtk_widget_set_overflow(view->pane,GTK_OVERFLOW_HIDDEN);
  view->header=box(GTK_ORIENTATION_HORIZONTAL,4,"island-header-row");
  GtkWidget *header_button=gtk_button_new();gtk_widget_add_css_class(header_button,"island-header");gtk_widget_set_hexpand(header_button,TRUE);gtk_widget_set_valign(header_button,GTK_ALIGN_CENTER);
  GtkWidget *header=box(GTK_ORIENTATION_HORIZONTAL,8,"island-compact-content");gtk_widget_set_valign(header,GTK_ALIGN_CENTER);g_object_set_data(G_OBJECT(view->pane),"header-copy-root",header);
  view->idle_orb=anto_gpu_layer_new(14,14,snapshot_idle_orb,view);
  gtk_widget_add_css_class(view->idle_orb,"island-idle-orb");
  gtk_widget_set_valign(view->idle_orb,GTK_ALIGN_CENTER);
  gtk_box_append(GTK_BOX(header),view->idle_orb);
  view->header_art=anto_gpu_layer_new(24,24,snapshot_compact_art,view);
  gtk_widget_set_valign(view->header_art,GTK_ALIGN_CENTER);
  gtk_widget_set_visible(view->header_art,FALSE);
  gtk_box_append(GTK_BOX(header),view->header_art);
  view->header_icon=anto_ui_icon("media-record-symbolic",15,"island-status-icon");
  GtkWidget *art_bounds=anto_size_bin_new(view->header_icon,22,22);
  gtk_widget_set_valign(art_bounds,GTK_ALIGN_CENTER);
  gtk_widget_set_visible(art_bounds,FALSE);
  g_object_set_data(G_OBJECT(view->pane),"header-icon-wrap",art_bounds);
  gtk_box_append(GTK_BOX(header),art_bounds);
  GtkWidget *copy=box(GTK_ORIENTATION_VERTICAL,0,"island-copy");gtk_widget_set_hexpand(copy,TRUE);gtk_widget_set_valign(copy,GTK_ALIGN_CENTER);
  view->header_text=text("","island-status-text");GtkWidget *subtitle=text("","island-status-subtitle");gtk_box_append(GTK_BOX(copy),view->header_text);gtk_box_append(GTK_BOX(copy),subtitle);gtk_box_append(GTK_BOX(header),copy);g_object_set_data(G_OBJECT(view->pane),"header-copy",copy);g_object_set_data(G_OBJECT(view->pane),"header-subtitle",subtitle);
  view->clock=text("","island-clock");gtk_label_set_ellipsize(GTK_LABEL(view->clock),PANGO_ELLIPSIZE_NONE);gtk_label_set_width_chars(GTK_LABEL(view->clock),-1);gtk_widget_set_valign(view->clock,GTK_ALIGN_CENTER);gtk_box_append(GTK_BOX(header),view->clock);
  GtkWidget *wave=anto_gpu_layer_new(26,22,snapshot_compact_wave,view);gtk_widget_add_css_class(wave,"island-wave");gtk_widget_set_valign(wave,GTK_ALIGN_CENTER);gtk_box_append(GTK_BOX(header),wave);g_object_set_data(G_OBJECT(view->pane),"header-wave",wave);
  view->header_badge=text("","island-dual-dot");gtk_label_set_ellipsize(GTK_LABEL(view->header_badge),PANGO_ELLIPSIZE_NONE);gtk_label_set_width_chars(GTK_LABEL(view->header_badge),-1);gtk_label_set_xalign(GTK_LABEL(view->header_badge),0.5f);gtk_widget_set_valign(view->header_badge,GTK_ALIGN_CENTER);gtk_widget_set_visible(view->header_badge,FALSE);gtk_box_append(GTK_BOX(header),view->header_badge);
  if(bar->media_store)g_signal_connect_object(bar->media_store,"changed",G_CALLBACK(+[](WidgetStore *,guint fields,GtkWidget *canvas){if(fields&W_CHANGED_SPECTRUM)gtk_widget_queue_draw(canvas);}),wave,G_CONNECT_DEFAULT);
  gtk_button_set_child(GTK_BUTTON(header_button),header);gtk_box_append(GTK_BOX(view->header),header_button);
  g_signal_connect(header_button,"clicked",G_CALLBACK(+[](GtkButton *,gpointer data){auto *v=static_cast<BarView*>(data);if(v->expanded)bar_island_close(v);else if(has_media(v->bar))bar_island_media(v);else bar_island_open(v,true);}),view);
  GtkGesture *press_squish=gtk_gesture_click_new();
  gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(press_squish),GDK_BUTTON_PRIMARY);
  gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(press_squish),GTK_PHASE_CAPTURE);
  g_signal_connect(press_squish,"pressed",G_CALLBACK(+[](GtkGestureClick *,int,double,double,gpointer data){auto *v=static_cast<BarView*>(data);if(!v->expanded)pulse_island(v,-55.0,-28.0);}),view);
  gtk_widget_add_controller(header_button,GTK_EVENT_CONTROLLER(press_squish));
  GtkGesture *secondary_click=gtk_gesture_click_new();
  gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(secondary_click),GDK_BUTTON_SECONDARY);
  g_signal_connect(secondary_click,"pressed",G_CALLBACK(+[](GtkGestureClick *,int,double,double,gpointer data){
    auto *v=static_cast<BarView*>(data);
    if(v->expanded)bar_island_close(v);
    else bar_island_open(v,true);
  }),view);
  gtk_widget_add_controller(header_button,GTK_EVENT_CONTROLLER(secondary_click));
  GtkGesture *middle_click=gtk_gesture_click_new();
  gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(middle_click),GDK_BUTTON_MIDDLE);
  g_signal_connect(middle_click,"pressed",G_CALLBACK(+[](GtkGestureClick *,int,double,double,gpointer data){
    auto *v=static_cast<BarView*>(data);
    if(has_media(v->bar)) {bar_player_action(v->bar,"PlayPause");pulse_island(v,85.0,36.0);trigger_shimmer(v);}
  }),view);
  gtk_widget_add_controller(header_button,GTK_EVENT_CONTROLLER(middle_click));

  view->header_motion=anto_motion_bin_new(view->header);
  view->content=box(GTK_ORIENTATION_VERTICAL,0,"island-content");
  view->content_motion=anto_motion_bin_new(view->content);
  gtk_widget_set_opacity(view->content_motion,0);
  gtk_widget_set_visible(view->content_motion,FALSE);
  view->toast_bar=anto_gpu_layer_new(0,8,snapshot_toast_bar,view);
  gtk_widget_add_css_class(view->toast_bar,"island-toast-bar");
  gtk_widget_set_can_target(view->toast_bar,FALSE);
  gtk_widget_set_visible(view->toast_bar,FALSE);
  view->sheen=anto_gpu_layer_new(0,0,snapshot_island_sheen,view);
  gtk_widget_set_can_target(view->sheen,FALSE);
  gtk_fixed_put(GTK_FIXED(view->pane),view->header_motion,6,0);
  gtk_fixed_put(GTK_FIXED(view->pane),view->content_motion,0,0);
  gtk_fixed_put(GTK_FIXED(view->pane),view->toast_bar,24,31);
  gtk_fixed_put(GTK_FIXED(view->pane),view->sheen,0,0);
  view->bounds=anto_size_bin_new(view->pane,132,40);gtk_window_set_child(view->island,view->bounds);size_island(view,132,40);anto_glass_bind(view->island,view->pane,20);
  g_signal_connect(view->bounds,"map",G_CALLBACK(+[](GtkWidget *,gpointer data){ensure_wave_tick(static_cast<BarView*>(data));}),view);
  g_signal_connect(view->bounds,"unmap",G_CALLBACK(+[](GtkWidget *,gpointer data){
    auto *v=static_cast<BarView*>(data);
    if(v->animation){gtk_widget_remove_tick_callback(v->bounds,v->animation);v->animation=0;motion_finish(v);}
    if(v->fx_tick){gtk_widget_remove_tick_callback(v->bounds,v->fx_tick);v->fx_tick=0;v->fx_time=0;}
  }),view);
  GtkEventController *motion=gtk_event_controller_motion_new();
  g_signal_connect(motion,"enter",G_CALLBACK(+[](GtkEventControllerMotion *,double,double,gpointer data){
    auto *v=static_cast<BarView*>(data);
    v->hovered=true;
    gtk_widget_add_css_class(v->pane,"hovered");
    pause_collapse(v);
    if(v->sheen)gtk_widget_queue_draw(v->sheen);
    if(!v->expanded)morph(v,compact_target_width(v),compact_target_height(v),MORPH_COMPACT);
  }),view);
  g_signal_connect(motion,"leave",G_CALLBACK(+[](GtkEventControllerMotion *,gpointer data){
    auto *v=static_cast<BarView*>(data);
    v->hovered=false;
    gtk_widget_remove_css_class(v->pane,"hovered");
    if(v->sheen)gtk_widget_queue_draw(v->sheen);
    if(!v->expanded)morph(v,compact_target_width(v),compact_target_height(v),MORPH_COMPACT);
    else if(!v->center&&!v->media&&v->collapse_duration_ms>0) {
      guint rem=std::max(1800u,static_cast<guint>(std::lround(v->collapse_remaining*v->collapse_duration_ms)));
      arm_collapse(v,rem,false);
    }
  }),view);gtk_widget_add_controller(view->pane,motion);
  GtkEventController *island_scroll=gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
  g_signal_connect(island_scroll,"scroll",G_CALLBACK(+[](GtkEventControllerScroll *,double,double dy,gpointer data)->gboolean{
    auto *v=static_cast<BarView*>(data);
    gint64 now_us=g_get_monotonic_time();
    if(now_us-v->last_scroll_us<320000)return FALSE;
    if(!v->expanded&&dy>0.35) {
      v->last_scroll_us=now_us;
      if(has_media(v->bar))bar_island_media(v);else bar_island_open(v,true);
      return TRUE;
    }
    if(v->expanded&&!v->center&&dy<-0.35) {
      v->last_scroll_us=now_us;
      bar_island_close(v);
      return TRUE;
    }
    return FALSE;
  }),view);gtk_widget_add_controller(view->pane,island_scroll);
  GtkEventController *keys=gtk_event_controller_key_new();g_signal_connect(keys,"key-pressed",G_CALLBACK(+[](GtkEventControllerKey *,guint key,guint,GdkModifierType,gpointer data)->gboolean{if(key==GDK_KEY_Escape){bar_island_close(static_cast<BarView*>(data));return TRUE;}return FALSE;}),view);gtk_widget_add_controller(GTK_WIDGET(view->island),keys);
  g_signal_connect(view->island,"notify::is-active",G_CALLBACK(+[](GtkWindow *island,GParamSpec *,gpointer data){auto *v=static_cast<BarView*>(data);bool active=gtk_window_is_active(island);bool was=GPOINTER_TO_INT(g_object_get_data(G_OBJECT(island),"was-active"));g_object_set_data(G_OBJECT(island),"was-active",GINT_TO_POINTER(active));if(was&&!active&&v->expanded)bar_island_close(v);}),view);
  bar_space_attach(view);
  for(auto *w:{view->reserve,view->left,view->right,view->island})gtk_widget_set_visible(GTK_WIDGET(w),TRUE);
  return owner;
}
}

void bar_style(Bar *) {
  GdkDisplay *display=gdk_display_get_default();anto_ui_init(display);anto_load_glass_style(display);
  g_autofree char *widget_path=g_build_filename(g_get_home_dir(),".local/share/anto-desktop/widgets.css",nullptr);
  GtkCssProvider *widgets=gtk_css_provider_new();gtk_css_provider_load_from_path(widgets,widget_path);
  auto *previous_widgets=static_cast<GtkCssProvider*>(g_object_get_data(G_OBJECT(display),"anto-bar-widget-style"));
  if(previous_widgets)gtk_style_context_remove_provider_for_display(display,GTK_STYLE_PROVIDER(previous_widgets));
  gtk_style_context_add_provider_for_display(display,GTK_STYLE_PROVIDER(widgets),GTK_STYLE_PROVIDER_PRIORITY_USER+4);
  g_object_set_data_full(G_OBJECT(display),"anto-bar-widget-style",widgets,g_object_unref);
  const char *override=g_getenv("ANTO_BAR_STYLE");g_autofree char *fallback=g_build_filename(g_get_home_dir(),".local/share/anto-desktop/island.css",nullptr);
  GtkCssProvider *style=gtk_css_provider_new();gtk_css_provider_load_from_path(style,override&&*override?override:fallback);
  auto *old=static_cast<GtkCssProvider*>(g_object_get_data(G_OBJECT(display),"anto-bar-style"));
  if(old)gtk_style_context_remove_provider_for_display(display,GTK_STYLE_PROVIDER(old));
  gtk_style_context_add_provider_for_display(display,GTK_STYLE_PROVIDER(style),GTK_STYLE_PROVIDER_PRIORITY_USER+7);
  g_object_set_data_full(G_OBJECT(display),"anto-bar-style",style,g_object_unref);
}
void bar_sync_monitors(Bar *bar) {
  if(bar->stopping)return;
  if(!bar->monitors) {
    bar->monitors=G_LIST_MODEL(g_object_ref(gdk_display_get_monitors(gdk_display_get_default())));
    g_signal_connect(bar->monitors,"items-changed",G_CALLBACK(+[](GListModel *,guint,guint,guint,gpointer data){bar_sync_monitors(static_cast<Bar*>(data));}),bar);
  }
  std::set<GdkMonitor*> present;
  for(guint i=0;i<g_list_model_get_n_items(bar->monitors);++i) {
    auto *monitor=GDK_MONITOR(g_list_model_get_item(bar->monitors,i));present.insert(monitor);
    bool exists=std::any_of(bar->views.begin(),bar->views.end(),[monitor](auto &view){return view->monitor==monitor;});
    if(!exists)bar->views.push_back(create_view(bar,monitor));
    g_object_unref(monitor);
  }
  bar->views.erase(std::remove_if(bar->views.begin(),bar->views.end(),[&present](auto &view){return !present.count(view->monitor);}),bar->views.end());bar_render(bar);
}
void bar_view_render(BarView *view) {
  Bar *bar=view->bar;GdkRectangle screen;gdk_monitor_get_geometry(view->monitor,&screen);
  GtkWidget *control=GTK_WIDGET(g_object_get_data(G_OBJECT(view->right_panel),"control-button"));
  if(control)gtk_widget_set_visible(control,screen.width>=1350);
  GtkWidget *bluetooth=GTK_WIDGET(g_object_get_data(G_OBJECT(view->right_panel),"bluetooth-button"));
  if(bluetooth)gtk_widget_set_visible(bluetooth,screen.width>=1000);
  GtkWidget *calendar=GTK_WIDGET(g_object_get_data(G_OBJECT(view->right_panel),"calendar-card"));
  if(calendar)gtk_widget_set_visible(calendar,screen.width>=1450);

  bool output_focused=true;
  if(bar->monitor_state&&json_object_is_type(bar->monitor_state,json_type_array))for(size_t i=0;i<json_object_array_length(bar->monitor_state);++i) {
    json_object *monitor=json_object_array_get_idx(bar->monitor_state,i);
    if(view->output==json_string(monitor,"name")){output_focused=json_int(monitor,"focused",1)!=0;break;}
  }
  bool fs_now=workspace_fullscreen(view,output_focused);
  if(fs_now!=view->fullscreen_hidden) {
    view->fullscreen_hidden=fs_now;
    if(fs_now) {
      if(view->expanded)bar_island_close(view);
      if(view->fx_tick){gtk_widget_remove_tick_callback(view->bounds,view->fx_tick);view->fx_tick=0;view->fx_time=0;}
    } else {
      ensure_wave_tick(view);
    }
  }
  workspace_render(view);
  std::string win_title=bar->window_name;
  if(g_utf8_strlen(win_title.c_str(),-1)>22) {
    const char *end=g_utf8_offset_to_pointer(win_title.c_str(),21);
    win_title=std::string(win_title.c_str(),end-win_title.c_str())+"…";
  }
  set_label(view->window_title,win_title);
  GtkWidget *window_card=GTK_WIDGET(g_object_get_data(G_OBJECT(view->left_panel),"window-card"));
  gtk_widget_set_visible(window_card,screen.width>=1450&&output_focused&&!bar->window_name.empty());

  set_label(view->volume,bar->volume_text);gtk_widget_set_visible(view->volume,screen.width>=1300);
  set_image(view->volume_icon,bar->muted?"audio-volume-muted-symbolic":bar->volume<.34?"audio-volume-low-symbolic":bar->volume<.7?"audio-volume-medium-symbolic":"audio-volume-high-symbolic");
  set_image(view->network_icon,bar->connected?"network-wireless-signal-excellent-symbolic":"network-wireless-offline-symbolic");

  GtkWidget *battery_button=GTK_WIDGET(g_object_get_data(G_OBJECT(view->right_panel),"battery-button"));
  gtk_widget_set_visible(battery_button,bar->battery_present);
  g_autofree char *battery=g_strdup_printf("%.0f%%",bar->battery_level);set_label(view->battery,battery);
  gtk_widget_set_visible(view->battery,screen.width>=1000);
  set_image(view->battery_icon,bar->charging?"battery-good-charging-symbolic":bar->battery_level<15?"battery-caution-symbolic":bar->battery_level<35?"battery-low-symbolic":"battery-good-symbolic");
  if(bar->battery_level<15&&!bar->charging)gtk_widget_add_css_class(battery_button,"low-battery");else gtk_widget_remove_css_class(battery_button,"low-battery");

  g_autoptr(GDateTime) now=g_date_time_new_now_local();
  g_autofree char *clock=g_date_time_format(now,"%H:%M");set_label(view->clock,clock);
  static const char *const it_days[]={"Lun","Mar","Mer","Gio","Ven","Sab","Dom"};
  static const char *const it_months[]={"Gen","Feb","Mar","Apr","Mag","Giu","Lug","Ago","Set","Ott","Nov","Dic"};
  int dow=std::clamp(g_date_time_get_day_of_week(now),1,7)-1;
  int mon=std::clamp(g_date_time_get_month(now),1,12)-1;
  int dom=g_date_time_get_day_of_month(now);
  g_autofree char *date=has_media(bar)?
    g_strdup_printf("%d %s · %s",dom,it_months[mon],clock):
    g_strdup_printf("%s %d %s",it_days[dow],dom,it_months[mon]);
  set_label(GTK_WIDGET(g_object_get_data(G_OBJECT(view->right_panel),"date-label")),date);
  g_autofree char *full_date=g_date_time_format(now,"%A %d %B %Y");
  gtk_widget_set_tooltip_text(view->header,full_date);

  guint active=0;for(auto &notice:bar->notices)if(!notice->closed)++active;
  GtkWidget *notification_button=GTK_WIDGET(g_object_get_data(G_OBJECT(view->right_panel),"notification-button"));
  if(active)gtk_widget_add_css_class(notification_button,"has-notifications");else gtk_widget_remove_css_class(notification_button,"has-notifications");
  if(bar->dnd)gtk_widget_add_css_class(notification_button,"dnd");else gtk_widget_remove_css_class(notification_button,"dnd");

  WidgetStore *store=bar->media_store;bool music=has_media(bar);
  GtkWidget *copy=GTK_WIDGET(g_object_get_data(G_OBJECT(view->pane),"header-copy"));
  GtkWidget *subtitle=GTK_WIDGET(g_object_get_data(G_OBJECT(view->pane),"header-subtitle"));
  GtkWidget *wave=GTK_WIDGET(g_object_get_data(G_OBJECT(view->pane),"header-wave"));
  GtkWidget *header_copy_root=GTK_WIDGET(g_object_get_data(G_OBJECT(view->pane),"header-copy-root"));

  std::string heading,detail;
  bool toast_mode=view->expanded&&view->shown!=0&&!view->center&&!view->media;
  std::string next_mode=music?"media":active?"notice":bar->dnd?"dnd":"idle";
  bool mode_changed=!view->expanded&&!view->compact_mode_key.empty()&&view->compact_mode_key!=next_mode&&gtk_widget_get_mapped(view->header_motion);
  if(mode_changed)anto_motion_capture(view->header_motion);
  view->compact_mode_key=next_mode;

  if(!view->expanded) {
    if(music) {heading=store->track?store->track:"";detail=store->artist?store->artist:"";}
    else if(active)heading=std::to_string(active)+(active==1?" notifica":" notifiche");
    else if(bar->dnd)heading="Non disturbare";
  }
  set_label(view->header_text,heading);set_label(subtitle,detail);
  gtk_widget_set_visible(copy,!heading.empty());gtk_widget_set_visible(subtitle,!detail.empty());

  bool idle=!view->expanded&&!music&&!active&&!bar->dnd;
  gtk_widget_set_visible(view->clock,idle);
  gtk_widget_set_visible(wave,music&&!view->expanded);
  if(view->header_badge) {
    bool show_dual=music&&active>0&&!view->expanded;
    if(show_dual) {
      g_autofree char *cnt=g_strdup_printf("%u",active);
      set_label(view->header_badge,cnt);
    }
    gtk_widget_set_visible(view->header_badge,show_dual);
  }
  gtk_widget_set_halign(header_copy_root,idle?GTK_ALIGN_CENTER:GTK_ALIGN_FILL);

  bool show_media_art=music&&!view->expanded;
  compact_art(view,show_media_art);
  GtkWidget *icon_wrap=GTK_WIDGET(g_object_get_data(G_OBJECT(view->pane),"header-icon-wrap"));
  if(view->idle_orb)gtk_widget_set_visible(view->idle_orb,idle);
  if(view->header_art)gtk_widget_set_visible(view->header_art,show_media_art&&view->art_texture!=nullptr);
  if(icon_wrap)gtk_widget_set_visible(icon_wrap,!idle&&!(show_media_art&&view->art_texture!=nullptr));
  if(!show_media_art) {
    set_image(view->header_icon,bar->dnd?"notifications-disabled-symbolic":active?"preferences-system-notifications-symbolic":"media-record-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(view->header_icon),15);
  } else if(!view->art_texture) {
    set_image(view->header_icon,"audio-x-generic-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(view->header_icon),16);
  }
  if(mode_changed)anto_motion_reveal(view->header_motion,0);

  if(music)gtk_widget_add_css_class(view->pane,"has-media");else gtk_widget_remove_css_class(view->pane,"has-media");
  if(active)gtk_widget_add_css_class(view->pane,"has-notifications");else gtk_widget_remove_css_class(view->pane,"has-notifications");
  if(bar->dnd)gtk_widget_add_css_class(view->pane,"is-dnd");else gtk_widget_remove_css_class(view->pane,"is-dnd");

  if(!view->expanded) {
    double cw=compact_target_width(view),ch=compact_target_height(view);
    if(std::lround(view->target_width)!=std::lround(cw)||std::lround(view->target_height)!=std::lround(ch))
      morph(view,cw,ch,MORPH_COMPACT);
    ensure_wave_tick(view);
  }
  if(view->expanded&&view->center) {
    refresh_notices(view);
    if(view->dnd_button)anto_ui_action_set_text(view->dnd_button,bar->dnd?"Disattiva Non disturbare":"Non disturbare");
    GtkWidget *dnd_chip=GTK_WIDGET(g_object_get_data(G_OBJECT(view->content),"dnd-chip"));
    if(dnd_chip) {
      if(bar->dnd&&bar->dnd_until>0) {
        gint64 mins=std::max<gint64>(1,(bar->dnd_until-g_get_real_time()/G_USEC_PER_SEC+59)/60);
        g_autofree char *lbl=g_strdup_printf("Pausa · %" G_GINT64_FORMAT "m",mins);
        gtk_button_set_label(GTK_BUTTON(dnd_chip),lbl);
      } else gtk_button_set_label(GTK_BUTTON(dnd_chip),"Non disturbare");
      gtk_widget_set_visible(dnd_chip,bar->dnd);
    }
    GtkWidget *media_btn=GTK_WIDGET(g_object_get_data(G_OBJECT(view->content),"media-switch-btn"));
    if(media_btn)gtk_widget_set_visible(media_btn,music);
    double target_w=std::min(396,screen.width-28);
    double target_h=center_target_height(view,screen);
    if(target_w!=view->target_width||target_h!=view->target_height)morph(view,target_w,target_h,MORPH_RETARGET);
  } else if(toast_mode) {
    Notice *notice=bar_notice_find(bar,view->shown);if(!notice||notice->closed){bar_island_close(view);return;}
    if(notice->urgency==2)gtk_widget_add_css_class(view->pane,"critical-toast");else gtk_widget_remove_css_class(view->pane,"critical-toast");
    std::string signature=toast_signature(notice);
    const char *previous=static_cast<const char*>(g_object_get_data(G_OBJECT(view->content),"toast-signature"));
    if(previous&&signature!=previous) {
      GtkWidget *entry=GTK_WIDGET(g_object_get_data(G_OBJECT(view->content),"reply-entry"));std::string draft=entry?gtk_editable_get_text(GTK_EDITABLE(entry)):"";
      GtkWidget *focus=gtk_window_get_focus(view->island);
      bool focused=entry&&focus&&(focus==entry||gtk_widget_is_ancestor(focus,entry));
      populate_toast(view,notice,false);entry=GTK_WIDGET(g_object_get_data(G_OBJECT(view->content),"reply-entry"));
      if(entry&&!draft.empty())gtk_editable_set_text(GTK_EDITABLE(entry),draft.c_str());
      if(entry&&focused)gtk_widget_grab_focus(entry);
    }
    g_object_set_data_full(G_OBJECT(view->content),"toast-signature",g_strdup(signature.c_str()),g_free);
    int tw=384,th=94;
    measure_toast_size(view,notice,screen,&tw,&th);
    if(tw!=view->target_width||th!=view->target_height)morph(view,tw,th,MORPH_RETARGET);
  } else if(view->expanded&&view->media) {
    GtkWidget *switch_btn=GTK_WIDGET(g_object_get_data(G_OBJECT(view->content),"media-switch-btn"));
    if(switch_btn) {
      if(active)gtk_widget_add_css_class(switch_btn,"has-notifications");
      else gtk_widget_remove_css_class(switch_btn,"has-notifications");
    }
    double target_w=std::min(404,screen.width-28),target_h=std::min(214,screen.height-86);
    if(target_w!=view->target_width||target_h!=view->target_height)morph(view,target_w,target_h,MORPH_RETARGET);
  }
  bar_space_update(view);
  input_capsules(view->left_panel);input_capsules(view->right_panel);
}
void bar_render(Bar *bar) {
  if(bar->stopping)return;
  if(bar->bus&&!bar->frontend_subscription) {
    bar->frontend_subscription=g_dbus_connection_signal_subscribe(bar->bus,"org.freedesktop.DBus","org.freedesktop.DBus","NameOwnerChanged","/org/freedesktop/DBus","com.anto426.Shell.Frontend",G_DBUS_SIGNAL_FLAGS_NONE,
      +[](GDBusConnection *,const gchar *,const gchar *,const gchar *,const gchar *,GVariant *parameters,gpointer data) {
        const char *name,*old_owner,*new_owner;g_variant_get(parameters,"(&s&s&s)",&name,&old_owner,&new_owner);
        if(!new_owner||!*new_owner)return;
        Bar *owner=static_cast<Bar*>(data);if(owner->stopping)return;
        for(auto &view:owner->views)bar_island_close(view.get());
      },bar,nullptr);
  }
  for(auto &view:bar->views)bar_view_render(view.get());
}
void bar_island_open(BarView *view,bool center,Notice *notice) {
  if(!center&&!notice)return;
  if(view->expanded&&center&&view->center) {bar_view_render(view);return;}
  if(view->expanded&&!center&&!view->center&&!view->media&&view->shown==notice->id) {
    // Progress/replacement updates keep the current editor and motion alive.
    // A fresh card must not restart the expansion or discard a reply draft.
    bar_view_render(view);
    if(notice->urgency<2)arm_collapse(view);
    return;
  }
  for(auto &other:view->bar->views)if(other.get()!=view&&other->expanded)bar_island_close(other.get());
  bool was_expanded=view->expanded;
  bool was_media=view->media;
  cancel_collapse(view);view->expanded=true;view->center=center;view->media=false;view->shown=notice?notice->id:0;
  g_object_set_data(G_OBJECT(view->island),"was-active",GINT_TO_POINTER(FALSE));
  g_object_set_data(G_OBJECT(view->content),"toast-signature",nullptr);
  gtk_widget_add_css_class(view->pane,"expanded");
  gtk_widget_remove_css_class(view->pane,"media-expanded");
  if(center) {
    gtk_widget_remove_css_class(view->pane,"toast-expanded");
    gtk_widget_remove_css_class(view->pane,"critical-toast");
  } else {
    gtk_widget_add_css_class(view->pane,"toast-expanded");
    if(notice&&notice->urgency==2)gtk_widget_add_css_class(view->pane,"critical-toast");
    else gtk_widget_remove_css_class(view->pane,"critical-toast");
  }
  gtk_widget_set_visible(view->content_motion,TRUE);
  if(center)populate_center(view,was_expanded,was_media?1:0);
  else populate_toast(view,notice,was_expanded,0);
  gtk_layer_set_keyboard_mode(view->island,center||(notice&&notice->reply)?GTK_LAYER_SHELL_KEYBOARD_MODE_ON_DEMAND:GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
  GdkRectangle screen;gdk_monitor_get_geometry(view->monitor,&screen);
  int width=center?std::min(396,screen.width-28):384;
  int height=center?center_target_height(view,screen):94;
  if(!center&&notice)measure_toast_size(view,notice,screen,&width,&height);
  double vx=was_expanded?0.0:(center?75.0:115.0);
  double vy=was_expanded?0.0:(center?45.0:65.0);
  morph(view,width,height,was_expanded?MORPH_RETARGET:MORPH_EXPAND,vx,vy);
  trigger_shimmer(view);
  bar_view_render(view);bar_media_visibility(view->bar);
  if(!center&&notice->urgency<2)arm_collapse(view);
}
void bar_island_media(BarView *view) {
  if(!view->bar->media_store)return;
  if(view->expanded&&view->media){bar_view_render(view);return;}
  for(auto &other:view->bar->views)if(other.get()!=view&&other->expanded)bar_island_close(other.get());
  bool was_expanded=view->expanded;
  bool was_center=view->center;
  cancel_collapse(view);view->expanded=true;view->center=false;view->media=true;view->shown=0;
  g_object_set_data(G_OBJECT(view->island),"was-active",GINT_TO_POINTER(FALSE));
  g_object_set_data(G_OBJECT(view->content),"toast-signature",nullptr);
  gtk_widget_add_css_class(view->pane,"expanded");
  gtk_widget_add_css_class(view->pane,"media-expanded");
  gtk_widget_remove_css_class(view->pane,"toast-expanded");
  gtk_widget_remove_css_class(view->pane,"critical-toast");
  gtk_widget_set_visible(view->content_motion,TRUE);
  populate_media(view,was_expanded,was_center?-1:0);
  gtk_layer_set_keyboard_mode(view->island,GTK_LAYER_SHELL_KEYBOARD_MODE_ON_DEMAND);
  GdkRectangle screen;gdk_monitor_get_geometry(view->monitor,&screen);
  double vx=was_expanded?0.0:80.0;
  double vy=was_expanded?0.0:45.0;
  morph(view,std::min(404,screen.width-28),std::min(214,screen.height-86),was_expanded?MORPH_RETARGET:MORPH_EXPAND,vx,vy);
  trigger_shimmer(view);
  bar_view_render(view);bar_media_visibility(view->bar);
}
void bar_island_close(BarView *view) {
  if(!view->expanded)return;
  cancel_collapse(view);view->expanded=false;view->center=false;view->media=false;view->shown=0;view->dnd_button=nullptr;
  g_object_set_data(G_OBJECT(view->island),"was-active",GINT_TO_POINTER(FALSE));
  gtk_layer_set_keyboard_mode(view->island,GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
  gtk_widget_remove_css_class(view->pane,"expanded");
  gtk_widget_remove_css_class(view->pane,"media-expanded");
  gtk_widget_remove_css_class(view->pane,"toast-expanded");
  gtk_widget_remove_css_class(view->pane,"critical-toast");
  morph(view,compact_target_width(view),compact_target_height(view),MORPH_COLLAPSE);
  bar_view_render(view);bar_media_visibility(view->bar);
  ensure_wave_tick(view);
}
void bar_show_notification(Bar *bar,Notice *notice) {
  if(bar->dnd||bar->views.empty())return;
  BarView *target=bar->views.front().get();
  if(bar->monitor_state&&json_object_is_type(bar->monitor_state,json_type_array))for(size_t i=0;i<json_object_array_length(bar->monitor_state);++i) {
    json_object *monitor=json_object_array_get_idx(bar->monitor_state,i);if(!json_int(monitor,"focused"))continue;
    for(auto &view:bar->views)if(view->output==json_string(monitor,"name"))target=view.get();
  }
  if(target->fullscreen_hidden&&notice->urgency<2){bar_view_render(target);return;}
  if(target->expanded&&target->center)bar_view_render(target);else bar_island_open(target,false,notice);
}
