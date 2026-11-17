#include "shim.h"
#include <cassert>
#include <cmath>
#include <cstring>
#include <cstdio>
extern "C" {
const RecompFnEntry recomp_fn_table[]={{0,nullptr}};const uint32_t recomp_fn_count=0;
const RecompImport recomp_import_table[]={{0,nullptr,nullptr,0,nullptr}};const uint32_t recomp_import_count=0;
const RecompImageInfo recomp_image_info={};
const RecompModule recomp_modules[]={{}};const uint32_t recomp_module_count=0;
}
namespace {
uint32_t count=0;
void initializer(X86* c){++count;c->esp+=4;}
void comparator(X86* c){const int a=int32_t(rd32(rd32(c->esp+4))),b=int32_t(rd32(rd32(c->esp+8)));c->eax=(a>b)-(a<b);c->esp+=4;}
uint32_t call(X86* c,const char* name,std::initializer_list<uint32_t> args={}){auto fn=shim::resolve_export("msvcrt.dll",name,0);assert(fn);return rt::invoke(c,fn,args,false);}
void double_at(uint32_t at,double value){std::memcpy(rt::host_ptr(at),&value,8);}
}
int main(){
 assert(rt::mem_init());X86* c=rt::create_main_thread();
 const uint32_t p=call(c,"calloc",{16,4});assert(p);for(unsigned i=0;i<64;++i)assert(rd8(p+i)==0);
 assert(!call(c,"calloc",{0x80000000,8}));
 const auto io=shim::resolve_export("msvcrt.dll","_iob",0);assert(io&&rd32(io+16)==0&&rd32(io+48)==1&&rd32(io+80)==2);assert(shim::resolve_export("msvcrt.dll","_iob",0)==io);assert(!rt::lookup(io));
 const auto fmt=rt::guest_strdup("%s %08x %I64u %.2f");const auto text=rt::guest_strdup("hello");const auto va=rt::heap_alloc(24,true);wr32(va,text);wr32(va+4,42);wr32(va+8,1);wr32(va+12,1);double_at(va+16,1.25);
 const auto out=rt::heap_alloc(256,true);assert(call(c,"_vsnprintf",{out,128,fmt,va})==30);assert(!std::strcmp(rt::host_str(out),"hello 0000002a 4294967297 1.25"));
 std::memset(rt::host_ptr(out),0xCC,16);assert(call(c,"_vsnprintf",{out,5,fmt,va})==uint32_t(-1));assert(!std::memcmp(rt::host_ptr(out),"hello",5)&&rd8(out+5)==0xCC);
 const auto wide_fmt=rt::heap_alloc(10,true);for(unsigned i=0;i<4;++i)wr16(wide_fmt+2*i,uint16_t("%s!"[i]));const auto wide_text=rt::heap_alloc(12,true);wr16(wide_text,'A');wr16(wide_text+2,0x03A9);wr32(va,wide_text);
 assert(call(c,"_vsnwprintf",{out,10,wide_fmt,va})==3);assert(rd16(out)=='A'&&rd16(out+2)==0x03A9&&rd16(out+4)=='!'&&rd16(out+6)==0);
 const auto init=rt::alloc_thunk(initializer);wr32(p,init);wr32(p+4,0);wr32(p+8,init);call(c,"_initterm",{p,p+12});assert(count==2);
 auto saved=c->ftop;fpush(c,2);fpush(c,3);call(c,"_CIpow");assert(fpop(c)==8&&c->ftop==saved);
 fpush(c,7);fpush(c,3);call(c,"_CIfmod");assert(fpop(c)==1&&c->ftop==saved);
 int values[]={4,-1,7,0,4};std::memcpy(rt::host_ptr(p),values,sizeof values);call(c,"qsort",{p,5,4,rt::alloc_thunk(comparator)});int expected[]={-1,0,4,4,7};assert(!std::memcmp(rt::host_ptr(p),expected,sizeof expected));
 assert((call(c,"_controlfp",{0,0})&0x30000)==0x10000);
 call(c,"_controlfp",{0x20000,0x30000});assert((c->fcw&0x300)==0);
 call(c,"_controlfp",{0x10000,0x30000});assert((c->fcw&0x300)==0x200);
 const auto begin=rt::heap_alloc(8,true);assert(call(c,"__dllonexit",{init,begin,begin+4})==init);auto table=rd32(begin);assert(table&&rd32(table)==init&&rd32(begin+4)==table+4);
 call(c,"free",{p});std::puts("MSVCRT real guest ABI, data exports, formatting, x87, initializer and callback sort passed");
}
