// Logical user32 windows do not implement Windows common-control widgets.
// InitCommonControlsEx must report this capability honestly: a request for no
// classes is complete, while any real class registration remains unsupported.
#include "../shim.h"
using namespace shim;
namespace {
bool readable(uint32_t pointer,uint32_t size) {
    if(!pointer || uint64_t(pointer)+size>(uint64_t(1)<<32))return false;
    for(uint64_t at=pointer,end=uint64_t(pointer)+size;at<end;) {
        const auto region=rt::vm_query(uint32_t(at));
        const uint64_t next=uint64_t(region.base)+region.size;
        if(region.free || !region.committed || next<=at)return false;
        at=next<end?next:end;
    }
    return true;
}
}
STDCALL(comctl32, InitCommonControlsEx, 1) {
    // INITCOMMONCONTROLSEX contains two DWORDs on both Win32 and Win64.
    // ICC_* class groups occupy bits 0..15 (ICC_WIN95_CLASSES is 0x00FF).
    if(!readable(a[0],8) || rd32(a[0])!=8 || (rd32(a[0]+4)&~0xFFFFu)) {
        set_last_error(ERROR_INVALID_PARAMETER);return 0;
    }
    if(rd32(a[0]+4)){set_last_error(ERROR_NOT_SUPPORTED);return 0;}
    return 1;
}
