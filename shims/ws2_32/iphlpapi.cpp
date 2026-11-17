// IP Helper views of the same offline guest network as ws2_32.cpp. No host
// interface names, MAC addresses, routes, IPs or native pointers are exposed.
#include <algorithm>
#include "../shim.h"
using namespace shim;
namespace {
constexpr uint32_t kNoData=232, kNetworkUnreachable=1231;
bool valid_span(uint32_t address,uint64_t bytes) {
    const uint64_t end=uint64_t(address)+bytes;
    if(!address || end>(uint64_t(1)<<32))return false;
    uint64_t at=address;
    while(at<end) {
        const auto region=rt::vm_query(uint32_t(at));
        if(region.free || !region.committed)return false;
        const uint64_t next=uint64_t(region.base)+region.size;
        if(next<=at)return false;at=std::min(next,end);
    }
    return true;
}
uint32_t empty_table(uint32_t table,uint32_t size_pointer,uint32_t result) {
    if(!valid_span(size_pointer,4))return ERROR_INVALID_PARAMETER;
    const uint32_t capacity=rd32(size_pointer);
    if(table && capacity && !valid_span(table,capacity))return ERROR_INVALID_PARAMETER;
    if(table && capacity>=4 && uint64_t(size_pointer)<uint64_t(table)+4 && uint64_t(table)<uint64_t(size_pointer)+4)return ERROR_INVALID_PARAMETER;
    wr32(size_pointer,4); // Only the DWORD entry count is needed for an empty table.
    if(!table || capacity<4)return ERROR_INSUFFICIENT_BUFFER;
    wr32(table,0);return result;
}
}
STDCALL(iphlpapi, GetIpAddrTable, 3) { return empty_table(a[0],a[1],ERROR_SUCCESS); }
STDCALL(iphlpapi, GetIpForwardTable, 3) { return empty_table(a[0],a[1],kNoData); }
STDCALL(iphlpapi, GetAdaptersInfo, 2) {
    if(!valid_span(a[1],4))return ERROR_INVALID_PARAMETER;
    const uint32_t capacity=rd32(a[1]);
    if(a[0] && !valid_span(a[0],capacity?capacity:1))return ERROR_INVALID_PARAMETER;
    // There is no IP_ADAPTER_INFO record. Leave the caller's buffer alone;
    // zeroing a record could be mistaken for a fabricated single adapter.
    wr32(a[1],0);return kNoData;
}
STDCALL(iphlpapi, GetBestRoute, 3) {
    // MIB_IPFORWARDROW is fourteen DWORDs in the Windows ABI (56 bytes).
    if(!valid_span(a[2],56))return ERROR_INVALID_PARAMETER;
    std::memset(rt::host_ptr(a[2]),0,56);return kNetworkUnreachable;
}
