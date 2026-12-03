#include "space.hpp"
#include <cassert>
#include <iostream>
using namespace anto::bar;
int main() {
  std::vector<SpaceOption> options={{0,false,46,800},{1,false,46,800},{2,false,180,100},
    {3,true,40,400},{4,true,40,650},{5,true,36,300},{6,true,36,500},{7,true,120,50},{8,true,140,150}};
  constexpr auto all=~std::uint64_t{0};
  for(int viewport:{800,1024,1280,1600,2560}) {
    double requested=std::min(620.0,island_limit(viewport,100,150));
    auto opened=resolve_space(viewport,284,requested,100,150,options,all);
    assert(opened.left<=opened.budget&&opened.right<=opened.budget);
    assert(14+opened.left+12<=viewport/2.0-std::max(284.0,requested)/2.0);
    assert(viewport-14-opened.right-12>=viewport/2.0+std::max(284.0,requested)/2.0);
    auto closing=resolve_space(viewport,requested,132,100,150,options,opened.visible);
    assert(closing.budget==opened.budget); // Do not reclaim space through a still-expanded island.
    auto closed=resolve_space(viewport,132,132,100,150,options,opened.visible);
    assert(closed.budget>opened.budget);
    assert(closed.left<=closed.budget&&closed.right<=closed.budget);
    auto settled=resolve_space(viewport,132,132,100,150,options,closed.visible);
    assert(settled.visible==closed.visible); // Stable after restoring; no repeated hide/show.
    std::cout<<viewport<<": reserve "<<requested<<", per-side "<<opened.budget<<", restored "<<closed.budget<<'\n';
  }
  std::vector<SpaceOption> single={{0,true,40,1}};
  auto hide=resolve_space(800,450,450,100,150,single,all);
  assert(hide.visible==0);
  auto threshold=resolve_space(800,368,368,100,150,single,0); // budget190, exactly 150+40
  assert(threshold.visible==0); // 12px hysteresis avoids a border oscillation.
  auto restored=resolve_space(800,344,344,100,150,single,0); // budget202
  assert(restored.visible==1);
  single[0].eligible=false;
  assert(resolve_space(1600,132,132,100,150,single,all).visible==0);
  std::cout<<"PASS target reservation, collision bounds, close restoration, hysteresis and eligibility\n";
}
