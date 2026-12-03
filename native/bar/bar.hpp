#pragma once
#include <gtk/gtk.h>
#include <gtk4-layer-shell.h>
#include <gio/gunixsocketaddress.h>
#include <json-c/json.h>
#include <sqlite3.h>
#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <string>
#include <vector>
extern "C" {
#include "glass.h"
#include "primitives.h"
#include "query.h"
#include "size_bin.h"
#include "motion.h"
#include "widgets.h"
}
struct Bar;
struct Notice {
  Bar *bar{};
  guint id{}, timer{};
  gint64 time{};
  std::string sender, app, summary, body, icon;
  std::vector<std::string> actions;
  int urgency{1}, progress{-1};
  bool closed{}, transient{}, resident{}, reply{};
  GdkTexture *texture{};
  ~Notice() { if(timer)g_source_remove(timer); g_clear_object(&texture); }
};
struct Player {
  Bar *bar{};
  std::string name, title, artist, status;
  GDBusProxy *proxy{};
  ~Player() { g_clear_object(&proxy); }
};
struct BarView {
  Bar *bar{};
  GdkMonitor *monitor{};
  std::string output;
  GtkWindow *left{}, *right{}, *island{}, *reserve{};
  GtkWidget *left_panel{}, *right_panel{}, *workspaces{}, *window_title{};
  GtkWidget *volume{}, *volume_icon{}, *battery{}, *battery_icon{}, *network_icon{};
  GtkWidget *bounds{}, *pane{}, *header{}, *header_motion{}, *header_icon{}, *header_art{}, *header_text{}, *header_badge{}, *idle_orb{}, *clock{}, *content{}, *content_motion{}, *media_backdrop{}, *toast_bar{}, *sheen{};
  GtkWidget *notice_count{}, *dnd_button{};
  GdkTexture *art_texture{};
  bool expanded{}, center{}, hovered{}, media{}, fullscreen_hidden{};
  guint animation{}, collapse{}, fx_tick{};
  double width{132}, height{40}, target_width{132}, target_height{40};
  double expanded_width{384}, expanded_height{94};
  AntoSpring width_motion{}, height_motion{}, opacity_motion{};
  gint64 animation_time{}, fx_time{}, collapse_start_us{}, last_scroll_us{}, shimmer_start_us{};
  guint collapse_duration_ms{};
  double collapse_remaining{1.0};
  double shimmer_progress{1.0};
  double orb_phase{};
  double wave_bars[6]{.18,.26,.34,.28,.22,.16};
  double wave_phase{};
  double art_r{0.98}, art_g{0.86}, art_b{0.68};
  double target_art_r{0.98}, target_art_g{0.86}, target_art_b{0.68};
  bool has_art_accent{};
  int morph_kind{0};
  std::string compact_mode_key;
  bool motion_initialized{};
  guint shown{};
  ~BarView();
};
struct Bar {
  GtkApplication *application{};
  WidgetStore *media_store{};
  GDBusConnection *bus{}, *system{};
  GCancellable *cancel{};
  sqlite3 *database{};
  GDBusNodeInfo *notification_info{}, *control_info{};
  guint notification_owner{}, control_owner{}, notification_registration{}, control_registration{}, clock_tick{}, refresh_tick{}, snooze_timer{};
  guint mpris_subscription{};
  guint frontend_subscription{};
  GDBusProxy *network{}, *battery{};
  GSocketConnection *hypr_connection{};
  GDataInputStream *hypr_stream{}, *audio_stream{};
  GSubprocess *audio_process{};
  AntoQuery *monitors_query{}, *workspaces_query{}, *window_query{}, *volume_query{};
  guint hypr_retry{}, audio_retry{}, model_refresh{};
  guint hypr_retry_seconds{1}, audio_retry_seconds{1};
  GListModel *monitors{};
  std::vector<std::unique_ptr<BarView>> views;
  std::vector<std::unique_ptr<Notice>> notices;
  std::map<std::string,std::unique_ptr<Player>> players;
  std::string scope, state_path, player, window_name, volume_text{"—"};
  int window_fullscreen{};
  json_object *workspace_state{}, *monitor_state{};
  double volume{}, battery_level{};
  bool muted{}, connected{}, battery_present{}, charging{}, dnd{}, stopping{}, ready{};
  gint64 dnd_until{};
  guint next_id{1};
  ~Bar();
};
void bar_spawn(const char *const argv[]);
void bar_menu(const char *page);
void bar_style(Bar *bar);
void bar_sync_monitors(Bar *bar);
void bar_render(Bar *bar);
void bar_view_render(BarView *view);
void bar_island_open(BarView *view, bool center, Notice *notice=nullptr);
void bar_island_close(BarView *view);
void bar_island_media(BarView *view);
void bar_media_visible(Bar *bar, bool visible);
void bar_media_visibility(Bar *bar);
void bar_show_notification(Bar *bar, Notice *notice);
void bar_notifications_start(Bar *bar);
void bar_notice_close(Bar *bar, guint id, guint reason);
void bar_notice_action(Bar *bar, guint id, const char *action, const char *reply=nullptr);
Notice *bar_notice_find(Bar *bar, guint id);
void bar_dnd_set(Bar *bar, bool enabled, guint minutes=0);
void bar_archive_clear(Bar *bar);
void bar_emit_state(Bar *bar);
void bar_model_start(Bar *bar);
void bar_model_refresh(Bar *bar);
void bar_player_action(Bar *bar, const char *action);
void bar_workspace(Bar *bar, int id);
