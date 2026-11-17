// The guest VFS maps file paths; it does not expose Windows volume GUIDs or
// physical device/media enumeration. Report this unsupported capability rather
// than fabricate a volume, serial number, filesystem or removable-media type.
#include "../shim.h"
using namespace shim;
namespace {
bool span(uint32_t pointer,uint64_t size) {
    if(!pointer || uint64_t(pointer)+size>(uint64_t(1)<<32))return false;
    for(uint64_t at=pointer,end=uint64_t(pointer)+size;at<end;) {
        const auto region=rt::vm_query(uint32_t(at));const uint64_t next=uint64_t(region.base)+region.size;
        if(region.free || !region.committed || next<=at)return false;at=next<end?next:end;
    }
    return true;
}
uint32_t first(uint32_t output,uint32_t capacity,bool wide) {
    if(!capacity || !span(output,uint64_t(capacity)*(wide?2:1))){set_last_error(ERROR_INVALID_PARAMETER);return kInvalidHandle;}
    set_last_error(ERROR_NOT_SUPPORTED);return kInvalidHandle;
}
}
STDCALL(kernel32, FindFirstVolumeA, 2) {return first(a[0],a[1],false);}
STDCALL(kernel32, FindFirstVolumeW, 2) {return first(a[0],a[1],true);}
// No search handle is issued while volume enumeration is unsupported. In
// particular, these APIs must never consume unrelated file/event handles.
STDCALL(kernel32, FindNextVolumeA, 3) {set_last_error(ERROR_INVALID_HANDLE);return 0;}
STDCALL(kernel32, FindNextVolumeW, 3) {set_last_error(ERROR_INVALID_HANDLE);return 0;}
STDCALL(kernel32, FindVolumeClose, 1) {set_last_error(ERROR_INVALID_HANDLE);return 0;}
