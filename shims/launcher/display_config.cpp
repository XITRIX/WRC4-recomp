// Original LauncherDialogDLL.dll (hash pinned by config/modules.json):
// GetVideoDeviceResolution at 2000DCC0 reads Width/Height (fallback 640/480)
// and GetVideoDeviceRefreshRate at 2000DD30 reads RefreshRate (fallback 60)
// in [Video Configuration]. The file is CSIDL_APPDATA +
// "\\Milestone\\WRC4\\Config.ini"; main 004014FA consumes those values before
// creating its actual render device. Seed that private file, not game memory or
// presentation-only dimensions. All writes use the guarded Win32 profile shim.
#include "display_config.h"
#include "../shim.h"
#include <charconv>
#include <cstdlib>
#include <string>
#include <vector>

namespace shim::launcher {
namespace {
bool dimensions(uint32_t width,uint32_t height) {
    return width>=320 && height>=240 && width<=8192 && height<=8192;
}
bool number(const char* begin,const char* end,uint32_t& value) {
    if(begin==end)return false;
    const auto parsed=std::from_chars(begin,end,value);
    return parsed.ec==std::errc{} && parsed.ptr==end;
}
bool override_mode(const std::string& text,uint32_t& width,uint32_t& height,uint32_t& refresh) {
    const auto x=text.find_first_of("xX"),at=text.find('@');
    if(x==std::string::npos || (at!=std::string::npos && at<=x))return false;
    const char* begin=text.data();const auto end=text.size();
    if(!number(begin,begin+x,width) || !number(begin+x+1,begin+(at==std::string::npos?end:at),height))return false;
    refresh=60;
    if(at!=std::string::npos && !number(begin+at+1,begin+end,refresh))return false;
    return dimensions(width,height) && refresh>=24 && refresh<=360;
}
struct GuestStrings {
    std::vector<uint32_t> pointers;
    ~GuestStrings(){for(auto pointer:pointers)rt::heap_free(pointer);}
    uint32_t wide(const std::string& text){
        const auto value=to_utf16(text);const uint32_t pointer=rt::heap_alloc(uint32_t(value.size()*2+2),true);
        if(pointer){std::memcpy(rt::host_ptr(pointer),value.data(),value.size()*2);pointers.push_back(pointer);}
        return pointer;
    }
};
}
void initialize_display_config(X86* cpu) {
    const uint32_t get=resolve_export("kernel32.dll","GetPrivateProfileIntW",0);
    const uint32_t put=resolve_export("kernel32.dll","WritePrivateProfileStringW",0);
    if(!cpu || !get || !put){rt::log("display: profile APIs unavailable; original settings retained");return;}
    const X86 saved=*cpu;
    struct Restore {X86* cpu;const X86& state;~Restore(){*cpu=state;}} restore{cpu,saved};
    GuestStrings strings;
    const uint32_t path=strings.wide("C:\\Users\\Player\\AppData\\Roaming\\Milestone\\WRC4\\Config.ini");
    const uint32_t section=strings.wide("Video Configuration");
    const uint32_t width_key=strings.wide("Width"),height_key=strings.wide("Height"),refresh_key=strings.wide("RefreshRate");
    if(!path || !section || !width_key || !height_key || !refresh_key){rt::log("display: cannot allocate profile arguments");return;}
    auto read=[&](uint32_t key){return rt::invoke(cpu,get,{section,key,0,path},true);};
    const uint32_t old_width=read(width_key),old_height=read(height_key),old_refresh=read(refresh_key);
    uint32_t width=old_width,height=old_height,refresh=old_refresh;
    if(!dimensions(width,height)){width=1920;height=1080;}
    if(refresh<24 || refresh>360)refresh=60;
    if(const char* setting=std::getenv("WRC4_RESOLUTION")){
        uint32_t requested_width=0,requested_height=0,requested_refresh=0;
        if(override_mode(setting,requested_width,requested_height,requested_refresh)){
            width=requested_width;height=requested_height;refresh=requested_refresh;
        }else rt::log("display: invalid WRC4_RESOLUTION; use WIDTHxHEIGHT[@HZ]");
    }
    bool success=true;
    auto write=[&](uint32_t key,uint32_t value,uint32_t previous){
        if(value==previous)return;
        const uint32_t text=strings.wide(std::to_string(value));
        if(!text || !rt::invoke(cpu,put,{section,key,text,path},true))success=false;
    };
    write(width_key,width,old_width);write(height_key,height,old_height);write(refresh_key,refresh,old_refresh);
    rt::log("display: private Config.ini %ux%u at %u Hz%s",width,height,refresh,success?"":" (write failed; original getter decides fallback)");
}
}
