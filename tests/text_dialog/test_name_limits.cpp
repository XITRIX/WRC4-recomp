// Actual constructor wrapper with synthetic typed delegates and guest stack.
#include "recomp/host.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>

extern "C" void f_005BDF00(X86*);
namespace {uint32_t teb;X86 expected{};uint32_t seen_capacity;}
extern "C" {
const RecompImageInfo recomp_image_info={"65f33596d64e44f9bada477e0211d7ff9a71701b4cd0d990cf2723dd0712d9f5",0x400000,0x10000,0,0,0,0,0,0};
const RecompModule recomp_modules[]={{"synthetic.exe",&recomp_image_info,nullptr,0,nullptr,0,nullptr,0}};
const uint32_t recomp_module_count=1;
void recomp_resume_at(uint32_t){std::abort();}
void f_005BDF00_orig(X86* cpu){
 assert(rd32(cpu->esp+8)==0x11111111&&rd32(cpu->esp+12)==0x22222222&&rd32(cpu->esp+16)==0x33333333);
 seen_capacity=rd32(cpu->esp+20);cpu->eax=cpu->ecx;cpu->edx=0x11223344;cpu->eflags=0x247;
 cpu->xmm[2].u[3]=0x87654321;cpu->esp+=24;expected=*cpu;
}
}
namespace rt {
uint32_t current_teb(){return teb;}uint32_t current_thread_id(){return 1;}
void log(const char*,...){}[[noreturn]]void fatal(const char*,...){std::abort();}
}
int main(){
 assert(rt::mem_init());teb=rt::vm_alloc(0,4096,true);X86 cpu{};cpu.esp=rt::vm_alloc(0,65536,true)+0xF000;
 assert(rt::vm_alloc(0xE50000,0x10000,true)==0xE50000);wr32(0xE59E5C,0xF1627C);
 const auto receiver=rt::heap_alloc(16,true);wr32(receiver,0xE59E60);wr32(receiver+4,0x01020304);
 auto run=[&](uint32_t input,uint32_t capacity,uint32_t wanted){
  const auto stack=cpu.esp;wr32(stack,0xAABBCCDD);push32(&cpu,capacity);push32(&cpu,0x33333333);
  push32(&cpu,0x22222222);push32(&cpu,0x11111111);push32(&cpu,input);push32(&cpu,rt::kReturnSentinel);cpu.ecx=0x12345678;
  f_005BDF00(&cpu);assert(cpu.esp==stack&&seen_capacity==wanted&&!std::memcmp(&cpu,&expected,sizeof cpu));
  assert(rd32(stack)==0xAABBCCDD&&rd32(stack-4)==capacity); // Original argument/caller memory restored.
 };
 for(uint32_t code:{0x71D740u,0x583740u}){wr32(receiver+8,code);run(receiver,10,32);run(receiver,32,32);}
 for(uint32_t code:{0x5838C0u,0x583470u,0x583650u,0x400000u}){wr32(receiver+8,code);run(receiver,7,7);}
 wr32(receiver+8,0x71D740);wr32(receiver+12,1);run(receiver,10,10);wr32(receiver+12,0);
 wr32(receiver,0xE59E64);run(receiver,10,10);wr32(receiver,0xE59E60);
 wr32(0xE59E5C,0);run(receiver,10,10);wr32(0xE59E5C,0xF1627C);
 run(0,10,10);run(0x1234,10,10);
 std::puts("Name capacity wrapper passed: verified name/surname only, 31+NUL capacity, other fields unchanged, original five args/RET14/CPU and stack canaries");
}
