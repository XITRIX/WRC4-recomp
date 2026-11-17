// Shell path pointers remain inside the caller's original ANSI/UTF-16 buffer.
#include "../shim.h"
using namespace shim;
namespace {
uint32_t extension(uint32_t path,bool wide) {
    if(!path){set_last_error(ERROR_INVALID_PARAMETER);return 0;}
    uint32_t last=0;const uint32_t stride=wide?2:1;
    for(uint32_t i=0;i<260;++i) {
        const uint64_t at=uint64_t(path)+i*stride;
        if(at+stride>(uint64_t(1)<<32)){set_last_error(ERROR_INVALID_PARAMETER);return 0;}
        const auto region=rt::vm_query(uint32_t(at));
        if(region.free || !region.committed || at+stride>uint64_t(region.base)+region.size){set_last_error(ERROR_INVALID_PARAMETER);return 0;}
        const uint16_t ch=wide?rd16(uint32_t(at)):rd8(uint32_t(at));
        if(!ch)return last?last:uint32_t(at);
        if(ch=='\\' || ch==' ')last=0;
        else if(ch=='.')last=uint32_t(at);
    }
    set_last_error(ERROR_INVALID_PARAMETER);return 0;
}
uint32_t file_name(uint32_t path,bool wide) {
    if(!path){set_last_error(ERROR_INVALID_PARAMETER);return 0;}
    const uint32_t stride=wide?2:1;uint32_t result=path;bool separator=false;
    for(uint32_t i=0;i<260;++i) {
        const uint64_t at=uint64_t(path)+i*stride;
        if(at+stride>(uint64_t(1)<<32)){set_last_error(ERROR_INVALID_PARAMETER);return 0;}
        const auto region=rt::vm_query(uint32_t(at));
        if(region.free || !region.committed || at+stride>uint64_t(region.base)+region.size){set_last_error(ERROR_INVALID_PARAMETER);return 0;}
        const uint16_t ch=wide?rd16(uint32_t(at)):rd8(uint32_t(at));
        if(!ch)return result;
        // A trailing separator is not an empty filename. Repeated directory
        // separators are skipped; drive/stream colons also delimit components.
        if(separator && ch!='\\' && ch!='/')result=uint32_t(at);
        separator=ch=='\\' || ch=='/' || ch==':';
    }
    set_last_error(ERROR_INVALID_PARAMETER);return 0;
}
}
STDCALL(shlwapi,PathFindExtensionA,1){return extension(a[0],false);}
STDCALL(shlwapi,PathFindExtensionW,1){return extension(a[0],true);}
STDCALL(shlwapi,PathFindFileNameA,1){return file_name(a[0],false);}
STDCALL(shlwapi,PathFindFileNameW,1){return file_name(a[0],true);}
