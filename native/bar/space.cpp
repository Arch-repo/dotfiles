#include "bar.hpp"
#include "space.hpp"
#include <memory>

namespace {
constexpr const char *state_key="anto-bar-space-state";
constexpr const char *slot_key="anto-bar-space-slot";
struct SpaceSlot {
  GWeakRef child{}, revealer{};
  unsigned bit{};
  int priority{};
  bool right{}, target{true};
  gulong notify{};
  SpaceSlot(GtkWidget *widget,GtkWidget *wrapper,unsigned index,int importance,bool side)
    :bit(index),priority(importance),right(side) {g_weak_ref_init(&child,widget);g_weak_ref_init(&revealer,wrapper);}
  ~SpaceSlot() {
    auto *wrapper=static_cast<GtkWidget*>(g_weak_ref_get(&revealer));
    if(wrapper){if(notify)g_signal_handler_disconnect(wrapper,notify);g_object_set_data(G_OBJECT(wrapper),slot_key,nullptr);g_object_unref(wrapper);}
    auto *widget=static_cast<GtkWidget*>(g_weak_ref_get(&child));
    if(widget){g_object_set_data(G_OBJECT(widget),slot_key,nullptr);g_object_unref(widget);}
    g_weak_ref_clear(&child);g_weak_ref_clear(&revealer);
  }
};
struct SpaceState {
  BarView *view{};
  GtkWidget *left_fixed{},*right_fixed{},*left_bounds{},*right_bounds{};
  std::vector<std::unique_ptr<SpaceSlot>> slots;
  std::uint64_t visible{~std::uint64_t{0}};
  guint tick{};
  gint64 until{};
  int budget{100000};
  bool updating{};
  ~SpaceState(){if(tick)gtk_widget_remove_tick_callback(left_bounds,tick);slots.clear();}
};
static SpaceState *get(BarView *view) {
  return view&&view->pane?static_cast<SpaceState*>(g_object_get_data(G_OBJECT(view->pane),state_key)):nullptr;
}
static int natural(GtkWidget *widget) {
  int minimum=0,width=0;
  if(widget&&gtk_widget_get_visible(widget))gtk_widget_measure(widget,GTK_ORIENTATION_HORIZONTAL,-1,&minimum,&width,nullptr,nullptr);
  return std::max(minimum,width);
}
static int required(GtkWidget *widget) {
  if(!gtk_widget_get_visible(widget)||g_object_get_data(G_OBJECT(widget),slot_key))return 0;
  std::vector<GtkWidget*> children;
  for(GtkWidget *child=gtk_widget_get_first_child(widget);child;child=gtk_widget_get_next_sibling(child))
    if(gtk_widget_get_visible(child))children.push_back(child);
  if(children.empty())return natural(widget);
  bool horizontal=GTK_IS_BOX(widget)&&gtk_orientable_get_orientation(GTK_ORIENTABLE(widget))==GTK_ORIENTATION_HORIZONTAL;
  int spacing=GTK_IS_BOX(widget)?gtk_box_get_spacing(GTK_BOX(widget)):0;
  int full=0,base=0,kept=0;
  for(auto *child:children) {
    int all=natural(child),need=required(child);
    if(horizontal){full+=all;base+=need;}else{full=std::max(full,all);base=std::max(base,need);}
    if(need>0)++kept;
  }
  if(horizontal){full+=spacing*std::max(0,static_cast<int>(children.size())-1);base+=spacing*std::max(0,kept-1);}
  return std::max(0,natural(widget)-full)+base;
}
static GtkWidget *data(GtkWidget *root,const char *key) {return GTK_WIDGET(g_object_get_data(G_OBJECT(root),key));}
static GtkWidget *role(GtkWidget *root,const char *css) {
  for(GtkWidget *child=gtk_widget_get_first_child(root);child;child=gtk_widget_get_next_sibling(child)) {
    if(gtk_widget_has_css_class(child,css))return child;
    if(GTK_IS_REVEALER(child)) {
      GtkWidget *nested=gtk_revealer_get_child(GTK_REVEALER(child));
      if(nested&&gtk_widget_has_css_class(nested,css))return nested;
    }
  }
  return nullptr;
}
static void add_slot(SpaceState *state,GtkWidget *child,int priority,bool right) {
  if(!child||g_object_get_data(G_OBJECT(child),slot_key))return;
  GtkWidget *parent=gtk_widget_get_parent(child);
  if(!GTK_IS_BOX(parent))return;
  unsigned index=0;
  for(;;++index)if(std::none_of(state->slots.begin(),state->slots.end(),[index](const auto &slot){return slot->bit==index;}))break;
  if(index>=64)return;
  GtkWidget *before=gtk_widget_get_prev_sibling(child);
  g_object_ref(child);gtk_box_remove(GTK_BOX(parent),child);
  GtkWidget *wrapper=gtk_revealer_new();
  gtk_revealer_set_transition_type(GTK_REVEALER(wrapper),right?GTK_REVEALER_TRANSITION_TYPE_SLIDE_LEFT:GTK_REVEALER_TRANSITION_TYPE_SLIDE_RIGHT);
  gtk_revealer_set_transition_duration(GTK_REVEALER(wrapper),220);
  gtk_revealer_set_child(GTK_REVEALER(wrapper),child);g_object_unref(child);
  gtk_revealer_set_reveal_child(GTK_REVEALER(wrapper),TRUE);
  gtk_box_insert_child_after(GTK_BOX(parent),wrapper,before);
  auto owner=std::make_unique<SpaceSlot>(child,wrapper,index,priority,right);
  SpaceSlot *slot=owner.get();g_object_set_data(G_OBJECT(wrapper),slot_key,slot);g_object_set_data(G_OBJECT(child),slot_key,slot);
  // The wrapper is what the resolver removes; the raw child remains eligible
  // when a model refresh changes its label or the monitor's responsive policy.
  slot->notify=g_signal_connect(wrapper,"notify::child-revealed",G_CALLBACK(+[](GtkRevealer *revealer,GParamSpec *,gpointer pointer){
    auto *item=static_cast<SpaceSlot*>(pointer);
    if(!item->target&&!gtk_revealer_get_child_revealed(revealer))gtk_widget_set_visible(GTK_WIDGET(revealer),FALSE);
  }),slot);
  state->slots.push_back(std::move(owner));
}
static void prune_slots(SpaceState *state) {
  state->slots.erase(std::remove_if(state->slots.begin(),state->slots.end(),[](const auto &slot){
    auto *child=static_cast<GtkWidget*>(g_weak_ref_get(&slot->child));
    bool dead=!child;if(child)g_object_unref(child);return dead;
  }),state->slots.end());
  // Workspace buttons are rebuilt by the Hyprland model. Register only new
  // non-active buttons; weak references retire the preceding set safely.
  std::vector<GtkWidget*> extras;
  for(GtkWidget *child=gtk_widget_get_first_child(state->view->workspaces);child;child=gtk_widget_get_next_sibling(child))
    if(GTK_IS_BUTTON(child)&&!gtk_widget_has_css_class(child,"active"))extras.push_back(child);
  for(auto *child:extras)add_slot(state,child,800,false);
}
static void input_region(GtkWidget *root,GtkWindow *window) {
  GdkSurface *surface=gtk_native_get_surface(GTK_NATIVE(window));if(!surface)return;
  cairo_region_t *region=cairo_region_create();
  for(GtkWidget *child=gtk_widget_get_first_child(root);child;child=gtk_widget_get_next_sibling(child)) {
    graphene_rect_t rect;
    if(!gtk_widget_get_visible(child)||!gtk_widget_compute_bounds(child,GTK_WIDGET(window),&rect))continue;
    cairo_rectangle_int_t bounds{static_cast<int>(std::floor(rect.origin.x)),static_cast<int>(std::floor(rect.origin.y)),static_cast<int>(std::ceil(rect.size.width)),static_cast<int>(std::ceil(rect.size.height))};
    if(bounds.width>0&&bounds.height>0)cairo_region_union_rectangle(region,&bounds);
  }
  cairo_rectangle_int_t viewport{0,0,gdk_surface_get_width(surface),gdk_surface_get_height(surface)};
  cairo_region_intersect_rectangle(region,&viewport);gdk_surface_set_input_region(surface,region);cairo_region_destroy(region);
}
static void size_sides(SpaceState *state) {
  auto *view=state->view;
  int left=std::max(1,std::min(state->budget,natural(view->left_panel)));
  int right=std::max(1,std::min(state->budget,natural(view->right_panel)));
  anto_size_bin_set_size(state->left_bounds,left,46);anto_size_bin_set_size(state->right_bounds,right,46);
  gtk_fixed_move(GTK_FIXED(state->left_fixed),view->left_panel,0,0);
  gtk_fixed_move(GTK_FIXED(state->right_fixed),view->right_panel,std::min(0,right-natural(view->right_panel)),0);
  gtk_window_set_default_size(view->left,left,46);gtk_window_set_default_size(view->right,right,46);
  input_region(view->left_panel,view->left);input_region(view->right_panel,view->right);
}
static void animate_sides(SpaceState *state) {
  state->until=g_get_monotonic_time()+300000;
  if(state->tick||!gtk_widget_get_mapped(state->left_bounds))return;
  state->tick=gtk_widget_add_tick_callback(state->left_bounds,+[](GtkWidget *,GdkFrameClock *clock,gpointer pointer)->gboolean{
    auto *current=static_cast<SpaceState*>(pointer);size_sides(current);
    if(gdk_frame_clock_get_frame_time(clock)<current->until)return G_SOURCE_CONTINUE;
    current->tick=0;return G_SOURCE_REMOVE;
  },state,nullptr);
}
}
void bar_space_attach(BarView *view) {
  if(get(view))return;
  auto state=std::make_unique<SpaceState>();state->view=view;
  auto wrap=[](GtkWindow *window,GtkWidget *root,GtkWidget **fixed,GtkWidget **bounds){
    g_object_ref(root);gtk_window_set_child(window,nullptr);
    *fixed=gtk_fixed_new();gtk_widget_set_overflow(*fixed,GTK_OVERFLOW_HIDDEN);
    gtk_fixed_put(GTK_FIXED(*fixed),root,0,0);g_object_unref(root);
    *bounds=anto_size_bin_new(*fixed,std::max(1,natural(root)),46);gtk_window_set_child(window,*bounds);
  };
  wrap(view->left,view->left_panel,&state->left_fixed,&state->left_bounds);
  wrap(view->right,view->right_panel,&state->right_fixed,&state->right_bounds);
  add_slot(state.get(),data(view->left_panel,"window-card"),100,false);
  add_slot(state.get(),data(view->right_panel,"calendar-card"),50,true);
  add_slot(state.get(),role(view->right_panel,"bar-quick"),150,true);
  add_slot(state.get(),data(view->right_panel,"bluetooth-button"),400,true);
  add_slot(state.get(),gtk_widget_get_parent(view->network_icon),650,true);
  add_slot(state.get(),view->volume,300,true);
  add_slot(state.get(),view->battery,500,true);
  g_object_set_data_full(G_OBJECT(view->pane),state_key,state.release(),+[](gpointer pointer){delete static_cast<SpaceState*>(pointer);});
}
double bar_space_limit(BarView *view) {
  auto *state=get(view);
  GdkRectangle screen;gdk_monitor_get_geometry(view->monitor,&screen);
  if(!state)return std::max(1,screen.width-28);
  prune_slots(state);
  int left=required(view->left_panel)+8,right=required(view->right_panel)+8;
  return anto::bar::island_limit(screen.width,left,right);
}
double bar_space_claim(BarView *view,double requested) {
  bar_space_attach(view);auto *state=get(view);prune_slots(state);
  GdkRectangle screen;gdk_monitor_get_geometry(view->monitor,&screen);
  int left=required(view->left_panel)+8,right=required(view->right_panel)+8;
  if(view->expanded) {
    int minimum=0;
    gtk_widget_measure(view->content,GTK_ORIENTATION_HORIZONTAL,-1,&minimum,nullptr,nullptr,nullptr);
    requested=std::max(requested,static_cast<double>(minimum));
  }
  return std::clamp(requested,1.0,anto::bar::island_limit(screen.width,left,right));
}
void bar_space_update(BarView *view) {
  auto *state=get(view);if(!state||state->updating)return;
  state->updating=true;prune_slots(state);
  GdkRectangle screen;gdk_monitor_get_geometry(view->monitor,&screen);
  std::vector<anto::bar::SpaceOption> options;
  for(const auto &slot:state->slots) {
    auto *child=static_cast<GtkWidget*>(g_weak_ref_get(&slot->child));
    auto *wrapper=static_cast<GtkWidget*>(g_weak_ref_get(&slot->revealer));
    if(child&&wrapper) {
      GtkWidget *parent=gtk_widget_get_parent(wrapper);
      int spacing=GTK_IS_BOX(parent)?gtk_box_get_spacing(GTK_BOX(parent)):0;
      options.push_back({slot->bit,slot->right,natural(child)+spacing,slot->priority,gtk_widget_get_visible(child)!=FALSE});
    }
    if(child)g_object_unref(child);
    if(wrapper)g_object_unref(wrapper);
  }
  auto plan=anto::bar::resolve_space(screen.width,view->width,view->target_width,
    required(view->left_panel)+8,required(view->right_panel)+8,options,state->visible);
  state->budget=plan.budget;bool changed=plan.visible!=state->visible;state->visible=plan.visible;
  for(auto &slot:state->slots) {
    bool shown=(plan.visible&(std::uint64_t{1}<<slot->bit))!=0;
    if(shown==slot->target)continue;
    slot->target=shown;auto *wrapper=static_cast<GtkWidget*>(g_weak_ref_get(&slot->revealer));
    if(wrapper) {
      gtk_revealer_set_transition_duration(GTK_REVEALER(wrapper),anto_motion_enabled(wrapper)?220:0);
      if(shown)gtk_widget_set_visible(wrapper,TRUE);
      gtk_revealer_set_reveal_child(GTK_REVEALER(wrapper),shown);
      if(!shown&&!gtk_revealer_get_child_revealed(GTK_REVEALER(wrapper)))gtk_widget_set_visible(wrapper,FALSE);
      g_object_unref(wrapper);
    }
  }
  size_sides(state);if(changed)animate_sides(state);state->updating=false;
}
void bar_space_stop(BarView *view) {
  if(view&&view->pane)g_object_set_data(G_OBJECT(view->pane),state_key,nullptr);
}
