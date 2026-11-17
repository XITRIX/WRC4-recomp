#pragma once
#include "../platform.h"
#include <algorithm>
#include <tuple>

namespace platform {
// Absolute render modes are useful even when the desktop is a Retina or
// ultrawide mode: 1080p must not depend on a fraction of the monitor's size.
inline std::vector<DisplayMode> make_display_modes(DisplayMode desktop,std::vector<DisplayMode> host) {
    if(desktop.width<320 || desktop.height<240 || desktop.width>8192 || desktop.height>8192)desktop={1920,1080,60,1};
    if(!desktop.refresh)desktop.refresh=60;
    desktop.scale=1;
    std::vector<DisplayMode> result;
    auto add=[&](DisplayMode mode,bool native=false){
        if(mode.width<320 || mode.height<240 || mode.width>8192 || mode.height>8192 || mode.refresh<24 || mode.refresh>360)return;
        auto found=std::find_if(result.begin(),result.end(),[&](const auto& value){return value.width==mode.width&&value.height==mode.height&&value.refresh==mode.refresh;});
        if(found!=result.end()){if(native)found->scale=1;return;}
        mode.scale=native?1.f:0.f;result.push_back(mode);
    };
    for(const auto& size:std::vector<std::pair<uint32_t,uint32_t>>{{640,480},{800,600},{1024,768},{1280,720},{1280,800},{1600,900},{1920,1080},{1920,1200},{2560,1440},{2560,1600},{3840,2160}})
        add({size.first,size.second,60,0});
    for(const auto& mode:host)add(mode);
    add(desktop,true);
    std::sort(result.begin(),result.end(),[](const auto& a,const auto& b){return std::tie(a.width,a.height,a.refresh)<std::tie(b.width,b.height,b.refresh);});
    return result;
}
}
