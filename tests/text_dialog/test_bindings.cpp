// Production native binding with synthetic guest objects/methods; no game bytes.
#include "../../shims/shim.h"
#include "../../shims/input/text_input.h"
#include "../../platform/platform.h"
#include <cassert>
#include <cstring>
#include <cstdlib>
#include <string>
#include <cstdio>
#include <utility>

extern "C" void f_00B7EE90(X86*);
extern "C" void f_006D8390(X86*);
extern "C" void f_006D81B0(X86*);
namespace {
uint32_t teb,object,text_buffer;
X86 cpu{},expected{};
unsigned prompts=0,clears=0,confirms=0,cancels=0;
bool accept=true;
std::string current="Old",answer="Ab";
void returned(X86* c,unsigned bytes){c->eax=0x89ABCDEF;c->ecx=0x12345678;c->edx=0x76543210;c->eflags=0x247;c->xmm[3].u[1]=0xAABBCCDD;c->esp+=4+bytes;expected=*c;}
uint32_t call(recomp_fn fn,std::initializer_list<uint32_t> args={}){
 const auto stack=cpu.esp;for(auto i=args.end();i!=args.begin();)push32(&cpu,*--i);push32(&cpu,rt::kReturnSentinel);cpu.ecx=object;fn(&cpu);assert(cpu.esp==stack);return cpu.eax;
}
void getter(X86* c){assert(c->ecx==object);for(unsigned i=0;i<current.size();++i)wr16(text_buffer+i*2,uint8_t(current[i]));wr16(text_buffer+current.size()*2,0);c->eax=text_buffer;c->esp+=4;}
void clear(X86* c){assert(c->ecx==object);current.clear();++clears;c->esp+=4;}
void valid(X86* c){assert(c->ecx==object);c->eax=current.empty()?0xABCD0000:0xABCD0001;c->esp+=4;}
void minimum(X86* c){c->eax=0xABCD0001;c->esp+=4;}
void maximum(X86* c){c->eax=0xABCD0020;c->esp+=4;}
void command(X86* c){assert(c->ecx==object);const auto name=std::string(rt::host_str(rd32(c->esp+4)));if(name=="PCBTN_CONFIRM")++confirms;else{assert(name=="PCBTN_BACK");++cancels;}c->esp+=8;}
void finish_typing(){
 uint8_t state[256]{};
 while(shim::text_input::pending()){
  std::memset(state,0,sizeof state);shim::text_input::poll_keyboard(state);
  char16_t text[2]{};int count=0;
  if(state[0xE7]&0x80){assert(shim::text_input::unicode_packet(0xE7,0,state,text,2,count));if(count==1&&text[0]>='A'&&text[0]<='z')current+=char(text[0]);}
 }
 shim::text_input::observe_controller_neutral(true);
}
void event(const char* text){const auto p=rt::guest_strdup(text);call(f_00B7EE90,{p});assert(!std::memcmp(&cpu,&expected,sizeof cpu));rt::heap_free(p);}
void update(){call(f_006D8390,{0x3C888889});assert(!std::memcmp(&cpu,&expected,sizeof cpu));}
}
extern "C" {
const RecompImageInfo recomp_image_info={"65f33596d64e44f9bada477e0211d7ff9a71701b4cd0d990cf2723dd0712d9f5",0x400000,0x10000,0,0,0,0,0,0};
const RecompModule recomp_modules[]={{"synthetic.exe",&recomp_image_info,nullptr,0,nullptr,0,nullptr,0}};
const uint32_t recomp_module_count=1;
void recomp_resume_at(uint32_t){std::abort();}
void f_00B7EE90_orig(X86* c){returned(c,4);}
void f_006D8390_orig(X86* c){returned(c,4);}
void f_006D81B0_orig(X86* c){wr32(object,0xDEADBEEF);returned(c,0);}
}
namespace rt {
uint32_t current_teb(){return teb;}uint32_t current_thread_id(){return 1;}
void log(const char*,...){}[[noreturn]]void fatal(const char*,...){std::abort();}
}
namespace platform {
bool prompt_text(const std::string&,const std::string&,const std::string& initial,std::string& out){++prompts;assert(initial==current);out=answer;return accept;}
}
int main(){
 assert(rt::mem_init());teb=rt::vm_alloc(0,4096,true);cpu.esp=rt::vm_alloc(0,65536,true)+0xF000;
 assert(rt::vm_alloc(0xE80000,0x10000,true)==0xE80000);
 object=rt::heap_alloc(16,true);text_buffer=rt::heap_alloc(128,true);wr32(object,0xE81EF4);wr32(0xE81EF0,0xF2CBC0);
 const std::pair<unsigned,uint32_t> slots[]={{6,0xB7EE90},{8,0x6D8390},{22,0x6FDD80},{35,0x6D8280},{36,0x6D5320},{37,0x6D8290},{38,0x6D82F0},{39,0x6D8300}};
 for(const auto& slot:slots)wr32(0xE81EF4+slot.first*4,slot.second);
 rt::register_thunk(0xB7EE90,f_00B7EE90);rt::register_thunk(0x6D8390,f_006D8390);rt::register_thunk(0x6D81B0,f_006D81B0);
 rt::register_thunk(0x6FDD80,command);rt::register_thunk(0x6D8280,getter);rt::register_thunk(0x6D5320,clear);
 rt::register_thunk(0x6D8290,valid);rt::register_thunk(0x6D82F0,minimum);rt::register_thunk(0x6D8300,maximum);
 update();assert(!prompts); // Construction/update alone is not a text-focus event.
 event("FRM_NAV_EN");event("FRM_NAV_EN");assert(!prompts);update();assert(prompts==1&&clears==1&&!confirms);
 finish_typing();update();assert(current=="Ab"&&confirms==1);update();assert(prompts==1&&confirms==1);
 event("FRM_EXIT");shim::text_input::observe_controller_neutral(true);
 // Cancel routes Back, preserves current text, and uses the same real body ABI.
 accept=false;event("FRM_NAV_EN");update();assert(prompts==2&&clears==1&&cancels==1&&current=="Ab");
 event("FRM_EXIT_end");shim::text_input::observe_controller_neutral(true);
 // A bad RTTI/vtable binding must not manufacture a prompt.
 wr32(object,0x12340000);event("FRM_NAV_EN");update();assert(prompts==2);wr32(object,0xE81EF4);
 event("FRM_NAV_EN");call(f_006D81B0);assert(!std::memcmp(&cpu,&expected,sizeof cpu));update();assert(prompts==2);
 std::puts("Text dialog binding passed: genuine ready/exit events, public methods, filter queue, confirm/back, target identity and full CPU/stack preservation");
}
