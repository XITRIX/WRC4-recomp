// VFS paths do not imply physical Windows volumes. Exercise the real capability
// failures, guest ABI and preservation of unrelated handles and output buffers.
#include "recomp/host.h"
#include "../../shims/shim.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <iterator>
namespace {uint32_t teb;}
extern "C" {
const RecompImageInfo recomp_image_info={"",0x400000,0x4000,0,0,0,0,0,0};
const RecompModule recomp_modules[]={{"test.exe",&recomp_image_info,nullptr,0,nullptr,0,nullptr,0}};
const uint32_t recomp_module_count=1;void recomp_resume_at(uint32_t){std::abort();}
}
namespace rt {
uint32_t current_teb(){return teb;}uint32_t current_thread_id(){return 1;}
void log(const char*,...){}[[noreturn]]void fatal(const char*,...){std::abort();}
}
int main() {
 assert(rt::mem_init());teb=rt::vm_alloc(0,0x1000,true);X86 cpu{};cpu.esp=rt::vm_alloc(0,0x10000,true)+0xF000;
 const uint32_t original_esp=cpu.esp,buffer=rt::heap_alloc(4096,false);
 const auto invoke=[&](const char* name,std::initializer_list<uint32_t> args) {
   const auto function=rt::lookup(shim::resolve_export("kernel32",name,0));assert(function);
   for(auto it=std::rbegin(args);it!=std::rend(args);++it)push32(&cpu,*it);
   push32(&cpu,rt::kReturnSentinel);function(&cpu);assert(cpu.esp==original_esp);return cpu.eax;
 };
 for(const bool wide:{false,true}) {
   const char* first=wide?"FindFirstVolumeW":"FindFirstVolumeA";
   const char* next=wide?"FindNextVolumeW":"FindNextVolumeA";
   std::memset(rt::host_ptr(buffer),0xA5,4096);
   assert(invoke(first,{buffer,1024})==0xFFFFFFFF && shim::last_error()==shim::ERROR_NOT_SUPPORTED);
   for(unsigned i=0;i<4096;++i)assert(rd8(buffer+i)==0xA5);
   assert(invoke(first,{0,1024})==0xFFFFFFFF && shim::last_error()==shim::ERROR_INVALID_PARAMETER);
   assert(invoke(first,{buffer,0})==0xFFFFFFFF && shim::last_error()==shim::ERROR_INVALID_PARAMETER);
   assert(invoke(first,{buffer,0xFFFFFFFF})==0xFFFFFFFF && shim::last_error()==shim::ERROR_INVALID_PARAMETER);
   assert(invoke(first,{0x1234,1024})==0xFFFFFFFF && shim::last_error()==shim::ERROR_INVALID_PARAMETER);
   assert(invoke(first,{0xFFFFFFFC,8})==0xFFFFFFFF && shim::last_error()==shim::ERROR_INVALID_PARAMETER);
   const uint32_t page=rt::vm_alloc(0,4096,true),edge=page+4096-(wide?2:1);
   std::memset(rt::host_ptr(page),0xCC,4096);
   assert(invoke(first,{edge,1})==0xFFFFFFFF && shim::last_error()==shim::ERROR_NOT_SUPPORTED);
   assert(invoke(first,{edge,2})==0xFFFFFFFF && shim::last_error()==shim::ERROR_INVALID_PARAMETER);
   assert(rd8(edge)==0xCC);rt::vm_free(page,0,true);
   const uint32_t unrelated=shim::handle_new(std::make_shared<shim::KObject>(shim::Kind::Other));
   for(const uint32_t handle:{0u,0xFFFFFFFFu,0x12345678u,unrelated}) {
     assert(!invoke(next,{handle,buffer,1024}) && shim::last_error()==shim::ERROR_INVALID_HANDLE);
     assert(!invoke("FindVolumeClose",{handle}) && shim::last_error()==shim::ERROR_INVALID_HANDLE);
   }
   assert(shim::handle_get(unrelated));assert(shim::handle_close(unrelated));
   for(unsigned i=0;i<4096;++i)assert(rd8(buffer+i)==0xA5);
 }
 std::puts("PASS: volume enumeration is explicitly unavailable; A/W bounds, INVALID_HANDLE_VALUE, buffer/handle preservation and stdcall ABI");
}
