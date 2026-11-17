// Production activation-context state with a recording guest-SEH boundary.
#include "recomp/host.h"
#include "../../shims/shim.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <unistd.h>
namespace {
std::string game;
thread_local uint32_t exception_code=0,caller_esp=0;
uint32_t call(X86* cpu,const char* name,std::initializer_list<uint32_t> args){const auto address=shim::resolve_export("kernel32",name,0);assert(address);caller_esp=cpu->esp;return rt::invoke(cpu,address,args,true);}
uint32_t wide(const std::string& text){const uint32_t size=uint32_t(shim::to_utf16(text).size()+1),p=rt::heap_alloc(size*2,true);shim::copy_out_w(p,size,text);return p;}
}
extern "C" {
const RecompImageInfo recomp_image_info={"",0x400000,0x4000,0,0,0,0,0,0};
const RecompModule recomp_modules[]={{"main.exe",&recomp_image_info,nullptr,0,nullptr,0,nullptr,0}};
const uint32_t recomp_module_count=1;
void recomp_resume_at(uint32_t){std::abort();}
}
namespace rt {
void log(const char*,...){}[[noreturn]]void fatal(const char*,...){std::abort();}std::string game_dir(){return game;}
void raise_exception(X86* cpu,uint32_t code,uint32_t flags,uint32_t count,uint32_t parameters){
 assert(flags==0 && count==0 && parameters==0);assert(rd32(cpu->esp)==kReturnSentinel);
 assert(cpu->esp+20==caller_esp);exception_code=code;
}
}
int main(){
 assert(rt::mem_init());X86* cpu=rt::create_main_thread();
 const uint32_t out=rt::heap_alloc(16,true),context=rt::heap_alloc(32,true);
 wr32(out,0xA5A5A5A5);wr32(out+4,0xA5A5A5A5);
 assert(call(cpu,"GetCurrentActCtx",{out}) && rd32(out)==0 && rd32(out+4)==0xA5A5A5A5);
 assert(!call(cpu,"ActivateActCtx",{0,0}));assert(shim::last_error()==shim::ERROR_INVALID_PARAMETER);
 assert(!call(cpu,"ActivateActCtx",{0xDEADBEEF,out}));assert(shim::last_error()==shim::ERROR_INVALID_HANDLE && rd32(out)==0);
 assert(call(cpu,"ActivateActCtx",{0,out}));const uint32_t first=rd32(out);assert(first && rd32(out+4)==0xA5A5A5A5);
 assert(call(cpu,"ActivateActCtx",{0,out}));const uint32_t second=rd32(out);assert(second && second!=first);
 assert(!call(cpu,"DeactivateActCtx",{0,first}));assert(exception_code==0xC015000F && shim::last_error()==14084);
 assert(!call(cpu,"DeactivateActCtx",{1,second}));assert(shim::last_error()==shim::ERROR_INVALID_PARAMETER);
 assert(!call(cpu,"DeactivateActCtx",{2,second}));assert(shim::last_error()==shim::ERROR_INVALID_PARAMETER);
 assert(call(cpu,"DeactivateActCtx",{0,second}));
 std::thread other([&]{X86* current=rt::create_main_thread();const uint32_t value=rt::heap_alloc(4,true);
  assert(call(current,"GetCurrentActCtx",{value}) && !rd32(value));
  assert(!call(current,"DeactivateActCtx",{0,first}));assert(exception_code==0xC0150010);
  assert(call(current,"ActivateActCtx",{0,value}));assert(rd32(value)!=first);assert(call(current,"DeactivateActCtx",{0,rd32(value)}));
 });other.join();
 assert(call(cpu,"DeactivateActCtx",{0,first}));
 assert(!call(cpu,"DeactivateActCtx",{0,first}));assert(exception_code==0xC0150010 && shim::last_error()==14085);
 assert(call(cpu,"ActivateActCtx",{0,out}));const auto bottom=rd32(out);
 assert(call(cpu,"ActivateActCtx",{0,out}));const auto top=rd32(out);
 assert(call(cpu,"DeactivateActCtx",{1,bottom}));assert(!call(cpu,"DeactivateActCtx",{0,top}));assert(exception_code==0xC0150010);
 assert(call(cpu,"GetCurrentActCtx",{out}) && !rd32(out));
 shim::set_last_error(123);call(cpu,"AddRefActCtx",{0});call(cpu,"ReleaseActCtx",{0});assert(shim::last_error()==123);
 call(cpu,"AddRefActCtx",{0xDEADBEEF});assert(shim::last_error()==shim::ERROR_INVALID_HANDLE);
 assert(call(cpu,"CreateActCtxW",{0})==0xFFFFFFFF && shim::last_error()==shim::ERROR_INVALID_PARAMETER);
 wr32(context,31);assert(call(cpu,"CreateActCtxW",{context})==0xFFFFFFFF && shim::last_error()==shim::ERROR_INVALID_PARAMETER);
 wr32(context,32);wr32(context+4,0x40);assert(call(cpu,"CreateActCtxW",{context})==0xFFFFFFFF && shim::last_error()==shim::ERROR_INVALID_PARAMETER);
 wr32(context+4,0);wr32(context+8,wide("missing.manifest"));assert(call(cpu,"CreateActCtxW",{context})==0xFFFFFFFF && shim::last_error()==shim::ERROR_FILE_NOT_FOUND);
 char pattern[]="/tmp/wrc4-actctx-XXXXXX";const char* root=mkdtemp(pattern);assert(root);game=root;
 {std::ofstream file(game+"/test.manifest");file<<"<assembly manifestVersion=\"1.0\" xmlns=\"urn:schemas-microsoft-com:asm.v1\"/>";}
 wr32(context+8,wide("test.manifest"));assert(call(cpu,"CreateActCtxW",{context})==0xFFFFFFFF && shim::last_error()==shim::ERROR_NOT_SUPPORTED);
 wr32(context+8,rt::guest_strdup("test.manifest"));assert(call(cpu,"CreateActCtxA",{context})==0xFFFFFFFF && shim::last_error()==shim::ERROR_NOT_SUPPORTED);
 wr32(context+4,0x88);wr32(context+20,2);wr32(context+28,0x400000);
 assert(call(cpu,"CreateActCtxW",{context})==0xFFFFFFFF && shim::last_error()==shim::ERROR_NOT_SUPPORTED);
 wr32(context+28,0xDEADBEEF);assert(call(cpu,"CreateActCtxW",{context})==0xFFFFFFFF && shim::last_error()==shim::ERROR_INVALID_HANDLE);
 uint32_t oldest=0;
 for(unsigned i=0;i<4096;++i){assert(call(cpu,"ActivateActCtx",{0,out}));if(!i)oldest=rd32(out);}
 assert(!call(cpu,"ActivateActCtx",{0,out}) && !rd32(out) && shim::last_error()==shim::ERROR_NOT_ENOUGH_MEMORY);
 assert(call(cpu,"DeactivateActCtx",{1,oldest}));assert(call(cpu,"GetCurrentActCtx",{out}) && !rd32(out));
 std::filesystem::remove_all(game);
 puts("PASS: production default activation frames, guest32 cookies, LIFO/forced deactivation, thread isolation and explicit unsupported creation");
}
