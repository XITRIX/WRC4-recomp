// Production LoadImage A/W capability boundaries through real guest dispatch.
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
const uint32_t recomp_module_count=1;
void recomp_resume_at(uint32_t){std::abort();}
}
namespace rt {
uint32_t current_teb(){return teb;}uint32_t current_thread_id(){return 1;}
void log(const char*,...){}[[noreturn]]void fatal(const char*,...){std::abort();}
}
int main() {
 assert(rt::mem_init());teb=rt::vm_alloc(0,0x1000,true);
 X86 cpu{};cpu.esp=rt::vm_alloc(0,0x10000,true)+0xF000;const auto saved_esp=cpu.esp;
 const uint32_t buffer=rt::heap_alloc(128,true);
 for(const bool wide:{false,true}) {
   const auto target=shim::resolve_export("user32.dll",wide?"LoadImageW":"LoadImageA",0);assert(target);
   const auto failure=[&](std::initializer_list<uint32_t> args,uint32_t error) {
     shim::set_last_error(0);cpu.ebx=0x12345678;cpu.esi=0x23456789;cpu.edi=0x3456789A;
     for(auto it=std::rbegin(args);it!=std::rend(args);++it)push32(&cpu,*it);
     push32(&cpu,rt::kReturnSentinel);rt::lookup(target)(&cpu);
     assert(!cpu.eax && cpu.esp==saved_esp && shim::last_error()==error);
     assert(cpu.ebx==0x12345678 && cpu.esi==0x23456789 && cpu.edi==0x3456789A);
   };
   // Both actual launcher sizes produce genuine unsupported failures.
   failure({0x20000000,197,1,32,32,0},50);failure({0x20000000,197,1,16,16,0},50);
   for(const uint32_t type:{0u,1u,2u})failure({0x400000,1,type,0,0,0},50);
   failure({0,32512,2,0,0,0x8040},50); // Valid shared predefined cursor request.
   failure({0x400000,0xFFFF,1,0,0,0},50);failure({0x400000,197,1,0x7FFFFFFF,1,0},50);
   std::memset(rt::host_ptr(buffer),0xA5,128);
   if(wide)shim::copy_out_w(buffer,32,"icon.ico");else shim::copy_out(buffer,32,"icon.ico");
   const std::string original(reinterpret_cast<char*>(rt::host_ptr(buffer)),128);
   failure({0,buffer,1,0,0,0x10},50);failure({0x400000,buffer,1,32,32,0},50);
   assert(std::memcmp(rt::host_ptr(buffer),original.data(),128)==0);
   failure({0x400000,197,3,32,32,0},87);
   failure({0x400000,197,1,0xFFFFFFFF,32,0},87);failure({0x400000,197,1,32,0x80000000,0},87);
   failure({0x400000,197,1,32,32,0x80000000},87);
   failure({0x400000,0,1,32,32,0},87);failure({0,197,1,32,32,0x10},87);
   failure({0x400000,0x123456,1,32,32,0},87);
   if(wide)wr16(buffer,0);else wr8(buffer,0);failure({0,buffer,1,32,32,0x10},87);
   const auto page=rt::vm_alloc(0,0x1000,true),edge=page+0x1000-(wide?2:1);
   if(wide)wr16(edge,'a');else wr8(edge,'a');failure({0,edge,1,32,32,0x10},87);
   rt::vm_free(page,0,true);
   const uint32_t too_long=rt::heap_alloc(32768*(wide?2:1),false);
   std::memset(rt::host_ptr(too_long),'A',32768*(wide?2:1));failure({0,too_long,1,32,32,0x10},87);rt::heap_free(too_long);
 }
 std::puts("PASS: LoadImage A/W return truthful unsupported results, validate names/types/dimensions/flags, preserve inputs and stdcall stack");
}
