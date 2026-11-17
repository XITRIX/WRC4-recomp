// Offline Winsock surface: initialization is available, but the emulated stack
// has no network interfaces. Socket/DNS requests fail explicitly; byte order and
// numeric address formatting are local operations and never use host networking.
#include <arpa/inet.h>
#include <sys/socket.h>
#include <algorithm>
#include <atomic>
#include <string>
#include "../shim.h"
using namespace shim;
namespace {
constexpr uint32_t SOCKET_ERROR = 0xFFFFFFFF, WSAEFAULT = 10014, WSAEINVAL = 10022,
    WSAENETDOWN = 10050, WSANOTINITIALISED = 10093, WSAHOST_NOT_FOUND = 11001;
std::atomic<uint32_t> g_started{0};
thread_local uint32_t t_wsa_error = 0;
bool valid_span(uint32_t address, uint64_t bytes) {
    const uint64_t end = uint64_t(address)+bytes;
    if (!address || end > (uint64_t(1)<<32)) return false;
    uint64_t at = address;
    while (at < end) {
        const auto region = rt::vm_query(uint32_t(at));
        if (region.free || !region.committed) return false;
        const uint64_t next = uint64_t(region.base)+region.size;
        if (next <= at) return false;
        at = std::min(next,end);
    }
    return true;
}
bool valid_string(uint32_t address) {
    if (!address) return true;
    uint64_t at=address;
    // DNS names/services beyond this bound cannot be consumed by this layer.
    const uint64_t end=std::min<uint64_t>(uint64_t(address)+65536,uint64_t(1)<<32);
    while(at<end) {
        const auto region=rt::vm_query(uint32_t(at));
        if(region.free || !region.committed)return false;
        const uint64_t next=std::min<uint64_t>(uint64_t(region.base)+region.size,end);
        if(next<=at)return false;
        if(std::memchr(rt::host_ptr(uint32_t(at)),0,size_t(next-at)))return true;
        at=next;
    }
    return false;
}
uint32_t wsa_error(uint32_t code) { t_wsa_error=code;return code; }
uint32_t net_down() {
    wsa_error(g_started.load()?WSAENETDOWN:WSANOTINITIALISED);
    return SOCKET_ERROR;
}
}
STDCALL_ORD(ws2_32, 115, 2) { // WSAStartup(WORD requested, WSADATA[400]) -- PE32 layout.
    if(!valid_span(a[1],400))return WSAEFAULT;
    const uint32_t major=a[0]&255,minor=(a[0]>>8)&255;
    if(!major)return 10092; // WSAVERNOTSUPPORTED
    const uint16_t version=major==1?uint16_t(1|(std::min<uint32_t>(minor,1)<<8)):
        uint16_t(2|((major==2?std::min<uint32_t>(minor,2):2)<<8));
    std::memset(rt::host_ptr(a[1]),0,400);wr16(a[1],version);wr16(a[1]+2,0x0202);
    copy_out(a[1]+4,257,"Offline Winsock 2.2");copy_out(a[1]+261,129,"No network interfaces available");
    g_started.fetch_add(1);return 0;
}
STDCALL_ORD(ws2_32, 116, 0) {
    uint32_t count=g_started.load();
    while(count)if(g_started.compare_exchange_weak(count,count-1))return 0;
    wsa_error(WSANOTINITIALISED);return SOCKET_ERROR;
}
STDCALL_ORD(ws2_32, 111, 0) { return t_wsa_error; }
STDCALL_ORD(ws2_32, 112, 1) { t_wsa_error=a[0];return 0; }
STDCALL_ORD(ws2_32, 23, 3) { return net_down(); } // socket
STDCALL_ORD(ws2_32, 3, 1) { return net_down(); }  // No sockets were created to close.
STDCALL_ORD(ws2_32, 1, 3) { return net_down(); }
STDCALL_ORD(ws2_32, 2, 3) { return net_down(); }
STDCALL_ORD(ws2_32, 4, 3) { return net_down(); }
STDCALL_ORD(ws2_32, 5, 3) { return net_down(); }
STDCALL_ORD(ws2_32, 6, 3) { return net_down(); }
STDCALL_ORD(ws2_32, 7, 5) { return net_down(); }
STDCALL_ORD(ws2_32, 10, 3) { return net_down(); }
STDCALL_ORD(ws2_32, 13, 2) { return net_down(); }
STDCALL_ORD(ws2_32, 16, 4) { return net_down(); }
STDCALL_ORD(ws2_32, 17, 6) { return net_down(); }
STDCALL_ORD(ws2_32, 18, 5) { return net_down(); } // select must not report invented readiness.
STDCALL_ORD(ws2_32, 19, 4) { return net_down(); }
STDCALL_ORD(ws2_32, 20, 6) { return net_down(); }
STDCALL_ORD(ws2_32, 21, 5) { return net_down(); }
STDCALL_ORD(ws2_32, 22, 2) { return net_down(); }
STDCALL_ORD(ws2_32, 151, 2) { // __WSAFDIsSet is a pure guest fd_set membership check.
    if(!valid_span(a[1],4)) { wsa_error(WSAEFAULT);return 0; }
    const uint32_t count=rd32(a[1]);
    if(count>64 || !valid_span(a[1],4+uint64_t(count)*4)) { wsa_error(WSAEFAULT);return 0; }
    for(uint32_t i=0;i<count;++i)if(rd32(a[1]+4+4*i)==a[0])return 1;
    return 0;
}
STDCALL_ORD(ws2_32, 8, 1) { return __builtin_bswap32(a[0]); }
STDCALL_ORD(ws2_32, 14, 1) { return __builtin_bswap32(a[0]); }
STDCALL_ORD(ws2_32, 9, 1) { return __builtin_bswap16(uint16_t(a[0])); }
STDCALL_ORD(ws2_32, 15, 1) { return __builtin_bswap16(uint16_t(a[0])); }
STDCALL_ORD(ws2_32, 11, 1) {
    in_addr address{};
    if(!a[0] || !valid_string(a[0])) { wsa_error(WSAEFAULT);return 0xFFFFFFFF; }
    return inet_pton(AF_INET,a.str(0),&address)==1?address.s_addr:0xFFFFFFFF;
}
STDCALL_ORD(ws2_32, 12, 1) {
    static thread_local uint32_t output=0;
    if(!output)output=rt::heap_alloc(16);
    if(!output){wsa_error(8);return 0;}
    in_addr address{};address.s_addr=a[0];char text[INET_ADDRSTRLEN];
    if(!inet_ntop(AF_INET,&address,text,sizeof text)){wsa_error(WSAEINVAL);return 0;}
    copy_out(output,16,text);return output;
}
STDCALL_ORD(ws2_32, 51, 3) { wsa_error(g_started.load()?WSAHOST_NOT_FOUND:WSANOTINITIALISED);return 0; }
STDCALL_ORD(ws2_32, 52, 1) { wsa_error(g_started.load()?WSAHOST_NOT_FOUND:WSANOTINITIALISED);return 0; }
STDCALL_ORD(ws2_32, 57, 2) {
    if(!g_started.load()){wsa_error(WSANOTINITIALISED);return SOCKET_ERROR;}
    if(a[1]<7 || !valid_span(a[0],a[1])){wsa_error(WSAEFAULT);return SOCKET_ERROR;}
    copy_out(a[0],a[1],"wrc4pc");return 0;
}
STDCALL(ws2_32, getaddrinfo, 4) {
    if(!valid_span(a[3],4))return wsa_error(WSAEFAULT);
    wr32(a[3],0); // No host addrinfo/native pointer can escape into guest memory.
    if(!g_started.load())return wsa_error(WSANOTINITIALISED);
    if(!valid_string(a[0]) || !valid_string(a[1]))return wsa_error(WSAEFAULT);
    if(!a[0] && !a[1])return wsa_error(WSAHOST_NOT_FOUND);
    if(a[2]) {
        if(!valid_span(a[2],32))return wsa_error(WSAEFAULT);
        if(rd32(a[2])&~0xD0Fu)return wsa_error(WSAEINVAL);
        const uint32_t family=rd32(a[2]+4),type=rd32(a[2]+8);
        if(family!=0 && family!=2 && family!=23)return wsa_error(10047);
        if(type>5)return wsa_error(10044);
        if(rd32(a[2]+16)||rd32(a[2]+20)||rd32(a[2]+24)||rd32(a[2]+28))return wsa_error(11003);
    }
    // This bounded offline implementation deliberately issues no address list,
    // including for numeric names, because it exposes no usable sockets/routes.
    return wsa_error(WSAENETDOWN);
}
STDCALL(ws2_32, freeaddrinfo, 1) {
    // getaddrinfo above never issues a list. NULL is valid; unknown addresses
    // are never dereferenced or passed to the runtime allocator.
    if(a[0])wsa_error(WSAEINVAL);return 0;
}
STDCALL(ws2_32, getnameinfo, 7) {
    if(!g_started.load())return wsa_error(WSANOTINITIALISED);
    if((a[6]&~0x1Fu) || (a[2]&&!a[3]) || (a[4]&&!a[5]))return wsa_error(WSAEINVAL);
    if(!a[2]&&!a[4])return wsa_error(WSAHOST_NOT_FOUND);
    if(!valid_span(a[0],a[1]) || a[1]<2)return wsa_error(WSAEFAULT);
    const uint16_t family=rd16(a[0]);const uint32_t size=family==2?16:family==23?28:0;
    if(!size)return wsa_error(10047);
    if(a[1]<size)return wsa_error(WSAEFAULT);
    if((a[2] && !valid_span(a[2],a[3])) || (a[4] && !valid_span(a[4],a[5])))return wsa_error(WSAEFAULT);
    // NI_NOFQDN=1, NUMERICHOST=2, NAMEREQD=4, NUMERICSERV=8, DGRAM=16.
    if(a[2] && (a[6]&4) && !(a[6]&2))return wsa_error(WSAHOST_NOT_FOUND);
    if(a[4] && !(a[6]&8))return wsa_error(WSAHOST_NOT_FOUND);
    char address[INET6_ADDRSTRLEN];
    if(!inet_ntop(family==2?AF_INET:AF_INET6,rt::host_ptr(a[0]+(family==2?4:8)),address,sizeof address))return wsa_error(WSAEINVAL);
    std::string node=address;
    if(family==23 && rd32(a[0]+24))node+="%"+std::to_string(rd32(a[0]+24));
    const uint32_t port=(uint32_t(rd8(a[0]+2))<<8)|rd8(a[0]+3);
    const std::string service=std::to_string(port);
    if((a[2] && a[3]<=node.size()) || (a[4] && a[5]<=service.size()))return wsa_error(WSAEFAULT);
    if(a[2])copy_out(a[2],a[3],node);
    if(a[4])copy_out(a[4],a[5],service);
    return 0;
}
// Named dynamic lookups and ordinal imports resolve to the same implementation.
namespace {
const Registrar startup_name("ws2_32.dll","WSAStartup",0,imp_ws2_32_ord115);
const Registrar cleanup_name("ws2_32.dll","WSACleanup",0,imp_ws2_32_ord116);
const Registrar error_name("ws2_32.dll","WSAGetLastError",0,imp_ws2_32_ord111);
const Registrar set_error_name("ws2_32.dll","WSASetLastError",0,imp_ws2_32_ord112);
}
