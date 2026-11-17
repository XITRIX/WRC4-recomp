#include "../../platform/sdl/display_modes.h"
#include <cassert>
#include <cstdio>
using platform::DisplayMode;
void check(const std::vector<DisplayMode>& modes,DisplayMode native) {
 unsigned desktops=0;
 for(size_t i=0;i<modes.size();++i){
  const auto& mode=modes[i];if(mode.scale==1){++desktops;assert(mode.width==native.width&&mode.height==native.height&&mode.refresh==native.refresh);}
  if(i){const auto& previous=modes[i-1];assert(std::tie(previous.width,previous.height,previous.refresh)<std::tie(mode.width,mode.height,mode.refresh));}
 }
 assert(desktops==1);
 for(const auto& size:std::vector<std::pair<unsigned,unsigned>>{{1280,720},{1920,1080},{2560,1440}})
  assert(std::any_of(modes.begin(),modes.end(),[&](const auto& mode){return mode.width==size.first&&mode.height==size.second&&mode.refresh==60;}));
}
int main(){
 auto modes=platform::make_display_modes({3456,2234,120,1},{{1920,1080,60,9},{1920,1080,120,9},{1920,1080,120,9},{0,0,60,1},{16384,16384,60,1}});
 check(modes,{3456,2234,120,1});
 assert(std::none_of(modes.begin(),modes.end(),[](const auto& mode){return mode.width==16384||!mode.width;}));
 check(platform::make_display_modes({1920,1080,60,1},{{1920,1080,60,0}}),{1920,1080,60,1});
 check(platform::make_display_modes({1280,720,60,1},{}),{1280,720,60,1});
 check(platform::make_display_modes({0,0,0,0},{}),{1920,1080,60,1});
 std::puts("Display modes passed: absolute 720p/1080p/1440p, host modes, one native mode, refresh variants, deduplication and bounds");
}
