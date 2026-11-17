// Production common-control export/dispatch, with no renderer or game fixture.
#include "recomp/host.h"
#include "../../shims/shim.h"
#include <array>
#include <cassert>
#include <cstdio>
#include <cstdlib>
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
 X86 cpu{};cpu.esp=rt::vm_alloc(0,0x10000,true)+0xF000;const uint32_t saved_esp=cpu.esp;
 const auto api=shim::resolve_export("comctl32.dll","InitCommonControlsEx",0);assert(api);
 const auto invoke=[&](uint32_t input){const auto result=rt::invoke(&cpu,api,{input},true);assert(cpu.esp==saved_esp);return result;};
 const auto input=rt::heap_alloc(16,true);wr32(input,8);wr32(input+8,0xA5A5A5A5);wr32(input+12,0xA5A5A5A5);
 shim::set_last_error(12345);assert(invoke(input) && shim::last_error()==12345);
 // The actual launcher requests ICC_WIN95_CLASSES (FF), then ignores FALSE.
 for(const uint32_t flags:{0xFFu,1u,2u,4u,8u,0x10u,0x20u,0x40u,0x80u,0x100u,0x200u,0x400u,0x800u,0x1000u,0x2000u,0x4000u,0x8000u,0xFFFFu}) {
   wr32(input+4,flags);assert(!invoke(input) && shim::last_error()==shim::ERROR_NOT_SUPPORTED);
   assert(rd32(input)==8 && rd32(input+4)==flags && rd32(input+8)==0xA5A5A5A5 && rd32(input+12)==0xA5A5A5A5);
 }
 for(const uint32_t flags:{0x10000u,0xFFFFFFFFu,0x80000000u}) {
   wr32(input+4,flags);assert(!invoke(input) && shim::last_error()==shim::ERROR_INVALID_PARAMETER);
 }
 wr32(input+4,0);
 for(const uint32_t size:{0u,4u,7u,9u,12u,0xFFFFFFFFu}) {
   wr32(input,size);assert(!invoke(input) && shim::last_error()==shim::ERROR_INVALID_PARAMETER && rd32(input)==size);
 }
 for(const uint32_t pointer:{0u,0x1234u,0xFFFFFFFCu})assert(!invoke(pointer) && shim::last_error()==shim::ERROR_INVALID_PARAMETER);
 const uint32_t page=rt::vm_alloc(0,0x1000,true);wr32(page+0xFFC,8);
 assert(!invoke(page+0xFFC) && shim::last_error()==shim::ERROR_INVALID_PARAMETER);
 // A structure may span two contiguous committed VM allocations.
 const uint32_t first=0x20000000;assert(rt::vm_alloc(first,0x10000,true)==first);
 assert(rt::vm_alloc(first+0x10000,0x10000,true)==first+0x10000);
 wr32(first+0xFFFC,8);wr32(first+0x10000,0);assert(invoke(first+0xFFFC));
 wr32(input,8);assert(invoke(input)); // Failed registrations leave no fake class state.
 std::puts("PASS: production common-control capability failure, empty requests, ABI, flags/sizes, mapped bounds and canaries");
}
