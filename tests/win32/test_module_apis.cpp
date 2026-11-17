// Links production process/string shims, module registry, memory and dispatch.
#include "recomp/host.h"
#include "../../shims/shim.h"
#include "../../shims/vfs.h"
#include "../../platform/platform.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
namespace {
uint32_t teb;
platform::Renderer selected_renderer=platform::Renderer::DX9;
const RecompImageInfo engine={"",0x10000000,0x4000,0,0,0,0,0,0};
const RecompExport engine_exports[]={{"NativeCandidate",7,0x10001010},{"Unchanged",8,0x10001020}};
void native_candidate(X86* cpu){cpu->eax=rd32(cpu->esp+4)^0x12345678u;cpu->esp+=8;}
const RecompImageInfo unicode={"",0x20000000,0x4000,0,0x20001000,0x20001004,0x20002000,0,0};
uint32_t wide(const std::string& text) {
 const auto size=uint32_t(shim::to_utf16(text).size()+1);
 const uint32_t output=rt::heap_alloc(size*2,true);
 shim::copy_out_w(output,size,text);return output;
}
uint32_t call(X86& cpu,const char* name,std::initializer_list<uint32_t> args) {
 const uint32_t target=shim::resolve_export("kernel32.dll",name,0);
 assert(target && rt::lookup(target));return rt::invoke(&cpu,target,args,true);
}
}
extern "C" {
const RecompImageInfo recomp_image_info={"",0x400000,0x4000,0,0,0,0,0,0};
const RecompModule recomp_modules[]={
 {"WRC4.exe",&recomp_image_info,nullptr,0,nullptr,0,nullptr,0},
 {"Engine.dll",&engine,nullptr,0,nullptr,0,engine_exports,2},
 {"engine-\xF0\x9F\x90\xBE.dll",&unicode,nullptr,0,nullptr,0,nullptr,0}};
const uint32_t recomp_module_count=3;
void recomp_resume_at(uint32_t) { std::abort(); }
}
namespace rt {
uint32_t current_teb(){return teb;} uint32_t current_thread_id(){return 1;}
void log(const char*, ...){} [[noreturn]] void fatal(const char*, ...){std::abort();}
void raise_exception(X86*,uint32_t,uint32_t,uint32_t,uint32_t){std::abort();}
void rtl_unwind(X86*,uint32_t,uint32_t,uint32_t){std::abort();}
}
namespace platform { Renderer renderer(){return selected_renderer;} }
int main() {
 assert(rt::mem_init());teb=rt::vm_alloc(0,0x1000,true);
 X86 cpu{};cpu.esp=rt::vm_alloc(0,0x10000,true)+0xF000;
 const uint32_t output=rt::heap_alloc(1024,true);
 // A host shim alone cannot replace a lifted DLL. Only the named opt-in
 // intercepts both named and ordinal GetProcAddress, retaining raw fallback.
 shim::register_shim("Engine.dll","Unchanged",0,native_candidate);
 assert(call(cpu,"GetProcAddress",{0x10000000,rt::guest_strdup("Unchanged")})==0x10001020);
 shim::register_guest_export_override("ENGINE.DLL","NativeCandidate",native_candidate);
 shim::register_guest_export_override("Engine.dll","Absent",native_candidate);
 const auto native=call(cpu,"GetProcAddress",{0x10000000,rt::guest_strdup("NativeCandidate")});
 assert(native&&rt::lookup(native)==native_candidate);
 assert(call(cpu,"GetProcAddress",{0x10000000,7})==native);
 assert(rt::guest_module_export(0x10000000,"NativeCandidate",0)==0x10001010);
 const auto before=cpu.esp;assert(rt::invoke(&cpu,native,{0xaabbccddu},true)==(0xaabbccddu^0x12345678u));assert(cpu.esp==before);
 assert(!call(cpu,"GetProcAddress",{0x10000000,rt::guest_strdup("Absent")}));
 assert(call(cpu,"GetModuleHandleW",{0})==0x400000);
 assert(call(cpu,"GetModuleHandleW",{wide("C:\\WRC4\\ENGINE.DLL")})==0x10000000);
 assert(call(cpu,"GetModuleHandleA",{rt::guest_strdup("engine")})==0x10000000);
 assert(call(cpu,"GetModuleHandleW",{wide("kernel32.dll")})==0x7C800000);
 assert(!call(cpu,"GetModuleHandleW",{wide("missing.dll")}));assert(shim::last_error()==shim::ERROR_MOD_NOT_FOUND);
 assert(call(cpu,"LoadLibraryW",{wide("Engine.dll")})==0x10000000);
 assert(call(cpu,"LoadLibraryW",{wide("kernel32")})==0x7C800000);
 for(const bool is_wide:{false,true}) {
   const char* api=is_wide?"LoadLibraryExW":"LoadLibraryExA";
   const auto text=[&](const std::string& name){return is_wide?wide(name):rt::guest_strdup(name);};
   assert(call(cpu,api,{text("Engine.dll"),0,0})==0x10000000);
   assert(call(cpu,api,{text("kernel32"),0,0})==0x7C800000);
   const uint32_t translation=text("C:\\WRC4\\LauncherDialogDLLENG.dll");
   assert(!call(cpu,api,{translation,0,0}) && shim::last_error()==shim::ERROR_MOD_NOT_FOUND);
   assert(!call(cpu,api,{text("d3d11.dll"),0,0}) && shim::last_error()==shim::ERROR_MOD_NOT_FOUND);
   assert(!call(cpu,api,{text("Engine.dll"),123,0}) && shim::last_error()==shim::ERROR_INVALID_PARAMETER);
   assert(!call(cpu,api,{0,0,0}) && shim::last_error()==shim::ERROR_INVALID_PARAMETER);
   assert(!call(cpu,api,{text(""),0,0}) && shim::last_error()==shim::ERROR_INVALID_PARAMETER);
   assert(!call(cpu,api,{0x1234,0,0}) && shim::last_error()==shim::ERROR_INVALID_PARAMETER);
   for(const uint32_t flags:{1u,2u,8u,0x20u,0x40u,0x800u})
     assert(!call(cpu,api,{text("Engine.dll"),0,flags}) && shim::last_error()==shim::ERROR_NOT_SUPPORTED);
   for(const uint32_t flags:{0x80000000u,0x42u,0x808u})
     assert(!call(cpu,api,{text("Engine.dll"),0,flags}) && shim::last_error()==shim::ERROR_INVALID_PARAMETER);
   const uint32_t page=rt::vm_alloc(0,0x1000,true),edge=page+0x1000-(is_wide?2:1);
   if(is_wide)wr16(edge,'a');else wr8(edge,'a');
   assert(!call(cpu,api,{edge,0,0}) && shim::last_error()==shim::ERROR_INVALID_PARAMETER);
   rt::vm_free(page,0,true);
 }
 assert(call(cpu,"LoadLibraryExW",{wide("engine-\xF0\x9F\x90\xBE.dll"),0,0})==0x20000000);

 assert(!call(cpu,"LoadLibraryW",{0}));assert(shim::last_error()==shim::ERROR_INVALID_PARAMETER);
 assert(!call(cpu,"LoadLibraryW",{wide("d3d11.dll")}));assert(shim::last_error()==shim::ERROR_MOD_NOT_FOUND);
 selected_renderer=platform::Renderer::DX11;
 assert(call(cpu,"LoadLibraryA",{rt::guest_strdup("d3d11.dll")})==0x69800000);
 const std::string path=std::string(vfs::kInstallDir)+"\\Engine.dll";
 assert(call(cpu,"GetModuleFileNameW",{0x10000000,output,512})==path.size());assert(shim::from_utf16(output)==path);
 assert(call(cpu,"GetModuleFileNameA",{0x10000000,output,512})==path.size());assert(std::string(rt::host_str(output))==path);
 const std::string host_path="C:\\Windows\\system32\\kernel32.dll";
 assert(call(cpu,"GetModuleFileNameW",{0x7C800000,output,512})==host_path.size());assert(shim::from_utf16(output)==host_path);
 const std::string main_path=std::string(vfs::kInstallDir)+"\\WRC4.exe";
 assert(call(cpu,"GetModuleFileNameW",{0,output,512})==main_path.size());assert(shim::from_utf16(output)==main_path);
 const std::string unicode_name="engine-\xF0\x9F\x90\xBE.dll",unicode_path=std::string(vfs::kInstallDir)+"\\"+unicode_name;
 assert(call(cpu,"GetModuleHandleW",{wide(unicode_name)})==0x20000000);
 assert(call(cpu,"GetModuleFileNameW",{0x20000000,output,512})==shim::to_utf16(unicode_path).size());assert(shim::from_utf16(output)==unicode_path);
 wr16(output+8,0x1234);
 assert(call(cpu,"GetModuleFileNameW",{0x10000000,output,4})==4);assert(shim::last_error()==shim::ERROR_INSUFFICIENT_BUFFER);
 assert(shim::from_utf16(output)=="C:\\");assert(rd16(output+8)==0x1234);
 assert(!call(cpu,"GetModuleFileNameW",{0x123,output,512}));assert(shim::last_error()==shim::ERROR_MOD_NOT_FOUND);
 assert(!call(cpu,"GetModuleFileNameW",{0,0,512}));assert(shim::last_error()==shim::ERROR_INVALID_PARAMETER);
 assert(!call(cpu,"GetModuleFileNameW",{0,output,0}));assert(shim::last_error()==shim::ERROR_INSUFFICIENT_BUFFER);
 assert(call(cpu,"GetModuleHandleExW",{6,0x10003FFF,output}));assert(rd32(output)==0x10000000);
 assert(!call(cpu,"GetModuleHandleExW",{6,0x10004000,output}));assert(!rd32(output));assert(shim::last_error()==shim::ERROR_MOD_NOT_FOUND);
 assert(call(cpu,"GetModuleHandleExW",{0,wide("Engine.dll"),output}));assert(rd32(output)==0x10000000);
 assert(call(cpu,"GetModuleHandleExW",{1,0,output}));assert(rd32(output)==0x400000);
 assert(!call(cpu,"GetModuleHandleExW",{3,0,output}));assert(shim::last_error()==shim::ERROR_INVALID_PARAMETER);
 assert(!call(cpu,"GetModuleHandleExW",{8,0,output}));assert(shim::last_error()==shim::ERROR_INVALID_PARAMETER);
 assert(!call(cpu,"GetModuleHandleExW",{0,0,0}));assert(shim::last_error()==shim::ERROR_INVALID_PARAMETER);
 assert(!call(cpu,"DisableThreadLibraryCalls",{0}));assert(shim::last_error()==shim::ERROR_INVALID_PARAMETER);
 assert(!call(cpu,"DisableThreadLibraryCalls",{0x400000}));assert(shim::last_error()==shim::ERROR_INVALID_PARAMETER);
 assert(!call(cpu,"DisableThreadLibraryCalls",{0xDEADBEEF}));assert(shim::last_error()==shim::ERROR_INVALID_PARAMETER);
 assert(!call(cpu,"DisableThreadLibraryCalls",{0x20000000}));assert(shim::last_error()==shim::ERROR_INVALID_PARAMETER);
 assert(call(cpu,"DisableThreadLibraryCalls",{0x10000000}));assert(call(cpu,"DisableThreadLibraryCalls",{0x10000000}));
 std::memset(rt::host_ptr(output),0xFF,72);call(cpu,"GetStartupInfoW",{output});assert(rd32(output)==68);
 for(uint32_t i=4;i<68;++i)assert(rd8(output+i)==0);assert(rd32(output+68)==0xFFFFFFFF);
 assert(call(cpu,"GetErrorMode",{})==0);
 assert(call(cpu,"SetErrorMode",{1})==0 && call(cpu,"GetErrorMode",{})==1);
 assert(call(cpu,"SetErrorMode",{0x8004})==1 && call(cpu,"GetErrorMode",{})==0x8004);
 assert(call(cpu,"SetErrorMode",{0})==0x8004 && call(cpu,"GetErrorMode",{})==4);
 puts("PASS: production ANSI/UTF-16 module shims, registry, truncation/errors, startup info");
}
