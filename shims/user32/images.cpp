// Image handles must represent decoded, owned UI images. The current logical
// desktop has no bitmap/icon decoder or image lifetime store, so these exports
// explicitly fail instead of manufacturing an HICON/HBITMAP/HANDLE.
#include "../shim.h"
using namespace shim;
namespace {
bool span(uint32_t pointer,uint32_t size) {
    if(!pointer || uint64_t(pointer)+size>(uint64_t(1)<<32))return false;
    for(uint64_t at=pointer,end=uint64_t(pointer)+size;at<end;) {
        const auto region=rt::vm_query(uint32_t(at));const uint64_t next=uint64_t(region.base)+region.size;
        if(region.free || !region.committed || next<=at)return false;at=next<end?next:end;
    }
    return true;
}
bool image_name(uint32_t name,bool wide,bool file) {
    if(!name)return false;
    if(name<0x10000)return !file; // MAKEINTRESOURCE, never a native pointer.
    const uint32_t stride=wide?2:1;
    for(uint32_t i=0;i<32768;++i) {
        const uint64_t at=uint64_t(name)+uint64_t(i)*stride;
        if(at>0xFFFFFFFF || !span(uint32_t(at),stride))return false;
        if((wide?rd16(uint32_t(at)):rd8(uint32_t(at)))==0)return i!=0;
    }
    return false;
}
uint32_t load_image(const Args& args,bool wide) {
    constexpr uint32_t load_from_file=0x10;
    constexpr uint32_t known_flags=0xB0F1; // Documented LR_* LoadImage flags.
    if(args[2]>2 || int32_t(args[3])<0 || int32_t(args[4])<0 ||
       (args[5]&~known_flags) || !image_name(args[1],wide,(args[5]&load_from_file)!=0)) {
        set_last_error(ERROR_INVALID_PARAMETER);return 0;
    }
    set_last_error(ERROR_NOT_SUPPORTED);return 0;
}
}
STDCALL(user32, LoadImageA, 6) {return load_image(a,false);}
STDCALL(user32, LoadImageW, 6) {return load_image(a,true);}
