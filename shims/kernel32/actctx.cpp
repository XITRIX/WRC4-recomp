// Activation contexts for the port's existing default bindings. Microsoft
// explicitly permits ActivateActCtx(NULL): it pushes the original defaults over
// earlier frames. Cookies are guest-sized, per-activation and thread-owned.
// Non-default SxS assembly/COM/window-class binding is unavailable and creation
// fails explicitly rather than claiming that a manifest's redirects were applied.
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <fstream>
#include <new>
#include <string>
#include <vector>
#include "../shim.h"
#include "../vfs.h"
using namespace shim;
namespace {
struct Frame {uint32_t cookie,handle;};
thread_local std::vector<Frame> t_frames;
std::atomic<uint64_t> g_cookie{1};
constexpr uint32_t kEarlyDeactivation=0xC015000F,kInvalidDeactivation=0xC0150010;
bool span(uint32_t pointer,uint64_t bytes) {
    if(!pointer || uint64_t(pointer)+bytes>(uint64_t(1)<<32))return false;
    for(uint64_t at=pointer,end=uint64_t(pointer)+bytes;at<end;) {
        const auto region=rt::vm_query(uint32_t(at));const uint64_t next=uint64_t(region.base)+region.size;
        if(region.free || !region.committed || next<=at)return false;at=std::min(next,end);
    }
    return true;
}
bool read_text(uint32_t pointer,bool wide,std::string& value) {
    if(!pointer)return false;
    for(uint32_t i=0;i<32768;++i) {
        const uint64_t at=uint64_t(pointer)+uint64_t(i)*(wide?2:1);
        if(at>UINT32_MAX || !span(uint32_t(at),wide?2:1))return false;
        const uint16_t ch=wide?rd16(uint32_t(at)):rd8(uint32_t(at));
        if(!ch) {
            if(wide)value=from_utf16(pointer,int(i));
            return true;
        }
        if(!wide) { // The existing guest ACP is Latin-1-compatible.
            if(ch<0x80)value+=char(ch);else{value+=char(0xC0|(ch>>6));value+=char(0x80|(ch&63));}
        }
    }
    return false;
}
uint32_t invalid_deactivation(X86* cpu,uint32_t code,uint32_t error) {
    set_last_error(error);
    // raise_exception's context builder models four RaiseException arguments.
    // Adjust its synthetic return frame so a handler sees the correct caller
    // stack for DeactivateActCtx's two arguments, then restore on continuation.
    const uint32_t original=cpu->esp;
    if(original<8 || !span(original-8,4))return 0;
    cpu->esp=original-8;wr32(cpu->esp,rd32(original));
    rt::raise_exception(cpu,code,0,0,0);
    cpu->esp=original;return 0;
}
uint32_t create_context(uint32_t structure,bool wide) {
    auto fail=[](uint32_t error){set_last_error(error);return kInvalidHandle;};
    if(!span(structure,32) || rd32(structure)!=32)return fail(ERROR_INVALID_PARAMETER);
    const uint32_t flags=rd32(structure+4);
    if(flags&~0xBFu)return fail(ERROR_INVALID_PARAMETER);
    std::string value;
    for(const auto field:{std::pair<uint32_t,uint32_t>{4,16},{32,24}})
        if((flags&field.first) && !read_text(rd32(structure+field.second),wide,value))return fail(ERROR_INVALID_PARAMETER);
    if(flags&8) {
        const uint32_t resource=rd32(structure+20);
        if(!resource || (resource>=0x10000 && !read_text(resource,wide,value)))return fail(ERROR_INVALID_PARAMETER);
    }
    if(flags&0x80) {
        const uint32_t module=rd32(structure+28);bool found=false;
        for(uint32_t i=0;i<recomp_module_count;++i)if(recomp_modules[i].image->image_base==module){found=true;break;}
        if(!found)return fail(ERROR_INVALID_HANDLE);
    } else {
        value.clear();if(!read_text(rd32(structure+8),wide,value) || value.empty())return fail(ERROR_INVALID_PARAMETER);
        errno=0;std::ifstream source(vfs::host_path(value),std::ios::binary);
        if(!source)return fail(errno==EACCES?ERROR_ACCESS_DENIED:ERROR_FILE_NOT_FOUND);
    }
    return fail(ERROR_NOT_SUPPORTED);
}
}
STDCALL(kernel32, ActivateActCtx, 2) {
    if(!span(a[1],4)){set_last_error(ERROR_INVALID_PARAMETER);return 0;}
    wr32(a[1],0);
    if(a[0]){set_last_error(ERROR_INVALID_HANDLE);return 0;}
    if(t_frames.size()>=4096){set_last_error(ERROR_NOT_ENOUGH_MEMORY);return 0;}
    const uint64_t cookie=g_cookie.fetch_add(1);
    if(cookie>UINT32_MAX){set_last_error(ERROR_NOT_ENOUGH_MEMORY);return 0;}
    try {t_frames.push_back({uint32_t(cookie),0});}catch(const std::bad_alloc&){set_last_error(ERROR_NOT_ENOUGH_MEMORY);return 0;}
    wr32(a[1],uint32_t(cookie));return 1;
}
STDCALL(kernel32, DeactivateActCtx, 2) {
    if(a[0]&~1u){set_last_error(ERROR_INVALID_PARAMETER);return 0;}
    const auto found=std::find_if(t_frames.begin(),t_frames.end(),[&](const Frame& frame){return frame.cookie==a[1];});
    if(found==t_frames.end())return invalid_deactivation(c,kInvalidDeactivation,14085);
    const bool top=found+1==t_frames.end();
    if(!a[0] && !top)return invalid_deactivation(c,kEarlyDeactivation,14084);
    if(a[0] && top){set_last_error(ERROR_INVALID_PARAMETER);return 0;}
    t_frames.erase(found,t_frames.end());return 1;
}
STDCALL(kernel32, GetCurrentActCtx, 1) {
    if(!span(a[0],4)){set_last_error(ERROR_INVALID_PARAMETER);return 0;}
    wr32(a[0],t_frames.empty()?0:t_frames.back().handle);return 1;
}
STDCALL(kernel32, CreateActCtxA, 1) {return create_context(a[0],false);}
STDCALL(kernel32, CreateActCtxW, 1) {return create_context(a[0],true);}
STDCALL(kernel32, AddRefActCtx, 1) {if(a[0])set_last_error(ERROR_INVALID_HANDLE);return 0;}
STDCALL(kernel32, ReleaseActCtx, 1) {if(a[0])set_last_error(ERROR_INVALID_HANDLE);return 0;}
