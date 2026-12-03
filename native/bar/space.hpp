#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace anto::bar {
struct SpaceOption {
  unsigned bit;
  bool right;
  int width, priority;
  bool eligible{true};
};
struct SpacePlan {
  int budget{}, left{}, right{};
  std::uint64_t visible{};
};
inline int side_budget(int monitor_width,double current,double target) {
  return std::max(0,static_cast<int>(std::floor((monitor_width-std::max(current,target))/2.0))-26);
}
inline double island_limit(int monitor_width,int left_required,int right_required) {
  return std::max(1,std::min(monitor_width-28,monitor_width-2*(26+std::max(left_required,right_required))));
}
inline SpacePlan resolve_space(int monitor_width,double current,double target,
                               int left_required,int right_required,
                               std::vector<SpaceOption> options,std::uint64_t previous) {
  SpacePlan plan{side_budget(monitor_width,current,target),left_required,right_required,0};
  std::stable_sort(options.begin(),options.end(),[](const auto &a,const auto &b){return a.priority>b.priority;});
  for(const auto &option:options) {
    if(!option.eligible||option.bit>=64)continue;
    std::uint64_t flag=std::uint64_t{1}<<option.bit;
    int &used=option.right?plan.right:plan.left;
    int reserve=previous&flag?0:12;
    if(used+option.width+reserve<=plan.budget){used+=option.width;plan.visible|=flag;}
  }
  return plan;
}
}

struct BarView;
void bar_space_attach(BarView *view);
double bar_space_claim(BarView *view,double requested);
double bar_space_limit(BarView *view);
void bar_space_update(BarView *view);
void bar_space_stop(BarView *view);
