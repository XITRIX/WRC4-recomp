// Links real Winsock/IP Helper shims and guest runtime. Never opens host sockets.
#include "recomp/host.h"
#include "../../shims/shim.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
namespace {
uint32_t call(X86* cpu,const char* dll,const char* name,std::initializer_list<uint32_t> args){const auto address=shim::resolve_export(dll,name,0);assert(address);return rt::invoke(cpu,address,args,true);}
uint32_t ordinal(X86* cpu,uint16_t number,std::initializer_list<uint32_t> args){const auto address=shim::resolve_export("ws2_32",nullptr,number);assert(address);return rt::invoke(cpu,address,args,true);}
uint32_t error(X86* cpu){return call(cpu,"ws2_32","WSAGetLastError",{});}
void unchanged(uint32_t start,uint32_t size){for(uint32_t i=0;i<size;++i)assert(rd8(start+i)==0xA5);}
}
extern "C" {
const RecompImageInfo recomp_image_info={"",0x400000,0x4000,0,0,0,0,0,0};
const RecompModule recomp_modules[]={{"main.exe",&recomp_image_info,nullptr,0,nullptr,0,nullptr,0}};
const uint32_t recomp_module_count=1;
void recomp_resume_at(uint32_t){std::abort();}
}
namespace rt {void log(const char*,...){}[[noreturn]]void fatal(const char*,...){std::abort();}}
int main(){
 assert(rt::mem_init());X86* cpu=rt::create_main_thread();
 const uint32_t data=rt::heap_alloc(1024,true),result=rt::heap_alloc(8,true),hints=rt::heap_alloc(32,true),address=rt::heap_alloc(32,true);
 wr32(result,0xFFFFFFFF);wr32(result+4,0xA5A5A5A5);
 assert(call(cpu,"ws2_32","getaddrinfo",{0,0,0,result})==10093 && rd32(result)==0 && rd32(result+4)==0xA5A5A5A5);
 assert(error(cpu)==10093);assert(ordinal(cpu,23,{2,1,6})==0xFFFFFFFF && error(cpu)==10093);
 std::memset(rt::host_ptr(data),0xA5,404);
 assert(call(cpu,"ws2_32","WSAStartup",{0x0202,data})==0);assert(rd16(data)==0x0202 && rd16(data+2)==0x0202);unchanged(data+400,4);
 assert(rd32(data+396)==0); // lpVendorInfo is a 32-bit guest NULL, never a native pointer.
 assert(ordinal(cpu,23,{2,1,6})==0xFFFFFFFF && error(cpu)==10050);
 assert(ordinal(cpu,18,{0,0,0,0,0})==0xFFFFFFFF && error(cpu)==10050);
 assert(call(cpu,"ws2_32","WSAStartup",{0,data})==10092);
 assert(call(cpu,"ws2_32","WSAStartup",{0x0202,0})==10014);
 const uint32_t node=rt::guest_strdup("offline.example.invalid"),service=rt::guest_strdup("1234");
 assert(call(cpu,"ws2_32","getaddrinfo",{node,service,0,result})==10050 && rd32(result)==0);
 wr32(hints+4,99);assert(call(cpu,"ws2_32","getaddrinfo",{node,service,hints,result})==10047);
 wr32(hints+4,2);wr32(hints+24,0x1234);assert(call(cpu,"ws2_32","getaddrinfo",{node,service,hints,result})==11003);wr32(hints+24,0);
 assert(call(cpu,"ws2_32","getaddrinfo",{node,service,0,0})==10014);
 assert(call(cpu,"ws2_32","getaddrinfo",{0x1000,service,0,result})==10014 && rd32(result)==0);
 call(cpu,"ws2_32","freeaddrinfo",{0});call(cpu,"ws2_32","freeaddrinfo",{0xDEADBEEF});assert(error(cpu)==10022);
 // Windows SOCKADDR_IN layout, numeric operations do not imply a usable route.
 wr16(address,2);wr8(address+2,0x1F);wr8(address+3,0x90);wr8(address+4,127);wr8(address+5,0);wr8(address+6,0);wr8(address+7,1);
 std::memset(rt::host_ptr(data),0xA5,128);
 assert(call(cpu,"ws2_32","getnameinfo",{address,16,data,32,data+64,16,10})==0);
 assert(std::strcmp(rt::host_str(data),"127.0.0.1")==0 && std::strcmp(rt::host_str(data+64),"8080")==0);unchanged(data+32,4);unchanged(data+80,4);
 assert(call(cpu,"ws2_32","getnameinfo",{address,16,data,32,0,0,4})==11001);
 std::memset(rt::host_ptr(data),0xA5,128);
 assert(call(cpu,"ws2_32","getnameinfo",{address,16,data,5,data+64,16,10})==10014);unchanged(data,128);
 assert(call(cpu,"ws2_32","getnameinfo",{address,2,data,32,0,0,2})==10014);
 assert(call(cpu,"ws2_32","getnameinfo",{address,16,data,0,0,0,2})==10022);
 assert(call(cpu,"ws2_32","getnameinfo",{address,16,0,0,0,0,0})==11001);
 wr16(address,23);std::memset(rt::host_ptr(address+8),0,16);wr8(address+23,1);
 assert(call(cpu,"ws2_32","getnameinfo",{address,28,data,32,0,0,2})==0 && std::strcmp(rt::host_str(data),"::1")==0);
 // Thread-local error state is independent despite process-wide startup.
 call(cpu,"ws2_32","WSASetLastError",{77});
 std::thread other([&]{X86* c=rt::create_main_thread();assert(error(c)==0);ordinal(c,23,{2,1,6});assert(error(c)==10050);});other.join();assert(error(cpu)==77);
 const uint32_t ipv4=ordinal(cpu,11,{rt::guest_strdup("10.20.30.40")});const uint32_t text=ordinal(cpu,12,{ipv4});assert(std::strcmp(rt::host_str(text),"10.20.30.40")==0);
 assert(text<0x80000000 && rt::heap_size(text)>=16);
 // Empty IP tables use only a 4-byte entry-count header and advertise its size.
 const uint32_t size_pointer=result;wr32(result,0);std::memset(rt::host_ptr(data),0xA5,128);
 assert(call(cpu,"iphlpapi","GetIpAddrTable",{0,size_pointer,0})==122 && rd32(result)==4);
 wr32(result,3);assert(call(cpu,"iphlpapi","GetIpAddrTable",{data,size_pointer,0})==122 && rd32(result)==4);unchanged(data,128);
 assert(call(cpu,"iphlpapi","GetIpAddrTable",{data,size_pointer,1})==0 && rd32(data)==0 && rd32(result)==4);unchanged(data+4,124);
 wr32(result,4);assert(call(cpu,"iphlpapi","GetIpForwardTable",{data,size_pointer,0})==232 && rd32(data)==0 && rd32(result)==4);
 assert(call(cpu,"iphlpapi","GetIpForwardTable",{data,0,0})==87);
 wr32(result,4);assert(call(cpu,"iphlpapi","GetIpAddrTable",{0x1000,result,0})==87 && rd32(result)==4);
 wr32(result,4);assert(call(cpu,"iphlpapi","GetIpAddrTable",{result,result,0})==87 && rd32(result)==4);
 std::memset(rt::host_ptr(data),0xA5,128);wr32(result,128);
 assert(call(cpu,"iphlpapi","GetAdaptersInfo",{data,result})==232 && rd32(result)==0);unchanged(data,128);
 assert(call(cpu,"iphlpapi","GetAdaptersInfo",{0,0})==87);
 assert(call(cpu,"iphlpapi","GetBestRoute",{0x0100007F,0,data})==1231);for(uint32_t i=0;i<56;++i)assert(rd8(data+i)==0);unchanged(data+56,72);
 assert(call(cpu,"iphlpapi","GetBestRoute",{0,0,0})==87);
 assert(call(cpu,"ws2_32","WSACleanup",{})==0);
 assert(call(cpu,"ws2_32","WSACleanup",{})==0xFFFFFFFF && error(cpu)==10093);
 assert(call(cpu,"ws2_32","getnameinfo",{address,28,data,32,0,0,2})==10093);
 puts("PASS: production offline Winsock/IP Helper errors, numeric formatting, guest pointers, thread state and buffer canaries");
}
